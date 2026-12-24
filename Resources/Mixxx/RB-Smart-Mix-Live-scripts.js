// RB Smart Mix Live, read-only mapping for Mixxx 2.4.2.
// No Mixxx control is changed. No audio, track names, paths or Internet access.
var RBSmartMixLive = {
    timer: 0,
    connections: [],

    // Unknown/unavailable values are transmitted as zero, not guessed.
    bpm10: function(value) {
        if (typeof value !== "number" || !isFinite(value) || value <= 0 || value > 1638.3) return 0;
        return Math.round(value * 10);
    },
    key: function(value) {
        return typeof value === "number" && isFinite(value) && value === Math.floor(value)
            && value >= 1 && value <= 24 ? value : 0;
    },
    // A snapshot always contains both decks. MIDI SysEx data are 7-bit bytes.
    deck: function(group) {
        var loaded = engine.getValue(group, "track_loaded") === 1;
        if (!loaded) return [0, 0, 0, 0, 0, 0, 0];
        // play_latched was introduced in Mixxx 2.3; unlike play it excludes CUE preview.
        var playing = engine.getValue(group, "play_latched") === 1;
        var fileBpm = RBSmartMixLive.bpm10(engine.getValue(group, "file_bpm"));
        var liveBpm = RBSmartMixLive.bpm10(engine.getValue(group, "bpm"));
        return [1 + (playing ? 2 : 0), fileBpm & 127, (fileBpm >> 7) & 127,
            liveBpm & 127, (liveBpm >> 7) & 127,
            RBSmartMixLive.key(engine.getValue(group, "file_key")), RBSmartMixLive.key(engine.getValue(group, "key"))];
    },
    send: function() {
        var packet = [0xF0, 0x7D, 0x52, 0x42, 1]
            .concat(RBSmartMixLive.deck("[Channel1]"), RBSmartMixLive.deck("[Channel2]"), [0xF7]);
        midi.sendSysexMsg(packet, packet.length);
    },
    init: function() {
        RBSmartMixLive.shutdown();
        var self = RBSmartMixLive;
        var send = function() { self.send(); };
        ["[Channel1]", "[Channel2]"].forEach(function(group) {
            ["play_latched", "track_loaded"].forEach(function(control) {
                var connection = engine.makeConnection(group, control, send);
                if (connection) self.connections.push(connection);
            });
        });
        self.timer = engine.beginTimer(250, send);
        self.send();
    },
    shutdown: function() {
        var self = RBSmartMixLive;
        if (self.timer) engine.stopTimer(self.timer);
        self.timer = 0;
        self.connections.forEach(function(connection) { connection.disconnect(); });
        self.connections = [];
    }
};
