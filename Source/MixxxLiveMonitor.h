#pragma once

#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_core/juce_core.h>
#include <memory>
#include <mutex>
#include "MixxxLiveProtocol.h"

// Opens a local virtual CoreMIDI pair only. Never opens a physical device,
// sends commands to Mixxx, reads audio, or writes to Mixxx's library.
class MixxxLiveMonitor final : private juce::MidiInputCallback
{
public:
    static constexpr const char* portName = "RB Smart Mix Live";

    ~MixxxLiveMonitor() override
    {
        if (input) input->stop();
        input.reset();
        unusedSource.reset();
    }

    bool open()
    {
        if (input && unusedSource) return true;
        // PortMidi in Mixxx 2.4.2 enumerates inputs and pairs matching outputs.
        // A destination alone is not listed, so also create a matching, silent
        // source. The input callback receives Mixxx's output on the destination.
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

    rbmixxx::State snapshot() const
    {
        const std::lock_guard<std::mutex> lock(mutex);
        return state;
    }

    void reset()
    {
        const std::lock_guard<std::mutex> lock(mutex);
        state = rbmixxx::State{};
    }

private:
    // The callback only parses a fixed-size frame and copies small state.
    // All UI and recommendation activity stays on the message thread.
    void handleIncomingMidiMessage(juce::MidiInput*, const juce::MidiMessage& msg) override
    {
        if (!msg.isSysEx()) return;
        rbmixxx::Frame frame;
        const auto size = msg.getSysExDataSize();
        if (size < 0 || !rbmixxx::decode(msg.getSysExData(), static_cast<std::size_t>(size), frame))
            return;
        const std::lock_guard<std::mutex> lock(mutex);
        state.accept(frame, juce::Time::getMillisecondCounter());
    }

    mutable std::mutex mutex;
    rbmixxx::State state;
    std::unique_ptr<juce::MidiOutput> unusedSource;
    std::unique_ptr<juce::MidiInput> input;
};
