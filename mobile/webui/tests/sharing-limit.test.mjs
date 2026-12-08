import test from 'node:test';
import assert from 'node:assert/strict';
import { sharingLimitClock } from '../src/sharing-limit.mjs';
const sharing = { enabled: true, timing: { limitMinutes: 30, elapsedMs: 5000, remainingMs: 3000 } };
test('unlimited and stopped sharing have no visible clock', () => {
  for (const stale of [true, false]) assert.equal(sharingLimitClock({ ...sharing, timing: { ...sharing.timing, limitMinutes: 0, remainingMs: -1 } }, 4000, stale), null);
  assert.equal(sharingLimitClock({ ...sharing, enabled: false }, 1000, false), null);
});
test('timed sharing advances until expiry without claiming confirmed stop', () => {
  assert.deepEqual(sharingLimitClock(sharing, 1000, false), { state: 'active', elapsedMs: 6000, remainingMs: 2000 });
  assert.equal(sharingLimitClock(sharing, 4000, false).state, 'expired');
});
test('stale or malformed observations do not show a live countdown', () => {
  for (const age of [11000, -1, NaN]) assert.equal(sharingLimitClock(sharing, age, false).state, 'stale');
  assert.equal(sharingLimitClock(sharing, 1000, true).state, 'stale');
  assert.equal(sharingLimitClock({ ...sharing, timing: { ...sharing.timing, remainingMs: -1 } }, 1000, false).state, 'stale');
});
