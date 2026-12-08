import test from 'node:test';
import assert from 'node:assert/strict';
import { sharingTime } from '../../src/sharing-clock.mjs';
const info = { enabled: true, elapsedMs: 5000, remainingMs: 3000, sampledAt: 10000 };
test('elapsed and countdown advance from phone observation without wall clock synchronization', () => { assert.deepEqual(sharingTime(info, 11000), { state: 'active', elapsed: '00:00:06', remaining: '00:00:02', label: '' }); });
test('expiry waits for confirmed stop; stale/offline metadata is not current sharing', () => { assert.equal(sharingTime(info, 14000).state, 'expired'); assert.equal(sharingTime(info, 26000).state, 'stale'); assert.equal(sharingTime(info, 10000, false).state, 'stale'); });
test('unlimited sharing never shows elapsed, countdown or stale clock', () => { for (const now of [11000, 26000]) for (const fresh of [true, false]) assert.equal(sharingTime({ ...info, remainingMs: -1, limitMinutes: 0 }, now, fresh), null); assert.equal(sharingTime(null, 11000), null); });
test('stopped sharing hides clock and malformed observations never render NaN', () => { assert.equal(sharingTime({ ...info, enabled: false }, 11000), null); assert.equal(sharingTime({ ...info, remainingMs: undefined }, 11000).state, 'stale'); });
