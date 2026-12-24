#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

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

// Conventional 3-byte CC messages provide an alternative to SysEx on CoreMIDI.
// A complete ordered frame is required, including the same protocol signature.
struct CcDecoder
{
    std::array<unsigned char, payloadSize> bytes{};
    std::size_t next = 0;
    bool accept(int channel, int controller, int value, Frame& frame)
    {
        if (channel != 16 || controller < 100 || controller >= 100 + int(payloadSize))
            return false;
        if (controller == 100) next = 0;
        if (value < 0 || value > 127 || controller != 100 + int(next))
        {
            next = 0;
            return false;
        }
        bytes[next++] = static_cast<unsigned char>(value);
        if (next != payloadSize) return false;
        next = 0;
        return decode(bytes.data(), bytes.size(), frame);
    }
};

constexpr std::uint32_t logTimeoutMs = 3000;
struct LogFrame
{
    Frame frame;
    std::int64_t timestamp = 0;
};

// Only explicitly tagged numeric telemetry is consumed, never track paths or titles.
inline bool decodeLog(std::string_view tail, std::int64_t now, LogFrame& result)
{
    constexpr std::string_view tag = "RBMIXLIVE1:";
    const auto pos = tail.rfind(tag);
    if (pos == std::string_view::npos) return false;
    auto data = tail.substr(pos + tag.size());
    constexpr std::size_t len = 14 + 2 * payloadSize;
    if (data.size() <= len || data[13] != ':'
        || (data[len] != '\n' && data[len] != '\r' && data[len] != '"' && data[len] != ' '))
        return false;
    std::int64_t stamp = 0;
    for (std::size_t i = 0; i < 13; ++i)
    {
        if (data[i] < '0' || data[i] > '9') return false;
        stamp = stamp * 10 + data[i] - '0';
    }
    if (stamp > now || now - stamp >= logTimeoutMs) return false;
    const auto hex = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    std::array<unsigned char, payloadSize> bytes{};
    for (std::size_t i = 0; i < payloadSize; ++i)
    {
        const int a = hex(data[14 + 2 * i]), b = hex(data[15 + 2 * i]);
        if (a < 0 || b < 0) return false;
        bytes[i] = static_cast<unsigned char>(a * 16 + b);
    }
    Frame parsed;
    if (!decode(bytes.data(), bytes.size(), parsed)) return false;
    result = {parsed, stamp};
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

    bool fresh(std::uint32_t now, std::uint32_t timeout = timeoutMs) const
    {
        return received && (now - lastSeen) < timeout;
    }

    void accept(const Frame& next, std::uint32_t now, std::uint32_t timeout = timeoutMs)
    {
        if (!fresh(now, timeout))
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
