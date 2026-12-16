#include <juce_audio_utils/juce_audio_utils.h>
#include <SoundTouch.h>
#include <rubberband/RubberBandStretcher.h>
#include <memory>
#include <BPMDetect.h>
#include <cmath>
#include <atomic>
#include <limits>
#include <vector>
#include <algorithm>
#include <array>
#include <thread>
#include <mutex>


// Fallback BPM estimator based on the autocorrelation of short-window energy.
// It runs once when a track is loaded (not on the realtime audio thread).
static double estimateBpmFromEnergy(const juce::AudioBuffer<float>& audio, double sampleRate)
{
    if (audio.getNumSamples() < static_cast<int>(sampleRate * 2.0) || sampleRate <= 0.0)
        return 0.0;

    constexpr double windowSeconds = 0.01; // 10 ms energy envelope
    const int hop = juce::jmax(1, static_cast<int>(sampleRate * windowSeconds));
    const int frameCount = audio.getNumSamples() / hop;
    if (frameCount < 200)
        return 0.0;

    std::vector<double> envelope(static_cast<size_t>(frameCount), 0.0);
    const int channels = audio.getNumChannels();
    for (int frame = 0; frame < frameCount; ++frame)
    {
        const int start = frame * hop;
        double energy = 0.0;
        for (int i = 0; i < hop; ++i)
            for (int ch = 0; ch < channels; ++ch)
            {
                const double sample = audio.getSample(ch, start + i);
                energy += sample * sample;
            }
        envelope[static_cast<size_t>(frame)] =
            std::sqrt(energy / static_cast<double>(hop * juce::jmax(1, channels)));
    }

    // Emphasise attacks rather than sustained musical energy.
    double mean = 0.0;
    std::vector<double> onset(static_cast<size_t>(frameCount), 0.0);
    for (int i = 1; i < frameCount; ++i)
    {
        const double rise = juce::jmax(0.0, envelope[static_cast<size_t>(i)] -
                                             envelope[static_cast<size_t>(i - 1)]);
        onset[static_cast<size_t>(i)] = rise;
        mean += rise;
    }
    mean /= static_cast<double>(frameCount);
    for (auto& value : onset)
        value -= mean;

    const int minLag = juce::jmax(1, static_cast<int>(std::floor(60.0 / (180.0 * windowSeconds))));
    const int maxLag = static_cast<int>(std::ceil(60.0 / (70.0 * windowSeconds)));
    double bestScore = 0.0;
    int bestLag = 0;
    for (int lag = minLag; lag <= maxLag; ++lag)
    {
        double score = 0.0;
        for (int i = lag; i < frameCount; ++i)
            score += onset[static_cast<size_t>(i)] * onset[static_cast<size_t>(i - lag)];
        if (score > bestScore)
        {
            bestScore = score;
            bestLag = lag;
        }
    }

    if (bestLag == 0 || bestScore <= 0.0)
        return 0.0;
    return 60.0 / (static_cast<double>(bestLag) * windowSeconds);
}


/**
 * The audio-device callback must never run SoundTouch or decode MP3s.
 * An independent worker per deck maintains an output FIFO. The callback
 * only copies already-rendered stereo frames, avoiding realtime stalls.
 *
 * KEY LOCK off: JUCE resampling (continuous tempo with changing pitch).
 * KEY LOCK on: Rubber Band real-time time stretching (tempo changes, stable key).
 */
class PitchTempoSource : public juce::AudioSource, private juce::Thread
{
public:
    explicit PitchTempoSource(juce::AudioTransportSource& source)
        : juce::Thread("DJ Studio RB pitch renderer"),
          transport(source), resampler(&source, false, 2), outputFifo(fifoCapacity)
    {
    }

    ~PitchTempoSource() override
    {
        stopThread(3000);
    }

    void prepareToPlay(int samplesPerBlockExpected, double sampleRate) override
    {
        stopThread(3000);
        outputFifo.reset();
        sampleRateHz = sampleRate;
        ringBuffer.setSize(2, fifoCapacity, false, true, true);
        inputBuffer.setSize(2, 2048, false, true, true);
        rubberBandOutput.setSize(2, 8192, false, true, true);
        resampler.setResamplingRatio(1.0);
        resampler.prepareToPlay(juce::jmax(2048, samplesPerBlockExpected), sampleRate);

        // Rubber Band real-time stretcher: tempo changes while pitch remains fixed.
        // Use the lower-CPU R2 engine for compatibility with older Intel Macs.
        const auto options = RubberBand::RubberBandStretcher::OptionProcessRealTime
                           | RubberBand::RubberBandStretcher::OptionEngineFaster
                           | RubberBand::RubberBandStretcher::OptionChannelsTogether
                           | RubberBand::RubberBandStretcher::OptionTransientsCrisp
                           | RubberBand::RubberBandStretcher::OptionThreadingNever;
        rubberBand.reset(new RubberBand::RubberBandStretcher(
            static_cast<size_t>(sampleRate), 2, options, 1.0, 1.0));
        rubberBand->setMaxProcessSize(2048);
        rubberBand->setTimeRatio(1.0);
        rubberBand->setPitchScale(1.0);
        currentMode = -1;
        appliedPercent = 0.0;
        appliedKeyLock = preservePitch.load();
        lastHandledReset = resetRequest.load();
        lastConsumedReset.store(lastHandledReset, std::memory_order_release);
        resetAck.store(lastHandledReset);
        edgeFadeRemaining = 0;
        previousOutput[0] = previousOutput[1] = 0.0f;
        underrunCount.store(0);
        startThread(juce::Thread::Priority::high);
    }

    void releaseResources() override
    {
        stopThread(3000);
        outputFifo.reset();
        rubberBand.reset();
        resampler.releaseResources();
    }

    void setPitchPercent(double percent, bool preserveKey)
    {
        requestedPercent.store(juce::jlimit(-16.0, 16.0, percent));
        preservePitch.store(preserveKey);
        notify();
    }

    void setJogBend(double percent) { jogPercent.store(percent); notify(); }

    // Position of the audio currently reaching the speakers, not the renderer's
    // read-ahead position. The renderer fills this FIFO ahead of playback.
    double getAudiblePosition() const
    {
        const double rate = 1.0 + (requestedPercent.load(std::memory_order_relaxed)
                                  + jogPercent.load(std::memory_order_relaxed)) / 100.0;
        const double queuedSeconds = sampleRateHz > 0.0
            ? static_cast<double>(outputFifo.getNumReady()) / sampleRateHz : 0.0;
        return juce::jmax(0.0, transport.getCurrentPosition() - queuedSeconds * rate);
    }

    // Waveform zoom follows only the permanent pitch fader.
    // Temporary jog pitch-bend moves the audio/playhead, never stretches
    // the waveform display while the DJ nudges a beat into alignment.
    double getWaveformTempoRatio() const noexcept
    {
        const double basePercent = requestedPercent.load(std::memory_order_relaxed);
        return juce::jlimit(0.5, 1.5, 1.0 + basePercent / 100.0);
    }

    // Call after a track load, jump, loop or jog seek.
    void resetStream()
    {
        resetRequest.fetch_add(1);
        notify();
    }

    // Queue CUE transport operations for this deck's worker thread. The UI
    // thread only posts an atomic request and never waits for AudioTransportSource.
    void requestCueSeek(double position)
    {
        requestedCuePosition.store(juce::jmax(0.0, position), std::memory_order_release);
        cueSeekRequested.store(true, std::memory_order_release);
        cueSeekInFlight.store(true, std::memory_order_release);
        notify();
    }

    // Arm a clean, pre-buffered start. Keep the device callback silent until
    // the worker has rendered a safety block, avoiding a partial first block.
    void armStart() { startReadyPulse.store(false); startGate.store(true, std::memory_order_release); notify(); }
    bool consumeStartReady() { return startReadyPulse.exchange(false, std::memory_order_acq_rel); }
    void holdOutputForStart(bool hold) { holdOutput.store(hold, std::memory_order_release); notify(); }
    void releasePreparedCueGate()
    {
        // CUE has already primed a complete output block. Do not leave a stale
        // generic start gate armed from an earlier PLAY when releasing that block.
        startGate.store(false, std::memory_order_release);
        // Restore the mixer gain on the first prepared audio block.
        startReadyPulse.store(true, std::memory_order_release);
        notify();
    }
    bool isStartPrimed() const noexcept
    {
        const auto requested = resetRequest.load(std::memory_order_acquire);
        return !cueSeekInFlight.load(std::memory_order_acquire)
            && !cueSeekRequested.load(std::memory_order_acquire)
            && resetAck.load(std::memory_order_acquire) == requested
            && lastConsumedReset.load(std::memory_order_acquire) == requested
            && outputFifo.getNumReady() >= targetBuffered;
    }

    // Wake the renderer after PLAY without clearing its prepared audio queue.
    void wakeRenderer() { notify(); }

    int getUnderrunCount() const noexcept { return underrunCount.load(); }

    void getNextAudioBlock(const juce::AudioSourceChannelInfo& info) override
    {
        if (info.buffer == nullptr || info.numSamples <= 0)
            return;

        info.clearActiveBufferRegion();
        if (!transport.isPlaying())
        {
            if (!holdOutput.load(std::memory_order_acquire))
                discardQueuedOutput();
            notify();
            return;
        }

        const auto desiredReset = resetRequest.load();
        if (desiredReset != lastConsumedReset.load(std::memory_order_acquire))
        {
            discardQueuedOutput();
            lastConsumedReset.store(desiredReset, std::memory_order_release);
        }
        if (resetAck.load() != desiredReset)
        {
            notify();
            return;
        }

        // Silent CUE pre-roll: let the renderer fill the FIFO without consuming it.
        if (holdOutput.load(std::memory_order_acquire))
        {
            notify();
            return;
        }

        // Do not expose the first fragment of a new stream to the output.
        // Wait for a complete safety block so PLAY never begins with a tiny skip.
        if (startGate.load(std::memory_order_acquire))
        {
            const int requiredFrames = juce::jmin(targetBuffered, juce::jmax(startupReadyFrames, info.numSamples));
            if (outputFifo.getNumReady() < requiredFrames)
            {
                notify();
                return;
            }
            startGate.store(false, std::memory_order_release);
            startReadyPulse.store(true, std::memory_order_release);
        }

        const int available = juce::jmin(info.numSamples, outputFifo.getNumReady());
        if (available < info.numSamples)
            underrunCount.fetch_add(1);
        if (available > 0)
        {
            int start1 = 0, size1 = 0, start2 = 0, size2 = 0;
            outputFifo.prepareToRead(available, start1, size1, start2, size2);
            const int channels = juce::jmin(2, info.buffer->getNumChannels());
            for (int ch = 0; ch < channels; ++ch)
            {
                if (size1 > 0)
                    info.buffer->copyFrom(ch, info.startSample, ringBuffer, ch, start1, size1);
                if (size2 > 0)
                    info.buffer->copyFrom(ch, info.startSample + size1, ringBuffer, ch, start2, size2);
            }
            outputFifo.finishedRead(size1 + size2);
        }
        notify();
    }

private:
    static constexpr int fifoCapacity = 131072;
    // Keep a moderate output cushion. A very large queue makes live PITCH
    // changes arrive late because already-rendered audio cannot be retimed.
    // Underrun counters are zero on the user's system, so prioritize control
    // responsiveness rather than adding more latency.
    static constexpr int targetBuffered = 1024;
    juce::AudioTransportSource& transport;
    juce::ResamplingAudioSource resampler;
    std::unique_ptr<RubberBand::RubberBandStretcher> rubberBand;
    juce::AudioBuffer<float> ringBuffer, inputBuffer, rubberBandOutput;
    juce::AbstractFifo outputFifo;
    double sampleRateHz = 0.0;
     std::atomic<double> requestedPercent{0.0};
    std::atomic<double> jogPercent{0.0};
    std::atomic<bool> preservePitch{true};
    std::atomic<unsigned int> resetRequest{0}, resetAck{0};
    std::atomic<int> underrunCount{0};
    std::atomic<bool> startGate{false};
    std::atomic<bool> startReadyPulse{false};
    std::atomic<bool> holdOutput{false};
    std::atomic<bool> cueSeekRequested{false};
    std::atomic<bool> cueSeekInFlight{false};
    std::atomic<double> requestedCuePosition{0.0};
    static constexpr int startupReadyFrames = 1024;
    unsigned int lastHandledReset = 0;
    std::atomic<unsigned int> lastConsumedReset{ 0 };
    int currentMode = -1; // 0 = clean/resampled, 1 = preserve tonalidad
    double appliedPercent = 0.0;
    bool appliedKeyLock = true;
    static constexpr int fadeLength = 512;
    int edgeFadeRemaining = 0;
    float previousOutput[2] = {0.0f, 0.0f};

    float blendTransition(int channel, float sample, int fadeRemaining)
    {
        if (fadeRemaining <= 0)
            return sample;
        const float mix = 1.0f - static_cast<float>(fadeRemaining) / fadeLength;
        return previousOutput[channel] * (1.0f - mix) + sample * mix;
    }

    void discardQueuedOutput()
    {
        const int available = outputFifo.getNumReady();
        if (available > 0)
        {
            int s1 = 0, n1 = 0, s2 = 0, n2 = 0;
            outputFifo.prepareToRead(available, s1, n1, s2, n2);
            outputFifo.finishedRead(n1 + n2);
        }
    }

    // Assemble the next audio block on the background thread. Smooth the
    // first 512 samples when the playback DSP path changes to avoid a click.
    void queueAudio(const juce::AudioBuffer<float>& block, int count)
    {
        if (count <= 0)
            return;
        const int amount = juce::jmin(count, outputFifo.getFreeSpace());
        if (amount <= 0)
            return;
        int s1 = 0, n1 = 0, s2 = 0, n2 = 0;
        outputFifo.prepareToWrite(amount, s1, n1, s2, n2);
        for (int i = 0; i < amount; ++i)
        {
            const int destination = i < n1 ? s1 + i : s2 + i - n1;
            const int fading = edgeFadeRemaining;
            for (int ch = 0; ch < 2; ++ch)
            {
                const float v = blendTransition(ch, block.getSample(ch, i), fading);
                ringBuffer.setSample(ch, destination, v);
                previousOutput[ch] = v;
            }
            if (edgeFadeRemaining > 0)
                --edgeFadeRemaining;
        }
        outputFifo.finishedWrite(n1 + n2);
    }

 
    void renderOnce(int mode)
    {
        if (mode == 0)
        {
            // Normal speed and pitch changes without KEY LOCK are rendered
            // using JUCE interpolation, never SoundTouch.
            juce::AudioSourceChannelInfo block(&inputBuffer, 0, 2048);
            resampler.getNextAudioBlock(block);
            queueAudio(inputBuffer, 2048);
            return;
        }

        constexpr int rubberBandBlock = 2048;
        juce::AudioSourceChannelInfo block(&inputBuffer, 0, rubberBandBlock);
        resampler.getNextAudioBlock(block);

        const float* inputChannels[2] = {
            inputBuffer.getReadPointer(0), inputBuffer.getReadPointer(1)
        };
        rubberBand->process(inputChannels, static_cast<size_t>(rubberBandBlock), false);

        // Drain all currently available stretched frames into the prepared FIFO.
        // Rubber Band may return a different frame count from the input because
        // tempo is changed independently of pitch.
        int available = rubberBand->available();
        while (available > 0 && outputFifo.getFreeSpace() > 0)
        {
            const int request = juce::jmin(available, rubberBandOutput.getNumSamples());
            float* outputChannels[2] = {
                rubberBandOutput.getWritePointer(0), rubberBandOutput.getWritePointer(1)
            };
            const size_t received = rubberBand->retrieve(outputChannels, static_cast<size_t>(request));
            if (received == 0)
                break;
            queueAudio(rubberBandOutput, static_cast<int>(received));
            available = rubberBand->available();
        }
    }

    void run() override
    {
        while (!threadShouldExit())
        {
            // Perform stop/seek/start away from the message thread. Some audio
            // backends briefly serialize setPosition() with their callback; doing
            // it here prevents the entire DJ interface from freezing on CUE.
            if (cueSeekRequested.exchange(false, std::memory_order_acq_rel))
            {
                // The output is already muted. Never call stop() from the
                // renderer: JUCE stop waits for a subsequent transport read,
                // which this very thread must perform.
                transport.setPosition(requestedCuePosition.load(std::memory_order_acquire));
                resetRequest.fetch_add(1, std::memory_order_acq_rel);
                if (!transport.isPlaying()) transport.start();
                cueSeekInFlight.store(false, std::memory_order_release);
            }

            if (!transport.isPlaying())
            {
                // Preserve DSP history and queued frames across pause/CUE handoff.
                // resetStream() performs an explicit reset when required.
                wait(2);
                continue;
            }

            const auto requestedReset = resetRequest.load();
            if (requestedReset != lastHandledReset)
            {
                // A CUE seek at neutral pitch does not need to flush Rubber Band:
                // the neutral path below uses the zero-latency JUCE resampler.
                // Only reset the time-stretcher when it was actually active.
                // A transport seek does not invalidate only the time-stretcher:
                // JUCE's resampler also keeps a read-ahead cache. Flush it before
                // rendering from the new CUE position or old audio can leak out.
                resampler.flushBuffers();
                if (currentMode == 1 && rubberBand != nullptr)
                    rubberBand->reset();
                previousOutput[0] = previousOutput[1] = 0.0f;
                currentMode = -1;
                lastHandledReset = requestedReset;
                resetAck.store(requestedReset);
            }

            // Do not render new samples until the consumer has discarded old ones.
            if (lastConsumedReset.load(std::memory_order_acquire) != requestedReset)
            {
                wait(1);
                continue;
            }

            if (outputFifo.getNumReady() >= targetBuffered)
            {
                // The reset is acknowledged before the renderer can fill this
                // FIFO (the callback discards stale frames on reset). Keep the
                // transport running silently at the prepared CUE point and park
                // the full FIFO until PLAY opens the output gate. This avoids a
                // transport stop/start handoff after CUE.
                wait(2);
                continue;
            }

            const double basePitch = requestedPercent.load();
            const double bend = jogPercent.load();
            const double pitch = juce::jlimit(-30.0, 30.0, basePitch + bend);
            const bool locked = preservePitch.load();
            // Keep the KEY LOCK processing path active even at 0% pitch.
            // Switching from the clean resampler to SoundTouch at the first
            // tiny slider movement clears SoundTouch's history and introduces
            // its startup latency, which can be heard as a cut/click.
            // SoundTouch at 0% is the prepared neutral state; tempo changes
            // then happen inside the same continuous processing path.
            // At 0% pitch, KEY LOCK has nothing to correct. Bypass Rubber Band
            // entirely so CUE can seek and refill its short audio cushion using
            // the lightweight resampler instead of waiting for time-stretch startup.
            // Keep the DSP path tied to the base tempo, not momentary jog ticks.
            const int mode = (locked && std::abs(basePitch) >= 0.01) ? 1 : 0;
            if (currentMode != mode)
            {
                const int previousMode = currentMode;
                currentMode = mode;
                edgeFadeRemaining = fadeLength;
                if (mode == 1)
                {
                    if (rubberBand != nullptr)
                    {
                        rubberBand->reset();
                        rubberBand->setPitchScale(1.0);
                        rubberBand->setTimeRatio(1.0 / (1.0 + pitch / 100.0));
                    }
                    resampler.setResamplingRatio(1.0);
                }
                else
                {
                    // Reset the stretcher only when leaving its active mode.
                    if (previousMode == 1 && rubberBand != nullptr)
                        rubberBand->reset();
                    resampler.setResamplingRatio(1.0 + pitch / 100.0);
                }
                appliedPercent = pitch;
                appliedKeyLock = locked;
            }
            else if (mode == 1)
            {
                // Do not jump SoundTouch's tempo directly for every slider event.
                // Slew toward the requested value in small steps so the time-stretch
                // engine can keep its output queue continuous while PITCH is moved.
                const double difference = pitch - appliedPercent;
                if (std::abs(difference) >= 0.01)
                {
                    // Slew tempo ratio smoothly on the worker thread. Rubber Band
                    // supports real-time ratio changes without restarting its state.
                    // Jog targets are already smoothed by the control thread. A slow 0.10%
                    // step would swallow a short platter gesture before it becomes audible.
                    const double maxStep = 1.8;
                    appliedPercent += juce::jlimit(-maxStep, maxStep, difference);
                    if (rubberBand != nullptr)
                        rubberBand->setTimeRatio(1.0 / (1.0 + appliedPercent / 100.0));
                }
                appliedKeyLock = locked;
            }
            else if (std::abs(pitch - appliedPercent) >= 0.05 || appliedKeyLock != locked)
            {
                resampler.setResamplingRatio(1.0 + pitch / 100.0);
                appliedPercent = pitch;
                appliedKeyLock = locked;
            }
            renderOnce(mode);
        }
    }
};

class VirtualJogWheel : public juce::Component
{
public:
    std::function<void(double)> onSeekChange;
    std::function<void()> onScratchStart;
    std::function<void(double, double)> onScratchMove;
    std::function<void(double)> onScratchEnd;

    void setPosition(double newPosition)
    {
        position = juce::jlimit(0.0, 1.0, newPosition);
        if (!dragging && !seeking)
            repaint();
    }

    void paint(juce::Graphics& g) override
    {
        auto area = getLocalBounds().toFloat().reduced(5.0f);
        const auto centre = area.getCentre();
        const float radius = juce::jmin(area.getWidth(), area.getHeight()) * 0.5f;

        g.setColour(juce::Colour(9, 12, 18));
        g.fillEllipse(centre.x - radius, centre.y - radius, radius * 2.0f, radius * 2.0f);
        g.setColour(juce::Colour(70, 83, 98));
        g.drawEllipse(centre.x - radius, centre.y - radius, radius * 2.0f, radius * 2.0f, 3.0f);

        // Circular track-position indicator replaces the old horizontal seek bar.
        const float progressRadius = radius * 0.94f;
        g.setColour(juce::Colour(65, 78, 91));
        g.drawEllipse(centre.x - progressRadius, centre.y - progressRadius,
                      progressRadius * 2.0f, progressRadius * 2.0f, 4.0f);
        g.setColour(juce::Colour(45, 230, 205));
        if (position >= 0.999)
            g.drawEllipse(centre.x - progressRadius, centre.y - progressRadius,
                          progressRadius * 2.0f, progressRadius * 2.0f, 4.0f);
        else if (position > 0.001)
        {
            juce::Path progressArc;
            progressArc.addCentredArc(centre.x, centre.y, progressRadius, progressRadius,
                                      0.0f, -juce::MathConstants<float>::halfPi,
                                      -juce::MathConstants<float>::halfPi
                                          + static_cast<float>(position * juce::MathConstants<double>::twoPi),
                                      true);
            g.strokePath(progressArc, juce::PathStrokeType(4.0f));
        }

        for (int ring = 1; ring <= 4; ++ring)
        {
            const float r = radius * (0.28f + 0.13f * ring);
            g.setColour(juce::Colour(35 + ring * 5, 48 + ring * 5, 61 + ring * 5));
            g.drawEllipse(centre.x - r, centre.y - r, r * 2.0f, r * 2.0f, 1.2f);
        }

        g.setColour(juce::Colour(35, 210, 205));
        const float markerAngle = static_cast<float>(position * juce::MathConstants<double>::twoPi);
        const juce::Point<float> marker(centre.x + std::sin(markerAngle) * radius * 0.82f,
                                        centre.y - std::cos(markerAngle) * radius * 0.82f);
        g.drawLine(centre.x, centre.y, marker.x, marker.y, 3.0f);
        g.fillEllipse(marker.x - 4.0f, marker.y - 4.0f, 8.0f, 8.0f);

        const float hub = radius * 0.31f;
        // Keep the platter hub clear for the BPM readout drawn by the deck.
        g.setColour(juce::Colour(24, 105, 105));
        g.fillEllipse(centre.x - hub, centre.y - hub, hub * 2.0f, hub * 2.0f);
        g.setColour(juce::Colour(65, 235, 215));
        g.drawEllipse(centre.x - hub, centre.y - hub, hub * 2.0f, hub * 2.0f, 2.0f);
    }

    void mouseDown(const juce::MouseEvent& event) override
    {
        const auto centre = getLocalBounds().toFloat().getCentre();
        const float outerRadius = juce::jmin(getWidth(), getHeight()) * 0.5f;
        if (event.position.getDistanceFrom(centre) >= outerRadius * 0.86f)
        {
            seeking = true;
            dragging = false;
            position = positionAt(event.position);
            if (onSeekChange) onSeekChange(position);
            repaint();
            return;
        }
        dragging = true;
        startAngle = angleAt(event.position);
        lastAngle = startAngle;
        startPosition = position;
        lastDragTime = juce::Time::getMillisecondCounterHiRes();
        if (onScratchStart)
            onScratchStart();
    }

    void mouseDrag(const juce::MouseEvent& event) override
    {
        if (seeking)
        {
            position = positionAt(event.position);
            if (onSeekChange) onSeekChange(position);
            const auto repaintNow = juce::Time::getMillisecondCounter();
            if (repaintNow - lastRepaintTimeMs >= 33)
            {
                lastRepaintTimeMs = repaintNow;
                repaint();
            }
            return;
        }
        if (!dragging)
            return;

        // Incremental angular tracking avoids the half-turn wrap that made
        // the platter jump or reverse unexpectedly during a continuous scratch.
        const double currentAngle = angleAt(event.position);
        double delta = currentAngle - lastAngle;
        if (delta > juce::MathConstants<double>::pi)
            delta -= juce::MathConstants<double>::twoPi;
        else if (delta < -juce::MathConstants<double>::pi)
            delta += juce::MathConstants<double>::twoPi;

        const double now = juce::Time::getMillisecondCounterHiRes();
        const double elapsed = juce::jmax(0.001, (now - lastDragTime) / 1000.0);
        const double positionDelta = delta / juce::MathConstants<double>::twoPi * 0.30;
        position = juce::jlimit(0.0, 1.0, position + positionDelta);
        const double speed = positionDelta / elapsed;
        lastAngle = currentAngle;
        lastDragTime = now;
        if (onScratchMove)
            onScratchMove(position, speed);
        // Avoid flooding the message queue with repaint requests during fast platter drags.
        const auto repaintNow = juce::Time::getMillisecondCounter();
        if (repaintNow - lastRepaintTimeMs >= 33)
        {
            lastRepaintTimeMs = repaintNow;
            repaint();
        }
    }

    void mouseUp(const juce::MouseEvent&) override
    {
        if (seeking)
        {
            seeking = false;
            repaint();
            return;
        }
        if (!dragging) return;
        dragging = false;
        repaint();
        if (onScratchEnd)
            onScratchEnd(position);
    }

private:
    double position = 0.0;
    double startPosition = 0.0;
    double startAngle = 0.0;
    double lastAngle = 0.0;
    bool dragging = false;
    bool seeking = false;
    double lastDragTime = 0.0;
    uint32_t lastRepaintTimeMs = 0;

    double angleAt(juce::Point<float> point) const
    {
        const auto centre = getLocalBounds().toFloat().getCentre();
        return std::atan2(static_cast<double>(point.y - centre.y),
                          static_cast<double>(point.x - centre.x));
    }

    double positionAt(juce::Point<float> point) const
    {
        double angle = angleAt(point) + juce::MathConstants<double>::halfPi;
        if (angle < 0.0) angle += juce::MathConstants<double>::twoPi;
        return juce::jlimit(0.0, 1.0, angle / juce::MathConstants<double>::twoPi);
    }
};

// V5 library settings are persisted separately from the selected removable disk.
static juce::File librarySettingsFile()
{
    return juce::File::getSpecialLocation(juce::File::userHomeDirectory)
        .getChildFile("Library/Application Support/DJStudioRB").getChildFile("library-root.txt");
}
static juce::File libraryRoot()
{
    auto settings = librarySettingsFile();
    auto path = settings.loadFileAsString().trim();
    return path.isNotEmpty() ? juce::File(path) : settings.getParentDirectory();
}
static juce::File stemFolderFor(const juce::File& file)
{
    return libraryRoot().getChildFile("STEMS2").getChildFile(
        file.getFileNameWithoutExtension() + "_" + juce::String(file.getSize()) + "_"
        + juce::String(file.getLastModificationTime().toMilliseconds() / 1000));
}
static bool libraryStemReady(const juce::File& file)
{
    if (!file.existsAsFile()) return false;
    auto folder = stemFolderFor(file);
    auto manifest = juce::JSON::parse(folder.getChildFile("manifest.json").loadFileAsString());
    return manifest.getProperty("source", juce::var()).toString() == file.getFullPathName()
        && manifest.getProperty("status", juce::var()).toString() == "complete"
        && manifest.getProperty("model", juce::var()).toString() == "spleeter:2stems"
        && folder.getChildFile("vocals.wav").getSize() > 44
        && folder.getChildFile("accompaniment.wav").getSize() > 44;
}

class MusicLibraryPanel : public juce::Component, private juce::ListBoxModel
{
public:
    std::function<void(int, const juce::File&)> onLoadTrack;
    std::function<void()> onClose;
    std::function<void()> onMidiSettings;
    std::function<void(const juce::Array<juce::File>&)> onAnalyze;
    std::function<bool()> canChangeRoot;
    std::function<double(const juce::File&)> bpmFor;
    void updateAnalysisStatus() { refreshMetadata(); }
    void setAnalysisState(const juce::File& file, int stage)
    {
        if (file == juce::File()) return;
        auto key = file.getFullPathName();
        if (analysisStates.contains(key) && analysisStates[key] == stage) return;
        analysisStates.set(key, stage);
        tracks.repaint();
    }
    void setQueueSummary(int finished, int total, bool waiting = false)
    {
        info.setText("Analizar todo: " + juce::String(finished) + " / " + juce::String(total)
            + " procesadas" + (waiting ? " | En cola: deten ambos decks" : finished == total && total > 0 ? " | FINALIZADO" : " | BPM + STEMS"),
            juce::dontSendNotification);
    }
    void paint(juce::Graphics& g) override { g.fillAll(juce::Colour(18, 24, 33)); }

