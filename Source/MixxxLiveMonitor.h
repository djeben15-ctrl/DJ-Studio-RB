#pragma once

#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_core/juce_core.h>
#include <memory>
#include <mutex>
#include "MixxxLiveProtocol.h"

// Local read-only telemetry. The virtual source is silent.
class MixxxLiveMonitor final : private juce::MidiInputCallback
{
public:
    static constexpr const char* portName = "RB Smart Mix Live";
    enum class Transport { none, cc, sysex, log };
    struct Snapshot
    {
        rbmixxx::State state;
        Transport transport = Transport::none;
        unsigned int midiMessages = 0;
        bool logFound = false;
    };

    ~MixxxLiveMonitor() override
    {
        if (input) input->stop();
        input.reset();
        unusedSource.reset();
    }

    bool open()
    {
        if (input && unusedSource) return true;
        // PortMidi requires one matching virtual input/output device pair.
        unusedSource = juce::MidiOutput::createNewDevice(portName);
        if (!unusedSource) return false;
        input = juce::MidiInput::createNewDevice(portName, this);
        if (!input)
        {
            unusedSource.reset();
            return false;
        }
        input->start();
        return true;
    }

    bool ready() const { return input != nullptr && unusedSource != nullptr; }

    Snapshot snapshot()
    {
        const auto now = juce::Time::getMillisecondCounter();
        Snapshot result;
        {
            const std::lock_guard<std::mutex> lock(mutex);
            result = {state, transport, midiMessages, logFound};
        }
        if (result.state.fresh(now)) return result;
        // File reads happen only on the message thread, at most twice per second,
        // and only when live MIDI is absent. Read the last 64 KiB, not the library.
        if (!polledLog || now - lastPoll >= 500)
        {
            lastPoll = now;
            polledLog = true;
            pollLog(now);
        }
        result.logFound = logFound;
        if (logState.fresh(now, rbmixxx::logTimeoutMs))
        {
            result.state = logState;
            result.transport = Transport::log;
        }
        else result.transport = Transport::none;
        return result;
    }

    void reset()
    {
        const std::lock_guard<std::mutex> lock(mutex);
        state = rbmixxx::State{};
        transport = Transport::none;
        midiMessages = 0;
        cc = rbmixxx::CcDecoder{};
        logState = rbmixxx::State{};
        lastLogStamp = 0;
        polledLog = false;
        logFound = false;
    }

private:
    void handleIncomingMidiMessage(juce::MidiInput*, const juce::MidiMessage& msg) override
    {
        const std::lock_guard<std::mutex> lock(mutex);
        ++midiMessages;
        rbmixxx::Frame frame;
        if (msg.isSysEx())
        {
            const auto size = msg.getSysExDataSize();
            if (size < 0 || !rbmixxx::decode(msg.getSysExData(), static_cast<std::size_t>(size), frame))
                return;
            transport = Transport::sysex;
        }
        else if (msg.isController())
        {
            if (!cc.accept(msg.getChannel(), msg.getControllerNumber(), msg.getControllerValue(), frame))
                return;
            transport = Transport::cc;
        }
        else return;
        state.accept(frame, juce::Time::getMillisecondCounter());
    }

    void pollLog(std::uint32_t now)
    {
        const auto home = juce::File::getSpecialLocation(juce::File::userHomeDirectory);
        const auto container = home.getChildFile("Library/Containers/org.mixxx.mixxx/Data/Library");
        auto file = container.getChildFile("Application Support/Mixxx/mixxx.log");
        if (!file.existsAsFile()) file = container.getChildFile("Logs/Mixxx/mixxx.log");
        if (!file.existsAsFile()) file = home.getChildFile("Library/Application Support/Mixxx/mixxx.log");
        if (!file.existsAsFile()) file = home.getChildFile("Library/Logs/Mixxx/mixxx.log");
        logFound = file.existsAsFile();
        if (!logFound) return;
        juce::FileInputStream stream(file);
        if (!stream.openedOk()) return;
        const auto size = stream.getTotalLength();
        if (size <= 0) return;
        constexpr int maxBytes = 65536;
        const auto count = static_cast<int>(juce::jmin<juce::int64>(size, maxBytes));
        if (!stream.setPosition(size - count)) return;
        std::array<char, maxBytes> bytes{};
        const int actual = stream.read(bytes.data(), count);
        const auto wallNow = juce::Time::currentTimeMillis();
        rbmixxx::LogFrame frame;
        if (actual > 0 && rbmixxx::decodeLog(std::string_view(bytes.data(), static_cast<std::size_t>(actual)),
                                              wallNow, frame)
            && frame.timestamp > lastLogStamp)
        {
            lastLogStamp = frame.timestamp;
            logState.accept(frame.frame, now - static_cast<std::uint32_t>(wallNow - frame.timestamp),
                            rbmixxx::logTimeoutMs);
        }
    }

    mutable std::mutex mutex;
    rbmixxx::State state, logState;
    rbmixxx::CcDecoder cc;
    Transport transport = Transport::none;
    unsigned int midiMessages = 0;
    std::uint32_t lastPoll = 0;
    std::int64_t lastLogStamp = 0;
    bool polledLog = false, logFound = false;
    std::unique_ptr<juce::MidiOutput> unusedSource;
    std::unique_ptr<juce::MidiInput> input;
};
