import test from 'node:test';
import assert from 'node:assert/strict';
import { sharingTime } from './sharing-clock.mjs';
const info = { enabled: true, elapsedMs: 5000, remainingMs: 3000, sampledAt: 10000 };
test('elapsed and countdown advance from phone observation without wall clock synchronization', () => { assert.equal(sharingTime(info, 11000), '已共享 00:00:06 · 剩余 00:00:02'); });
test('expiry waits for confirmed stop; stale/offline metadata is not current sharing', () => { assert.match(sharingTime(info, 14000), /已到期/); assert.equal(sharingTime(info, 26000), '共享时间待同步'); assert.equal(sharingTime(info, 10000, false), '共享时间待同步'); });
test('unlimited and legacy metadata', () => { assert.equal(sharingTime({ ...info, remainingMs: -1 }, 11000), '已共享 00:00:06'); assert.equal(sharingTime(null, 11000), ''); });