    MusicLibraryPanel()
    {
        setOpaque(true);
        heading.setText("BIBLIOTECA MUSICAL", juce::dontSendNotification);
        heading.setFont(juce::Font(25.0f, juce::Font::bold));
        heading.setJustificationType(juce::Justification::centred);
        addAndMakeVisible(heading);

        chooseFolder.setButtonText("IMPORTAR CARPETA");
        rootButton.setButtonText("UBICACION");
        saveButton.setButtonText("GUARDAR LISTA");
        openButton.setButtonText("ABRIR LISTA");
        analyzeButton.setButtonText("ANALIZAR TODO");
        analyzeButton.setColour(juce::TextButton::buttonColourId, juce::Colour(25, 110, 95));
        midiSettingsButton.setButtonText("CONFIG. MIDI");
        midiSettingsButton.setColour(juce::TextButton::buttonColourId, juce::Colour(38, 91, 135));
        for (auto* b : { &rootButton, &saveButton, &openButton, &analyzeButton, &midiSettingsButton }) addAndMakeVisible(b);
        midiSettingsButton.onClick = [this] { if (onMidiSettings) onMidiSettings(); };
        rootButton.onClick = [this] { chooseStorage(); };
        saveButton.onClick = [this] { choosePlaylist(true); };
        openButton.onClick = [this] { choosePlaylist(false); };
        analyzeButton.onClick = [this] { if (onAnalyze) onAnalyze(allTracks); };
        restorePlaylist(libraryRoot().getChildFile("last-playlist.m3u8"));
        searchLabel.setText("BUSCAR", juce::dontSendNotification);
        search.setTextToShowWhenEmpty("Nombre de canción o artista...", juce::Colours::grey);
        search.onTextChange = [this] { refreshFilteredTracks(); };
        addAndMakeVisible(chooseFolder);
        addAndMakeVisible(searchLabel);
        addAndMakeVisible(search);
        chooseFolder.onClick = [this] { chooseMusicFolder(); };

        tracks.setModel(this);
        tracks.setColour(juce::ListBox::backgroundColourId, juce::Colour(24, 29, 38));
        tracks.setColour(juce::ListBox::outlineColourId, juce::Colour(70, 83, 98));
        addAndMakeVisible(tracks);

        loadA.setButtonText("CARGAR SELECCIÓN EN DECK A");
        loadB.setButtonText("CARGAR SELECCIÓN EN DECK B");
        close.setButtonText("VOLVER A MEZCLADORA");
        addAndMakeVisible(loadA);
        addAndMakeVisible(loadB);
        addAndMakeVisible(close);

        loadA.onClick = [this] { loadSelected(0); };
        loadB.onClick = [this] { loadSelected(1); };
        close.onClick = [this] { if (onClose) onClose(); };

        info.setText("Elige una carpeta para buscar canciones de audio.", juce::dontSendNotification);
        info.setColour(juce::Label::textColourId, juce::Colour(180, 190, 205));
        info.setJustificationType(juce::Justification::centredLeft);
        addAndMakeVisible(info);
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced(28);
        heading.setBounds(area.removeFromTop(45));
        area.removeFromTop(12);
        auto top = area.removeFromTop(42);
        chooseFolder.setBounds(top.removeFromLeft(245));
        top.removeFromLeft(18);
        searchLabel.setBounds(top.removeFromLeft(75));
        search.setBounds(top);
        area.removeFromTop(8);
        auto actions = area.removeFromTop(34);
        const int actionWidth = juce::jmax(92, actions.getWidth() / 5);
        for (auto* b : { &rootButton, &saveButton, &openButton, &analyzeButton, &midiSettingsButton })
            b->setBounds(actions.removeFromLeft(actionWidth).reduced(3, 0));
        area.removeFromTop(8);
        info.setBounds(area.removeFromBottom(30));
        area.removeFromBottom(8);
        auto buttons = area.removeFromBottom(42);
        loadA.setBounds(buttons.removeFromLeft(buttons.getWidth() / 2 - 8));
        buttons.removeFromLeft(16);
        loadB.setBounds(buttons.removeFromLeft(buttons.getWidth() - 190));
        buttons.removeFromLeft(10);
        close.setBounds(buttons);
        area.removeFromBottom(8);
        tracks.setBounds(area);
    }
private:
    juce::Label heading, searchLabel, info;
    juce::TextButton chooseFolder, loadA, loadB, close, rootButton, saveButton, openButton, analyzeButton, midiSettingsButton;
    juce::TextEditor search;
    juce::ListBox tracks;
    std::unique_ptr<juce::FileChooser> folderChooser;
    juce::Array<juce::File> allTracks, filteredTracks;
    juce::StringArray metadata;
    juce::Array<bool> readyRows;
    juce::HashMap<juce::String, int> analysisStates;
    juce::File currentPlaylist;

    int getNumRows() override { return filteredTracks.size(); }

    void paintListBoxItem(int row, juce::Graphics& g, int width, int height, bool selected) override
    {
        if (!juce::isPositiveAndBelow(row, filteredTracks.size()))
            return;
        if (selected)
            g.fillAll(juce::Colour(35, 95, 100));
        else if (row % 2 == 0)
        {
            g.setColour(juce::Colour(29, 35, 45));
            g.fillRect(0, 0, width, height);
        }
        g.setColour(juce::Colours::white);
        g.setFont(juce::Font(14.0f));
        const int barWidth = juce::jlimit(100, 180, width / 5);
        const int barX = width - barWidth - 12;
        const int bpmWidth = 100;
        g.drawText(filteredTracks.getReference(row).getFileName(), 12, 0,
                   juce::jmax(10, barX - bpmWidth - 22), height, juce::Justification::centredLeft, true);
        g.drawText(metadata[row], barX - bpmWidth, 0, bpmWidth - 8, height,
                   juce::Justification::centredRight, true);
        const auto key = filteredTracks.getReference(row).getFullPathName();
        int stage = analysisStates.contains(key) ? analysisStates[key] : 0;
        if (readyRows[row] && stage != 2 && stage != 3) stage = 4;
        auto bar = juce::Rectangle<float>((float)barX, 4.0f, (float)barWidth, (float)juce::jmax(10, height - 8));
        g.setColour(juce::Colour(50, 59, 72));
        g.fillRoundedRectangle(bar, 4.0f);
        const float fraction = stage == 4 ? 1.0f : stage == 3 ? 0.5f : stage == 2 ? 0.25f : 0.0f;
        if (fraction > 0)
        {
            g.setColour(stage == 4 ? juce::Colour(25, 145, 104) : juce::Colour(33, 111, 170));
            g.fillRoundedRectangle(bar.withWidth(bar.getWidth() * fraction), 4.0f);
        }
        g.setColour(stage == -1 ? juce::Colour(255, 140, 125) : juce::Colours::white);
        g.setFont(juce::Font(11.0f, juce::Font::bold));
        const juce::String label = stage == 4 ? "100%  READY" : stage == 3 ? "STEMS..." :
            stage == 2 ? "BPM..." : stage == 1 ? "EN COLA" : stage == -1 ? "ERROR" : "0%  PENDIENTE";
        g.drawText(label, bar.toNearestInt(), juce::Justification::centred, true);
    }

    void chooseMusicFolder()
    {
        folderChooser = std::make_unique<juce::FileChooser>(
            "Selecciona tu carpeta de música",
            juce::File::getSpecialLocation(juce::File::userMusicDirectory));
        folderChooser->launchAsync(juce::FileBrowserComponent::openMode |
                                   juce::FileBrowserComponent::canSelectDirectories,
            [this](const juce::FileChooser& chooser)
            {
                const auto folder = chooser.getResult();
                if (folder.isDirectory())
                    scanFolder(folder);
            });
    }

    void scanFolder(const juce::File& folder)
    {
        juce::Array<juce::File> found;
        folder.findChildFiles(found, juce::File::findFiles, true);
        for (const auto& file : found)
        {
            const auto ext = file.getFileExtension().toLowerCase();
            if (ext == ".mp3" || ext == ".wav" || ext == ".aif" ||
                ext == ".aiff" || ext == ".flac" || ext == ".ogg")
                allTracks.addIfNotAlreadyThere(file);
        }
        refreshFilteredTracks();
        persistPlaylist(libraryRoot().getChildFile("last-playlist.m3u8"));
        if (currentPlaylist != juce::File()) persistPlaylist(currentPlaylist);
        info.setText(juce::String(allTracks.size()) + " canciones encontradas en: " +
                     folder.getFileName(), juce::dontSendNotification);
    }

    void refreshFilteredTracks()
    {
        filteredTracks.clear();
        const auto query = search.getText().trim().toLowerCase();
        for (const auto& file : allTracks)
            if (query.isEmpty() || file.getFileName().toLowerCase().contains(query))
                filteredTracks.add(file);
        refreshMetadata();
        tracks.updateContent();
        tracks.deselectAllRows();
    }

    void refreshMetadata()
    {
        metadata.clear();
        readyRows.clear();
        for (auto& f : filteredTracks)
        {
            double bpm = bpmFor ? bpmFor(f) : 0.0;
            metadata.add(bpm > 0 ? "BPM " + juce::String(bpm, 1) : juce::String("BPM --"));
            readyRows.add(libraryStemReady(f));
        }
        tracks.repaint();
    }
    void persistPlaylist(const juce::File& destination)
    {
        if (!destination.getParentDirectory().isDirectory()) return;
        juce::StringArray lines;
        lines.add("#EXTM3U");
        for (auto& f : allTracks) lines.add(f.getFullPathName());
        if (!destination.replaceWithText(lines.joinIntoString("\n") + "\n"))
            info.setText("No se pudo guardar la playlist.", juce::dontSendNotification);
    }
    void restorePlaylist(const juce::File& source)
    {
        if (!source.existsAsFile()) return;
        allTracks.clear();
        for (auto& line : juce::StringArray::fromLines(source.loadFileAsString()))
            if (line.trim().isNotEmpty() && !line.startsWithChar('#'))
                allTracks.addIfNotAlreadyThere(juce::File(line.trim()));
        refreshFilteredTracks();
    }
    void chooseStorage()
    {
        if (canChangeRoot && !canChangeRoot()) {
            info.setText("Deten los decks y espera el analisis antes de cambiar ubicacion.", juce::dontSendNotification); return;
        }
        folderChooser = std::make_unique<juce::FileChooser>("Guardar biblioteca y STEMS en", libraryRoot());
        folderChooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
            [this](const juce::FileChooser& c) {
                auto f = c.getResult();
                if (!f.isDirectory() || (canChangeRoot && !canChangeRoot())) return;
                auto settings = librarySettingsFile();
                settings.getParentDirectory().createDirectory();
                if (!f.hasWriteAccess() || !settings.replaceWithText(f.getFullPathName())) {
                    info.setText("No se pudo guardar la ubicacion.", juce::dontSendNotification); return;
                }
                currentPlaylist = juce::File();
                persistPlaylist(f.getChildFile("last-playlist.m3u8"));
                refreshMetadata();
                info.setText("Biblioteca: " + f.getFullPathName(), juce::dontSendNotification);
            });
    }
    void choosePlaylist(bool save)
    {
        folderChooser = std::make_unique<juce::FileChooser>(save ? "Guardar playlist" : "Abrir playlist",
            libraryRoot().getChildFile("playlist.m3u8"), "*.m3u8");
        folderChooser->launchAsync((save ? juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::warnAboutOverwriting
                                        : juce::FileBrowserComponent::openMode) | juce::FileBrowserComponent::canSelectFiles,
            [this, save](const juce::FileChooser& c) {
                auto f = c.getResult();
                if (f == juce::File()) return;
                if (save) { currentPlaylist = f.withFileExtension(".m3u8"); persistPlaylist(currentPlaylist); }
                else { currentPlaylist = f; restorePlaylist(f); }
                persistPlaylist(libraryRoot().getChildFile("last-playlist.m3u8"));
            });
    }

    void loadSelected(int deck)
    {
        const int row = tracks.getSelectedRow();
        if (!juce::isPositiveAndBelow(row, filteredTracks.size()))
        {
            info.setText("Selecciona primero una canción de la lista.", juce::dontSendNotification);
            return;
        }
        if (onLoadTrack)
            onLoadTrack(deck, filteredTracks.getReference(row));
    }
};

class WaveformDisplay : public juce::Component
{
public:
    struct RgbBin
    {
        float amplitude = 0.0f;
        juce::Colour colour = juce::Colours::white;
    };

    struct PreparedWaveform
    {
        std::vector<RgbBin> bins;
        std::vector<RgbBin> overviewBins;
        double duration = 1.0, bpm = 0.0, offset = 0.0;
        std::vector<double> beatTimes;
    };

    // Pure computation; invoked by the track-loader worker, never by paint()
    // or the JUCE message thread.
    static std::shared_ptr<PreparedWaveform> prepareWaveform(const juce::AudioBuffer<float>& audio,
                                                             double duration, double bpm)
    {
        auto result = std::make_shared<PreparedWaveform>();
        result->duration = juce::jmax(0.1, duration);
        result->bpm = bpm;
        result->bins = buildRgbWaveform(audio);
        // Compact peak-preserving overview, prepared once on the loader.
        const size_t count = juce::jmin<size_t>(1024, result->bins.size());
        result->overviewBins.reserve(count);
        for (size_t i=0; i<count; ++i)
        {
            const size_t first = i*result->bins.size()/count;
            const size_t end = (i+1)*result->bins.size()/count;
            auto peak = result->bins[first];
            for (size_t j=first+1; j<end; ++j)
                if (result->bins[j].amplitude > peak.amplitude) peak = result->bins[j];
            result->overviewBins.push_back(peak);
        }
        result->offset = calculateBeatOffset(result->bins, result->duration, bpm);
        result->beatTimes = locateBeatAttacks(result->bins, result->duration, bpm, result->offset);
        return result;
    }

    void installWaveform(PreparedWaveform& prepared)
    {
        rgbBins.swap(prepared.bins);
        durationSeconds = prepared.duration;
        gridBpm = prepared.bpm;
        beatOffset = prepared.offset;
        beatTimes.swap(prepared.beatTimes);
        waveformRaster = juce::Image();
        rasterStart = -1;
        playhead = 0.0;
        repaint();
    }

    void setPlayhead(double normalizedPosition)
    {
        const double next = juce::jlimit(0.0, 1.0, normalizedPosition);
        if (next == playhead) return;
        playhead = next;
        repaint();
    }

    void setZoom(double seconds) { windowSeconds = seconds; repaint(); }
    void setDeckName(const juce::String& name) { deckName = name; }
    void setMarkers(double cue, const double* hotCues)
    {
        bool changed = cueSeconds != cue;
        cueSeconds = cue;
        for(int i=0;i<8;++i) { changed = changed || hotCueSeconds[i] != hotCues[i]; hotCueSeconds[i]=hotCues[i]; }
        if (changed) repaint();
    }
    void setTempoRatio(double ratio)
    {
        const double next = juce::jlimit(0.5, 1.5, ratio);
        if (std::abs(next-tempoRatio) < 1.0e-8) return;
        tempoRatio = next;
        repaint();
    }

    // Loop markers use the same normalized timeline as the scrolling RGB waveform.
    void setLoopRegion(bool enabled, double startSeconds, double endSeconds)
    {
        const double start = juce::jlimit(0.0, 1.0, startSeconds / durationSeconds);
        const double end = juce::jlimit(0.0, 1.0, endSeconds / durationSeconds);
        const bool visible = enabled && end > start;
        if (visible == loopVisible && (!visible || (start == loopStart && end == loopEnd))) return;
        loopVisible = visible;
        loopStart = start;
        loopEnd = end;
        repaint();
    }

    void paint(juce::Graphics& g) override
    {
        auto area = getLocalBounds().toFloat();
        g.setColour(juce::Colour(5, 9, 17));
        g.fillRoundedRectangle(area, 6.0f);
        g.setColour(juce::Colour(48, 61, 78));
        g.drawRoundedRectangle(area.reduced(0.5f), 6.0f, 1.0f);

        const float centreY = area.getCentreY();
        g.setColour(juce::Colour(45, 57, 72));
        g.drawHorizontalLine(juce::roundToInt(centreY), area.getX() + 4.0f, area.getRight() - 4.0f);

        if (rgbBins.empty())
        {
            g.setColour(juce::Colour(150, 165, 183));
            g.setFont(13.0f);
            g.drawFittedText("CARGA UNA PISTA PARA VER LA ONDA RGB",
                             getLocalBounds(), juce::Justification::centred, 1);
            return;
        }

        // Show a moving 12-second window. The audio waveform scrolls beneath
        // a fixed playhead, like a DJ performance display.
        // Display a shared window of real playback time, not original file time.
        // A faster deck covers more source seconds in the same screen width.
        // Only the base pitch fader changes this scale; jog nudges move the playhead.
        const double visibleSpan = windowSeconds * tempoRatio / durationSeconds;
        const double samplesPerPixel = visibleSpan / juce::jmax(1, getWidth() - 12);
        const int columns = juce::jmax(1, getWidth() - 12);
        const float halfHeight = juce::jmax(3.0f, area.getHeight() * 0.46f);
        const double centrePosition = playhead;

        // Keep the playhead fixed in the exact centre. At the beginning of a
        // track, the waveform starts at the centre and scrolls left on PLAY.
        const float waveformLeft = area.getX() + 6.0f;
        const float waveformRight = waveformLeft + static_cast<float>(columns);
        const float loopStartX = waveformLeft + static_cast<float>(columns * 0.5)
            + static_cast<float>((loopStart - centrePosition) / samplesPerPixel);
        const float loopEndX = waveformLeft + static_cast<float>(columns * 0.5)
            + static_cast<float>((loopEnd - centrePosition) / samplesPerPixel);

        // Shade the active loop behind the RGB waveform, so the audio colours remain visible.
        if (loopVisible && loopEndX > waveformLeft && loopStartX < waveformRight)
        {
            const float visibleStart = juce::jlimit(waveformLeft, waveformRight, loopStartX);
            const float visibleEnd = juce::jlimit(waveformLeft, waveformRight, loopEndX);
            if (visibleEnd > visibleStart)
            {
                g.setColour(juce::Colour(35, 190, 235).withAlpha(0.19f));
                g.fillRect(visibleStart, area.getY() + 2.0f,
                           visibleEnd - visibleStart, area.getHeight() - 4.0f);
            }
        }

        // Cache a small rolling strip in screen pixels. Rebuild only when
        // scrolling leaves its margin or the base pitch/zoom changes.
        // The normal 60 Hz paint path is a single clipped image blit.
        const double pixelsPerTrack = 1.0 / samplesPerPixel;
        const double leftPixel = centrePosition * pixelsPerTrack - columns * 0.5;
        const int origin = static_cast<int>(std::floor(leftPixel));
        const int rasterHeight = getHeight();
        if (!waveformRaster.isValid() || rasterColumns != columns
            || waveformRaster.getHeight() != rasterHeight
            || std::abs(rasterScale - samplesPerPixel) > samplesPerPixel * 1.0e-7
            || origin < rasterStart || origin + columns + 2 > rasterStart + waveformRaster.getWidth())
        {
            rasterStart = origin - columns / 2;
            rasterScale = samplesPerPixel;
            rasterColumns = columns;
            waveformRaster = juce::Image(juce::Image::ARGB, columns * 2 + 4,
                                         juce::jmax(1, rasterHeight), true);
            juce::Graphics cache(waveformRaster);
            for (int x=0; x<waveformRaster.getWidth(); ++x)
            {
                const double position = (rasterStart+x)*samplesPerPixel;
                if (position < 0.0 || position >= 1.0) continue;
                const int bin = juce::jlimit(0, static_cast<int>(rgbBins.size())-1,
                    static_cast<int>(position*rgbBins.size()));
                const auto& sample = rgbBins[static_cast<size_t>(bin)];
                const int h = juce::roundToInt(juce::jlimit(1.5f, halfHeight, sample.amplitude*halfHeight*1.9f));
                cache.setColour(sample.colour);
                cache.fillRect(x, rasterHeight/2-h, 1, 2*h+1);
            }
        }
        {
            juce::Graphics::ScopedSaveState state(g);
            g.reduceClipRegion(juce::Rectangle<int>(6,0,columns,getHeight()));
            g.drawImageAt(waveformRaster, 6+rasterStart-origin, 0);
        }

        // Shared screen time scale; both decks use the same pixels per playback second.
        if(gridBpm >= 40.0 && gridBpm <= 300.0)
        {
            const double start = (centrePosition-visibleSpan*0.5)*durationSeconds;
            const double end = (centrePosition+visibleSpan*0.5)*durationSeconds;
            auto first = std::lower_bound(beatTimes.begin(), beatTimes.end(), juce::jmax(0.0,start));
            for (auto it=first; it!=beatTimes.end() && *it<=end; ++it)
            {
                const int k = static_cast<int>(it-beatTimes.begin());
                const float x=waveformLeft+columns*0.5f+static_cast<float>((*it/durationSeconds-centrePosition)/samplesPerPixel);
                // Serato-inspired beat-point lane: a small marker for each beat,
                // and a larger numbered downbeat marker for beat 1 of each bar.
                const bool downbeat = ((k % 4) + 4) % 4 == 0;
                g.setColour(downbeat ? juce::Colour(255, 205, 75).withAlpha(0.98f)
                                     : juce::Colour(225, 235, 245).withAlpha(0.88f));
                // Mirrored beat-point lanes: Deck B points at the top, Deck A at the bottom.
                const bool pointsAtTop = deckName == "DECK B";
                const float dotY = pointsAtTop ? area.getY() + 8.0f : area.getBottom() - 8.0f;
                const float laneEnd = pointsAtTop ? area.getY() + 2.0f : area.getBottom() - 2.0f;
                const float laneStart = pointsAtTop ? area.getY() + 14.0f : area.getBottom() - 14.0f;
                const float labelY = pointsAtTop ? dotY + 5.0f : dotY - 15.0f;
                const float dotSize = downbeat ? 7.0f : 4.2f;
                g.fillEllipse(x - dotSize * 0.5f, dotY - dotSize * 0.5f, dotSize, dotSize);
                if (downbeat)
                {
                    g.setColour(juce::Colour(255, 205, 75).withAlpha(0.28f));
                    g.drawLine(x, laneStart, x, laneEnd, 1.0f);
                    g.setColour(juce::Colour(255, 225, 155));
                    g.setFont(juce::Font(8.0f, juce::Font::bold));
                    g.drawText("1", juce::Rectangle<float>(x - 5.0f, labelY, 10.0f, 9.0f),
                               juce::Justification::centred, false);
                }
                else
                {
                    g.setColour(juce::Colours::white.withAlpha(0.12f));
                    g.drawLine(x, pointsAtTop ? area.getY() + 12.0f : area.getBottom() - 12.0f,
                               x, laneEnd, 0.55f);
                }

                // Serato-style beat ruler on the edge opposite the beat-dot lane.
                const float rulerY = pointsAtTop ? area.getBottom() - 2.0f : area.getY() + 2.0f;
                const float tickLength = downbeat ? 8.0f : 4.0f;
                g.setColour(downbeat ? juce::Colour(235, 240, 248).withAlpha(0.85f)
                                     : juce::Colour(190, 205, 220).withAlpha(0.38f));
                g.drawLine(x, rulerY, x, pointsAtTop ? rulerY - tickLength : rulerY + tickLength,
                           downbeat ? 1.0f : 0.65f);
                if (downbeat)
                {
                    const int barNumber = k / 4 + 1;
                    g.setFont(juce::Font(8.0f, juce::Font::bold));
                    const float labelY = pointsAtTop ? area.getBottom() - 13.0f : area.getY() + 3.0f;
                    g.drawText(juce::String(barNumber),
                        juce::Rectangle<float>(x + 2.0f, labelY, 18.0f, 9.0f),
                        juce::Justification::centredLeft, false);
                }
            }
        }
        // Show the effective deck tempo in the waveform header, matching the
        // current pitch fader while keeping jog bend out of the base BPM readout.
        if (gridBpm >= 40.0 && gridBpm <= 300.0)
        {
            g.setColour(juce::Colour(8, 14, 23).withAlpha(0.88f));
            g.fillRoundedRectangle(area.getRight() - 78.0f, area.getY() + 3.0f, 72.0f, 14.0f, 3.0f);
            g.setColour(juce::Colour(220, 232, 245));
            g.setFont(juce::Font(9.0f, juce::Font::bold));
            g.drawText(juce::String(gridBpm * tempoRatio, 1) + " BPM",
                juce::Rectangle<float>(area.getRight() - 76.0f, area.getY() + 3.0f, 68.0f, 14.0f),
                juce::Justification::centredRight, false);
        }
        auto marker = [&](double seconds,const juce::String& name,juce::Colour colour)
        {
            if(seconds<0 || seconds>durationSeconds) return;
            const float x=waveformLeft+columns*0.5f+static_cast<float>((seconds/durationSeconds-centrePosition)/samplesPerPixel);
            if(x<waveformLeft || x>waveformRight) return;
            g.setColour(colour); g.drawLine(x,area.getY()+2,x,area.getBottom()-2,1.4f);
            g.setFont(juce::Font(10.0f,juce::Font::bold));
            g.drawText(name,juce::Rectangle<float>(x+2,area.getBottom()-15,48,13),juce::Justification::centredLeft,false);
        };
        marker(cueSeconds,"CUE",juce::Colour(255,200,70));
        for(int i=0;i<8;++i) marker(hotCueSeconds[i],"H"+juce::String(i+1),juce::Colour(100,240,175));
        g.setColour(juce::Colour(12,19,29).withAlpha(0.85f));
        g.fillRoundedRectangle(8.0f,4.0f,58.0f,16.0f,3.0f);
        g.setColour(juce::Colours::white); g.setFont(juce::Font(11.0f,juce::Font::bold));
        g.drawText(deckName,8,4,58,16,juce::Justification::centred,false);

        // Draw IN/OUT boundaries over the waveform, aligned to its scrolling timeline.
        if (loopVisible)
        {
            const auto markerColour = juce::Colour(80, 225, 255);
            if (loopStartX >= waveformLeft && loopStartX <= waveformRight)
            {
                g.setColour(markerColour.withAlpha(0.95f));
                g.drawLine(loopStartX, area.getY() + 2.0f, loopStartX, area.getBottom() - 2.0f, 1.8f);
                g.setFont(juce::Font(10.0f, juce::Font::bold));
                g.drawText("IN", juce::Rectangle<float>(loopStartX + 3.0f, area.getY() + 3.0f, 24.0f, 14.0f),
                           juce::Justification::centredLeft, false);
            }
            if (loopEndX >= waveformLeft && loopEndX <= waveformRight)
            {
                g.setColour(markerColour.withAlpha(0.95f));
                g.drawLine(loopEndX, area.getY() + 2.0f, loopEndX, area.getBottom() - 2.0f, 1.8f);
                g.setFont(juce::Font(10.0f, juce::Font::bold));
                g.drawText("OUT", juce::Rectangle<float>(loopEndX - 29.0f, area.getY() + 3.0f, 26.0f, 14.0f),
                           juce::Justification::centredRight, false);
            }
        }

        // Playhead and track start are aligned at the centre when playback begins.
        const float cursorX = area.getX() + area.getWidth() * 0.5f;
        g.setColour(juce::Colour::fromRGBA(255, 255, 255, 235));
        g.drawLine(cursorX, area.getY() + 2.0f, cursorX, area.getBottom() - 2.0f, 2.0f);
        g.setColour(juce::Colour::fromRGBA(255, 70, 75, 210));
        g.fillEllipse(cursorX - 3.0f, centreY - 3.0f, 6.0f, 6.0f);
    }

private:
    static double calculateBeatOffset(const std::vector<RgbBin>& rgbBins, double durationSeconds, double bpm)
    {
        if (bpm < 40.0 || bpm > 300.0 || rgbBins.size() < 2) return 0.0;
        // Detect the beat phase from actual waveform transients over the first
        // 90 seconds. Use a smoothed peak envelope and score local attacks at
        // each candidate beat position, rather than placing points from time zero.
        const double beat = 60.0 / bpm;
        const double step = durationSeconds / static_cast<double>(rgbBins.size());
        const size_t count = juce::jmin(rgbBins.size(), static_cast<size_t>(90.0 / step));
        if (count < 8) return 0.0;
        std::vector<double> onset(count, 0.0);
        for (size_t i=3; i+3<count; ++i)
        {
            const double localFloor = (rgbBins[i-3].amplitude + rgbBins[i-2].amplitude
                                     + rgbBins[i-1].amplitude) / 3.0;
            const double attack = juce::jmax(0.0, static_cast<double>(rgbBins[i].amplitude) - localFloor);
            const double peak = juce::jmax(0.0, static_cast<double>(rgbBins[i].amplitude)
                                             - 0.5 * (rgbBins[i+1].amplitude + rgbBins[i+2].amplitude));
            onset[i] = attack + 0.35 * peak;
        }
        std::array<double, 256> scores{};
        for (int phase=0; phase<256; ++phase)
        {
            const double offset = beat * phase / 256.0;
            double score = 0.0;
            int hits = 0;
            for (double t=offset; t<static_cast<double>(count)*step; t+=beat)
            {
                const int centre = static_cast<int>(std::round(t/step));
                double local = 0.0;
                for (int d=-3; d<=3; ++d)
                    if (centre+d>=0 && centre+d<static_cast<int>(count))
                        local = juce::jmax(local, onset[static_cast<size_t>(centre+d)]);
                score += local;
                ++hits;
            }
            scores[static_cast<size_t>(phase)] = hits > 0 ? score / hits : 0.0;
        }
        int best = 0;
        for (int i=1; i<256; ++i)
            if (scores[static_cast<size_t>(i)] > scores[static_cast<size_t>(best)]) best = i;
        return beat * best / 256.0;
    }
    // Refine each predicted beat against the nearby actual attack, once per load.
    // Search a limited window so subdivisions cannot freely replace the beat grid.
    static std::vector<double> locateBeatAttacks(const std::vector<RgbBin>& bins,
                                                double duration, double bpm, double offset)
    {
        std::vector<double> result;
        if (!std::isfinite(bpm) || bpm < 40.0 || bpm > 300.0 || bins.size()<8) return result;
        const double beat = 60.0/bpm;
        const double step = duration/static_cast<double>(bins.size());
        const int n = static_cast<int>(bins.size());
        std::vector<double> attacks(bins.size(),0.0);
        for (int i=3;i<n;++i)
        {
            const double baseline = (bins[i-1].amplitude+bins[i-2].amplitude+bins[i-3].amplitude)/3.0;
            attacks[i] = juce::jmax(0.0, static_cast<double>(bins[i].amplitude)-baseline);
        }
        double correction = 0.0;
        const double radius = juce::jmin(0.095,beat*0.20);
        for (double nominal=offset; nominal<duration; nominal+=beat)
        {
            const double expected = nominal+correction;
            const int lo = juce::jlimit(0,n-1,static_cast<int>(std::floor((expected-radius)/step)));
            const int hi = juce::jlimit(lo,n-1,static_cast<int>(std::ceil((expected+radius)/step)));
            int best=lo;
            double score=0.0;
            for (int i=lo;i<=hi;++i)
            {
                const double weight = 1.0-0.35*juce::jmin(1.0,std::abs(i*step-expected)/radius);
                const double value=attacks[i]*weight;
                if(value>score){score=value;best=i;}
            }
            double t=juce::jlimit(0.0,duration,expected);
            if(score>0.035)
            {
                // Backtrack from the strongest rise to the leading edge.
                const int limit=juce::jmax(lo,best-static_cast<int>(0.025/step));
                int edge=best;
                const double threshold=attacks[best]*0.18;
                while(edge>limit && attacks[edge-1]>=threshold) --edge;
                t=edge*step;
                correction=juce::jlimit(-beat*0.4,beat*0.4,correction+0.20*(t-expected));
            }
            if(result.empty() || t>result.back()+beat*0.45) result.push_back(t);
        }
        return result;
    }

