"use strict";
const assert = require("node:assert/strict");
const fs = require("node:fs");
const vm = require("node:vm");
const path = require("node:path");

const values = {
    "[Channel1]": { track_loaded:1, play_latched:1, play:1, file_bpm:128, bpm:130, file_key:1, key:22 },
    "[Channel2]": { track_loaded:1, play_latched:0, play:1, file_bpm:95, bpm:95, file_key:15, key:15 }
};
const frames = [];
const cc = [];
const warnings = [];
const slots = new Map();
const timers = new Map();
let nextTimer = 1;
const sandbox = {
    console: { warn: line => warnings.push(line) },
    engine: {
        getValue: (deck, key) => values[deck][key],
        setValue: () => { throw Error("READ ONLY"); },
        makeConnection: (deck, key, fn) => {
            const id = deck + key;
            slots.set(id, fn);
            return { disconnect: () => slots.delete(id) };
        },
        beginTimer: (interval, callback) => {
            assert.equal(interval, 250); const id = nextTimer++; timers.set(id, callback); return id;
        },
        stopTimer: id => timers.delete(id)
    },
    midi: {
        sendShortMsg: (status, control, value) => cc.push([status, control, value]),
        sendSysexMsg: (data, size) => {
            assert.equal(data.length, size);
            frames.push(Array.from(data));
        }
    }
};
vm.createContext(sandbox);
vm.runInContext(fs.readFileSync(path.join(__dirname, "../Resources/Mixxx/RB-Smart-Mix-Live-scripts.js"), "utf8"), sandbox);
const mapping = sandbox.RBSmartMixLive;
mapping.init();
assert.equal(timers.size, 1);
assert.equal(slots.size, 4);
assert.deepEqual(frames.at(-1), [0xF0,0x7D,0x52,0x42,1,3,0,10,20,10,1,22,1,54,7,54,7,15,15,0xF7]);
assert.deepEqual(cc, frames.at(-1).slice(1, -1).map((value, i) => [0xBF, 100 + i, value]));
assert.match(warnings[0], /2\.3\.1 iniciado/);
assert.match(warnings[1], /^RBMIXLIVE1:[0-9]{13}:7d52420103000a140a011601360736070f0f$/);
// B's play flag is on because of CUE preview, but play_latched remains off.
assert.equal(frames.at(-1)[12], 1);
values["[Channel2]"].play_latched = 1;
slots.get("[Channel2]play_latched")();
assert.equal(frames.at(-1)[12], 3);
values["[Channel1]"].track_loaded = 0;
slots.get("[Channel1]track_loaded")();
assert.deepEqual(frames.at(-1).slice(5,12), [0,0,0,0,0,0,0]);
values["[Channel2]"].bpm = NaN;
values["[Channel2]"].key = 25;
timers.values().next().value();
assert.deepEqual(frames.at(-1).slice(15,19), [0,0,15,0]);
const detachedInit = mapping.init;
detachedInit(); // no duplicate timers, even without a bound this
assert.equal(timers.size, 1);
assert.equal(slots.size, 4);
const detachedShutdown = mapping.shutdown;
detachedShutdown();
assert.equal(timers.size, 0);
assert.equal(slots.size, 0);
console.log("Mixxx 2.4.2 read-only mapping tests passed");
