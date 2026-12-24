#include "MixxxLiveProtocol.h"
#include <array>
#include <cassert>
#include <cstring>
#include <iostream>

int main()
{
    using namespace rbmixxx;
    // Same fixture as JS mapping test: 128/130 BPM, C major/A minor on A;
    // B loaded but paused, 95 BPM, D minor.
    const std::array<unsigned char, payloadSize> packet{
        0x7D, 0x52, 0x42, 1, 3, 0, 10, 20, 10, 1, 22, 1, 54, 7, 54, 7, 15, 15
    };
    Frame f;
    assert(decode(packet.data(), packet.size(), f));
    assert(f.decks[0].playing && f.decks[0].loaded);
    assert(f.decks[0].fileBpm10 == 1280 && f.decks[0].liveBpm10 == 1300);
    assert(f.decks[0].fileKey == 1 && f.decks[0].liveKey == 22);
    assert(f.decks[1].loaded && !f.decks[1].playing && f.decks[1].fileBpm10 == 950);
    assert(std::strcmp(camelot(1), "8B") == 0 && std::strcmp(camelot(22), "8A") == 0);
    assert(std::strcmp(camelot(15), "7A") == 0 && std::strcmp(camelot(25), "?") == 0);
    auto bad = packet;
    bad[3] = 2;
    assert(!decode(bad.data(), bad.size(), f));
    bad = packet; bad[4] = 2; assert(!decode(bad.data(), bad.size(), f));
    bad = packet; bad[9] = 25; assert(!decode(bad.data(), bad.size(), f));
    bad = packet; bad[5] = 128; assert(!decode(bad.data(), bad.size(), f));
    bad = packet; bad[4] = 0; assert(!decode(bad.data(), bad.size(), f));
    assert(!decode(packet.data(), packet.size() - 1, f));
    assert(!decode(nullptr, packet.size(), f));
    assert(f.decks[0].playing); // failed packets cannot overwrite last valid frame

    CcDecoder cc;
    for (std::size_t i = 0; i < packet.size(); ++i)
        assert(cc.accept(16, 100 + int(i), packet[i], f) == (i + 1 == packet.size()));
    assert(f.decks[0].playing && f.decks[0].liveBpm10 == 1300);
    assert(!cc.accept(16, 100, packet[0], f));
    assert(!cc.accept(16, 102, packet[2], f)); // incomplete/out of order
    for (std::size_t i = 1; i < packet.size(); ++i)
        assert(!cc.accept(16, 100 + int(i), packet[i], f));
    for (std::size_t i = 0; i < packet.size(); ++i)
        assert(!cc.accept(15, 100 + int(i), packet[i], f));

    constexpr std::int64_t timestamp = 1798123456789;
    const std::string_view line = "[Controller] RBMIXLIVE1:1798123456789:7d52420103000a140a011601360736070f0f\n";
    LogFrame log;
    assert(decodeLog(line, timestamp + 1000, log));
    assert(log.timestamp == timestamp && log.frame.decks[0].liveBpm10 == 1300);
    assert(!decodeLog(line, timestamp + logTimeoutMs, log));
    assert(!decodeLog(line, timestamp - 1, log));
    assert(!decodeLog(line.substr(0, line.size() - 2), timestamp, log));
    assert(!decodeLog("RBMIXLIVE1:1798123456789:zz52420103000a140a011601360736070f0f\n", timestamp, log));
    assert(!decodeLog("other log line\n", timestamp, log));

    State s;
    assert(!s.fresh(0));
    s.accept(f, 100);
    assert(s.active == 0 && s.fresh(1599) && !s.fresh(1600));
    f.decks[1].playing = true;
    s.accept(f, 350);
    assert(s.active == 1); // B PLAY while A stays playing
    s.accept(f, 600);
    assert(s.active == 1); // heartbeat cannot change active
    f.decks[1].playing = false;
    s.accept(f, 850);
    assert(s.active == 0);
    f.decks[0].playing = false;
    s.accept(f, 1100);
    assert(s.active == -1);
    f.decks[0].playing = f.decks[1].playing = true;
    s.accept(f, 1350);
    assert(s.active == -1); // simultaneous PLAY is ambiguous
    s.accept(f, 4000);
    assert(s.active == -1); // reconnect with both playing must not invent order
    f.decks[0].playing = false;
    s.accept(f, UINT32_MAX - 100);
    assert(s.active == 1 && s.fresh(120)); // monotonic counter wrap
    std::cout << "Mixxx Live protocol/PLAY tests passed\n";
}