    static std::vector<RgbBin> buildRgbWaveform(const juce::AudioBuffer<float>& audioBuffer)
    {
        std::vector<RgbBin> rgbBins;
        const auto* audio = &audioBuffer;
        if (audio->getNumSamples() == 0)
            return rgbBins;

        constexpr int samplesPerBin = 256;
        const int samples = audio->getNumSamples();
        const int channels = audio->getNumChannels();
        const int binCount = (samples + samplesPerBin - 1) / samplesPerBin;
        rgbBins.reserve(static_cast<size_t>(binCount));

        std::vector<float> lowValues(static_cast<size_t>(binCount), 0.0f);
        std::vector<float> midValues(static_cast<size_t>(binCount), 0.0f);
        std::vector<float> highValues(static_cast<size_t>(binCount), 0.0f);
        std::vector<float> peaks(static_cast<size_t>(binCount), 0.0f);
        float lowPass = 0.0f;
        float previous = 0.0f;

        for (int i = 0; i < samples; ++i)
        {
            float mono = 0.0f;
            for (int ch = 0; ch < channels; ++ch)
                mono += audio->getReadPointer(ch)[i];
            mono /= static_cast<float>(juce::jmax(1, channels));

            lowPass += 0.025f * (mono - lowPass);
            const float low = std::abs(lowPass);
            const float high = std::abs(mono - previous);
            const float mid = std::abs(mono - lowPass) * 0.65f;
            previous = mono;

            const size_t bin = static_cast<size_t>(i / samplesPerBin);
            lowValues[bin] += low;
            midValues[bin] += mid;
            highValues[bin] += high;
            peaks[bin] = juce::jmax(peaks[bin], std::abs(mono));
        }

        for (int b = 0; b < binCount; ++b)
        {
            const int count = juce::jmin(samplesPerBin, samples - b * samplesPerBin);
            const float divisor = static_cast<float>(juce::jmax(1, count));
            const float low = juce::jlimit(0.0f, 1.0f, lowValues[static_cast<size_t>(b)] / divisor * 3.2f);
            const float mid = juce::jlimit(0.0f, 1.0f, midValues[static_cast<size_t>(b)] / divisor * 3.8f);
            const float high = juce::jlimit(0.0f, 1.0f, highValues[static_cast<size_t>(b)] / divisor * 2.4f);
            const auto red = static_cast<juce::uint8>(juce::jlimit(25.0f, 255.0f, 24.0f + low * 231.0f));
            const auto green = static_cast<juce::uint8>(juce::jlimit(25.0f, 255.0f, 24.0f + mid * 231.0f));
            const auto blue = static_cast<juce::uint8>(juce::jlimit(25.0f, 255.0f, 24.0f + high * 231.0f));
            RgbBin item;
            item.amplitude = juce::jlimit(0.02f, 1.0f, peaks[static_cast<size_t>(b)]);
            item.colour = juce::Colour(red, green, blue);
            rgbBins.push_back(item);
        }
        return rgbBins;
    }

    std::vector<RgbBin> rgbBins;
    juce::Image waveformRaster;
    int rasterStart = -1, rasterColumns = 0;
    double rasterScale = 0.0;
    std::vector<double> beatTimes;
    double playhead = 0.0;
    double durationSeconds = 1.0;
    double windowSeconds = 6.0, tempoRatio = 1.0, gridBpm = 0.0, beatOffset = 0.0, cueSeconds = 0.0;
    double hotCueSeconds[8] = {-1,-1,-1,-1,-1,-1,-1,-1};
    juce::String deckName;
    double loopStart = 0.0, loopEnd = 0.0;
    bool loopVisible = false;
};

class WaveformOverviewDisplay : public juce::Component
{
public:
    using Prepared = WaveformDisplay::PreparedWaveform;

    void setDeckTrack(int deck, std::shared_ptr<Prepared> track)
    {
        if (deck == 0) trackA = std::move(track);
        else trackB = std::move(track);
        overviewCache = juce::Image();
        repaint();
    }

    void setPlayheads(double a, double b)
    {
        a = juce::jlimit(0.0, 1.0, a);
        b = juce::jlimit(0.0, 1.0, b);
        const double pixel = 1.0 / juce::jmax(1, getWidth()-29);
        if (std::abs(a-playheadA) < pixel && std::abs(b-playheadB) < pixel) return;
        playheadA = a;
        playheadB = b;
        repaint();
    }

    void paint(juce::Graphics& target) override
    {
        if (getWidth() <= 0 || getHeight() <= 0) return;
        if (!overviewCache.isValid() || overviewCache.getWidth()!=getWidth() || overviewCache.getHeight()!=getHeight())
        {
        overviewCache = juce::Image(juce::Image::RGB, getWidth(), getHeight(), true);
        juce::Graphics g(overviewCache);
        auto area = getLocalBounds().toFloat();
        g.setColour(juce::Colour(5, 9, 17));
        g.fillRoundedRectangle(area, 5.0f);
        g.setColour(juce::Colour(45, 59, 77));
        g.drawRoundedRectangle(area.reduced(0.5f), 5.0f, 1.0f);

        const float left = area.getX() + 24.0f;
        const float right = area.getRight() - 5.0f;
        const float width = juce::jmax(1.0f, right-left);
        const float rowHeight = area.getHeight() * 0.42f;
        const float centreA = area.getY() + area.getHeight() * 0.28f;
        const float centreB = area.getY() + area.getHeight() * 0.72f;

        auto drawTrack = [&](const std::shared_ptr<Prepared>& track, float centre,
                             double playhead, const juce::String& label, juce::Colour playheadColour)
        {
            g.setColour(juce::Colour(190, 202, 218));
            g.setFont(juce::Font(9.0f, juce::Font::bold));
            g.drawText(label, juce::Rectangle<float>(area.getX()+4.0f, centre-6.0f, 17.0f, 12.0f),
                       juce::Justification::centred, false);
            if (!track || track->overviewBins.empty()) return;

            const int count = static_cast<int>(track->overviewBins.size());
            for (int x=0; x<static_cast<int>(width); ++x)
            {
                const int bin = juce::jlimit(0, count-1,
                    static_cast<int>((static_cast<double>(x)/width)*count));
                const auto& sample = track->overviewBins[static_cast<size_t>(bin)];
                const float h = juce::jmax(1.0f, rowHeight * 0.88f * sample.amplitude);
                g.setColour(sample.colour.withAlpha(0.88f));
                const float px = left + static_cast<float>(x);
                g.drawLine(px, centre-h, px, centre+h, 1.2f);
            }

            if (track->duration > 0.0 && track->bpm >= 40.0 && track->bpm <= 300.0)
            {
                for (size_t i=0; i<track->beatTimes.size(); ++i)
                {
                    const float x = left + static_cast<float>(
                        track->beatTimes[i] / track->duration * width);
                    if (x < left || x > right) continue;
                    g.setColour((i%4)==0 ? juce::Colours::white.withAlpha(0.42f)
                                         : juce::Colours::white.withAlpha(0.14f));
                    g.drawLine(x, centre-rowHeight, x, centre+rowHeight, (i%4)==0 ? 0.9f : 0.5f);
                }
            }

        };

        g.setColour(juce::Colour(42, 53, 68));
        g.drawHorizontalLine(juce::roundToInt(area.getCentreY()), left, right);
        drawTrack(trackA, centreA, playheadA, "A", juce::Colour(50, 190, 255));
        drawTrack(trackB, centreB, playheadB, "B", juce::Colour(255, 65, 190));
        }
        target.drawImageAt(overviewCache, 0, 0);
        const float width = static_cast<float>(juce::jmax(1,getWidth()-29));
        const float h = static_cast<float>(getHeight());
        if (trackA) { target.setColour(juce::Colour(50,190,255)); const float x=24.0f+static_cast<float>(playheadA)*width; target.drawLine(x,1.0f,x,h*0.5f,1.2f); }
        if (trackB) { target.setColour(juce::Colour(255,65,190)); const float x=24.0f+static_cast<float>(playheadB)*width; target.drawLine(x,h*0.5f,x,h-1.0f,1.2f); }
    }

private:
    juce::Image overviewCache;
    std::shared_ptr<Prepared> trackA, trackB;
    double playheadA = 0.0, playheadB = 0.0;
};

class VUMeter : public juce::Component
{
public:
    void setLevel(float newLevel)
    {
        const float target = juce::jlimit(0.0f, 1.0f, newLevel);
        level = target > level ? target : juce::jmax(target, level * 0.88f);
        repaint();
    }

    void paint(juce::Graphics& g) override
    {
        auto bounds = getLocalBounds().toFloat().reduced(2.0f);
        g.setColour(juce::Colour(8, 12, 18));
        g.fillRoundedRectangle(bounds, 4.0f);
        constexpr int segments = 20;
        constexpr float gap = 1.6f;
        const float segmentHeight = (bounds.getHeight() - gap * (segments - 1)) / segments;
        const int lit = juce::roundToInt(level * segments);
        for (int i = 0; i < segments; ++i)
        {
            const int fromBottom = segments - 1 - i;
            // Pioneer-inspired signal colors: green for normal, yellow for hot,
            // and red only when the signal approaches its peak.
            const juce::Colour colour = fromBottom >= 18 ? juce::Colour(245, 72, 65)
                                      : fromBottom >= 15 ? juce::Colour(245, 190, 55)
                                      : juce::Colour(35, 220, 145);
            g.setColour(fromBottom < lit ? colour : juce::Colour(48, 58, 67));
            const float y = bounds.getY() + i * (segmentHeight + gap);
            g.fillRoundedRectangle(bounds.getX() + 1.0f, y,
                                   bounds.getWidth() - 2.0f, segmentHeight, 2.0f);
        }
    }

private:
    float level = 0.0f;
};

// Positionable two-stem source. It sums only enabled stems in the transport's
// worker path, so mute toggles are atomic and require no locks or allocations
// in the audio callback.
class StemMixPositionableAudioSource : public juce::PositionableAudioSource
{
public:
    StemMixPositionableAudioSource(
        std::array<std::unique_ptr<juce::AudioFormatReader>, 2> readers,
        std::atomic<bool>* enabledFlags)
        : stems(std::move(readers)), enabled(enabledFlags),
          totalSamples(stems[0]->lengthInSamples)
    {
        scratch.setSize(2, 4096);
    }
    void prepareToPlay(int, double) override {}
    void releaseResources() override {}

    // Only called by the existing pitch-render worker, not the device callback.
    void getNextAudioBlock(const juce::AudioSourceChannelInfo& info) override
    {
        if (info.buffer == nullptr || info.numSamples <= 0) return;
        info.clearActiveBufferRegion();
        auto pos = readPosition.load();
        int done = 0;
        const bool on[] = { enabled[0].load(), enabled[1].load() };
        while (done < info.numSamples)
        {
            if (pos >= totalSamples)
            {
                if (!looping.load()) break;
                pos = 0;
            }
            const int count = static_cast<int>(juce::jmin<juce::int64>(
                juce::jmin(4096, info.numSamples - done), totalSamples - pos));
            if (count <= 0) break;
            for (int stem = 0; stem < 2; ++stem)
            {
                if (!on[stem]) continue;
                scratch.clear();
                if (!stems[stem]->read(&scratch, 0, count, pos, true, true))
                    continue;
                for (int ch = 0; ch < juce::jmin(2, info.buffer->getNumChannels()); ++ch)
                    info.buffer->addFrom(ch, info.startSample + done, scratch,
                        stems[stem]->numChannels == 1 ? 0 : ch, 0, count);
            }
            pos += count;
            done += count;
        }
        readPosition.store(pos);
    }
    void setNextReadPosition(juce::int64 p) override
    { readPosition.store(juce::jlimit<juce::int64>(0, totalSamples, p)); }
    juce::int64 getNextReadPosition() const override { return readPosition.load(); }
    juce::int64 getTotalLength() const override { return totalSamples; }
    bool isLooping() const override { return looping.load(); }
    void setLooping(bool b) override { looping.store(b); }

private:
    std::array<std::unique_ptr<juce::AudioFormatReader>, 2> stems;
    std::atomic<bool>* enabled;
    juce::AudioBuffer<float> scratch;
    std::atomic<juce::int64> readPosition{0};
    std::atomic<bool> looping{false};
    const juce::int64 totalSamples;
};

class MomentaryCueButton : public juce::TextButton
{
public:
    using juce::TextButton::TextButton;
    std::function<void(bool)> onPress;
    std::function<void()> onRelease;

    void mouseDown(const juce::MouseEvent& event) override
    {
        held = true;
        if (onPress) onPress(event.mods.isShiftDown());
        juce::TextButton::mouseDown(event);
    }

    void mouseUp(const juce::MouseEvent& event) override
    {
        juce::TextButton::mouseUp(event);
        if (held)
        {
            held = false;
            if (onRelease) onRelease();
        }
    }

private:
    bool held = false;
};

struct MidiBinding
{
    juce::String action;
    int status = 0, data1 = 0;
    bool isController = false;
};

static juce::StringArray midiActions()
{
    juce::StringArray a;
    for (auto deck : { " A", " B" })
        for (auto name : { "PLAY", "CUE", "KEY LOCK", "LOOP IN", "LOOP OUT", "RELOOP",
                          "AUTO +", "AUTO -", "AUTO LOOP", "FLANGER", "ECHO",
                          "HEADPHONE CUE", "HOT CUE MODE", "PAD FX1 MODE", "STEMS MODE",
                          "PAD 1", "PAD 2", "PAD 3", "PAD 4", "PAD 5", "PAD 6", "PAD 7", "PAD 8",
                          "VOLUME", "LOW", "MID", "HIGH", "FILTER", "GAIN", "PITCH", "JOG BEND" })
            a.add(juce::String(name) + deck);
    a.add("CROSSFADER");
    a.add("MASTER");
    return a;
}

static bool midiContinuous(const juce::String& a)
{
    return a == "MASTER" || a == "CROSSFADER" || a.startsWith("VOLUME ")
        || a.startsWith("LOW ") || a.startsWith("MID ") || a.startsWith("HIGH ")
        || a.startsWith("FILTER ") || a.startsWith("GAIN ") || a.startsWith("PITCH ") || a.startsWith("JOG BEND ");
}

class MidiMappingPanel : public juce::Component, private juce::ListBoxModel
{
public:
    std::function<void(int, const juce::String&)> onLearn;
    std::function<void(const juce::Array<MidiBinding>&)> onChange;
    std::function<void()> onCancel;
    juce::Array<MidiBinding> rows;
    MidiMappingPanel()
    {
        setSize(780, 520);
        title.setText("MIDI MAPPING  |  DJ STUDIO RB", juce::dontSendNotification);
        title.setFont(juce::Font(22.0f, juce::Font::bold));
        addAndMakeVisible(title);
        for (const auto& a : midiActions()) action.addItem(a, action.getNumItems() + 1);
        action.setSelectedId(1);
        addAndMakeVisible(action);
        table.setModel(this);
        table.setRowHeight(27);
        addAndMakeVisible(table);
        header.setText("FUNCIÓN                              MIDI IN (STATUS / NOTE / CC)                  TIPO", juce::dontSendNotification);
        addAndMakeVisible(header);
        info.setText("Selecciona una fila o agrega una función para aprender.", juce::dontSendNotification);
        addAndMakeVisible(info);
        for (auto* b : { &learn, &add, &duplicate, &remove, &importButton, &exportButton, &defaults, &cancel })
            addAndMakeVisible(b);
        learn.onClick = [this] {
            int i = table.getSelectedRow();
            if (i < 0) { MidiBinding b; b.action = action.getText(); rows.add(b); changed(); i = rows.size()-1; table.selectRow(i); }
            if (onLearn && juce::isPositiveAndBelow(i, rows.size())) {
                onLearn(i, rows[i].action);
                info.setText("LEARN: presiona o mueve el control físico.", juce::dontSendNotification);
            }
        };
        add.onClick = [this] { MidiBinding b; b.action = action.getText(); rows.add(b); changed(); table.selectRow(rows.size()-1); };
        duplicate.onClick = [this] { int i=table.getSelectedRow(); if (juce::isPositiveAndBelow(i, rows.size())) { auto b=rows[i]; b.status=0; b.data1=0; rows.add(b); changed(); table.selectRow(rows.size()-1); } };
        remove.onClick = [this] { int i=table.getSelectedRow(); if (juce::isPositiveAndBelow(i, rows.size())) { rows.remove(i); changed(); } };
        defaults.onClick = [this] { rows.clear(); changed(); info.setText("Mapeo personalizado borrado; controles originales activos.", juce::dontSendNotification); };
        cancel.onClick = [this] { if(onCancel) onCancel(); info.setText("Aprendizaje cancelado.", juce::dontSendNotification); };
        importButton.onClick = [this] { chooseFile(false); };
        exportButton.onClick = [this] { chooseFile(true); };
    }
    void refresh(const juce::Array<MidiBinding>& data)
    {
        rows = data; table.updateContent(); table.repaint();
    }
    void report(const juce::String& message) { info.setText(message, juce::dontSendNotification); }
    void paint(juce::Graphics& g) override { g.fillAll(juce::Colour(18,24,33)); }
    void resized() override
    {
        auto a=getLocalBounds().reduced(18);
        title.setBounds(a.removeFromTop(38));
        action.setBounds(a.removeFromTop(32));
        a.removeFromTop(8);
        header.setBounds(a.removeFromTop(28));
        auto buttons=a.removeFromBottom(36);
        for(auto* b : { &learn,&add,&duplicate,&remove,&importButton,&exportButton,&defaults,&cancel })
            b->setBounds(buttons.removeFromLeft(buttons.getWidth() / (b==&cancel ? 1 : b==&defaults ? 2 : b==&exportButton ? 3 : b==&importButton ? 4 : b==&remove ? 5 : b==&duplicate ? 6 : b==&add ? 7 : 8)).reduced(2,0));
        info.setBounds(a.removeFromBottom(38));
        table.setBounds(a);
    }
private:
    juce::Label title,header,info;
    juce::ComboBox action;
    juce::ListBox table;
    juce::TextButton learn{"LEARN"},add{"ADD"},duplicate{"DUPLICATE"},remove{"DELETE"},
        importButton{"IMPORT"},exportButton{"EXPORT"},defaults{"DEFAULT"},cancel{"CANCEL"};
    std::unique_ptr<juce::FileChooser> chooser;
    int getNumRows() override { return rows.size(); }
    void paintListBoxItem(int i,juce::Graphics& g,int w,int h,bool selected) override
    {
        if(!juce::isPositiveAndBelow(i,rows.size())) return;
        if(selected) g.fillAll(juce::Colour(32,95,125));
        else if(i%2==0) g.fillAll(juce::Colour(31,39,50));
        const auto& b=rows.getReference(i);
        g.setColour(juce::Colours::white);
        g.drawText(b.action,8,0,w*38/100,h,juce::Justification::centredLeft,true);
        g.drawText(b.status==0 ? juce::String("--") : juce::String(b.status)+" / "+juce::String(b.data1),
                   w*40/100,0,w*30/100,h,juce::Justification::centredLeft,true);
        g.drawText(b.status==0 ? juce::String("--") : b.isController ? juce::String("CC") : juce::String("NOTE"),
                   w*76/100,0,w*24/100,h,juce::Justification::centredLeft,true);
    }
    void changed()
    {
        if(onCancel) onCancel();
        table.updateContent(); table.repaint();
        if(onChange) onChange(rows);
    }
    void chooseFile(bool save)
    {
        chooser=std::make_unique<juce::FileChooser>(save?"Exportar mapeo DJ Studio RB":"Importar mapeo DJ Studio RB",
            juce::File::getSpecialLocation(juce::File::userDocumentsDirectory).getChildFile("DJStudioRB-mapping.csv"),"*.csv");
        juce::Component::SafePointer<MidiMappingPanel> safe(this);
        chooser->launchAsync((save ? juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::warnAboutOverwriting :
            juce::FileBrowserComponent::openMode) | juce::FileBrowserComponent::canSelectFiles,
            [safe,save](const juce::FileChooser& fc) {
                if(safe==nullptr || fc.getResult()==juce::File()) return;
                auto f=fc.getResult();
                if(save) {
                    juce::String out="Action,Status,Data1,Type\n";
                    for(const auto& b:safe->rows)
                        out+=b.action+","+juce::String(b.status)+","+juce::String(b.data1)+","+(b.isController?"CC":"NOTE")+"\n";
                    safe->report(f.withFileExtension(".csv").replaceWithText(out)?"CSV exportado.":"Error al exportar.");
                } else {
                    juce::Array<MidiBinding> imported;
                    const auto lines=juce::StringArray::fromLines(f.loadFileAsString());
                    if(lines.isEmpty() || lines[0].trim()!="Action,Status,Data1,Type") { safe->report("Formato CSV no compatible."); return; }
                    for(int i=1;i<lines.size();++i) {
                        if(lines[i].trim().isEmpty()) continue;
                        auto p=juce::StringArray::fromTokens(lines[i],",","");
                        if(p.size()!=4 || !midiActions().contains(p[0])) { safe->report("CSV contiene una función no compatible."); return; }
                        MidiBinding b; b.action=p[0]; b.status=p[1].getIntValue(); b.data1=p[2].getIntValue(); b.isController=p[3]=="CC";
                        if(b.data1<0 || b.data1>127 || (b.status!=0 && (b.status< (b.isController?176:144) || b.status>(b.isController?191:159))) || (p[3]!="CC" && p[3]!="NOTE") || (b.status!=0 && midiContinuous(b.action) && !b.isController)) { safe->report("Señal MIDI inválida."); return; }
                        for(const auto& old:imported) if(b.status!=0 && old.status==b.status && old.data1==b.data1) { safe->report("CSV tiene señales duplicadas."); return; }
                        imported.add(b);
                    }
                    safe->rows=imported; safe->changed(); safe->report("CSV importado.");
                }
            });
    }
};

