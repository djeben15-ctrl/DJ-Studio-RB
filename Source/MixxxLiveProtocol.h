#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace rbmixxx
{
// SysEx payload, excluding F0 and F7. 0x7D is the non-commercial MIDI
// manufacturer ID. RB/version distinguishes this private local test protocol.
constexpr std::size_t payloadSize = 18;
constexpr std::uint32_t timeoutMs = 1500;
constexpr unsigned char manufacturer = 0x7D;
constexpr unsigned char version = 1;

struct Deck
{
    bool loaded = false;
    bool playing = false; // Mixxx play_latched, not CUE and not an audibility claim.
    int fileBpm10 = 0, liveBpm10 = 0;
    int fileKey = 0, liveKey = 0; // ChromaticKey in Mixxx 2.4.2 (0 = unknown).
};

struct Frame
{
    std::array<Deck, 2> decks{};
};

inline bool decode(const unsigned char* bytes, std::size_t size, Frame& result)
{
    if (bytes == nullptr || size != payloadSize
            || bytes[0] != manufacturer || bytes[1] != 0x52
            || bytes[2] != 0x42 || bytes[3] != version)
        return false;
    for (std::size_t i = 0; i < size; ++i)
        if (bytes[i] > 0x7F) return false;

    Frame parsed;
    for (std::size_t d = 0; d != 2; ++d)
    {
        const auto* b = bytes + 4 + d * 7;
        if (b[0] > 3 || b[0] == 2 || b[5] > 24 || b[6] > 24)
            return false;
        auto& deck = parsed.decks[d];
        deck.loaded = (b[0] & 1) != 0;
        deck.playing = (b[0] & 2) != 0;
        deck.fileBpm10 = b[1] | (b[2] << 7);
        deck.liveBpm10 = b[3] | (b[4] << 7);
        deck.fileKey = b[5];
        deck.liveKey = b[6];
        if (!deck.loaded && (deck.fileBpm10 || deck.liveBpm10 || deck.fileKey || deck.liveKey))
            return false;
    }
    result = parsed;
    return true;
}

// Source: mixxx 2.4.2 src/proto/keys.proto. Numeric order is chromatic,
// not Camelot order. Never display an invalid value as a real key.
inline const char* camelot(int key)
{
    static constexpr const char* names[] = {
        "?", "8B", "3B", "10B", "5B", "12B", "7B", "2B", "9B", "4B", "11B", "6B", "1B",
        "5A", "12A", "7A", "2A", "9A", "4A", "11A", "6A", "1A", "8A", "3A", "10A"
    };
    return key >= 0 && key <= 24 ? names[key] : "?";
}

struct State
{
    Frame frame;
    int active = -1; // Most recent unambiguous PLAY, not crossfader/audibility.
    std::uint32_t lastSeen = 0;
    bool received = false;

    bool fresh(std::uint32_t now) const
    {
        return received && (now - lastSeen) < timeoutMs;
    }

    void accept(const Frame& next, std::uint32_t now)
    {
        if (!fresh(now))
            *this = State{};
        const bool a = next.decks[0].playing, b = next.decks[1].playing;
        if (a != b)
            active = a ? 0 : 1;
        else if (!a)
            active = -1;
        else
        {
            const bool newA = !frame.decks[0].playing;
            const bool newB = !frame.decks[1].playing;
            // Both starting at once is ambiguous; do not invent which came first.
            if (newA != newB) active = newA ? 0 : 1;
            else if (newA && newB) active = -1;
        }
        frame = next;
        lastSeen = now;
        received = true;
    }
};
}