class DJStudioRB : public juce::AudioAppComponent, private juce::Timer, public juce::FileDragAndDropTarget, public juce::MidiInputCallback
{
public:
    DJStudioRB()
    {
        formatManager.registerBasicFormats();
        loadMidiBindings();

        setSize(1280, 820);
        setAudioChannels(0, 4);

        title.setText("DJ STUDIO RB", juce::dontSendNotification);
        title.setFont(juce::Font(30.0f, juce::Font::bold));
        title.setJustificationType(juce::Justification::centred);
        addAndMakeVisible(title);

        setupDeck(deckA, "DECK A", loadA, playA, stopA, trackA);
        setupDeck(deckB, "DECK B", loadB, playB, stopB, trackB);

        auto setupPitchFader = [this](juce::Slider& slider)
        {
            slider.setSliderStyle(juce::Slider::LinearVertical);
            slider.setRange(-8.0, 8.0, 0.1);
            slider.setValue(0.0, juce::dontSendNotification);
            slider.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
            slider.setColour(juce::Slider::trackColourId, juce::Colour(35, 210, 205));
            slider.setColour(juce::Slider::thumbColourId, juce::Colours::white);
            slider.setDoubleClickReturnValue(true, 0.0);
            addAndMakeVisible(slider);
        };
        setupPitchFader(pitchA);
        setupPitchFader(pitchB);
        pitchA.setRange(-8.0, 8.0, 0.1);
        pitchB.setRange(-8.0, 8.0, 0.1);

        auto setupPitchOptions = [this](juce::ComboBox& range, juce::ToggleButton& keyLock)
        {
            range.addItem("±8%", 8);
            range.addItem("±10%", 10);
            range.addItem("±16%", 16);
            range.setSelectedId(8, juce::dontSendNotification);
            range.setColour(juce::ComboBox::backgroundColourId, juce::Colour(30, 38, 48));
            range.setColour(juce::ComboBox::textColourId, juce::Colours::white);
            addAndMakeVisible(range);
            keyLock.setButtonText("KEY LOCK");
            keyLock.setTooltip("Mantiene la tonalidad al modificar el pitch (Master Tempo).");
            keyLock.setToggleState(true, juce::dontSendNotification);
            keyLock.setColour(juce::TextButton::buttonColourId, juce::Colour(35, 90, 90));
            keyLock.setColour(juce::TextButton::textColourOffId, juce::Colours::white);
            keyLock.setColour(juce::TextButton::textColourOnId, juce::Colour(35, 230, 210));
            addAndMakeVisible(keyLock);
        };
        setupPitchOptions(pitchRangeA, keyLockA);
        setupPitchOptions(pitchRangeB, keyLockB);
        pitchRangeA.onChange = [this] { pitchA.setRange(-pitchRangeA.getSelectedId(), pitchRangeA.getSelectedId(), 0.1); };
        pitchRangeB.onChange = [this] { pitchB.setRange(-pitchRangeB.getSelectedId(), pitchRangeB.getSelectedId(), 0.1); };
        keyLockA.onClick = [this] { pitchSourceA.setPitchPercent(-pitchA.getValue(), keyLockA.getToggleState()); };
        keyLockB.onClick = [this] { pitchSourceB.setPitchPercent(-pitchB.getValue(), keyLockB.getToggleState()); };

        auto setupBpmLabel = [this](juce::Label& label)
        {
            label.setText("BPM: --", juce::dontSendNotification);
            label.setJustificationType(juce::Justification::centredLeft);
            label.setColour(juce::Label::textColourId, juce::Colours::white);
            label.setFont(juce::Font(13.0f, juce::Font::bold));
            addAndMakeVisible(label);
        };
        setupBpmLabel(bpmLabelA);
        setupBpmLabel(bpmLabelB);

        auto setupPitchLabel = [this](juce::Label& label, const juce::String& text)
        {
            label.setText(text, juce::dontSendNotification);
            label.setJustificationType(juce::Justification::centred);
            label.setColour(juce::Label::textColourId, juce::Colours::white);
            label.setFont(juce::Font(11.0f, juce::Font::bold));
            addAndMakeVisible(label);
        };
        setupPitchLabel(pitchLabelA, "PITCH");
        setupPitchLabel(pitchLabelB, "PITCH");
        setupPitchLabel(pitchValueA, "0.0%");
        setupPitchLabel(pitchValueB, "0.0%");

        pitchA.onValueChange = [this]
        {
            const double percent = pitchA.getValue();
            // Inverted DJ fader response: moving PITCH upward slows playback.
            const double ratio = 1.0 - percent / 100.0;
            pitchRatioA.store(ratio);
            pitchSourceA.setPitchPercent(-percent, keyLockA.getToggleState());
            waveformA.setTempoRatio(pitchSourceA.getWaveformTempoRatio());
            const double displayPercent = -percent;
            pitchValueA.setText((displayPercent > 0.0 ? "+" : "") + juce::String(displayPercent, 1) + "%",
                                juce::dontSendNotification);
            if (detectedBpmA > 0.0)
                bpmLabelA.setText("BPM: " + juce::String(detectedBpmA, 1) + "  |  ACTUAL: " +
                    juce::String(detectedBpmA * ratio, 1), juce::dontSendNotification);
        };
        pitchB.onValueChange = [this]
        {
            const double percent = pitchB.getValue();
            // Inverted DJ fader response: moving PITCH upward slows playback.
            const double ratio = 1.0 - percent / 100.0;
            pitchRatioB.store(ratio);
            pitchSourceB.setPitchPercent(-percent, keyLockB.getToggleState());
            waveformB.setTempoRatio(pitchSourceB.getWaveformTempoRatio());
            const double displayPercent = -percent;
            pitchValueB.setText((displayPercent > 0.0 ? "+" : "") + juce::String(displayPercent, 1) + "%",
                                juce::dontSendNotification);
            if (detectedBpmB > 0.0)
                bpmLabelB.setText("BPM: " + juce::String(detectedBpmB, 1) + "  |  ACTUAL: " +
                    juce::String(detectedBpmB * ratio, 1), juce::dontSendNotification);
        };

        loadA.onClick = [this] { loadTrack(0); };
        loadB.onClick = [this] { loadTrack(1); };
        playA.onClick = [this] { startDeck(0); };
        playB.onClick = [this] { startDeck(1); };
        stopA.onClick = [this] { stopDeck(0); };
        stopB.onClick = [this] { stopDeck(1); };

        mixerPanel.setText("MIXER");
        addAndMakeVisible(mixerPanel);

        auto setupMixerKnob = [this](juce::Slider& slider)
        {
            slider.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
            slider.setRotaryParameters(juce::MathConstants<float>::pi * 1.2f,
                                       juce::MathConstants<float>::pi * 2.8f, true);
            slider.setRange(0.0, 1.0, 0.01);
            slider.setValue(1.0);
            slider.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 42, 18);
            slider.setColour(juce::Slider::rotarySliderFillColourId, juce::Colour(35, 210, 205));
            slider.setColour(juce::Slider::thumbColourId, juce::Colours::white);
            slider.setColour(juce::Slider::textBoxTextColourId, juce::Colours::white);
            addAndMakeVisible(slider);
        };
        auto setupVerticalFader = [this](juce::Slider& slider)
        {
            slider.setSliderStyle(juce::Slider::LinearVertical);
            slider.setRange(0.0, 1.0, 0.01);
            slider.setValue(1.0);
            slider.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 42, 18);
            slider.setColour(juce::Slider::trackColourId, juce::Colour(35, 210, 205));
            slider.setColour(juce::Slider::thumbColourId, juce::Colours::white);
            slider.setColour(juce::Slider::textBoxTextColourId, juce::Colours::white);
            addAndMakeVisible(slider);
        };
        setupMixerKnob(channelFaderA);
        setupMixerKnob(channelFaderB);
        setupMixerKnob(masterFader);
        masterFader.setValue(0.85);
        setupMixerKnob(filterA);
        setupMixerKnob(filterB);
        filterA.setRange(-1.0, 1.0, 0.01);
        filterA.setValue(0.0);
        filterB.setRange(-1.0, 1.0, 0.01);
        filterB.setValue(0.0);

        crossfader.setSliderStyle(juce::Slider::LinearHorizontal);
        crossfader.setRange(0.0, 1.0, 0.001);
        crossfader.setValue(0.5);
        crossfader.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
        crossfader.setColour(juce::Slider::trackColourId, juce::Colour(35, 210, 205));
        crossfader.setColour(juce::Slider::thumbColourId, juce::Colours::white);
        addAndMakeVisible(crossfader);
        crossfader.onValueChange = [this] { crossPosition.store(static_cast<float>(crossfader.getValue())); };
        crossCurveButton.setButtonText("CURVA: LINEAL");
        crossCurveButton.setColour(juce::TextButton::buttonColourId, juce::Colour(38,91,135));
        crossCurveButton.setTooltip("Seleccionar respuesta del crossfader: Smooth, Sharp o Ajustable");
        crossCurveButton.onClick = [this] { showCrossfaderCurve(); };
        addAndMakeVisible(crossCurveButton);
        loadCrossfaderCurve();

        mixerLabel.setText("CROSSFADER A / B", juce::dontSendNotification);
        mixerLabel.setJustificationType(juce::Justification::centred);
        mixerLabel.setJustificationType(juce::Justification::centred);
        addAndMakeVisible(mixerLabel);
        channelLabelA.setText("A", juce::dontSendNotification);
        channelLabelB.setText("B", juce::dontSendNotification);
        masterLabel.setText("MASTER", juce::dontSendNotification);
        clipLabel.setText("CLIP", juce::dontSendNotification);
        clipLabel.setJustificationType(juce::Justification::centred);
        clipLabel.setFont(juce::Font(11.0f, juce::Font::bold));
        clipLabel.setColour(juce::Label::textColourId, juce::Colour(105, 112, 122));
        addAndMakeVisible(clipLabel);
        vuLabelA.setText("VU A", juce::dontSendNotification);
        vuLabelB.setText("VU B", juce::dontSendNotification);
        for (auto* label : { &vuLabelA, &vuLabelB })
        {
            label->setJustificationType(juce::Justification::centred);
            label->setColour(juce::Label::textColourId, juce::Colour(190, 200, 215));
            label->setFont(juce::Font(10.0f, juce::Font::bold));
            addAndMakeVisible(label);
        }
        addAndMakeVisible(vuMeterA);
        addAndMakeVisible(vuMeterB);
        addAndMakeVisible(waveformOverview);
        addAndMakeVisible(waveformA);
        addAndMakeVisible(waveformB);
        waveformA.setDeckName("DECK A"); waveformB.setDeckName("DECK B");
        waveformZoom.addItem("ZOOM 3 s",1); waveformZoom.addItem("ZOOM 6 s",2); waveformZoom.addItem("ZOOM 12 s",3);
        waveformZoom.setSelectedId(2,juce::dontSendNotification);
        waveformZoom.setTooltip("Zoom compartido para cuadrar beats en Deck A y Deck B");
        waveformZoom.onChange=[this] { const double seconds=waveformZoom.getSelectedId()==1?3.0:waveformZoom.getSelectedId()==3?12.0:6.0; waveformA.setZoom(seconds); waveformB.setZoom(seconds); };
        addAndMakeVisible(waveformZoom);
        for (auto* label : { &channelLabelA, &channelLabelB, &masterLabel })
        {
            label->setJustificationType(juce::Justification::centred);
            label->setColour(juce::Label::textColourId, juce::Colour(190, 200, 215));
            addAndMakeVisible(label);
        }

        status.setText("Listo. Carga una canción en cada deck.", juce::dontSendNotification);
        status.setJustificationType(juce::Justification::centred);
        status.setColour(juce::Label::textColourId, juce::Colour(180, 190, 205));
        addAndMakeVisible(status);

        audioDiagnostic.setText("AUDIO: esperando reproducción", juce::dontSendNotification);
        audioDiagnostic.setJustificationType(juce::Justification::centred);
        audioDiagnostic.setColour(juce::Label::textColourId, juce::Colour(255, 205, 90));
        audioDiagnostic.setFont(juce::Font(11.0f, juce::Font::bold));
        addAndMakeVisible(audioDiagnostic);

        setupDeckControls();

        audioSettingsButton.setButtonText("AUDIO");
        audioSettingsButton.onClick = [this] { showAudioSettings(); };
        addAndMakeVisible(audioSettingsButton);

        midiLabel.setText("MIDI DDJ-RB", juce::dontSendNotification);
        midiLabel.setColour(juce::Label::textColourId, juce::Colours::white);
        addAndMakeVisible(midiLabel);
        midiDeviceBox.setTextWhenNothingSelected("Seleccionar controlador MIDI");
        midiDeviceBox.onChange = [this] { connectMidiInput(); };
        addAndMakeVisible(midiDeviceBox);
        refreshMidiButton.setButtonText("BUSCAR MIDI");
        refreshMidiButton.onClick = [this] { refreshMidiDevices(); };
        addAndMakeVisible(refreshMidiButton);
        refreshMidiDevices();

        libraryButton.setButtonText("BIBLIOTECA");
        libraryButton.onClick = [this]
        {
            libraryPanel.updateAnalysisStatus();
            libraryPanel.setVisible(true);
            libraryPanel.toFront(true);
        };
        addAndMakeVisible(libraryButton);
        libraryPanel.onLoadTrack = [this](int deck, const juce::File& file)
        {
            loadTrackFromFile(deck, file);
            libraryPanel.setVisible(false);
        };
        libraryPanel.onClose = [this] { libraryPanel.setVisible(false); };
        libraryPanel.onMidiSettings = [this]
        {
            if (midiPanel != nullptr) return;
            auto* panel = new MidiMappingPanel();
            midiPanel = panel;
            { const juce::ScopedLock lock(midiMappingLock); panel->refresh(midiBindings); }
            juce::Component::SafePointer<DJStudioRB> safe(this);
            panel->onCancel = [safe] { if(safe!=nullptr) { safe->midiLearnArmed.store(false); safe->pendingMidiLearnCapture.store(false); } };
            panel->onChange = [safe](const juce::Array<MidiBinding>& rows) {
                if(safe==nullptr) return;
                { const juce::ScopedLock lock(safe->midiMappingLock); safe->midiBindings=rows; }
                safe->saveMidiBindings();
            };
            panel->onLearn = [safe](int row,const juce::String& action) {
                if(safe==nullptr) return;
                const juce::ScopedLock lock(safe->midiMappingLock);
                safe->midiLearnRow=row;
                safe->midiLearnAction=action;
                safe->pendingMidiLearnCapture.store(false);
                safe->midiLearnArmed.store(true);
            };
            juce::DialogWindow::LaunchOptions options;
            options.content.setOwned(panel);
            options.dialogTitle = "MIDI Mapping - DJ Studio RB";
            options.dialogBackgroundColour = juce::Colour(18,24,33);
            options.escapeKeyTriggersCloseButton=true;
            options.useNativeTitleBar=true;
            options.resizable=true;
            options.launchAsync();
        };
        libraryPanel.bpmFor = [this](const juce::File& f) { return loadCachedTrackBpm(f); };
        libraryPanel.canChangeRoot = [this] {
            return !transportA.isPlaying() && !transportB.isPlaying() && !batchJob && batchQueue.isEmpty()
                && trackLoader.getNumJobs() == 0
                && (!stemsJobA || stemsJobA->load() != 1)
                && (!stemsJobB || stemsJobB->load() != 1);
        };
        libraryPanel.onAnalyze = [this](const juce::Array<juce::File>& files) {
            if (!batchJob && batchQueue.isEmpty()) { batchTotal = 0; batchFinished = 0; }
            for (auto& f : files)
                if (f.existsAsFile() && f != batchCurrentFile && !batchQueue.contains(f))
                {
                    batchQueue.add(f); ++batchTotal;
                    libraryPanel.setAnalysisState(f, 1);
                }
            libraryPanel.setQueueSummary(batchFinished, batchTotal, transportA.isPlaying() || transportB.isPlaying());
            status.setText("Analizar todo: " + juce::String(batchQueue.size()) + " canciones en cola, sin cargar decks.", juce::dontSendNotification);
        };
        addAndMakeVisible(libraryPanel);
        libraryPanel.setVisible(false);

        // Poll CUE priming at 60 Hz so the deck returns from the cue seek promptly.
        startTimerHz(60);
    }

    ~DJStudioRB() override
    {
        stopTimer();
        trackLoader.removeAllJobs(true, -1);
        midiInput.reset();
        closeRbLedOutput();
        shutdownAudio();
        transportA.setSource(nullptr);
        transportB.setSource(nullptr);
    }

    // Accept audio files dragged from Finder/Explorer directly onto either deck.
    bool isInterestedInFileDrag(const juce::StringArray& files) override
    {
        for (const auto& path : files)
        {
            const juce::String extension = juce::File(path).getFileExtension().toLowerCase();
            if (extension == ".mp3" || extension == ".wav" || extension == ".aif" ||
                extension == ".aiff" || extension == ".flac" || extension == ".ogg")
                return true;
        }
        return false;
    }

    void fileDragEnter(const juce::StringArray&, int, int) override
    {
        status.setText("Suelta la canción dentro de DECK A o DECK B.",
                       juce::dontSendNotification);
    }

    void fileDragExit(const juce::StringArray&) override
    {
        status.setText("Listo. Arrastra una canción a uno de los decks.",
                       juce::dontSendNotification);
    }

    void filesDropped(const juce::StringArray& files, int x, int y) override
    {
        if (files.isEmpty())
            return;

        const juce::Point<int> dropPosition(x, y);
        const int deckNumber = deckA.getBounds().contains(dropPosition) ? 0
                            : deckB.getBounds().contains(dropPosition) ? 1 : -1;

        if (deckNumber < 0)
        {
            status.setText("Suelta el archivo dentro del recuadro DECK A o DECK B.",
                           juce::dontSendNotification);
            return;
        }

        const juce::File audioFile(files[0]);
        if (!audioFile.existsAsFile())
        {
            status.setText("No se encontró el archivo de audio.",
                           juce::dontSendNotification);
            return;
        }

        loadTrackFromFile(deckNumber, audioFile);
        if (files.size() > 1)
            status.setText("Se cargó la primera canción. Arrastra otra al otro deck.",
                           juce::dontSendNotification);
    }

    void prepareToPlay(int samplesPerBlockExpected, double sampleRate) override
    {
        pitchSourceA.prepareToPlay(samplesPerBlockExpected, sampleRate);
        pitchSourceB.prepareToPlay(samplesPerBlockExpected, sampleRate);
        pitchSourceA.setPitchPercent(-pitchA.getValue(), keyLockA.getToggleState());
        pitchSourceB.setPitchPercent(-pitchB.getValue(), keyLockB.getToggleState());
        outputSampleRate = sampleRate;
        lowAlpha = 1.0f - std::exp(-2.0f * juce::MathConstants<float>::pi * 250.0f / static_cast<float>(sampleRate));
        midAlpha = 1.0f - std::exp(-2.0f * juce::MathConstants<float>::pi * 4000.0f / static_cast<float>(sampleRate));
        scratchA.setSize(2, samplesPerBlockExpected);
        scratchB.setSize(2, samplesPerBlockExpected);
        const int flangerCapacity = juce::jmax(512, static_cast<int>(sampleRate * 0.012) + 8);
        const int echoCapacity = juce::jmax(2048, static_cast<int>(sampleRate * 1.5) + 8);
        for (auto* delay : { &flangerDelayA, &flangerDelayB })
        {
            delay->setSize(2, flangerCapacity);
            delay->clear();
        }
        for (auto* delay : { &echoDelayA, &echoDelayB })
        {
            delay->setSize(2, echoCapacity);
            delay->clear();
        }
        flangerWriteA = flangerWriteB = echoWriteA = echoWriteB = 0;
        flangerPhaseA = flangerPhaseB = 0.0;
    }

    void getNextAudioBlock(const juce::AudioSourceChannelInfo& info) override
    {
        if (info.buffer == nullptr)
            return;

        const int outputChannels = info.buffer->getNumChannels();
        const int channels = juce::jmin(2, outputChannels);
        if (info.numSamples > scratchA.getNumSamples())
        {
            scratchA.setSize(2, info.numSamples, false, false, true);
            scratchB.setSize(2, info.numSamples, false, false, true);
        }

        scratchA.clear(0, info.numSamples);
        scratchB.clear(0, info.numSamples);

        juce::AudioSourceChannelInfo blockA(&scratchA, 0, info.numSamples);
        juce::AudioSourceChannelInfo blockB(&scratchB, 0, info.numSamples);
        pitchSourceA.getNextAudioBlock(blockA);
        pitchSourceB.getNextAudioBlock(blockB);

        // Fade in only after each deck has a complete pre-rendered output block.
        // This removes the start transient without delaying the other deck.
        if (pitchSourceA.consumeStartReady())
        {
            jogFadingOutA = false; jogFadingInA = true;
            jogFadeRemainingA = jogFadeLength; jogGainA = 0.0f;
        }
        if (pitchSourceB.consumeStartReady())
        {
            jogFadingOutB = false; jogFadingInB = true;
            jogFadeRemainingB = jogFadeLength; jogGainB = 0.0f;
        }

        // During a scratch gesture, render directly from the decoded track buffer.
        // This supports forward and reverse motion without repeatedly seeking the file decoder.
        renderScratchDeck(scratchA, 0, info.numSamples);
        renderScratchDeck(scratchB, 1, info.numSamples);

        const float blend = crossPosition.load(std::memory_order_relaxed);
        const auto curve = crossCurveExponent.load(std::memory_order_relaxed);
        const float crossA = crossGain(1.0f - blend, curve);
        const float crossB = crossGain(blend, curve);
        applyThreeBandEQ(scratchA, info.numSamples,
                         static_cast<float>(eqLowA.getValue()),
                         static_cast<float>(eqMidA.getValue()),
                         static_cast<float>(eqHighA.getValue()), lowStateA, midStateA);
        applyThreeBandEQ(scratchB, info.numSamples,
                         static_cast<float>(eqLowB.getValue()),
                         static_cast<float>(eqMidB.getValue()),
                         static_cast<float>(eqHighB.getValue()), lowStateB, midStateB);
        applyFilter(scratchA, info.numSamples, static_cast<float>(filterA.getValue()), filterStateA);
        applyFilter(scratchB, info.numSamples, static_cast<float>(filterB.getValue()), filterStateB);
        applyPadEffects(scratchA, info.numSamples, flangerEnabledA.load(std::memory_order_relaxed),
                        echoTriggerA.exchange(false, std::memory_order_acq_rel), echoOutActiveA, echoOutFinishedA,
                        flangerDelayA, echoDelayA, flangerWriteA, echoWriteA, flangerPhaseA,
                        echoBeatSecondsA.load(std::memory_order_relaxed));
        applyPadEffects(scratchB, info.numSamples, flangerEnabledB.load(std::memory_order_relaxed),
                        echoTriggerB.exchange(false, std::memory_order_acq_rel), echoOutActiveB, echoOutFinishedB,
                        flangerDelayB, echoDelayB, flangerWriteB, echoWriteB, flangerPhaseB,
                        echoBeatSecondsB.load(std::memory_order_relaxed));

        // Final safety gate, including EQ tails and queued pitch output.
        if (cuePrimingA.load(std::memory_order_acquire) || stemMuteGateA.load() || (stemsActiveA.load() && !stemEnabledA[0].load() && !stemEnabledA[1].load()))
            scratchA.clear(0, info.numSamples);
        if (cuePrimingB.load(std::memory_order_acquire) || stemMuteGateB.load() || (stemsActiveB.load() && !stemEnabledB[0].load() && !stemEnabledB[1].load()))
            scratchB.clear(0, info.numSamples);

        const float gainA = crossA * static_cast<float>(volumeA.getValue())
                         * static_cast<float>(channelFaderA.getValue())
                         * static_cast<float>(masterFader.getValue());
        const float gainB = crossB * static_cast<float>(volumeB.getValue())
                         * static_cast<float>(channelFaderB.getValue())
                         * static_cast<float>(masterFader.getValue());

        // A jog seek is performed only after its deck fades to silence.
        // The message-thread timer then changes the transport position and requests a fade-in.
        if (jogResumeRequestA.exchange(false))
        {
            jogFadingOutA = false;
            jogFadingInA = true;
            jogFadeRemainingA = jogFadeLength;
            jogGainA = 0.0f;
        }
        if (jogResumeRequestB.exchange(false))
        {
            jogFadingOutB = false;
            jogFadingInB = true;
            jogFadeRemainingB = jogFadeLength;
            jogGainB = 0.0f;
        }

        if (jogSeekRequestedA.exchange(false))
        {
            if (jogGainA > 0.0001f && !jogFadingOutA)
            {
                jogFadingInA = false;
                jogFadingOutA = true;
                jogFadeRemainingA = jogFadeLength;
            }
            else if (jogGainA <= 0.0001f)
                jogSeekReadyA.store(true);
        }
        if (jogSeekRequestedB.exchange(false))
        {
            if (jogGainB > 0.0001f && !jogFadingOutB)
            {
                jogFadingInB = false;
                jogFadingOutB = true;
                jogFadeRemainingB = jogFadeLength;
            }
            else if (jogGainB <= 0.0001f)
                jogSeekReadyB.store(true);
        }

        float peakA = 0.0f, peakB = 0.0f;
        const float fadeStep = 1.0f / static_cast<float>(jogFadeLength);
        for (int sample = 0; sample < info.numSamples; ++sample)
        {
            for (int channel = 0; channel < channels; ++channel)
            {
                const float deckA = scratchA.getSample(channel, sample);
                const float deckB = scratchB.getSample(channel, sample);
                const float sampleA = deckA * gainA * jogGainA;
                const float sampleB = deckB * gainB * jogGainB;
                const float mixedSample = sampleA + sampleB;
                if (std::abs(mixedSample) >= 0.999f)
                    clipHoldTicks.store(60); // Hold the CLIP warning for about one second.
                info.buffer->setSample(channel, info.startSample + sample, mixedSample);

                // DDJ-RB USB audio: outputs 1/2 feed MASTER RCA; outputs 3/4 feed headphones.
                // Headphone CUE is independent of the crossfader and master output level.
                if (outputChannels >= 4)
                {
                    const float cueA = headphoneCueA.load() ? deckA
                        * static_cast<float>(volumeA.getValue())
                        * static_cast<float>(channelFaderA.getValue()) : 0.0f;
                    const float cueB = headphoneCueB.load() ? deckB
                        * static_cast<float>(volumeB.getValue())
                        * static_cast<float>(channelFaderB.getValue()) : 0.0f;
                    info.buffer->setSample(channel + 2, info.startSample + sample,
                                           (cueA + cueB) * 0.8f);
                }
                peakA = juce::jmax(peakA, std::abs(sampleA));
                peakB = juce::jmax(peakB, std::abs(sampleB));
            }

            if (jogFadingOutA && jogFadeRemainingA > 0)
            {
                jogGainA = juce::jmax(0.0f, jogGainA - fadeStep);
                if (--jogFadeRemainingA <= 0 || jogGainA <= 0.0001f)
                {
                    jogGainA = 0.0f;
                    jogFadingOutA = false;
                    jogSeekReadyA.store(true);
                }
            }
            else if (jogFadingInA && jogFadeRemainingA > 0)
            {
                jogGainA = juce::jmin(1.0f, jogGainA + fadeStep);
                if (--jogFadeRemainingA <= 0 || jogGainA >= 0.9999f)
                {
                    jogGainA = 1.0f;
                    jogFadingInA = false;
                }
            }

            if (jogFadingOutB && jogFadeRemainingB > 0)
            {
                jogGainB = juce::jmax(0.0f, jogGainB - fadeStep);
                if (--jogFadeRemainingB <= 0 || jogGainB <= 0.0001f)
                {
                    jogGainB = 0.0f;
                    jogFadingOutB = false;
                    jogSeekReadyB.store(true);
                }
            }
            else if (jogFadingInB && jogFadeRemainingB > 0)
            {
                jogGainB = juce::jmin(1.0f, jogGainB + fadeStep);
                if (--jogFadeRemainingB <= 0 || jogGainB >= 0.9999f)
                {
                    jogGainB = 1.0f;
                    jogFadingInB = false;
                }
            }
        }
        meterLevelA.store(peakA);
        meterLevelB.store(peakB);
    }

    void releaseResources() override
    {
        pitchSourceA.releaseResources();
        pitchSourceB.releaseResources();
    }

    void paint(juce::Graphics& g) override
    {
        g.fillAll(juce::Colour(18, 20, 27));
        g.setColour(juce::Colour(35, 39, 49));
        g.fillRoundedRectangle(getLocalBounds().toFloat().reduced(15), 15.0f);
    }

    void handleIncomingMidiMessage(juce::MidiInput* input, const juce::MidiMessage& message) override
    {
        midiMessageCount.fetch_add(1);
        const int rawStatus = message.getRawDataSize() > 0 ? message.getRawData()[0] : 0;
        const int rawData1 = message.getRawDataSize() > 1 ? message.getRawData()[1] : 0;
        const int rawData2 = message.getRawDataSize() > 2 ? message.getRawData()[2] : 0;
        midiLastStatus.store(rawStatus);
        midiLastData1.store(rawData1);
        midiLastData2.store(rawData2);

        const bool notePress=message.isNoteOn() && message.getVelocity()>0;
        const bool cc=message.isController();
        if (midiLearnArmed.load() || pendingMidiLearnCapture.load())
        {
            const juce::ScopedLock lock(midiMappingLock);
            if (midiLearnArmed.load() && (notePress || cc) && (!midiContinuous(midiLearnAction) || cc))
            {
                pendingMidiLearnStatus.store(rawStatus);
                pendingMidiLearnData1.store(rawData1);
                pendingMidiLearnIsController.store(cc);
                pendingMidiLearnCapture.store(true);
                midiLearnArmed.store(false);
            }
            return;
        }
        // Factory mode/pad routing for the RB. MIDI Learn above remains available.
        // Handle these on the message thread and follow the software mode even
        // when it was selected with the mouse instead of the physical button.
        if (rbMidiInput.load() && message.isNoteOnOrOff())
        {
            const int ch = message.getChannel();
            const int note = message.getNoteNumber();
            const int modeNotes[] = {27, 30, 32, 34};
            if (ch == 1 || ch == 2)
            {
                for (int mode = 0; mode < 4; ++mode)
                {
                    if (note != modeNotes[mode]) continue;
                    if (notePress)
                    {
                        juce::Component::SafePointer<DJStudioRB> safe(this);
                        juce::MessageManager::callAsync([safe,ch,mode] {
                            if (safe != nullptr)
                            {
                                auto* modes = ch == 1 ? safe->padModesA : safe->padModesB;
                                if (modes[mode].onClick) modes[mode].onClick();
                                safe->refreshRbPadLeds();
                            }
                        });
                    }
                    return;
                }
            }
            if ((ch == 8 || ch == 9) && note >= 0 && note < 64)
            {
                if (notePress)
                {
                    juce::Component::SafePointer<DJStudioRB> safe(this);
                    juce::MessageManager::callAsync([safe,ch,note] {
                        if (safe == nullptr) return;
                        const int deck = ch - 8, pad = note & 7;
                        const int mode = deck == 0 ? safe->activePadModeA : safe->activePadModeB;
                        if ((note & 8) != 0 && mode == 0)
                            safe->triggerHotCue(deck, pad, true);
                        else if ((note & 8) == 0)
                            safe->dispatchMappedMidiAction("PAD " + juce::String(pad + 1)
                                + (deck == 0 ? " A" : " B"), 127);
                        safe->refreshRbPadLeds();
                    });
                }
                return;
            }
        }
        // Pioneer DDJ-RB MIDI protocol: Note 54 = platter touch;
        // CC34 = platter rotation; CC33 = outer jog rim (pitch bend).
        // MIDI channels 1/2 identify Deck A/B.
        const int channel = message.getChannel();
        const int deck = channel == 2 ? 1 : 0;
        if ((channel == 1 || channel == 2) && message.isNoteOnOrOff()
            && message.getNoteNumber() == 54)
        {
            (deck == 0 ? midiScratchTouchA : midiScratchTouchB).store(message.isNoteOn());
            return;
        }
        if ((channel == 1 || channel == 2) && cc)
        {
            if (rawData1 == 34)
            {
                if (rawData2 != 0 && rawData2 != 64)
                    (deck == 0 ? midiScratchDeltaA : midiScratchDeltaB).fetch_add(rawData2 - 64);
                return;
            }
            if (rawData1 == 33)
            {
                if (rawData2 != 0 && rawData2 != 64)
                    (deck == 0 ? midiJogDeltaA : midiJogDeltaB).fetch_add(rawData2 - 64);
                return;
            }
        }
        // DDJ-RB factory EQ assignments: MSB 7/11/15 on deck channels 1/2.
        // Ignore corresponding LSB messages so they cannot trigger a stale mapping.
        // Dedicated DDJ-RB deck EQ routing must not depend on the CoreMIDI
        // endpoint name (which can differ from the controller model name).
        if (cc && (channel == 1 || channel == 2))
        {
            if (rawData1 == 39 || rawData1 == 43 || rawData1 == 47) return;
            if (rawData1 == 7 || rawData1 == 11 || rawData1 == 15)
            {
                const juce::String action = juce::String(rawData1 == 7 ? "HIGH" : rawData1 == 11 ? "MID" : "LOW")
                    + (deck == 0 ? " A" : " B");
                juce::Component::SafePointer<DJStudioRB> safe(this);
                juce::MessageManager::callAsync([safe,action,rawData2] {
                    if (safe != nullptr) safe->dispatchMappedMidiAction(action,rawData2);
                });
                return;
            }
        }
        juce::String mappedAction;
        {
            const juce::ScopedLock lock(midiMappingLock);
            for(const auto& b:midiBindings)
                if(b.status!=0 && b.status==rawStatus && b.data1==rawData1
                    && ((cc && b.isController) || (notePress && !b.isController))) {
                    mappedAction=b.action; break;
                }
        }
        // Prevent stale EQ bindings on unrelated CCs from moving a second
        // band. The six hardware EQ knobs were already handled above.
        if (cc && (mappedAction.startsWith("LOW ") || mappedAction.startsWith("MID ")
                   || mappedAction.startsWith("HIGH "))) return;
        if(mappedAction.isNotEmpty())
        {
            if(cc && mappedAction.startsWith("JOG BEND "))
            {
                const int delta = rawData2 - 64;
                if(delta != 0 && rawData2 > 0)
                    (mappedAction.endsWith(" B") ? midiJogDeltaB : midiJogDeltaA).fetch_add(delta);
                return;
            }
            if(!cc || midiContinuous(mappedAction) || rawData2==127)
            {
                juce::Component::SafePointer<DJStudioRB> safe(this);
                juce::MessageManager::callAsync([safe,mappedAction,rawData2] {
                    if(safe!=nullptr) safe->dispatchMappedMidiAction(mappedAction,rawData2);
                });
            }
            return;
        }

        // Pioneer DDJ-RB: Deck A PLAY sends Note 11 on channel 1.
        // Queue the action for the message thread; never touch UI/audio
        // transport controls directly from the MIDI callback thread.
        if (message.isNoteOn() && message.getNoteNumber() == 11)
        {
            if (message.getChannel() == 1)
                midiPlayARequest.store(true);
            else if (message.getChannel() == 2)
                midiPlayBRequest.store(true);
        }

        // Pioneer DDJ-RB CUE buttons: Note 12, channel 1 = Deck A,
        // channel 2 = Deck B. Dispatch immediately to the message thread:
        // do not wait for the 60 Hz UI timer to poll a MIDI request flag.
        if (message.getNoteNumber() == 12)
        {
            const int deck = message.getChannel() == 1 ? 0
                           : (message.getChannel() == 2 ? 1 : -1);
            if (deck >= 0 && message.isNoteOn())
            {
                juce::Component::SafePointer<DJStudioRB> safe(this);
                juce::MessageManager::callAsync([safe, deck]
                {
                    if (safe != nullptr) safe->cueButtonPressed(deck, false);
                });
            }
            else if (deck >= 0 && (message.isNoteOff()
                     || (message.isNoteOn() && message.getVelocity() <= 0)))
            {
                juce::Component::SafePointer<DJStudioRB> safe(this);
                juce::MessageManager::callAsync([safe, deck]
                {
                    if (safe != nullptr) safe->cueButtonReleased(deck);
                });
            }
        }

        // Pioneer DDJ-RB jog wheels send relative encoder ticks:
        // Deck A status 176, Deck B status 177; 65 = forward, 63 = backward.
        // Deck A reverse was observed on CC 36; other jog ticks use CC 34.
        if (message.isController() && message.getRawDataSize() >= 3)
        {
            const int statusByte = message.getRawData()[0];
            const int controller = message.getControllerNumber();
            const int value = message.getControllerValue();
            const bool deckA = (statusByte == 176);
            const bool deckB = (statusByte == 177);
            if ((deckA || deckB) && (controller == 34 || controller == 36))
            {
                if (value > 0 && value != 64)
                    (deckA ? midiJogDeltaA : midiJogDeltaB).fetch_add(value - 64);
            }
        }

        // Pioneer DDJ-RB: FILTER B knob sends CC 56 on MIDI channel 7
        // (status 182). Re-purpose it as the Deck B volume slider control.
        if (message.isController() && message.getRawDataSize() >= 3
            && message.getRawData()[0] == 182
            && message.getControllerNumber() == 56)
        {
            midiDeckBLevel.store(static_cast<float>(message.getControllerValue()) / 127.0f);
            midiDeckBLevelRequest.store(true);
        }
    }

    juce::File midiMappingFile() const
    {
        auto folder = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
                          .getChildFile("DJStudioRB");
        folder.createDirectory();
        return folder.getChildFile("midi-mapping.txt");
    }

    void saveMidiBindings()
    {
        juce::String content;
        const juce::ScopedLock lock(midiMappingLock);
        for (const auto& binding : midiBindings)
            content += binding.action + "|" + juce::String(binding.status) + "|"
                + juce::String(binding.data1) + "|" + (binding.isController ? "CC" : "NOTE") + "\n";
        midiMappingFile().replaceWithText(content);
    }

    void loadMidiBindings()
    {
        const auto file = midiMappingFile();
        if (!file.existsAsFile()) return;
        juce::StringArray rows;
        rows.addLines(file.loadFileAsString());
        const juce::ScopedLock lock(midiMappingLock);
        midiBindings.clear();
        for (const auto& row : rows)
        {
            juce::StringArray fields;
            fields.addTokens(row, "|", "");
            if (fields.size() != 4) continue;
            MidiBinding binding;
            binding.action = fields[0];
            binding.status = fields[1].getIntValue();
            binding.data1 = fields[2].getIntValue();
            binding.isController = fields[3] == "CC";
            midiBindings.add(binding);
        }
    }

    void dispatchMappedMidiAction(const juce::String& action, int value)
    {
        const bool b=action.endsWith(" B");
        const int deck=b?1:0;
        auto* pads=b?hotCuePadsB:hotCuePadsA;
        auto* modes=b?padModesB:padModesA;
        auto press=[](juce::Button& button) {
            if(!button.isEnabled()) return;
            if(button.getClickingTogglesState()) button.setToggleState(!button.getToggleState(),juce::dontSendNotification);
            if(button.onClick) button.onClick();
        };
        if(action.startsWith("PLAY ")) toggleDeckPlayback(deck);
        else if(action.startsWith("CUE ")) cueButtonPressed(deck,false);
        else if(action.startsWith("KEY LOCK ")) press(b?keyLockB:keyLockA);
        else if(action.startsWith("HEADPHONE CUE ")) press(b?headphoneCueBButton:headphoneCueAButton);
        else if(action.startsWith("LOOP IN ")) press(b?loopInButtonB:loopInButtonA);
        else if(action.startsWith("LOOP OUT ")) press(b?loopOutButtonB:loopOutButtonA);
        else if(action.startsWith("RELOOP ")) press(b?reloopButtonB:reloopButtonA);
        else if(action.startsWith("HOT CUE MODE ")) press(modes[0]);
        else if(action.startsWith("PAD FX1 MODE ")) press(modes[1]);
        else if(action.startsWith("STEMS MODE ")) press(modes[2]);
        else if(action.startsWith("PAD ")) { int i=action.substring(4).getIntValue()-1; if(i>=0 && i<8) press(pads[i]); }
        else if(action.startsWith("AUTO ") || action.startsWith("FLANGER ") || action.startsWith("ECHO "))
        {
            if((b?activePadModeB:activePadModeA)!=1) press(modes[1]);
            int i=action.startsWith("AUTO +")?1:action.startsWith("AUTO -")?2:action.startsWith("AUTO LOOP")?3:action.startsWith("FLANGER")?6:7;
            press(pads[i]);
        }
        else if(midiContinuous(action))
        {
            juce::Slider* slider=nullptr;
            if(action=="MASTER") slider=&masterFader;
            else if(action=="CROSSFADER") slider=&crossfader;
            else if(action.startsWith("VOLUME ")) slider=b?&volumeB:&volumeA;
            else if(action.startsWith("GAIN ")) slider=b?&channelFaderB:&channelFaderA;
            else if(action.startsWith("LOW ")) slider=b?&eqLowB:&eqLowA;
            else if(action.startsWith("MID ")) slider=b?&eqMidB:&eqMidA;
            else if(action.startsWith("HIGH ")) slider=b?&eqHighB:&eqHighA;
            else if(action.startsWith("FILTER ")) slider=b?&filterB:&filterA;
            else if(action.startsWith("PITCH ")) slider=b?&pitchB:&pitchA;
            // DDJ-RB TEMPO: top sends minimum, bottom sends maximum.
            // Internal pitch is inverted (displayed tempo = -slider value).
            const int mappedValue = action.startsWith("PITCH ") ? 127 - value : value;
            if(slider) slider->setValue(slider->getMinimum()+(slider->getMaximum()-slider->getMinimum())*mappedValue/127.0,juce::sendNotificationSync);
        }
    }

    // DDJ-RB official MIDI implementation: mode switches on deck channels
    // 1/2, performance pads on channels 8/9. LED data is binary (0/127).
    static bool isRbMidiName(const juce::String& name)
    {
        return name.toLowerCase().retainCharacters("abcdefghijklmnopqrstuvwxyz0123456789").contains("ddjrb");
    }

    void rbLed(int channel, int note, bool on)
    {
        if (rbMidiOutput)
            rbMidiOutput->sendMessageNow(juce::MidiMessage::noteOn(channel, note,
                static_cast<juce::uint8>(on ? 127 : 0)));
    }

    void clearRbPadBank(int deck, int mode)
    {
        for (int pad = 0; pad < 8; ++pad)
            rbLed(8 + deck, mode * 16 + pad, false);
    }

    void closeRbLedOutput()
    {
        if (rbMidiOutput)
        {
            const int modeNotes[] = {27, 30, 32, 34};
            for (int deck = 0; deck < 2; ++deck)
            {
                for (int mode = 0; mode < 4; ++mode)
                {
                    clearRbPadBank(deck, mode);
                    rbLed(1 + deck, modeNotes[mode], false);
                }
            }
            rbMidiOutput.reset();
        }
        for (int deck = 0; deck < 2; ++deck)
            rbLedMode[deck] = rbLedMask[deck] = -1;
    }

    void refreshRbPadLeds()
    {
        if (!rbMidiOutput) return;
        const int modeNotes[] = {27, 30, 32, 34};
        for (int deck = 0; deck < 2; ++deck)
        {
            const int mode = deck == 0 ? activePadModeA : activePadModeB;
            int mask = 0;
            if (mode == 0)
            {
                const auto* cues = deck == 0 ? hotCuePositionsA : hotCuePositionsB;
                for (int pad = 0; pad < 8; ++pad)
                    if (cues[pad] >= 0.0) mask |= 1 << pad;
            }
            else if (mode == 1)
            {
                // Loop size and Echo are available; AUTO LOOP and FLANGER
                // indicate their actual latched state, not just availability.
                mask = (1 << 1) | (1 << 2) | (1 << 7);
                if (deck == 0 ? loopEnabledA : loopEnabledB) mask |= 1 << 3;
                if ((deck == 0 ? flangerEnabledA : flangerEnabledB).load()) mask |= 1 << 6;
            }
            else if (mode == 2)
            {
                for (int pad = 0; pad < 2; ++pad)
                    if ((deck == 0 ? stemEnabledA[pad] : stemEnabledB[pad]).load()) mask |= 1 << pad;
            }
            // SAMPLER has no playable pads yet.
            if (rbLedMode[deck] != mode)
            {
                // Clear inactive banks before lighting the selected bank.
                for (int k = 0; k < 4; ++k)
                {
                    if (k != mode) clearRbPadBank(deck, k);
                    rbLed(1 + deck, modeNotes[k], false);
                }
                rbLed(1 + deck, modeNotes[mode], true);
                rbLedMode[deck] = mode;
                rbLedMask[deck] = -1;
            }
            if (rbLedMask[deck] == mask) continue;
            for (int pad = 0; pad < 8; ++pad)
                if (rbLedMask[deck] < 0 || ((rbLedMask[deck] ^ mask) & (1 << pad)) != 0)
                    rbLed(8 + deck, mode * 16 + pad, (mask & (1 << pad)) != 0);
            rbLedMask[deck] = mask;
        }
    }

    void refreshMidiDevices()
    {
        midiInput.reset();
        closeRbLedOutput();
        rbMidiInput.store(false);
        midiDeviceBox.clear(juce::dontSendNotification);
        const auto devices = juce::MidiInput::getAvailableDevices();
        for (int i = 0; i < devices.size(); ++i)
            midiDeviceBox.addItem(devices[i].name, i + 1);
        if (devices.isEmpty())
        {
            midiLabel.setText("No se detectan dispositivos MIDI", juce::dontSendNotification);
            return;
        }
        midiDeviceBox.setSelectedId(1, juce::dontSendNotification);
        midiLabel.setText("Controladores MIDI detectados: " + juce::String(devices.size()),
                          juce::dontSendNotification);
        // setSelectedId(..., dontSendNotification) does not invoke onChange.
        // Connect explicitly so the detected controller is actually opened.
        connectMidiInput();
    }

    void connectMidiInput()
    {
        midiInput.reset();
        closeRbLedOutput();
        rbMidiInput.store(false);
        const auto devices = juce::MidiInput::getAvailableDevices();
        const int index = midiDeviceBox.getSelectedId() - 1;
        if (index < 0 || index >= devices.size())
            return;
        midiInput = juce::MidiInput::openDevice(devices[index].identifier, this);
        if (midiInput != nullptr)
        {
            rbMidiInput.store(isRbMidiName(devices[index].name));
            if (rbMidiInput.load())
            {
                const auto outputs = juce::MidiOutput::getAvailableDevices();
                int match = -1, count = 0;
                for (int i = 0; i < outputs.size(); ++i)
                {
                    if (!isRbMidiName(outputs[i].name)) continue;
                    if (outputs[i].identifier == devices[index].identifier
                        || outputs[i].name == devices[index].name)
                    { match = i; count = 1; break; }
                    match = i; ++count;
                }
                if (count == 1)
                    rbMidiOutput = juce::MidiOutput::openDevice(outputs[match].identifier);
                refreshRbPadLeds();
            }
            midiInput->start();
            midiLabel.setText("MIDI conectado: " + devices[index].name
                + (rbMidiOutput ? " | LED OK" : ""), juce::dontSendNotification);
            status.setText(rbMidiInput.load() && !rbMidiOutput
                ? "DDJ-RB conectado: no se encontró una salida MIDI LED única. Revisa BUSCAR MIDI."
                : "Mueve un control físico para comprobar la señal MIDI.", juce::dontSendNotification);
        }
        else
            midiLabel.setText("No se pudo abrir el dispositivo MIDI.", juce::dontSendNotification);
    }

    void resized() override
    {
        const int w = getWidth();
        const int h = getHeight();
        const int margin = 18;
        const int gap = 14;
        const int mixerW = juce::jlimit(286, 320, w / 4);
        const int deckW = juce::jmax(360, (w - 2 * margin - mixerW - 2 * gap) / 2);
        const int deckY = 260;
        const int deckH = juce::jmax(500, h - deckY - 18);
        const int mixerX = margin + deckW + gap;
        const int deckBX = mixerX + mixerW + gap;
        const int deckInner = deckW - 44;
        const int centerX_A = margin + (deckW - 150) / 2;
        const int centerX_B = deckBX + (deckW - 150) / 2;
        // Move each platter away from its transport buttons to give the BPM
        // readout a clean, prominent centre position.
        const int jogOffset = 22;
        const int jogX_A = centerX_A + jogOffset;
        const int jogX_B = centerX_B + jogOffset;
        // Performance controls are anchored to the bottom of each deck so they
        // remain visible and centered when the macOS window is resized.

        title.setBounds(0, 18, w, 55);
        libraryButton.setBounds(w - margin - 140, 28, 140, 34);
        audioSettingsButton.setBounds(w - margin - 220, 28, 70, 34);
        midiLabel.setBounds(margin + 10, 62, 120, 22);
        midiDeviceBox.setBounds(margin + 132, 62, 230, 24);
        refreshMidiButton.setBounds(margin + 370, 62, 110, 24);
        libraryPanel.setBounds(getLocalBounds());

        // Equal-width decks, mirrored around the centered mixer.
        deckA.setBounds(margin, deckY, deckW, deckH);
        deckB.setBounds(deckBX, deckY, deckW, deckH);

        // Serato-inspired performance waveform stack: compact dual overview,
        // followed by the detailed Deck A and Deck B scrolling waveforms.
        waveformZoom.setBounds(w-margin-125,76,125,20);
        waveformOverview.setBounds(margin, 101, w - 2 * margin, 34);
        waveformA.setBounds(margin, 139, w - 2 * margin, 56);
        waveformB.setBounds(margin, 199, w - 2 * margin, 56);

        // Track title, elapsed/total time and seek bar sit above the deck controls.
        const int bottom = h - 18;
        const int padHeight = 27;
        const int padGap = 5;
        const int padsY = bottom - (2 * padHeight + padGap);
        const int modesY = padsY - 32;
        const int loopY = modesY - 34;
        const int jogY = loopY - 154;
        const int transportY = jogY - 70;
        const int innerLeftA = margin + 22;
        const int innerLeftB = deckBX + 22;
        const int innerWidth = deckW - 44;
        const int padColumnWidth = (innerWidth - 18) / 4;
        const int transportWidth = 120;
        const int transportGap = 14;
        const int transportStartA = margin + (deckW - (2 * transportWidth + transportGap)) / 2;
        const int transportStartB = deckBX + (deckW - (2 * transportWidth + transportGap)) / 2;
        const int pitchX_A = margin + deckW - 62;
        const int pitchX_B = deckBX + deckW - 62;

        trackA.setBounds(margin + 20, deckY + 48, deckW - 164, 28);
        timeA.setBounds(margin + 20, deckY + 78, deckW - 40, 20);
        seekA.setVisible(false); // seek is now controlled by the platter's outer progress ring.
        seekA.setBounds(margin + 20, deckY + 102, deckW - 40, 22);
        cueA.setVisible(true);
        cueA.setBounds(centerX_A - 98, jogY + 28, 88, 36);
        playA.setBounds(centerX_A - 98, jogY + 72, 88, 36);
        jogWheelA.setBounds(jogX_A, jogY, 150, 150);
        pitchLabelA.setBounds(pitchX_A - 7, jogY - 42, 54, 18);
        pitchA.setBounds(pitchX_A, jogY, 36, 126);
        pitchValueA.setBounds(pitchX_A - 9, jogY + 127, 54, 18);
        pitchRangeA.setBounds(margin + deckW - 130, deckY + 50, 108, 22);
        keyLockA.setBounds(margin + deckW - 130, deckY + 23, 108, 24);
        // Put the BPM readout beside the A platter for quick visual reference.
        bpmLabelA.setJustificationType(juce::Justification::centred);
        bpmLabelA.setColour(juce::Label::textColourId, juce::Colour(125, 255, 232));
        bpmLabelA.setFont(juce::Font(13.5f, juce::Font::bold));
        bpmLabelA.setBounds(jogX_A, jogY + 65, 150, 20);
        bpmLabelA.toFront(false);
        const int loopWidthA = 252;
        const int loopStartA = margin + (deckW - loopWidthA) / 2;
        loopInButtonA.setBounds(loopStartA, loopY, 76, 28);
        loopOutButtonA.setBounds(loopStartA + 82, loopY, 76, 28);
        reloopButtonA.setBounds(loopStartA + 164, loopY, 88, 28);
        for (int i = 0; i < 4; ++i)
            padModesA[i].setBounds(innerLeftA + i * (innerWidth / 4), modesY, padColumnWidth, 25);
        for (int i = 0; i < 8; ++i)
            hotCuePadsA[i].setBounds(innerLeftA + (i % 4) * (innerWidth / 4),
                                     padsY + (i / 4) * (padHeight + padGap), padColumnWidth, padHeight);

        trackB.setBounds(deckBX + 20, deckY + 48, deckW - 164, 28);
        timeB.setBounds(deckBX + 20, deckY + 78, deckW - 40, 20);
        seekB.setVisible(false); // seek is now controlled by the platter's outer progress ring.
        seekB.setBounds(deckBX + 20, deckY + 102, deckW - 40, 22);
        cueB.setVisible(true);
        cueB.setBounds(centerX_B - 98, jogY + 28, 88, 36);
        playB.setBounds(centerX_B - 98, jogY + 72, 88, 36);
        jogWheelB.setBounds(jogX_B, jogY, 150, 150);
        pitchLabelB.setBounds(pitchX_B - 7, jogY - 42, 54, 18);
        pitchB.setBounds(pitchX_B, jogY, 36, 126);
        pitchValueB.setBounds(pitchX_B - 9, jogY + 127, 54, 18);
        pitchRangeB.setBounds(deckBX + deckW - 130, deckY + 50, 108, 22);
        keyLockB.setBounds(deckBX + deckW - 130, deckY + 23, 108, 24);
        // Put the BPM readout beside the B platter for quick visual reference.
        bpmLabelB.setJustificationType(juce::Justification::centred);
        bpmLabelB.setColour(juce::Label::textColourId, juce::Colour(125, 255, 232));
        bpmLabelB.setFont(juce::Font(13.5f, juce::Font::bold));
        bpmLabelB.setBounds(jogX_B, jogY + 65, 150, 20);
        bpmLabelB.toFront(false);
        const int loopStartB = deckBX + (deckW - loopWidthA) / 2;
        loopInButtonB.setBounds(loopStartB, loopY, 76, 28);
        loopOutButtonB.setBounds(loopStartB + 82, loopY, 76, 28);
        reloopButtonB.setBounds(loopStartB + 164, loopY, 88, 28);
        for (int i = 0; i < 4; ++i)
            padModesB[i].setBounds(innerLeftB + i * (innerWidth / 4), modesY, padColumnWidth, 25);
        for (int i = 0; i < 8; ++i)
            hotCuePadsB[i].setBounds(innerLeftB + (i % 4) * (innerWidth / 4),
                                     padsY + (i / 4) * (padHeight + padGap), padColumnWidth, padHeight);

        // Loading remains available from BIBLIOTECA; STOP is intentionally removed.
        loadA.setVisible(false);
        loadB.setVisible(false);
        stopA.setVisible(false);
        stopB.setVisible(false);
        volumeLabelA.setVisible(false);
        volumeLabelB.setVisible(false);
        volumeA.setVisible(false);
        volumeB.setVisible(false);

        // Fit the entire mixer in the visible window area, leaving room for the macOS Dock.
        const auto my = [](int y) { return 222 + juce::roundToInt((y - 222) * 0.80f); };
        const auto mh = [](int value) { return juce::roundToInt(value * 0.80f); };
        mixerPanel.setBounds(mixerX, my(222), mixerW, my(694) - my(222));

        const int colW = 90;
        const int colAX = mixerX + 12;
        const int colBX = mixerX + mixerW - 12 - colW;

        channelLabelA.setBounds(colAX, 222, colW, 18);
        channelLabelB.setBounds(colBX, 222, colW, 18);
        channelLabelGainA.setBounds(colAX, 241, colW, 18);
        channelFaderA.setBounds(colAX + 5, 258, colW - 10, 58);
        channelLabelGainB.setBounds(colBX, 241, colW, 18);
        channelFaderB.setBounds(colBX + 5, 258, colW - 10, 58);

        eqLabelLowA.setBounds(colAX, 464, colW, 18);
        eqLowA.setBounds(colAX + 5, 480, colW - 10, 58);
        eqLabelMidA.setBounds(colAX, 390, colW, 18);
        eqMidA.setBounds(colAX + 5, 406, colW - 10, 58);
        eqLabelHighA.setBounds(colAX, 316, colW, 18);
        eqHighA.setBounds(colAX + 5, 332, colW - 10, 58);

        eqLabelLowB.setBounds(colBX, 464, colW, 18);
        eqLowB.setBounds(colBX + 5, 480, colW - 10, 58);
        eqLabelMidB.setBounds(colBX, 390, colW, 18);
        eqMidB.setBounds(colBX + 5, 406, colW - 10, 58);
        eqLabelHighB.setBounds(colBX, 316, colW, 18);
        eqHighB.setBounds(colBX + 5, 332, colW - 10, 58);

        // Keep both VU meters paired and centered between A and B channels.
        const int vuX = mixerX + (mixerW - 42) / 2;
        vuLabelA.setBounds(vuX - 2, my(368), 22, mh(20));
        vuMeterA.setBounds(vuX, my(390), 18, mh(108));
        vuLabelB.setBounds(vuX + 22, my(368), 22, mh(20));
        vuMeterB.setBounds(vuX + 22, my(390), 18, mh(108));
        headphoneCueAButton.setBounds(mixerX + (mixerW - 126) / 2, my(506), 60, mh(26));
        headphoneCueBButton.setBounds(mixerX + (mixerW - 126) / 2 + 66, my(506), 60, mh(26));

        volumeLabelA.setBounds(mixerX + 8, my(540), 70, mh(18));
        volumeA.setBounds(mixerX + 12, my(558), 58, mh(62));
        volumeLabelB.setBounds(mixerX + mixerW - 78, my(540), 70, mh(18));
        volumeB.setBounds(mixerX + mixerW - 70, my(558), 58, mh(62));

        filterLabelA.setBounds(mixerX + 82, my(540), 72, mh(18));
        filterA.setBounds(mixerX + 82, my(558), 72, mh(54));
        filterLabelB.setBounds(mixerX + mixerW - 154, my(540), 72, mh(18));
        filterB.setBounds(mixerX + mixerW - 154, my(558), 72, mh(54));

        masterLabel.setBounds(mixerX + (mixerW - 80) / 2, my(612), 80, mh(18));
        masterFader.setBounds(mixerX + (mixerW - 80) / 2, my(628), 80, mh(28));
        clipLabel.setBounds(mixerX + mixerW - 66, my(628), 55, mh(26));
        // Keep the complete crossfader visible above the macOS Dock, centered
        // on the mixer panel rather than on the full application window.
        const int crossfaderWidth = juce::jmin(220, mixerW - 56);
        const int crossfaderX = mixerX + (mixerW - crossfaderWidth) / 2;
        mixerLabel.setBounds(mixerX + 8, my(658), (mixerW - 16) / 2, mh(18));
        crossCurveButton.setBounds(mixerX + mixerW / 2, my(657), mixerW / 2 - 8, mh(20));
        mixerLabel.setJustificationType(juce::Justification::centred);
        crossfader.setBounds(crossfaderX, my(674), crossfaderWidth, mh(20));
        // Keep the diagnostic in the clear strip above the deck panels.
        // The previous bottom placement overlapped the hot-cue area and could
        // be hidden by the compact layout on macOS High Sierra.
        audioDiagnostic.setBounds(margin, 205, w - 2 * margin, 22);
        audioDiagnostic.toFront(false);
        status.setBounds(margin, 740, w - 2 * margin, 25);
    }
private:
    juce::AudioFormatManager formatManager;
    juce::AudioTransportSource transportA, transportB;
    PitchTempoSource pitchSourceA{ transportA };
    PitchTempoSource pitchSourceB{ transportB };
    std::atomic<double> pitchRatioA{ 1.0 }, pitchRatioB{ 1.0 };
    // Playback uses the already-decoded in-memory audio, avoiding MP3 decoding
    // on the renderer thread while SoundTouch is processing KEY LOCK.
    std::unique_ptr<juce::PositionableAudioSource> memorySourceA, memorySourceB;
    juce::AudioBuffer<float> scratchA, scratchB;
    std::shared_ptr<juce::AudioBuffer<float>> trackAudioA, trackAudioB;
    // Only the current decoded track per deck is retained. Publish scratch pointers
    // under the device callback lock on the message thread.
    std::atomic<juce::AudioBuffer<float>*> scratchAudioA{ nullptr }, scratchAudioB{ nullptr };
    std::atomic<bool> scratchingA{ false }, scratchingB{ false };
    std::atomic<bool> cuePrimingA{ false }, cuePrimingB{ false };
    std::atomic<double> scratchPositionA{ 0.0 }, scratchPositionB{ 0.0 };
    std::atomic<double> scratchSpeedA{ 0.0 }, scratchSpeedB{ 0.0 };
    double outputSampleRate = 44100.0;
    double sourceSampleRateA = 44100.0, sourceSampleRateB = 44100.0;
    static constexpr int jogFadeLength = 48; // about 1 ms at 48 kHz: minimal click protection for near-immediate handoff
    std::atomic<double> jogPendingPositionA{ 0.0 }, jogPendingPositionB{ 0.0 };
    std::atomic<bool> jogSeekRequestedA{ false }, jogSeekRequestedB{ false };
    std::atomic<bool> jogSeekReadyA{ false }, jogSeekReadyB{ false };
    std::atomic<bool> jogResumeRequestA{ false }, jogResumeRequestB{ false };
    std::atomic<bool> jogResumePlaybackA{ false }, jogResumePlaybackB{ false };
    // These values are owned by the audio callback thread.
    float jogGainA = 1.0f, jogGainB = 1.0f;
    int jogFadeRemainingA = 0, jogFadeRemainingB = 0;
    bool jogFadingOutA = false, jogFadingOutB = false;
    bool jogFadingInA = false, jogFadingInB = false;
    std::unique_ptr<juce::FileChooser> chooserA, chooserB;

    juce::Label title, mixerLabel, status, audioDiagnostic, channelLabelA, channelLabelB, masterLabel, vuLabelA, vuLabelB, clipLabel;
    std::atomic<int> clipHoldTicks{ 0 };
    VUMeter vuMeterA, vuMeterB;
    WaveformOverviewDisplay waveformOverview;
    WaveformDisplay waveformA, waveformB;
    juce::ComboBox waveformZoom;
    std::atomic<float> meterLevelA{ 0.0f }, meterLevelB{ 0.0f };
    juce::Label eqLabelLowA, eqLabelMidA, eqLabelHighA, eqLabelLowB, eqLabelMidB, eqLabelHighB;
    juce::Label filterLabelA, filterLabelB, channelLabelGainA, channelLabelGainB;
    juce::GroupComponent mixerPanel;
    juce::Slider channelFaderA, channelFaderB, masterFader, filterA, filterB;
    juce::TextButton libraryButton, audioSettingsButton, refreshMidiButton;
    juce::ComboBox midiDeviceBox;
    juce::Label midiLabel;
    std::unique_ptr<juce::MidiInput> midiInput;
    std::unique_ptr<juce::MidiOutput> rbMidiOutput;
    std::atomic<bool> rbMidiInput{false};
    int rbLedMode[2] = {-1, -1};
    int rbLedMask[2] = {-1, -1};
    std::atomic<int> midiMessageCount{ 0 }, midiLastStatus{ 0 }, midiLastData1{ 0 }, midiLastData2{ 0 };
    juce::CriticalSection midiMappingLock;
    juce::Array<MidiBinding> midiBindings;
    juce::String midiLearnAction;
    int midiLearnRow = -1;
    juce::Component::SafePointer<MidiMappingPanel> midiPanel;
    std::atomic<bool> midiLearnArmed{ false }, pendingMidiLearnCapture{ false };
    std::atomic<int> pendingMidiLearnStatus{ 0 }, pendingMidiLearnData1{ 0 };
    std::atomic<bool> pendingMidiLearnIsController{ false };
    std::atomic<bool> midiPlayARequest{ false };
    std::atomic<bool> midiPlayBRequest{ false };
    double cuePositionA = 0.0, cuePositionB = 0.0;
    bool cueReadyA = false, cueReadyB = false;
    bool pendingPlayA = false, pendingPlayB = false;
    std::atomic<int> midiJogDeltaA{ 0 }, midiJogDeltaB{ 0 };
    std::atomic<int> midiScratchDeltaA{ 0 }, midiScratchDeltaB{ 0 };
    std::atomic<bool> midiScratchTouchA{ false }, midiScratchTouchB{ false };
    bool midiScratchActiveA = false, midiScratchActiveB = false;
    double midiScratchLastA = 0.0, midiScratchLastB = 0.0;
    double jogBendA = 0.0, jogBendB = 0.0;
    double jogBendUntilA = 0.0, jogBendUntilB = 0.0;
    double jogTargetA = 0.0, jogTargetB = 0.0;
    double jogUpdateA = 0.0, jogUpdateB = 0.0;
    double jogTickA = 0.0, jogTickB = 0.0;
    std::atomic<float> midiDeckBLevel{ 1.0f };
    std::atomic<bool> midiDeckBLevelRequest{ false };
    juce::TextButton headphoneCueAButton{ "CUE A" }, headphoneCueBButton{ "CUE B" };
    std::atomic<bool> headphoneCueA{ false }, headphoneCueB{ false };
    MusicLibraryPanel libraryPanel;
    juce::Array<juce::File> batchQueue;
    std::shared_ptr<std::atomic<int>> batchJob;
    juce::File batchCurrentFile;
    int batchTotal = 0, batchFinished = 0;
    std::shared_ptr<std::atomic<int>> batchStage;
    juce::GroupComponent deckA, deckB;
    juce::TextButton loadA{"CARGAR"};
    juce::TextButton playA{"PLAY"};
    juce::TextButton stopA{"STOP"};
    juce::TextButton loadB{"CARGAR"};
    juce::TextButton playB{"PLAY"};
    juce::TextButton stopB{"STOP"};
    juce::Label trackA, trackB;
    juce::Slider crossfader, seekA, seekB, volumeA, volumeB;
    juce::TextButton crossCurveButton;
    std::atomic<float> crossPosition{0.5f}, crossCurveExponent{1.0f};
    int crossCurveMode = 3;
    float crossCustomExponent = 1.0f;
    juce::Slider pitchA, pitchB;
    juce::Label pitchLabelA, pitchLabelB, pitchValueA, pitchValueB, bpmLabelA, bpmLabelB;
    juce::ComboBox pitchRangeA, pitchRangeB;
    juce::ToggleButton keyLockA, keyLockB;
    double detectedBpmA = 0.0, detectedBpmB = 0.0;
    MomentaryCueButton cueA{"CUE"};
    MomentaryCueButton cueB{"CUE"};
    juce::TextButton padModesA[4], padModesB[4];
    juce::TextButton hotCuePadsA[8], hotCuePadsB[8];
    juce::TextButton loopInButtonA{"IN"}, loopOutButtonA{"OUT"}, reloopButtonA{"RELOOP"};
    juce::TextButton loopInButtonB{"IN"}, loopOutButtonB{"OUT"}, reloopButtonB{"RELOOP"};
    int activePadModeA = 0, activePadModeB = 0;
    // Per-deck STEMS toggles; audio routing will consume these once stem buffers are loaded.
    std::atomic<bool> stemsActiveA{false}, stemsActiveB{false};
    std::atomic<bool> stemMuteGateA{false}, stemMuteGateB{false};
    std::atomic<bool> stemEnabledA[2] = { true, true };
    std::atomic<bool> stemEnabledB[2] = { true, true };
    juce::File loadedTrackA, loadedTrackB;
    std::shared_ptr<std::atomic<int>> stemsJobA = std::make_shared<std::atomic<int>>(-2);
    std::shared_ptr<std::atomic<int>> stemsJobB = std::make_shared<std::atomic<int>>(-2);
    double hotCueJumpA = -1.0, hotCueJumpB = -1.0;
    double hotCuePositionsA[8] = { -1.0, -1.0, -1.0, -1.0, -1.0, -1.0, -1.0, -1.0 };
    double hotCuePositionsB[8] = { -1.0, -1.0, -1.0, -1.0, -1.0, -1.0, -1.0, -1.0 };
    double loopInA = 0.0, loopOutA = 0.0, loopInB = 0.0, loopOutB = 0.0;
    bool loopEnabledA = false, loopEnabledB = false;
    // Auto-loop size steps: 2, 4, 8 and 16 beats; each deck keeps its own selection.
    int autoLoopStepA = 0, autoLoopStepB = 0;
    juce::Label timeA, timeB, volumeLabelA, volumeLabelB, eqTitleA, eqTitleB;
    juce::Slider eqLowA, eqMidA, eqHighA, eqLowB, eqMidB, eqHighB;
    VirtualJogWheel jogWheelA, jogWheelB;
    float lowAlpha = 0.03f, midAlpha = 0.3f;
    float lowStateA[2] = { 0.0f, 0.0f }, midStateA[2] = { 0.0f, 0.0f };
    float lowStateB[2] = { 0.0f, 0.0f }, midStateB[2] = { 0.0f, 0.0f };
    float filterStateA[2] = { 0.0f, 0.0f }, filterStateB[2] = { 0.0f, 0.0f };
    // Per-deck Pad FX delay lines; allocated during audio-device preparation.
    juce::AudioBuffer<float> flangerDelayA, flangerDelayB, echoDelayA, echoDelayB;
    int flangerWriteA = 0, flangerWriteB = 0, echoWriteA = 0, echoWriteB = 0;
    double flangerPhaseA = 0.0, flangerPhaseB = 0.0;
    std::atomic<bool> flangerEnabledA{ false }, flangerEnabledB{ false };
    std::atomic<bool> echoTriggerA{ false }, echoTriggerB{ false };
    std::atomic<bool> echoOutFinishedA{ false }, echoOutFinishedB{ false };
    // These active flags are owned exclusively by the audio callback.
    bool echoOutActiveA = false, echoOutActiveB = false;
    std::atomic<float> echoBeatSecondsA{ 0.30f }, echoBeatSecondsB{ 0.30f };

    void renderScratchDeck(juce::AudioBuffer<float>& destination, int deckNumber, int numSamples)
    {
        const bool active = (deckNumber == 0 ? scratchingA.load() : scratchingB.load());
        if (!active)
            return;
        // Never render the original MP3 over an active separated source.
        // STEMS jog gestures retain seek/handoff, but direct audible scratch
        // is temporarily unavailable until a bounded reverse-read renderer exists.
        if (deckNumber == 0 ? stemsActiveA.load() : stemsActiveB.load())
        {
            destination.clear(0, numSamples);
            return;
        }

        // Never acquire/release shared_ptr on the real-time audio callback.
        auto* audio = (deckNumber == 0 ? scratchAudioA.load(std::memory_order_acquire)
                                       : scratchAudioB.load(std::memory_order_acquire));
        if (audio == nullptr || audio->getNumSamples() < 2)
            return;

        const double sampleRate = deckNumber == 0 ? sourceSampleRateA : sourceSampleRateB;
        double positionSeconds = deckNumber == 0 ? scratchPositionA.load() : scratchPositionB.load();
        const double speed = deckNumber == 0 ? scratchSpeedA.load() : scratchSpeedB.load();
        const int sourceChannels = audio->getNumChannels();
        const int destinationChannels = destination.getNumChannels();
        const int totalSamples = audio->getNumSamples();
        const double pitchRatio = deckNumber == 0 ? pitchRatioA.load() : pitchRatioB.load();
        const double increment = speed * pitchRatio * sampleRate / juce::jmax(1.0, outputSampleRate);

        for (int i = 0; i < numSamples; ++i)
        {
            const double samplePosition = juce::jlimit(0.0, static_cast<double>(totalSamples - 2),
                                                       positionSeconds * sampleRate);
            const int index = static_cast<int>(samplePosition);
            const float fraction = static_cast<float>(samplePosition - index);

            for (int channel = 0; channel < destinationChannels; ++channel)
            {
                const int sourceChannel = juce::jmin(channel, sourceChannels - 1);
                const float s0 = audio->getSample(sourceChannel, index);
                const float s1 = audio->getSample(sourceChannel, index + 1);
                destination.setSample(channel, i, s0 + (s1 - s0) * fraction);
            }

            positionSeconds += increment / sampleRate;
            positionSeconds = juce::jlimit(0.0, static_cast<double>(totalSamples - 2) / sampleRate,
                                           positionSeconds);
        }

        if (deckNumber == 0)
            scratchPositionA.store(positionSeconds);
        else
            scratchPositionB.store(positionSeconds);
    }

    void applyThreeBandEQ(juce::AudioBuffer<float>& buffer, int numSamples,
                          float lowGain, float midGain, float highGain,
                          float* lowState, float* midState)
    {
        for (int channel = 0; channel < buffer.getNumChannels(); ++channel)
        {
            float* samples = buffer.getWritePointer(channel);
            float low = lowState[channel];
            float midLowPass = midState[channel];

            for (int i = 0; i < numSamples; ++i)
            {
                const float input = samples[i];
                low += lowAlpha * (input - low);
                midLowPass += midAlpha * (input - midLowPass);
                const float lowBand = low;
                const float midBand = midLowPass - low;
                const float highBand = input - midLowPass;
                samples[i] = lowBand * lowGain + midBand * midGain + highBand * highGain;
            }

            lowState[channel] = low;
            midState[channel] = midLowPass;
        }
    }

    void applyFilter(juce::AudioBuffer<float>& buffer, int numSamples,
                     float amount, float* state)
    {
        if (std::abs(amount) < 0.001f)
            return;

        const float magnitude = std::abs(amount);
        const float cutoff = amount < 0.0f
            ? 18000.0f * std::pow(200.0f / 18000.0f, magnitude)
            : 30.0f * std::pow(5000.0f / 30.0f, magnitude);
        const float alpha = 1.0f - std::exp(-2.0f * juce::MathConstants<float>::pi
                                            * cutoff / static_cast<float>(outputSampleRate));
        for (int channel = 0; channel < buffer.getNumChannels(); ++channel)
        {
            float* samples = buffer.getWritePointer(channel);
            float low = state[channel];
            for (int i = 0; i < numSamples; ++i)
            {
                low += alpha * (samples[i] - low);
                samples[i] = amount < 0.0f ? low : samples[i] - low;
            }
            state[channel] = low;
        }
    }

    void applyPadEffects(juce::AudioBuffer<float>& buffer, int numSamples,
                         bool flangerOn, bool echoTrigger,
                         bool& echoOutActive, std::atomic<bool>& echoOutFinished,
                         juce::AudioBuffer<float>& flangerDelay,
                         juce::AudioBuffer<float>& echoDelay,
                         int& flangerWrite, int& echoWrite,
                         double& flangerPhase, float echoBeatSeconds)
    {
        const int channels = juce::jmin(2, buffer.getNumChannels());
        const int flangerLength = flangerDelay.getNumSamples();
        const int echoLength = echoDelay.getNumSamples();
        if (channels == 0 || flangerLength < 8 || echoLength < 8) return;
        if (echoTrigger && !echoOutActive)
            echoOutActive = true;

        const double phaseStep = 2.0 * juce::MathConstants<double>::pi * 0.22
                               / juce::jmax(1.0, outputSampleRate);
        const int echoSamples = juce::jlimit(1, echoLength - 2,
            static_cast<int>(juce::jmax(0.02f, echoBeatSeconds) * outputSampleRate));
        float echoPeak = 0.0f;
        for (int sample = 0; sample < numSamples; ++sample)
        {
            const float lfo = static_cast<float>(0.5 + 0.5 * std::sin(flangerPhase));
            const int flangeSamples = juce::jlimit(1, flangerLength - 2,
                static_cast<int>((0.0035f + 0.0035f * lfo) * outputSampleRate));
            for (int channel = 0; channel < channels; ++channel)
            {
                const float input = buffer.getSample(channel, sample);
                float stage = input;
                if (flangerOn)
                {
                    const int read = (flangerWrite - flangeSamples + flangerLength) % flangerLength;
                    const float delayed = flangerDelay.getSample(channel, read);
                    flangerDelay.setSample(channel, flangerWrite, input + delayed * 0.22f);
                    stage = input * 0.72f + delayed * 0.28f;
                }
                else flangerDelay.setSample(channel, flangerWrite, 0.0f);

                // Keep a rolling pre-delay buffer while idle. On PAD 8, the dry
                // signal is cut and only the captured audio repeats at half-beat
                // intervals, with feedback fading naturally to silence.
                const int echoRead = (echoWrite - echoSamples + echoLength) % echoLength;
                const float delayed = echoDelay.getSample(channel, echoRead);
                if (echoOutActive)
                {
                    stage = delayed * 0.86f;
                    echoDelay.setSample(channel, echoWrite, delayed * 0.58f);
                    echoPeak = juce::jmax(echoPeak, std::abs(stage));
                }
                else
                {
                    echoDelay.setSample(channel, echoWrite, stage);
                }
                buffer.setSample(channel, sample, stage);
            }
            if (++flangerWrite >= flangerLength) flangerWrite = 0;
            if (++echoWrite >= echoLength) echoWrite = 0;
            flangerPhase += phaseStep;
            if (flangerPhase >= 2.0 * juce::MathConstants<double>::pi)
                flangerPhase -= 2.0 * juce::MathConstants<double>::pi;
        }

        // Stop the deck only after the echo tail has fallen below the noise floor.
        if (echoOutActive && echoPeak < 0.0008f)
        {
            echoOutActive = false;
            echoOutFinished.store(true, std::memory_order_release);
        }
    }

    void setupDeckControls()
    {
        auto setupSeek = [this](juce::Slider& slider)
        {
            slider.setRange(0.0, 1.0, 0.001);
            slider.setValue(0.0);
            slider.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
            slider.setColour(juce::Slider::trackColourId, juce::Colour(35, 210, 205));
            addAndMakeVisible(slider);
        };
        setupSeek(seekA);
        setupSeek(seekB);

        auto setupVolume = [this](juce::Slider& slider)
        {
            slider.setSliderStyle(juce::Slider::LinearVertical);
            slider.setRange(0.0, 1.0, 0.01);
            slider.setValue(1.0);
            slider.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 46, 18);
            slider.setColour(juce::Slider::trackColourId, juce::Colour(35, 210, 205));
            slider.setColour(juce::Slider::thumbColourId, juce::Colours::white);
            slider.setColour(juce::Slider::textBoxTextColourId, juce::Colours::white);
            addAndMakeVisible(slider);
        };
        setupVolume(volumeA);
        setupVolume(volumeB);

        auto setupEq = [this](juce::Slider& slider)
        {
            // Rotary EQ knobs with a compact value readout underneath.
            slider.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
            slider.setRotaryParameters(juce::MathConstants<float>::pi * 1.2f,
                                       juce::MathConstants<float>::pi * 2.8f, true);
            slider.setRange(0.0, 2.0, 0.01);
            slider.setValue(1.0);
            slider.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 42, 18);
            slider.setColour(juce::Slider::rotarySliderFillColourId, juce::Colour(35, 210, 205));
            slider.setColour(juce::Slider::thumbColourId, juce::Colours::white);
            slider.setColour(juce::Slider::textBoxTextColourId, juce::Colours::white);
            addAndMakeVisible(slider);
        };
        for (auto* slider : { &eqLowA, &eqMidA, &eqHighA, &eqLowB, &eqMidB, &eqHighB })
            setupEq(*slider);

        auto setupEqLabel = [this](juce::Label& label, const juce::String& text)
        {
            label.setText(text, juce::dontSendNotification);
            label.setJustificationType(juce::Justification::centred);
            label.setColour(juce::Label::textColourId, juce::Colour(190, 200, 215));
            addAndMakeVisible(label);
        };
        setupEqLabel(eqLabelLowA, "LOW");
        setupEqLabel(eqLabelMidA, "MID");
        setupEqLabel(eqLabelHighA, "HIGH");
        setupEqLabel(eqLabelLowB, "LOW");
        setupEqLabel(eqLabelMidB, "MID");
        setupEqLabel(eqLabelHighB, "HIGH");
        setupEqLabel(filterLabelA, "FILTER A");
        setupEqLabel(filterLabelB, "FILTER B");
        setupEqLabel(channelLabelGainA, "LEVEL A");
        setupEqLabel(channelLabelGainB, "LEVEL B");
        setupEqLabel(channelLabelGainB, "LEVEL B");
        eqTitleA.setVisible(false);
        eqTitleB.setVisible(false);
        // Keep the physical DDJ-RB controls and MIDI dispatch alive, but
        // hide only Deck B volume fader and filter from the UI; retain LEVEL B.
        channelFaderA.setVisible(true);
        channelFaderB.setVisible(true);
        channelLabelGainA.setVisible(true);
        channelLabelGainB.setVisible(true);
        volumeA.setVisible(true);
        volumeB.setVisible(false);
        volumeLabelA.setVisible(true);
        volumeLabelB.setVisible(false);
        filterA.setVisible(true);
        filterB.setVisible(false);
        filterLabelA.setVisible(true);
        filterLabelB.setVisible(false);

        cueA.onPress = [this](bool shift) { cueButtonPressed(0, shift); };
        cueB.onPress = [this](bool shift) { cueButtonPressed(1, shift); };
        cueA.onRelease = [this] { cueButtonReleased(0); };
        cueB.onRelease = [this] { cueButtonReleased(1); };
        jogWheelA.onSeekChange = [this](double p)
        {
            const double length = transportA.getLengthInSeconds();
            if (length > 0.0) transportA.setPosition(p * length);
        };
        jogWheelB.onSeekChange = [this](double p)
        {
            const double length = transportB.getLengthInSeconds();
            if (length > 0.0) transportB.setPosition(p * length);
        };

        for (auto* button : { &headphoneCueAButton, &headphoneCueBButton })
        {
            button->setClickingTogglesState(true);
            button->setColour(juce::TextButton::buttonColourId, juce::Colour(45, 55, 70));
            button->setColour(juce::TextButton::textColourOffId, juce::Colours::white);
            button->setColour(juce::TextButton::textColourOnId, juce::Colour(35, 220, 190));
            addAndMakeVisible(button);
        }
        headphoneCueAButton.onClick = [this]
        {
            headphoneCueA.store(headphoneCueAButton.getToggleState());
            status.setText(headphoneCueA.load()
                ? "Preescucha de DECK A activada en audífonos."
                : "Preescucha de DECK A desactivada.", juce::dontSendNotification);
        };
        headphoneCueBButton.onClick = [this]
        {
            headphoneCueB.store(headphoneCueBButton.getToggleState());
            status.setText(headphoneCueB.load()
                ? "Preescucha de DECK B activada en audífonos."
                : "Preescucha de DECK B desactivada.", juce::dontSendNotification);
        };

        jogWheelA.onScratchStart = [this]
        {
            const double length = transportA.getLengthInSeconds();
            if (length > 0.0)
            {
                jogResumePlaybackA.store(transportA.isPlaying());
                scratchPositionA.store(transportA.getCurrentPosition());
                scratchSpeedA.store(0.0);
                scratchingA.store(true);
            }
        };
        jogWheelA.onScratchMove = [this](double p, double speed)
        {
            const double length = transportA.getLengthInSeconds();
            if (length > 0.0)
            {
                scratchPositionA.store(p * length);
                scratchSpeedA.store(juce::jlimit(-4.0, 4.0, speed * length));
            }
        };
        jogWheelA.onScratchEnd = [this](double p)
        {
            const double length = transportA.getLengthInSeconds();
            // Keep rendering the platter's last scratch position until the audio
            // thread has prepared the handoff. Do not fall back to the stale transport early.
            scratchSpeedA.store(0.0);
            if (length > 0.0)
            {
                jogPendingPositionA.store(p * length);
                jogSeekRequestedA.store(true);
            }
        };

        jogWheelB.onScratchStart = [this]
        {
            const double length = transportB.getLengthInSeconds();
            if (length > 0.0)
            {
                jogResumePlaybackB.store(transportB.isPlaying());
                scratchPositionB.store(transportB.getCurrentPosition());
                scratchSpeedB.store(0.0);
                scratchingB.store(true);
            }
        };
        jogWheelB.onScratchMove = [this](double p, double speed)
        {
            const double length = transportB.getLengthInSeconds();
            if (length > 0.0)
            {
                scratchPositionB.store(p * length);
                scratchSpeedB.store(juce::jlimit(-4.0, 4.0, speed * length));
            }
        };
        jogWheelB.onScratchEnd = [this](double p)
        {
            const double length = transportB.getLengthInSeconds();
            // Keep rendering the platter's last scratch position until the audio
            // thread has prepared the handoff. Do not fall back to the stale transport early.
            scratchSpeedB.store(0.0);
            if (length > 0.0)
            {
                jogPendingPositionB.store(p * length);
                jogSeekRequestedB.store(true);
            }
        };
        addAndMakeVisible(jogWheelA);
        addAndMakeVisible(jogWheelB);

        // Performance section shared by both decks: four pad modes, eight hot cues and loop controls.
        auto setupPerformance = [this](juce::TextButton* modes, juce::TextButton* pads,
                                       juce::TextButton& loopIn, juce::TextButton& loopOut,
                                       juce::TextButton& reloop, int deckNumber)
        {
            const juce::String names[] = { "HOT CUE", "PAD FX1", "STEMS", "SAMPLER" };
            for (int i = 0; i < 4; ++i)
            {
                modes[i].setButtonText(names[i]);
                modes[i].setClickingTogglesState(true);
                modes[i].setColour(juce::TextButton::buttonColourId, juce::Colour(35, 43, 54));
                modes[i].setColour(juce::TextButton::textColourOffId, juce::Colours::white);
                const juce::Colour modeColours[] = {juce::Colour(175,48,78), juce::Colour(45,105,200),
                    juce::Colour(20,135,115), juce::Colour(110,78,160)};
                modes[i].setColour(juce::TextButton::buttonOnColourId, modeColours[i]);
                modes[i].setColour(juce::TextButton::textColourOnId, juce::Colours::white);
                addAndMakeVisible(modes[i]);
                modes[i].onClick = [this, modes, pads, deckNumber, i]
                {
                    for (int j = 0; j < 4; ++j) modes[j].setToggleState(j == i, juce::dontSendNotification);
                    // Clear colours from the previous pad mode before applying its own palette.
                    for (int j=0;j<8;++j)
                    {
                        pads[j].setColour(juce::TextButton::buttonColourId, juce::Colour(30,35,45));
                        pads[j].setColour(juce::TextButton::buttonOnColourId, juce::Colour(235,55,75));
                    }
                    (deckNumber == 0 ? activePadModeA : activePadModeB) = i;
                    if (i != 1)
                    {
                        if (deckNumber == 0)
                        {
                            flangerEnabledA.store(false, std::memory_order_release);
                            echoTriggerA.store(false, std::memory_order_release);
                        }
                        else
                        {
                            flangerEnabledB.store(false, std::memory_order_release);
                            echoTriggerB.store(false, std::memory_order_release);
                        }
                    }
                    if (i == 2)
                    {
                        for (int pad = 0; pad < 8; ++pad)
                        {
                            const juce::String stemNames[] = {
                                "VOCALS", "INST", "", "", "", "", "", ""
                            };
                            pads[pad].setClickingTogglesState(false);
                            pads[pad].setButtonText(stemNames[pad]);
                            pads[pad].setEnabled(pad < 2);
                            pads[pad].setToggleState(pad < 2
                                ? (deckNumber == 0 ? stemEnabledA[pad].load() : stemEnabledB[pad].load())
                                : false, juce::dontSendNotification);
                        }
                        status.setText("DECK " + juce::String(deckNumber == 0 ? "A" : "B")
                            + ": STEMS seleccionado. Los botones silenciarán cada pista cuando los dos WAV estén cargados.",
                            juce::dontSendNotification);
                    }
                    else
                    {
                        for (int pad = 0; pad < 8; ++pad)
                        {
                            // PAD 2/3 select loop size, PAD 4 toggles Auto Loop,
                            // PAD 7/8 remain the latched Flanger and one-shot Echo Out.
                            pads[pad].setClickingTogglesState(i == 1 && (pad == 3 || pad == 6));
                            pads[pad].setToggleState(i == 1 && pad == 3
                                ? (deckNumber == 0 ? loopEnabledA : loopEnabledB) : false,
                                juce::dontSendNotification);
                            pads[pad].setEnabled(i != 1 || (pad >= 1 && pad <= 3) || pad >= 6);
                            pads[pad].setButtonText(i == 1 && pad == 1 ? "AUTO +"
                                : (i == 1 && pad == 2 ? "AUTO -"
                                : (i == 1 && pad == 3 ? "AUTO LOOP"
                                : (i == 1 && pad == 6 ? "FLANGER"
                                : (i == 1 && pad == 7 ? "ECHO" : juce::String(pad + 1))))));
                        }
                        status.setText("DECK " + juce::String(deckNumber == 0 ? "A" : "B")
                            + ": modo " + modes[i].getButtonText() + ".", juce::dontSendNotification);
                        if (i == 0) refreshHotCuePads(deckNumber);
                        if (i == 1)
                        {
                            for (int j : {1,2,3,6,7})
                            {
                                const auto colour = j<=2 ? juce::Colour(45,105,185)
                                    : j==3 ? juce::Colour(20,145,115)
                                    : j==6 ? juce::Colour(125,70,185) : juce::Colour(190,105,35);
                                pads[j].setColour(juce::TextButton::buttonColourId, colour);
                                pads[j].setColour(juce::TextButton::buttonOnColourId, colour.brighter(0.65f));
                            }
                            pads[6].setToggleState((deckNumber==0 ? flangerEnabledA : flangerEnabledB).load(), juce::dontSendNotification);
                        }
                    }
                    refreshRbPadLeds();
                };
            }
            for (int i = 0; i < 8; ++i)
            {
                pads[i].setButtonText(juce::String(i + 1));
                pads[i].setColour(juce::TextButton::buttonColourId, juce::Colour(30, 35, 45));
                pads[i].setColour(juce::TextButton::textColourOffId, juce::Colours::white);
                pads[i].setColour(juce::TextButton::buttonOnColourId, juce::Colour(235, 55, 75));
                addAndMakeVisible(pads[i]);
                pads[i].onClick = [this, pads, deckNumber, i]
                {
                    const int activeMode = (deckNumber == 0 ? activePadModeA : activePadModeB);
                    if (activeMode == 2)
                    {
                        if (i >= 2)
                            return;
                        auto& enabled = (deckNumber == 0 ? stemEnabledA[i] : stemEnabledB[i]);
                        const bool nextState = !enabled.load();
                        enabled.store(nextState);
                        pads[i].setToggleState(nextState, juce::dontSendNotification);
                        const juce::String stemNames[] = { "VOCALS", "INSTRUMENTAL" };
                        const auto& job = (deckNumber == 0 ? stemsJobA : stemsJobB);
                        const bool sourceReady = job != nullptr && job->load() == 0;
                        auto& gate = deckNumber == 0 ? stemMuteGateA : stemMuteGateB;
                        gate.store(!sourceReady && (! (deckNumber == 0 ? stemEnabledA[0] : stemEnabledB[0]).load() || !(deckNumber == 0 ? stemEnabledA[1] : stemEnabledB[1]).load()));
                        // Apply stem gains to future blocks without resetting the pitch engine.
                        if (sourceReady)
                            (deckNumber == 0 ? pitchSourceA : pitchSourceB).wakeRenderer();
                        status.setText("DECK " + juce::String(deckNumber == 0 ? "A" : "B")
                            + " STEM " + stemNames[i] + (nextState ? " activado." : " silenciado.")
                            + (sourceReady ? " Audio STEMS aplicado." : " STEMS no listos: salida silenciada si una pista está desactivada."),
                            juce::dontSendNotification);
                        return;
                    }
                    if (activeMode == 1)
                    {
                        if (i == 1 || i == 2)
                        {
                            // PAD 2 selects a larger size; PAD 3 selects a smaller size.
                            // They do not start playback looping: PAD 4 is the dedicated toggle.
                            static constexpr int beatSteps[] = { 2, 4, 8, 16 };
                            auto& step = (deckNumber == 0 ? autoLoopStepA : autoLoopStepB);
                            const int previousStep = step;
                            step = juce::jlimit(0, 3, step + (i == 1 ? 1 : -1));
                            const int beats = beatSteps[step];
                            auto& enabled = (deckNumber == 0 ? loopEnabledA : loopEnabledB);
                            auto& loopIn = (deckNumber == 0 ? loopInA : loopInB);
                            auto& loopOut = (deckNumber == 0 ? loopOutA : loopOutB);
                            auto& transport = (deckNumber == 0 ? transportA : transportB);
                            const double sourceBpm = (deckNumber == 0 ? detectedBpmA : detectedBpmB);
                            const double pitchPercent = (deckNumber == 0 ? pitchA.getValue() : pitchB.getValue());
                            const double actualBpm = sourceBpm > 0.0
                                ? juce::jlimit(40.0, 300.0, sourceBpm * (1.0 - pitchPercent / 100.0)) : 120.0;
                            const double loopDuration = beats * 60.0 / actualBpm;
                            if (enabled && loopIn + loopDuration > transport.getLengthInSeconds())
                            {
                                step = previousStep;
                                status.setText("No hay suficiente pista para ampliar el AUTO LOOP a "
                                    + juce::String(beats) + " beats.", juce::dontSendNotification);
                                return;
                            }
                            if (enabled) loopOut = loopIn + loopDuration;
                            status.setText("DECK " + juce::String(deckNumber == 0 ? "A" : "B")
                                + ": tamaño seleccionado " + juce::String(beats) + " beats"
                                + (enabled ? " | AUTO LOOP actualizado." : " | Pulsa PAD 4 para activarlo."),
                                juce::dontSendNotification);
                            return;
                        }
                        if (i == 3)
                        {
                            auto& enabled = (deckNumber == 0 ? loopEnabledA : loopEnabledB);
                            auto& loopIn = (deckNumber == 0 ? loopInA : loopInB);
                            auto& loopOut = (deckNumber == 0 ? loopOutA : loopOutB);
                            auto& transport = (deckNumber == 0 ? transportA : transportB);
                            const bool nextState = !enabled;
                            if (!nextState)
                            {
                                enabled = false;
                                pads[i].setToggleState(false, juce::dontSendNotification);
                                status.setText("DECK " + juce::String(deckNumber == 0 ? "A" : "B")
                                    + ": AUTO LOOP desactivado.", juce::dontSendNotification);
                                return;
                            }
                            const double trackLength = transport.getLengthInSeconds();
                            if (trackLength <= 0.0)
                            {
                                pads[i].setToggleState(false, juce::dontSendNotification);
                                status.setText("Carga una pista antes de activar AUTO LOOP.", juce::dontSendNotification);
                                return;
                            }
                            static constexpr int beatSteps[] = { 2, 4, 8, 16 };
                            const int beats = beatSteps[(deckNumber == 0 ? autoLoopStepA : autoLoopStepB)];
                            const double sourceBpm = (deckNumber == 0 ? detectedBpmA : detectedBpmB);
                            const double pitchPercent = (deckNumber == 0 ? pitchA.getValue() : pitchB.getValue());
                            const double actualBpm = sourceBpm > 0.0
                                ? juce::jlimit(40.0, 300.0, sourceBpm * (1.0 - pitchPercent / 100.0)) : 120.0;
                            const double position = transport.getCurrentPosition();
                            const double duration = beats * 60.0 / actualBpm;
                            if (position + duration > trackLength)
                            {
                                pads[i].setToggleState(false, juce::dontSendNotification);
                                status.setText("No hay suficiente pista restante para un AUTO LOOP de "
                                    + juce::String(beats) + " beats.", juce::dontSendNotification);
                                return;
                            }
                            loopIn = position;
                            loopOut = position + duration;
                            enabled = true;
                            pads[i].setToggleState(true, juce::dontSendNotification);
                            status.setText("DECK " + juce::String(deckNumber == 0 ? "A" : "B")
                                + ": AUTO LOOP activado: " + juce::String(beats) + " beats"
                                + (sourceBpm > 0.0 ? " | BPM " + juce::String(actualBpm, 1) : " | BPM no detectado, usando 120")
                                + ".", juce::dontSendNotification);
                            return;
                        }
                        if (i == 6)
                        {
                            const bool enabled = pads[i].getToggleState();
                            (deckNumber == 0 ? flangerEnabledA : flangerEnabledB).store(enabled, std::memory_order_release);
                            status.setText("DECK " + juce::String(deckNumber == 0 ? "A" : "B")
                                + (enabled ? ": FLANGER activado." : ": FLANGER desactivado."),
                                juce::dontSendNotification);
                        }
                        else
                        {
                            // Echo Out is momentary: cut the dry deck, play its
                            // pre-buffered beat-synced repeats, then stop transport.
                            if (deckNumber == 0)
                            {
                                echoOutFinishedA.store(false, std::memory_order_release);
                                echoTriggerA.store(true, std::memory_order_release);
                            }
                            else
                            {
                                echoOutFinishedB.store(false, std::memory_order_release);
                                echoTriggerB.store(true, std::memory_order_release);
                            }
                            pads[i].setToggleState(false, juce::dontSendNotification);
                            status.setText("DECK " + juce::String(deckNumber == 0 ? "A" : "B")
                                + ": ECHO OUT activado; la música terminará con sus repeticiones.",
                                juce::dontSendNotification);
                        }
                        return;
                    }
                    if (activeMode != 0)
                    {
                        status.setText("Selecciona HOT CUE, PAD FX1 o STEMS para usar estos pads.",
                                       juce::dontSendNotification);
                        return;
                    }
                    triggerHotCue(deckNumber, i, juce::ModifierKeys::getCurrentModifiers().isShiftDown());
                };
            }
            for (auto* button : { &loopIn, &loopOut, &reloop })
            {
                button->setColour(juce::TextButton::buttonColourId, juce::Colour(45, 55, 70));
                button->setColour(juce::TextButton::textColourOffId, juce::Colours::white);
                addAndMakeVisible(button);
            }
            loopIn.onClick = [this, deckNumber]
            {
                (deckNumber == 0 ? loopInA : loopInB) =
                    (deckNumber == 0 ? transportA : transportB).getCurrentPosition();
                status.setText("LOOP IN marcado en DECK " + juce::String(deckNumber == 0 ? "A." : "B."),
                               juce::dontSendNotification);
            };
            loopOut.onClick = [this, deckNumber]
            {
                auto& in = (deckNumber == 0 ? loopInA : loopInB);
                auto& out = (deckNumber == 0 ? loopOutA : loopOutB);
                auto& transport = (deckNumber == 0 ? transportA : transportB);
                if (transport.getCurrentPosition() > in + 0.05)
                {
                    out = transport.getCurrentPosition();
                    (deckNumber == 0 ? loopEnabledA : loopEnabledB) = true;
                    status.setText("LOOP activado en DECK " + juce::String(deckNumber == 0 ? "A." : "B."),
                                   juce::dontSendNotification);
                }
                else status.setText("Marca LOOP IN antes de LOOP OUT.", juce::dontSendNotification);
            };
            reloop.onClick = [this, deckNumber]
            {
                auto& enabled = (deckNumber == 0 ? loopEnabledA : loopEnabledB);
                enabled = !enabled;
                status.setText(juce::String(enabled ? "LOOP activado en DECK " : "LOOP desactivado en DECK ")
                    + (deckNumber == 0 ? "A." : "B."), juce::dontSendNotification);
            };
        };
        setupPerformance(padModesA, hotCuePadsA, loopInButtonA, loopOutButtonA, reloopButtonA, 0);
        setupPerformance(padModesB, hotCuePadsB, loopInButtonB, loopOutButtonB, reloopButtonB, 1);
        refreshHotCuePads(0); refreshHotCuePads(1);
        padModesA[0].setToggleState(true, juce::dontSendNotification);
        padModesB[0].setToggleState(true, juce::dontSendNotification);

        for (auto* button : { &cueA, &cueB })
        {
            button->setColour(juce::TextButton::buttonColourId, juce::Colour(45, 55, 70));
            button->setColour(juce::TextButton::textColourOffId, juce::Colours::white);
            addAndMakeVisible(button);
        }

        timeA.setJustificationType(juce::Justification::centredLeft);
        timeB.setJustificationType(juce::Justification::centredLeft);
        volumeLabelA.setText("VOLUME A", juce::dontSendNotification);
        volumeLabelB.setText("VOLUME B", juce::dontSendNotification);
        for (auto* label : { &timeA, &timeB, &volumeLabelA, &volumeLabelB })
        {
            label->setColour(juce::Label::textColourId, juce::Colour(190, 200, 215));
            addAndMakeVisible(label);
        }

        seekA.onValueChange = [this] { seekDeckFromSlider(0); };
        seekB.onValueChange = [this] { seekDeckFromSlider(1); };
    }

    static juce::Colour hotCueColour(int i)
    {
        const juce::Colour colours[] = { juce::Colour(235,65,85), juce::Colour(245,140,40),
            juce::Colour(220,190,35), juce::Colour(35,185,100), juce::Colour(35,190,210),
            juce::Colour(55,125,245), juce::Colour(155,85,230), juce::Colour(225,65,175) };
        return colours[juce::jlimit(0,7,i)];
    }

    void refreshHotCuePads(int deck)
    {
        if ((deck == 0 ? activePadModeA : activePadModeB) != 0) return;
        auto* pads = deck == 0 ? hotCuePadsA : hotCuePadsB;
        auto* positions = deck == 0 ? hotCuePositionsA : hotCuePositionsB;
        for (int i=0;i<8;++i)
        {
            pads[i].setButtonText(juce::String::charToString(static_cast<juce::juce_wchar>('A'+i)));
            pads[i].setColour(juce::TextButton::buttonColourId,
                positions[i]>=0.0 ? hotCueColour(i) : juce::Colour(30,35,45));
        }
    }

    void triggerHotCue(int deck, int i, bool erase)
    {
        auto& transport = deck == 0 ? transportA : transportB;
        auto& pitch = deck == 0 ? pitchSourceA : pitchSourceB;
        auto* positions = deck == 0 ? hotCuePositionsA : hotCuePositionsB;
        auto& priming = deck == 0 ? cuePrimingA : cuePrimingB;
        auto& ready = deck == 0 ? cueReadyA : cueReadyB;
        auto& pending = deck == 0 ? pendingPlayA : pendingPlayB;
        if (transport.getLengthInSeconds() <= 0.0) return;
        if (erase) positions[i] = -1.0;
        else if (positions[i] < 0.0)
        {
            positions[i] = juce::jlimit(0.0, transport.getLengthInSeconds(),
                (priming.load() || ready) ? (deck == 0 ? cuePositionA : cuePositionB) : pitch.getAudiblePosition());
        }
        else
        {
            // Use the existing asynchronous seek and priming path, not a UI-thread seek.
            (deck == 0 ? loopEnabledA : loopEnabledB) = false;
            (deck == 0 ? scratchingA : scratchingB).store(false);
            ready = false;
            pending = true;
            pitch.holdOutputForStart(true);
            priming.store(true);
            (deck == 0 ? hotCueJumpA : hotCueJumpB) = positions[i];
            pitch.requestCueSeek(positions[i]);
        }
        refreshHotCuePads(deck);
    }

    static juce::String formatTime(double seconds)
    {
        const int total = juce::jmax(0, (int) seconds);
        return juce::String(total / 60).paddedLeft('0', 2) + ":" +
               juce::String(total % 60).paddedLeft('0', 2);
    }

    void timerCallback() override
    {
        // Message thread only; changed LEDs are sent once, never from the audio callback.
        refreshRbPadLeds();
        if (cuePrimingA.load(std::memory_order_acquire) && pitchSourceA.isStartPrimed())
        {
            cuePrimingA.store(false, std::memory_order_release);
            hotCueJumpA = -1.0;
            if (pendingPlayA)
            {
                pendingPlayA = false;
                cueReadyA = true;
                startDeck(0);
            }
            else
            {
                cueReadyA = true;
                playA.setButtonText("PLAY");
                status.setText("DECK A: CUE listo. PLAY inicia desde el punto guardado.", juce::dontSendNotification);
            }
        }
        if (cuePrimingB.load(std::memory_order_acquire) && pitchSourceB.isStartPrimed())
        {
            cuePrimingB.store(false, std::memory_order_release);
            hotCueJumpB = -1.0;
            if (pendingPlayB)
            {
                pendingPlayB = false;
                cueReadyB = true;
                startDeck(1);
            }
            else
            {
                cueReadyB = true;
                playB.setButtonText("PLAY");
                status.setText("DECK B: CUE listo. PLAY inicia desde el punto guardado.", juce::dontSendNotification);
            }
        }
        if (echoOutFinishedA.exchange(false, std::memory_order_acq_rel))
        {
            transportA.stop();
            playA.setButtonText("PLAY");
            status.setText("DECK A: Echo Out finalizado.", juce::dontSendNotification);
        }
        if (echoOutFinishedB.exchange(false, std::memory_order_acq_rel))
        {
            transportB.stop();
            playB.setButtonText("PLAY");
            status.setText("DECK B: Echo Out finalizado.", juce::dontSendNotification);
        }
        if (batchJob && batchJob->load() != 1)
        {
            libraryPanel.setAnalysisState(batchCurrentFile, batchJob->load() == 2 && libraryStemReady(batchCurrentFile) ? 4 : -1);
            ++batchFinished;
            libraryPanel.setQueueSummary(batchFinished, batchTotal);
            batchJob.reset();
            batchStage.reset();
            batchCurrentFile = juce::File();
            libraryPanel.updateAnalysisStatus();
        }
        else if (batchJob && batchStage)
            libraryPanel.setAnalysisState(batchCurrentFile, batchStage->load());
        if (!batchJob && !batchQueue.isEmpty() && !transportA.isPlaying() && !transportB.isPlaying()
            && (!stemsJobA || stemsJobA->load() != 1) && (!stemsJobB || stemsJobB->load() != 1))
        {
            libraryPanel.setQueueSummary(batchFinished, batchTotal);
            auto file = batchQueue.removeAndReturn(0);
            if (!libraryStemReady(file) || loadCachedTrackBpm(file) <= 0.0)
            {
                batchJob = std::make_shared<std::atomic<int>>(1);
                auto job = batchJob;
                batchCurrentFile = file;
                batchStage = std::make_shared<std::atomic<int>>(2);
                auto stage = batchStage;
                trackLoader.addJob([this, file, job, stage] {
                    if (loadCachedTrackBpm(file) <= 0.0)
                    {
                        juce::AudioFormatManager formats;
                        formats.registerBasicFormats();
                        std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(file));
                        if (reader && reader->sampleRate > 0 && reader->numChannels > 0)
                        {
                            const int channels = juce::jmin(2, (int)reader->numChannels);
                            soundtouch::BPMDetect detector(channels, (int)reader->sampleRate);
                            juce::AudioBuffer<float> block(channels, 4096);
                            std::vector<soundtouch::SAMPLETYPE> samples(4096 * channels);
                            for (juce::int64 pos = 0; pos < reader->lengthInSamples; pos += 4096)
                            {
                                int count = (int)juce::jmin<juce::int64>(4096, reader->lengthInSamples - pos);
                                if (!reader->read(&block, 0, count, pos, true, true)) break;
                                for (int i = 0; i < count; ++i)
                                    for (int ch = 0; ch < channels; ++ch)
                                        samples[i * channels + ch] = block.getSample(ch, i);
                                detector.inputSamples(samples.data(), count);
                            }
                            saveCachedTrackBpm(file, detector.getBpm());
                        }
                    }
                    if (libraryStemReady(file)) job->store(2);
                    else { stage->store(3); startStemsSeparationInBackground(file, job); }
                });
            }
            else
            {
                libraryPanel.setAnalysisState(file, 4);
                ++batchFinished;
                libraryPanel.setQueueSummary(batchFinished, batchTotal);
            }
        }
        // Do not launch expensive inference while either deck is playing.
        if (!batchJob && !transportA.isPlaying() && !transportB.isPlaying()
            && !scratchingA.load() && !scratchingB.load())
        {
            for (int deck = 0; deck < 2; ++deck)
            {
                auto job = deck == 0 ? stemsJobA : stemsJobB;
                if (job != nullptr && job->load() == 3)
                {
                    auto other = deck == 0 ? stemsJobB : stemsJobA;
                    if (other != nullptr && other->load() == 1) continue;
                    job->store(1);
                    startStemsSeparationInBackground(deck == 0 ? loadedTrackA : loadedTrackB, job);
                    break;
                }
            }
        }
        activateCompletedStems(0);
        activateCompletedStems(1);
        vuMeterA.setLevel(meterLevelA.load());
        vuMeterB.setLevel(meterLevelB.load());

        // Dedicated diagnostic label: keep the counters visible and independent
        // from transient status messages elsewhere in the interface.
        const int underrunsA = pitchSourceA.getUnderrunCount();
        const int underrunsB = pitchSourceB.getUnderrunCount();
        audioDiagnostic.setText("AUDIO UNDERRUNS  |  DECK A: " + juce::String(underrunsA)
            + "  |  DECK B: " + juce::String(underrunsB),
            juce::dontSendNotification);
        const double lengthA = transportA.getLengthInSeconds();
        const double lengthB = transportB.getLengthInSeconds();
        const double displayPositionA = (cuePrimingA.load() || cueReadyA)
            ? (hotCueJumpA >= 0.0 ? hotCueJumpA : cuePositionA) : pitchSourceA.getAudiblePosition();
        const double displayPositionB = (cuePrimingB.load() || cueReadyB)
            ? (hotCueJumpB >= 0.0 ? hotCueJumpB : cuePositionB) : pitchSourceB.getAudiblePosition();
        // Match waveform scale to the actual audio engine rate, including
        // real-time pitch changes and temporary outer-jog bend corrections.
        waveformA.setTempoRatio(pitchSourceA.getWaveformTempoRatio());
        waveformB.setTempoRatio(pitchSourceB.getWaveformTempoRatio());
        waveformA.setMarkers(cuePositionA,hotCuePositionsA);
        waveformB.setMarkers(cuePositionB,hotCuePositionsB);
        const double normalizedPositionA = lengthA > 0.0 ? (scratchingA.load() ? scratchPositionA.load() : displayPositionA) / lengthA : 0.0;
        const double normalizedPositionB = lengthB > 0.0 ? (scratchingB.load() ? scratchPositionB.load() : displayPositionB) / lengthB : 0.0;
        waveformA.setPlayhead(normalizedPositionA);
        waveformB.setPlayhead(normalizedPositionB);
        waveformOverview.setPlayheads(normalizedPositionA, normalizedPositionB);
        waveformA.setLoopRegion(loopEnabledA, loopInA, loopOutA);
        waveformB.setLoopRegion(loopEnabledB, loopInB, loopOutB);
        if (loopEnabledA && loopOutA > loopInA && transportA.isPlaying()
            && transportA.getCurrentPosition() >= loopOutA)
            transportA.setPosition(loopInA);
        if (loopEnabledB && loopOutB > loopInB && transportB.isPlaying()
            && transportB.getCurrentPosition() >= loopOutB)
            transportB.setPosition(loopInB);

        // Deterministic transport arbitration: CUE press is applied before PLAY.
        // PLAY then queues behind CUE priming or converts a held preview into
        // normal playback. CUE release is processed last and cannot stop PLAY.
        if (midiPlayARequest.exchange(false))
            toggleDeckPlayback(0);
        if (midiPlayBRequest.exchange(false))
            toggleDeckPlayback(1);
        const int jogDeltaA = midiJogDeltaA.exchange(0);
        const int jogDeltaB = midiJogDeltaB.exchange(0);
        updateJogBend(0, jogDeltaA);
        updateJogBend(1, jogDeltaB);

        // Turn top-platter relative ticks into scratch velocity. The audio
        // callback and waveform use the same scratch playhead position.
        const double scratchNow = juce::Time::getMillisecondCounterHiRes();
        auto updateMidiScratch = [this, scratchNow](int deck, bool& active, double& last)
        {
            auto& touch = deck == 0 ? midiScratchTouchA : midiScratchTouchB;
            auto& delta = deck == 0 ? midiScratchDeltaA : midiScratchDeltaB;
            auto& transport = deck == 0 ? transportA : transportB;
            auto& position = deck == 0 ? scratchPositionA : scratchPositionB;
            auto& speed = deck == 0 ? scratchSpeedA : scratchSpeedB;
            auto& scratching = deck == 0 ? scratchingA : scratchingB;
            auto& resume = deck == 0 ? jogResumePlaybackA : jogResumePlaybackB;
            auto& pending = deck == 0 ? jogPendingPositionA : jogPendingPositionB;
            auto& seek = deck == 0 ? jogSeekRequestedA : jogSeekRequestedB;
            const bool held = touch.load();
            const double length = transport.getLengthInSeconds();
            if (held && !active && length > 0.0)
            {
                resume.store(transport.isPlaying());
                position.store(deck == 0 ? pitchSourceA.getAudiblePosition() : pitchSourceB.getAudiblePosition());
                speed.store(0.0);
                scratching.store(true);
                active = true;
                last = scratchNow;
            }
            const int ticks = delta.exchange(0);
            if (active && held)
            {
                const double dt = last > 0.0 ? juce::jlimit(4.0, 80.0, scratchNow-last) : 16.0;
                last = scratchNow;
                speed.store(juce::jlimit(-4.0, 4.0, ticks * 0.0025 / (dt / 1000.0)));
            }
            else if (active && !held)
            {
                speed.store(0.0);
                pending.store(position.load());
                seek.store(true);
                active = false;
                last = 0.0;
            }
        };
        updateMidiScratch(0, midiScratchActiveA, midiScratchLastA);
        updateMidiScratch(1, midiScratchActiveB, midiScratchLastB);
        if (midiDeckBLevelRequest.exchange(false))
            volumeB.setValue(midiDeckBLevel.load(), juce::dontSendNotification);
        if(midiPanel==nullptr) { midiLearnArmed.store(false); pendingMidiLearnCapture.store(false); }
        if (pendingMidiLearnCapture.exchange(false))
        {
            juce::String feedback;
            {
                const juce::ScopedLock lock(midiMappingLock);
                if(midiPanel!=nullptr && juce::isPositiveAndBelow(midiLearnRow,midiBindings.size()))
                {
                    auto& binding=midiBindings.getReference(midiLearnRow);
                    const int st=pendingMidiLearnStatus.load(), n=pendingMidiLearnData1.load();
                    bool conflict=false;
                    for(int i=0;i<midiBindings.size();++i)
                        if(i!=midiLearnRow && midiBindings[i].status==st && midiBindings[i].data1==n) conflict=true;
                    if(conflict) feedback="Señal ya asignada. Elimina la asignación anterior.";
                    else { binding.status=st; binding.data1=n; binding.isController=pendingMidiLearnIsController.load(); feedback="MAPEO GUARDADO: "+binding.action; }
                    midiPanel->refresh(midiBindings);
                }
            }
            if(feedback.isNotEmpty()) { saveMidiBindings(); if(midiPanel!=nullptr) midiPanel->report(feedback); }
        }

        const int midiCount = midiMessageCount.load();
        static int previousMidiCount = 0;
        if (midiCount != previousMidiCount)
        {
            previousMidiCount = midiCount;
            status.setText("MIDI recibido: " + juce::String(midiLastStatus.load())
                + " / " + juce::String(midiLastData1.load()) + " / "
                + juce::String(midiLastData2.load()) + "  (" + juce::String(midiCount) + ")",
                juce::dontSendNotification);
        }
        int clipTicks = clipHoldTicks.load();
        if (clipTicks > 0)
        {
            clipLabel.setColour(juce::Label::textColourId, juce::Colour(255, 65, 60));
            clipHoldTicks.compare_exchange_strong(clipTicks, clipTicks - 1);
        }
        else
        {
            clipLabel.setColour(juce::Label::textColourId, juce::Colour(105, 112, 122));
        }

        // Apply each seek only after the audio thread has faded that deck out.
        if (jogSeekReadyA.exchange(false))
        {
            // Seek the running transport in place. Keep the scratch renderer active
            // until this point so there is no switch back to its stale read position.
            transportA.setPosition(jogPendingPositionA.load());
            lowStateA[0] = lowStateA[1] = 0.0f;
            midStateA[0] = midStateA[1] = 0.0f;
            scratchingA.store(false, std::memory_order_release);
            if (jogResumePlaybackA.exchange(false))
                jogResumeRequestA.store(true);
            else
                jogResumeRequestA.store(true);
        }
        if (jogSeekReadyB.exchange(false))
        {
            // Seek the running transport in place; avoid stop/start gaps on release.
            transportB.setPosition(jogPendingPositionB.load());
            lowStateB[0] = lowStateB[1] = 0.0f;
            midStateB[0] = midStateB[1] = 0.0f;
            scratchingB.store(false, std::memory_order_release);
            if (jogResumePlaybackB.exchange(false))
                jogResumeRequestB.store(true);
            else
                jogResumeRequestB.store(true);
        }

        updateDeckDisplay(0);
        updateDeckDisplay(1);
    }

    void updateDeckDisplay(int deckNumber)
    {
        auto& transport = (deckNumber == 0 ? transportA : transportB);
        auto& slider = (deckNumber == 0 ? seekA : seekB);
        auto& label = (deckNumber == 0 ? timeA : timeB);
        const double length = transport.getLengthInSeconds();
        const bool cueHeldAtPoint = deckNumber == 0
            ? (cuePrimingA.load() || cueReadyA) : (cuePrimingB.load() || cueReadyB);
        const double position = cueHeldAtPoint
            ? (deckNumber == 0 ? cuePositionA : cuePositionB)
            : transport.getCurrentPosition();
        auto& jogWheel = (deckNumber == 0 ? jogWheelA : jogWheelB);
        jogWheel.setPosition(length > 0.0 ? position / length : 0.0);

        if (!slider.isMouseButtonDown())
            slider.setValue(length > 0.0 ? position / length : 0.0,
                            juce::dontSendNotification);

        label.setText(formatTime(position) + " / " + formatTime(length),
                      juce::dontSendNotification);
    }

    void seekDeckFromSlider(int deckNumber)
    {
        auto& transport = (deckNumber == 0 ? transportA : transportB);
        const double length = transport.getLengthInSeconds();
        if (length > 0.0)
        {
            if (deckNumber == 0) cueReadyA = false;
            else cueReadyB = false;
            const auto& slider = (deckNumber == 0 ? seekA : seekB);
            transport.setPosition(slider.getValue() * length);
        }
    }

    void updateJogBend(int deck, int delta)
    {
        auto& transport = deck == 0 ? transportA : transportB;
        auto& bend = deck == 0 ? jogBendA : jogBendB;
        auto& target = deck == 0 ? jogTargetA : jogTargetB;
        auto& until = deck == 0 ? jogBendUntilA : jogBendUntilB;
        auto& last = deck == 0 ? jogUpdateA : jogUpdateB;
        auto& tick = deck == 0 ? jogTickA : jogTickB;
        auto& source = deck == 0 ? pitchSourceA : pitchSourceB;
        const double base = -(deck == 0 ? pitchA.getValue() : pitchB.getValue());
        const double now = juce::Time::getMillisecondCounterHiRes();
        const double dt = last > 0.0 ? juce::jlimit(1.0, 100.0, now-last) : 16.7;
        last = now;
        const bool playing = transport.isPlaying() && !(deck == 0 ? cuePrimingA.load() || cueReadyA : cuePrimingB.load() || cueReadyB);
        const double previous = bend;
        if (!playing)
        {
            bend = target = 0.0;
            tick = until = 0.0;
            if (delta != 0 && transport.getLengthInSeconds() > 0.0)
            {
                nudgeDeck(deck, delta * 0.025);
                source.resetStream();
            }
        }
        else
        {
            if (delta != 0)
            {
                // Relative encoder counts per second, with a short adaptive hold.
                // Slow single ticks make small adjustments; fast spins give more bend.
                const double interval = tick > 0.0 ? juce::jlimit(12.0, 100.0, now-tick) : dt;
                tick = now;
                const double speed = delta * 1000.0 / interval;
                // Slightly gentler jog response, with smooth release like a DJ
                // pitch-bend nudge: small rim movements make fine corrections.
                const double requested = juce::jlimit(-9.0,9.0,speed * 0.043);
                target = requested;
                until = now + juce::jlimit(55.0,125.0,interval * 1.8);
            }
            else if(now >= until) target = 0.0;
            // Smooth attack and a longer release avoid an abrupt speed snap-back.
            const double tau = target == 0.0 ? 78.0 : 18.0;
            bend += (target-bend) * (1.0-std::exp(-dt/tau));
            if(std::abs(bend)<0.02 && target==0.0) bend=0.0;
        }
        if (std::abs(previous-bend)>0.0001)
        {
            // Pitch Bend changes only the transient playback rate.
            // Keep the displayed detected/tempo BPM independent from jog correction.
            source.setJogBend(bend);
        }
    }

    void nudgeDeck(int deckNumber, double seconds)
    {
        auto& transport = (deckNumber == 0 ? transportA : transportB);
        const double length = transport.getLengthInSeconds();
        if (length <= 0.0)
        {
            status.setText(deckNumber == 0 ? "DECK A: carga una pista antes de usar JOG."
                                           : "DECK B: carga una pista antes de usar JOG.",
                           juce::dontSendNotification);
            return;
        }

        const double nextPosition = juce::jlimit(0.0, length,
                                                  transport.getCurrentPosition() + seconds);
        if (deckNumber == 0) cueReadyA = false;
        else cueReadyB = false;
        transport.setPosition(nextPosition);
        status.setText(deckNumber == 0 ? "DECK A: ajuste JOG de 0.10 segundos."
                                       : "DECK B: ajuste JOG de 0.10 segundos.",
                       juce::dontSendNotification);
    }

    void cueButtonPressed(int deckNumber, bool setCuePoint)
    {
        auto& transport = (deckNumber == 0 ? transportA : transportB);
        auto* source = (deckNumber == 0 ? memorySourceA.get() : memorySourceB.get());
        auto& cuePosition = (deckNumber == 0 ? cuePositionA : cuePositionB);
        if (source == nullptr)
        {
            status.setText(deckNumber == 0 ? "DECK A: carga una pista antes de usar CUE."
                                           : "DECK B: carga una pista antes de usar CUE.",
                           juce::dontSendNotification);
            return;
        }

        // SHIFT + CUE stores the current playhead as the main memory point.
        if (setCuePoint)
        {
            cuePosition = transport.getCurrentPosition();
            cueDeck(deckNumber);
            status.setText("DECK " + juce::String(deckNumber == 0 ? "A" : "B")
                + ": punto CUE guardado en " + formatTime(cuePosition) + ".",
                juce::dontSendNotification);
            return;
        }

        // CUE is a one-shot return command from either playing or stopped state.
        // It never starts momentary preview playback; only PLAY starts the deck.
        cueDeck(deckNumber);
    }

    void cueButtonReleased(int)
    {
        // Intentionally empty: releasing CUE must not seek, stop, or preview.
    }

    void cueDeck(int deckNumber)
    {
        auto& pitchSource = (deckNumber == 0 ? pitchSourceA : pitchSourceB);
        auto& playButton = (deckNumber == 0 ? playA : playB);
        auto& priming = (deckNumber == 0 ? cuePrimingA : cuePrimingB);
        auto& cuePosition = (deckNumber == 0 ? cuePositionA : cuePositionB);
        auto& pendingPlay = (deckNumber == 0 ? pendingPlayA : pendingPlayB);
        auto* source = (deckNumber == 0 ? memorySourceA.get() : memorySourceB.get());
        if (source == nullptr)
        {
            status.setText(deckNumber == 0 ? "DECK A: carga una pista antes de usar CUE."
                                           : "DECK B: carga una pista antes de usar CUE.",
                           juce::dontSendNotification);
            return;
        }

        // A fresh CUE command supersedes any queued PLAY request.
        (deckNumber == 0 ? hotCueJumpA : hotCueJumpB) = -1.0;
        pendingPlay = false;
        if (deckNumber == 0)
            cueReadyA = false;
        else
            cueReadyB = false;
        // The UI thread only mutes output and posts the seek. The renderer
        // worker performs stop/setPosition/start and prepares the audio cushion.
        pitchSource.holdOutputForStart(true);
        priming.store(true, std::memory_order_release);
        (deckNumber == 0 ? scratchingA : scratchingB).store(false, std::memory_order_release);
        (deckNumber == 0 ? jogSeekRequestedA : jogSeekRequestedB).store(false, std::memory_order_release);
        (deckNumber == 0 ? jogSeekReadyA : jogSeekReadyB).store(false, std::memory_order_release);
        (deckNumber == 0 ? jogResumeRequestA : jogResumeRequestB).store(false, std::memory_order_release);
        if (deckNumber == 0) cueReadyA = false;
        else cueReadyB = false;
        pitchSource.requestCueSeek(cuePosition);
        playButton.setButtonText("PLAY");
        status.setText("DECK " + juce::String(deckNumber == 0 ? "A" : "B")
            + ": retorno CUE en segundo plano.",
            juce::dontSendNotification);
    }

    static float crossGain(float x, float exponent)
    {
        x = juce::jlimit(0.0f, 1.0f, x);
        if (x <= 0.0f || x >= 1.0f) return x;
        return std::pow(x, exponent);
    }

    juce::File crossCurveFile() const
    {
        return midiMappingFile().getSiblingFile("crossfader-curve.txt");
    }

    void applyCrossfaderCurve(int mode, float custom, bool save)
    {
        crossCurveMode = juce::jlimit(1, 3, mode);
        crossCustomExponent = juce::jlimit(0.05f, 1.0f, custom);
        const float exponent = crossCurveMode == 1 ? 0.65f : crossCurveMode == 2 ? 0.05f : crossCustomExponent;
        crossCurveExponent.store(exponent);
        crossCurveButton.setButtonText(crossCurveMode == 1 ? "CURVA: SMOOTH" : crossCurveMode == 2 ? "CURVA: SHARP" : "CURVA: AJUSTABLE");
        if (save) crossCurveFile().replaceWithText(juce::String(crossCurveMode) + "\n" + juce::String(crossCustomExponent, 3));
    }

    void loadCrossfaderCurve()
    {
        const auto f = crossCurveFile();
        if (f.existsAsFile())
        {
            auto lines = juce::StringArray::fromLines(f.loadFileAsString());
            if (lines.size() >= 2) { applyCrossfaderCurve(lines[0].getIntValue(), lines[1].getFloatValue(), false); return; }
        }
        applyCrossfaderCurve(3, 1.0f, false);
    }

    void showCrossfaderCurve()
    {
        // Non-modal controls, safe callbacks and immediate audible preview.
        auto* content = new juce::Component();
        content->setSize(420, 166);
        auto* mode = new juce::ComboBox();
        auto* amount = new juce::Slider();
        auto* label = new juce::Label();
        content->addAndMakeVisible(mode);
        content->addAndMakeVisible(amount);
        content->addAndMakeVisible(label);
        mode->setBounds(20, 18, 380, 32);
        mode->addItem("SMOOTH - mezcla progresiva", 1);
        mode->addItem("SHARP - corte rapido", 2);
        mode->addItem("AJUSTABLE - curva personalizada", 3);
        mode->setSelectedId(crossCurveMode, juce::dontSendNotification);
        label->setBounds(20, 60, 380, 28);
        label->setText("Suave / lineal   <---->   corte rapido", juce::dontSendNotification);
        label->setJustificationType(juce::Justification::centred);
        amount->setBounds(20, 92, 380, 38);
        amount->setSliderStyle(juce::Slider::LinearHorizontal);
        amount->setRange(0.0, 100.0, 1.0);
        amount->setTextBoxStyle(juce::Slider::TextBoxRight, false, 55, 24);
        amount->setValue((1.0 - crossCustomExponent) / 0.95 * 100.0, juce::dontSendNotification);
        amount->setEnabled(crossCurveMode == 3);
        juce::Component::SafePointer<DJStudioRB> safe(this);
        mode->onChange = [safe, mode, amount] {
            amount->setEnabled(mode->getSelectedId() == 3);
            if (safe != nullptr) safe->applyCrossfaderCurve(mode->getSelectedId(), 1.0f - 0.95f * static_cast<float>(amount->getValue()/100.0), true);
        };
        amount->onValueChange = [safe, mode, amount] {
            if (safe != nullptr && mode->getSelectedId() == 3)
                safe->applyCrossfaderCurve(3, 1.0f - 0.95f * static_cast<float>(amount->getValue()/100.0), true);
        };
        // Component children are not automatically owned by Component.
        struct CurveDialogContent : juce::Component
        {
            std::unique_ptr<juce::Component> body;
            std::unique_ptr<juce::ComboBox> mode;
            std::unique_ptr<juce::Slider> amount;
            std::unique_ptr<juce::Label> label;
            CurveDialogContent(juce::Component* b, juce::ComboBox* m, juce::Slider* a, juce::Label* l)
                : body(b), mode(m), amount(a), label(l)
            { setSize(420,166); addAndMakeVisible(*body); body->setBounds(getLocalBounds()); }
        };
        juce::DialogWindow::LaunchOptions options;
        options.content.setOwned(new CurveDialogContent(content, mode, amount, label));
        options.dialogTitle = "CROSSFADER - CURVA";
        options.dialogBackgroundColour = juce::Colour(18,24,33);
        options.escapeKeyTriggersCloseButton = true;
        options.useNativeTitleBar = true;
        options.resizable = false;
        options.launchAsync();
    }

    void showAudioSettings()
    {
        juce::DialogWindow::LaunchOptions options;
        options.content.setOwned(new juce::AudioDeviceSelectorComponent(
            deviceManager, 0, 0, 2, 4, false, false, true, false));
        options.dialogTitle = "Configuración de audio - DJ Studio RB";
        options.dialogBackgroundColour = juce::Colour(24, 29, 38);
        options.escapeKeyTriggersCloseButton = true;
        options.useNativeTitleBar = true;
        options.resizable = false;
        options.launchAsync();
        status.setText("Selecciona Pioneer DDJ-RB y activa 4 canales de salida: 1/2 MASTER RCA, 3/4 audífonos.",
                       juce::dontSendNotification);
    }

    void setupDeck(juce::GroupComponent& deck, const juce::String& name,
                   juce::TextButton& load, juce::TextButton& play,
                   juce::TextButton& stop, juce::Label& track)
    {
        deck.setText(name);
        addAndMakeVisible(deck);

        for (auto* button : { &load, &play, &stop })
        {
            button->setColour(juce::TextButton::buttonColourId, juce::Colour(45, 55, 70));
            button->setColour(juce::TextButton::textColourOffId, juce::Colours::white);
            addAndMakeVisible(button);
        }

        track.setText("Ninguna pista cargada", juce::dontSendNotification);
        track.setJustificationType(juce::Justification::centred);
        track.setColour(juce::Label::textColourId, juce::Colour(190, 200, 215));
        addAndMakeVisible(track);
    }

    void startDeck(int deckNumber)
    {
        auto* source = (deckNumber == 0 ? memorySourceA.get() : memorySourceB.get());
        auto& transport = (deckNumber == 0 ? transportA : transportB);
        auto& playButton = (deckNumber == 0 ? playA : playB);

        if (source == nullptr)
        {
            status.setText(deckNumber == 0
                ? "DECK A: primero carga una canción."
                : "DECK B: primero carga una canción.", juce::dontSendNotification);
            return;
        }

        auto& pitchSource = (deckNumber == 0 ? pitchSourceA : pitchSourceB);
        auto& priming = (deckNumber == 0 ? cuePrimingA : cuePrimingB);
        auto& pendingPlay = (deckNumber == 0 ? pendingPlayA : pendingPlayB);
        auto& cueReady = (deckNumber == 0 ? cueReadyA : cueReadyB);
        // A completed CUE prime already owns a clean FIFO at the cue point.
        // Only normal starts/resumes without that prepared buffer need a reset.
        bool needsAudioReset = !cueReady;

        if (transport.getLengthInSeconds() > 0.0 &&
            transport.getCurrentPosition() >= transport.getLengthInSeconds())
        {
            transport.setPosition(0.0);
            needsAudioReset = true;
        }

        // Reuse the silent CUE pre-roll when available; otherwise request a
        // fresh stream reset before starting a normal deck/resume.
        if (needsAudioReset)
            pitchSource.resetStream();

        const bool usePreparedCueAudio = cueReady;

        priming.store(false, std::memory_order_release);
        pendingPlay = false;
        cueReady = false;

        // CUE already rendered a clean audio cushion. Release it directly:
        // there is no second startup gate or extra buffer wait after CUE.
        // Normal starts/resumes still use the protected start gate.
        if (usePreparedCueAudio)
            pitchSource.releasePreparedCueGate();
        else
            pitchSource.armStart();

        // Start transport before opening the output gate so the callback sees
        // a running deck and can consume the already-prepared CUE FIFO at once.
        if (!transport.isPlaying())
            transport.start();

        pitchSource.holdOutputForStart(false);
        pitchSource.wakeRenderer();
        playButton.setButtonText("PLAYING");
        status.setText(deckNumber == 0
            ? "DECK A: orden de reproducción enviada al motor de audio."
            : "DECK B: orden de reproducción enviada al motor de audio.",
            juce::dontSendNotification);
    }

    void toggleDeckPlayback(int deckNumber)
    {
        auto& transport = (deckNumber == 0 ? transportA : transportB);
        auto& playButton = (deckNumber == 0 ? playA : playB);
        auto* source = (deckNumber == 0 ? memorySourceA.get() : memorySourceB.get());

        if (source == nullptr)
        {
            status.setText(deckNumber == 0
                ? "DECK A: primero carga una canción."
                : "DECK B: primero carga una canción.", juce::dontSendNotification);
            return;
        }

        auto& priming = (deckNumber == 0 ? cuePrimingA : cuePrimingB);
        auto& pendingPlay = (deckNumber == 0 ? pendingPlayA : pendingPlayB);

        // If CUE is silently preparing its audio cushion, queue PLAY once.
        if (priming.load(std::memory_order_acquire))
        {
            pendingPlay = true;
            status.setText(deckNumber == 0
                ? "DECK A: PLAY en espera del punto CUE."
                : "DECK B: PLAY en espera del punto CUE.",
                juce::dontSendNotification);
            return;
        }

        // A primed CUE intentionally keeps the transport running silently so
        // its audio FIFO remains warm. Treat PLAY as opening that prepared deck,
        // not as a pause command merely because JUCE reports isPlaying().
        const bool cueReady = (deckNumber == 0 ? cueReadyA : cueReadyB);
        if (cueReady)
        {
            startDeck(deckNumber);
            return;
        }

        if (transport.isPlaying())
        {
            (deckNumber == 0 ? pitchSourceA : pitchSourceB).holdOutputForStart(true);
            transport.stop();
            playButton.setButtonText("PLAY");
            status.setText(deckNumber == 0 ? "DECK A en pausa." : "DECK B en pausa.",
                           juce::dontSendNotification);
        }
        else
        {
            startDeck(deckNumber);
        }
    }

    void stopDeck(int deckNumber)
    {
        // STOP returns to the start and prepares the same silent CUE buffer.
        cueDeck(deckNumber);
    }

    void loadTrack(int deckNumber)
    {
        auto& chooser = (deckNumber == 0 ? chooserA : chooserB);
        chooser = std::make_unique<juce::FileChooser>(
            "Selecciona una canción de audio",
            juce::File::getSpecialLocation(juce::File::userMusicDirectory),
            "*.mp3;*.wav;*.aif;*.aiff;*.flac;*.ogg");

        chooser->launchAsync(
            juce::FileBrowserComponent::openMode |
            juce::FileBrowserComponent::canSelectFiles,
            [this, deckNumber](const juce::FileChooser& fileChooser)
            {
                const juce::File file = fileChooser.getResult();
                if (file.existsAsFile())
                    loadTrackFromFile(deckNumber, file);
            });
    }

    juce::File getTrackAnalysisCacheFile(const juce::File& audioFile) const
    {
        auto cacheDirectory = libraryRoot().getChildFile("TrackAnalysis");
        cacheDirectory.createDirectory();
        const auto cacheKey = juce::String(audioFile.getFullPathName().hashCode());
        return cacheDirectory.getChildFile(cacheKey + ".analysis");
    }

    double loadCachedTrackBpm(const juce::File& audioFile) const
    {
        const auto cacheFile = getTrackAnalysisCacheFile(audioFile);
        if (!cacheFile.existsAsFile())
            return 0.0;

        const auto lines = juce::StringArray::fromLines(cacheFile.loadFileAsString());
        if (lines.size() < 4)
            return 0.0;

        const auto modified = audioFile.getLastModificationTime().toMilliseconds();
        if (lines[0] != audioFile.getFullPathName()
            || lines[1].getLargeIntValue() != audioFile.getSize()
            || lines[2].getLargeIntValue() != modified)
            return 0.0;

        const double bpm = lines[3].getDoubleValue();
        return (std::isfinite(bpm) && bpm >= 60.0 && bpm <= 200.0) ? bpm : 0.0;
    }

    void saveCachedTrackBpm(const juce::File& audioFile, double bpm) const
    {
        if (!std::isfinite(bpm) || bpm < 60.0 || bpm > 200.0)
            return;

        const auto cacheFile = getTrackAnalysisCacheFile(audioFile);
        juce::StringArray lines;
        lines.add(audioFile.getFullPathName());
        lines.add(juce::String(audioFile.getSize()));
        lines.add(juce::String(audioFile.getLastModificationTime().toMilliseconds()));
        lines.add(juce::String(bpm, 3));
        cacheFile.replaceWithText(lines.joinIntoString("\n"));
    }

    void startStemsSeparationInBackground(
        const juce::File& audioFile, std::shared_ptr<std::atomic<int>> jobState)
    {
        const auto sourcePath = audioFile.getFullPathName();
        const auto cachePath = libraryRoot().getChildFile("STEMS2").getFullPathName();
        const auto pythonPath = juce::File::getSpecialLocation(
            juce::File::userHomeDirectory).getChildFile("djstems-venv/bin/python").getFullPathName();
        const auto helperPath = juce::File::getSpecialLocation(
            juce::File::userHomeDirectory)
            .getChildFile("Library/Application Support/DJStudioRB/scripts/stems2.py").getFullPathName();

        // Separation runs outside the JUCE audio and message threads. It never
        // blocks playback, Scratch, KEY LOCK, PITCH, or the user interface.
        std::thread([sourcePath, pythonPath, helperPath, jobState, cachePath]()
        {
            // One inference process at a time across both decks.
            static std::mutex separationMutex;
            const std::lock_guard<std::mutex> guard(separationMutex);
            const auto logFile = juce::File::getSpecialLocation(juce::File::userHomeDirectory)
                .getChildFile("Library/Application Support/DJStudioRB").getChildFile("stems-last.log");
            logFile.getParentDirectory().createDirectory();
            if (!juce::File(pythonPath).existsAsFile()
                || !juce::File(helperPath).existsAsFile())
            {
                logFile.replaceWithText("STEMS: falta Python o stems2.py. Ejecuta Instalar STEMS.command de V3.1.");
                jobState->store(-1);
                return;
            }

            juce::ChildProcess process;
            juce::StringArray arguments;
            arguments.add(pythonPath);
            arguments.add(helperPath);
            arguments.add(sourcePath);
            arguments.add("--cache-root");
            arguments.add(cachePath);
            // Lower the priority of CPU-intensive inference on older Intel Macs.
            arguments.insert(0, "10");
            arguments.insert(0, "-n");
            arguments.insert(0, "/usr/bin/nice");
            logFile.replaceWithText("STEMS: iniciando analisis de " + sourcePath);
            if (process.start(arguments))
            {
                const auto diagnostic = process.readAllProcessOutput();
                 process.waitForProcessToFinish(-1);

                 logFile.replaceWithText(diagnostic);
                // A launched process is not necessarily a successful separation.
                // Only attempt to switch the deck to STEMS when Spleeter exits cleanly.
                jobState->store(process.getExitCode() == 0 ? 2 : -1);
            }
            else
            {
                jobState->store(-1);
            }
        }).detach();
    }

    std::unique_ptr<juce::PositionableAudioSource> createCachedStemSource(
        const juce::File& audioFile, std::atomic<bool>* enabledFlags,
        double* stemSampleRate = nullptr)
    {
        const auto stemFolder = stemFolderFor(audioFile);
        const auto manifestFile = stemFolder.getChildFile("manifest.json");
        if (!manifestFile.existsAsFile())
            return nullptr;
        const auto manifest = juce::JSON::parse(manifestFile.loadFileAsString());
        if (manifest.getProperty("status", juce::var()).toString() != "complete"
            || manifest.getProperty("model", juce::var()).toString() != "spleeter:2stems"
            || manifest.getProperty("source", juce::var()).toString() != audioFile.getFullPathName())
            return nullptr;
        const juce::String stemNames[] = { "vocals", "accompaniment" };

        std::array<std::unique_ptr<juce::AudioFormatReader>, 2> buffers;
        int expectedSamples = -1;
        double expectedRate = 0.0;
        for (int i = 0; i < 2; ++i)
        {
            const auto stemFile = stemFolder.getChildFile(stemNames[i] + ".wav");
            if (!stemFile.existsAsFile())
                return nullptr;
            std::unique_ptr<juce::AudioFormatReader> stemReader(formatManager.createReaderFor(stemFile));
            if (stemReader == nullptr || stemReader->numChannels < 1 || stemReader->numChannels > 2
                || stemReader->sampleRate <= 0.0 || stemReader->lengthInSamples < 2
                || stemReader->lengthInSamples > static_cast<juce::int64>(std::numeric_limits<int>::max()))
                return nullptr;
            const int samples = static_cast<int>(stemReader->lengthInSamples);
            if (i == 0)
            {
                expectedSamples = samples;
                expectedRate = stemReader->sampleRate;
            }
            else if (samples != expectedSamples
                || std::abs(stemReader->sampleRate - expectedRate) > 0.5)
                return nullptr;

            buffers[static_cast<size_t>(i)] = std::move(stemReader);
        }

        if (stemSampleRate != nullptr)
            *stemSampleRate = expectedRate;
        return std::make_unique<StemMixPositionableAudioSource>(
            std::move(buffers), enabledFlags);
    }

    void activateCompletedStems(int deckNumber)
    {
        auto jobState = (deckNumber == 0 ? stemsJobA : stemsJobB);
        if (jobState == nullptr)
            return;
        const int jobResult = jobState->load();
        if (jobResult == -1)
        {
            if (jobState->exchange(-2) == -1)
                status.setText("STEMS no se pudieron preparar. Comprueba la instalación de Python, Spleeter y FFmpeg.",
                               juce::dontSendNotification);
            return;
        }
        if (jobResult != 2)
            return;
        // Never replace a live deck source; install separated tracks when stopped.
        if ((deckNumber == 0 ? transportA : transportB).isPlaying()) return;

        auto& loadedFile = (deckNumber == 0 ? loadedTrackA : loadedTrackB);
        if (!loadedFile.existsAsFile())
        {
            jobState->store(-1);
            return;
        }

        // Scratching reads the original decoded buffer directly. Defer source
        // replacement until the jog handoff has returned to the transport.
        if (deckNumber == 0 ? scratchingA.load() : scratchingB.load())
            return;

        double stemRate = 0.0;
        auto stemSource = createCachedStemSource(
            loadedFile, deckNumber == 0 ? stemEnabledA : stemEnabledB, &stemRate);
        if (stemSource == nullptr || stemRate <= 0.0)
        {
            jobState->store(-1);
            status.setText("STEMS: no se pudieron validar los dos WAV. La pista original sigue activa.",
                           juce::dontSendNotification);
            return;
        }

        auto& transport = (deckNumber == 0 ? transportA : transportB);
        auto& memorySource = (deckNumber == 0 ? memorySourceA : memorySourceB);
        auto& pitchSource = (deckNumber == 0 ? pitchSourceA : pitchSourceB);
        const bool wasPlaying = transport.isPlaying();
        const double position = transport.getCurrentPosition();

        // Swap on JUCE's message thread, retaining playback position and state.
        transport.stop();
        transport.setSource(nullptr);
        memorySource.reset();
        memorySource = std::move(stemSource);
        transport.setSource(memorySource.get(), 0, nullptr, stemRate);
        transport.setPosition(position);
        pitchSource.resetStream();
        if (wasPlaying)
            transport.start();
        pitchSource.wakeRenderer();

        (deckNumber == 0 ? stemsActiveA : stemsActiveB).store(true);
        (deckNumber == 0 ? stemMuteGateA : stemMuteGateB).store(false);
        jobState->store(0);
        status.setText("STEMS activos en DECK " + juce::String(deckNumber == 0 ? "A" : "B")
            + ": VOCALS e INSTRUMENTAL ya controlan el audio.",
            juce::dontSendNotification);
    }

    // Generation tokens prevent an older load from replacing a newer selection.
    unsigned int loadGenerationA = 0, loadGenerationB = 0;
    juce::ThreadPool trackLoader{1};

    void loadTrackFromFile(int deckNumber, const juce::File& file)
    {
        auto& generation = deckNumber == 0 ? loadGenerationA : loadGenerationB;
        const auto request = ++generation;
        auto safe = juce::Component::SafePointer<DJStudioRB>(this);
        status.setText("Preparando pista en segundo plano...", juce::dontSendNotification);
        trackLoader.addJob([this, safe, file, deckNumber, request]()
        {
            auto publishError = [safe, deckNumber, request](const juce::String& message)
            {
                juce::MessageManager::callAsync([safe, deckNumber, request, message]()
                {
                    if (safe != nullptr && request == (deckNumber == 0 ? safe->loadGenerationA : safe->loadGenerationB))
                        safe->status.setText(message, juce::dontSendNotification);
                });
            };
            juce::AudioFormatManager localFormats;
            localFormats.registerBasicFormats();

        std::unique_ptr<juce::AudioFormatReader> reader(localFormats.createReaderFor(file));

        if (reader == nullptr)
        {
            publishError("No se pudo abrir ese formato de audio."); return;
        }

        const double sourceSampleRate = reader->sampleRate;
        if (reader->lengthInSamples < 2 ||
            reader->lengthInSamples > static_cast<juce::int64>(std::numeric_limits<int>::max()))
        {
            publishError("La pista es demasiado larga para el modo scratch en memoria."); return;
        }

        const int decodedSamples = static_cast<int>(reader->lengthInSamples);
        auto decodedAudio = std::make_shared<juce::AudioBuffer<float>>(
            static_cast<int>(reader->numChannels), decodedSamples);
        if (!reader->read(decodedAudio.get(), 0, decodedSamples, 0, true, true))
        {
            publishError("No se pudo preparar el audio para scratch."); return;
        }

        // Reuse saved Track Analysis when the source file has not changed.
        // This skips the expensive BPM scan on subsequent loads.
        double detectedBpm = loadCachedTrackBpm(file);
        if (detectedBpm <= 0.0)
        {
            // Analyze once on the loading thread, never on the real-time audio callback.
            const int bpmChannels = juce::jmin(2, decodedAudio->getNumChannels());
            if (bpmChannels > 0)
            {
                soundtouch::BPMDetect detector(bpmChannels, static_cast<int>(sourceSampleRate));
                constexpr int bpmChunk = 4096;
                std::vector<soundtouch::SAMPLETYPE> interleaved(static_cast<size_t>(bpmChunk) * bpmChannels);
                for (int offset = 0; offset < decodedSamples; offset += bpmChunk)
                {
                    const int count = juce::jmin(bpmChunk, decodedSamples - offset);
                    for (int i = 0; i < count; ++i)
                        for (int ch = 0; ch < bpmChannels; ++ch)
                            interleaved[static_cast<size_t>(i) * bpmChannels + ch] =
                                decodedAudio->getSample(ch, offset + i);
                    detector.inputSamples(interleaved.data(), count);
                }
                detectedBpm = detector.getBpm();
            }

            // Fallback for files where SoundTouch cannot estimate BPM.
            if (!std::isfinite(detectedBpm) || detectedBpm < 60.0 || detectedBpm > 200.0)
                detectedBpm = estimateBpmFromEnergy(*decodedAudio, sourceSampleRate);

            saveCachedTrackBpm(file, detectedBpm);
        }


            auto preparedWaveform = WaveformDisplay::prepareWaveform(*decodedAudio,
                static_cast<double>(decodedSamples) / sourceSampleRate, detectedBpm);
            juce::MessageManager::callAsync([safe, deckNumber, request, file, decodedAudio, sourceSampleRate, decodedSamples, detectedBpm, preparedWaveform]()
            {
                if (safe != nullptr && request == (deckNumber == 0 ? safe->loadGenerationA : safe->loadGenerationB))
                    safe->installPreparedTrack(deckNumber, file, decodedAudio, sourceSampleRate, decodedSamples, detectedBpm, preparedWaveform);
            });
        });
    }

    void installPreparedTrack(int deckNumber, const juce::File& file,
        std::shared_ptr<juce::AudioBuffer<float>> decodedAudio,
        double sourceSampleRate, int decodedSamples, double detectedBpm,
        std::shared_ptr<WaveformDisplay::PreparedWaveform> preparedWaveform)
    {
        auto& activePitchSource = (deckNumber == 0 ? pitchSourceA : pitchSourceB);
        (deckNumber == 0 ? cuePrimingA : cuePrimingB).store(false, std::memory_order_release);
        activePitchSource.holdOutputForStart(false);
        // The complete track has already been decoded into decodedAudio above.
        // Reuse that buffer for playback so MP3 decoding cannot starve the
        // SoundTouch renderer while KEY LOCK is active.
        double playbackSampleRate = sourceSampleRate;
        auto newSource = createCachedStemSource(
            file, deckNumber == 0 ? stemEnabledA : stemEnabledB, &playbackSampleRate);
        const bool stemsReady = (newSource != nullptr);
        auto* flags = deckNumber == 0 ? stemEnabledA : stemEnabledB;
        flags[0].store(true); flags[1].store(true);
        if (!stemsReady)
            newSource = std::make_unique<juce::MemoryAudioSource>(
                *decodedAudio, false, false);

        if (deckNumber == 0)
        {
            cuePositionA = 0.0;
            cueReadyA = false;
            pendingPlayA = false;
            cuePrimingA.store(false, std::memory_order_release);
            transportA.stop();
            transportA.setSource(nullptr);
            memorySourceA.reset();
            // Keep the old buffer alive until the callback can no longer access it.
            auto previousAudio = std::atomic_load(&trackAudioA);
            {
                const juce::ScopedLock callbackLock(deviceManager.getAudioCallbackLock());
                scratchingA.store(false);
                std::atomic_store(&trackAudioA, decodedAudio);
                scratchAudioA.store(decodedAudio.get(), std::memory_order_release);
                sourceSampleRateA = sourceSampleRate;
            }
            memorySourceA = std::move(newSource);
            transportA.setSource(memorySourceA.get(), 0, nullptr, playbackSampleRate);
            stemsActiveA.store(stemsReady); stemMuteGateA.store(false); pitchSourceA.resetStream();
            trackA.setText(file.getFileName(), juce::dontSendNotification);
            detectedBpmA = detectedBpm;
            if (detectedBpmA > 0.0) echoBeatSecondsA.store(static_cast<float>(30.0 / detectedBpmA));
            bpmLabelA.setText(detectedBpmA > 0.0
                ? "BPM: " + juce::String(detectedBpmA, 1) + "  |  ACTUAL: " +
                    juce::String(detectedBpmA * (1.0 - pitchA.getValue() / 100.0), 1)
                : "BPM: no detectado", juce::dontSendNotification);
            waveformA.installWaveform(*preparedWaveform);
            waveformOverview.setDeckTrack(0, preparedWaveform);
            waveformA.setPlayhead(0.0);
            playA.setButtonText("PLAY");
        }
        else
        {
            cuePositionB = 0.0;
            cueReadyB = false;
            pendingPlayB = false;
            cuePrimingB.store(false, std::memory_order_release);
            transportB.stop();
            transportB.setSource(nullptr);
            memorySourceB.reset();
            // Keep the old buffer alive until the callback can no longer access it.
            auto previousAudio = std::atomic_load(&trackAudioB);
            {
                const juce::ScopedLock callbackLock(deviceManager.getAudioCallbackLock());
                scratchingB.store(false);
                std::atomic_store(&trackAudioB, decodedAudio);
                scratchAudioB.store(decodedAudio.get(), std::memory_order_release);
                sourceSampleRateB = sourceSampleRate;
            }
            memorySourceB = std::move(newSource);
            transportB.setSource(memorySourceB.get(), 0, nullptr, playbackSampleRate);
            stemsActiveB.store(stemsReady); stemMuteGateB.store(false); pitchSourceB.resetStream();
            trackB.setText(file.getFileName(), juce::dontSendNotification);
            detectedBpmB = detectedBpm;
            if (detectedBpmB > 0.0) echoBeatSecondsB.store(static_cast<float>(30.0 / detectedBpmB));
            bpmLabelB.setText(detectedBpmB > 0.0
                ? "BPM: " + juce::String(detectedBpmB, 1) + "  |  ACTUAL: " +
                    juce::String(detectedBpmB * (1.0 - pitchB.getValue() / 100.0), 1)
                : "BPM: no detectado", juce::dontSendNotification);
            waveformB.installWaveform(*preparedWaveform);
            waveformOverview.setDeckTrack(1, preparedWaveform);
            waveformB.setPlayhead(0.0);
            playB.setButtonText("PLAY");
        }

        auto& loadedFile = (deckNumber == 0 ? loadedTrackA : loadedTrackB);
        auto& jobSlot = (deckNumber == 0 ? stemsJobA : stemsJobB);
        auto jobState = std::make_shared<std::atomic<int>>(stemsReady ? 0 : 1);
        jobSlot = jobState;
        if (loadedFile != file)
        {
            auto* positions = deckNumber == 0 ? hotCuePositionsA : hotCuePositionsB;
            for (int i=0;i<8;++i) positions[i] = -1.0;
        }
        (deckNumber == 0 ? hotCueJumpA : hotCueJumpB) = -1.0;
        loadedFile = file;
        refreshHotCuePads(deckNumber);
        if (stemsReady)
        {
            jobState->store(0);
            status.setText("STEMS activos en DECK " + juce::String(deckNumber == 0 ? "A" : "B")
                + ": VOCALS e INSTRUMENTAL controlan el audio.",
                juce::dontSendNotification);
        }
        else
        {
            jobState->store(3);
            status.setText("STEMS pendientes: detén ambos decks para iniciar el análisis.",
                juce::dontSendNotification);
        }
    }
};

class DJStudioRBApplication : public juce::JUCEApplication
{
public:
    const juce::String getApplicationName() override { return "DJ Studio RB"; }
    const juce::String getApplicationVersion() override { return "5.9.0"; }

    void initialise(const juce::String&) override { window.reset(new MainWindow()); }
    void shutdown() override { window = nullptr; }

private:
    class MainWindow : public juce::DocumentWindow
    {
    public:
        MainWindow()
            : DocumentWindow("DJ Studio RB", juce::Colour(18, 20, 27),
                             DocumentWindow::allButtons)
        {
            setUsingNativeTitleBar(true);
            setContentOwned(new DJStudioRB(), true);
            centreWithSize(1100, 700);
            setVisible(true);
        }

        void closeButtonPressed() override
        {
            juce::JUCEApplication::getInstance()->systemRequestedQuit();
        }
    };

    std::unique_ptr<MainWindow> window;
};

START_JUCE_APPLICATION(DJStudioRBApplication)