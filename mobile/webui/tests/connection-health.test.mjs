import test from 'node:test';
import assert from 'node:assert/strict';
import { rates, peerQuality, duration, size } from '../src/connection-health-model.mjs';
import { createClient } from '../src/api.mjs';

test('rates require consecutive fresh samples from the same mount', () => {
  const old = { id: 'a', sampleMs: 1000, receivedBytes: 20, sentBytes: 10 }, next = { id: 'a', receivedBytes: 2068, sentBytes: 1034 };
  assert.deepEqual(rates(old, next, 3000), { received: 1024, sent: 512 });
  for (const [previous, current, stamp] of [[null, next, 3000], [old, { ...next, id: 'b' }, 3000], [old, next, 1000], [old, next, 17001], [old, { ...next, receivedBytes: 0 }, 3000]]) assert.equal(rates(previous, current, stamp), null);
  assert.equal(size(0), '0 B');assert.equal(duration(120000), '2 分 0 秒');
});
test('missing, expired or degraded peer metrics cannot be shown as direct', () => {
  const mesh = { observedAt: 1000, peers: [{ ip: '10.0.0.2', path: 'direct', latency: 12.3 }] };
  assert.deepEqual(peerQuality(mesh, '10.0.0.2', true, 2000), { path: '直连', latency: '12.3 ms' });
  for (const [value, fresh, now] of [[mesh, false, 2000], [mesh, true, 20000], [{ ...mesh, statusDegraded: true }, true, 2000], [{}, true, 2000]]) assert.deepEqual(peerQuality(value, '10.0.0.2', fresh, now), { path: '路径待确认', latency: '—' });
});
test('event clearing is separate from commands and sharing; diagnostics cannot enable sharing', async () => {
  const client = createClient({ preview: true, usbPreview: true, historyPreview: true });
  await client.request('create-mesh');await client.request('set-sharing', { enabled: true });
  const events = await client.request('connection-events');assert.equal(events.entries.length, 4);
  await client.request('clear-events');const result = await client.request('status');
  assert.equal(result.history.count, 125);assert.equal(result.sharing.enabled, true);assert.equal(result.events.count, 0);
  await assert.rejects(client.request('connection-events', { before: 3, epoch: events.epoch }));
  await client.request('set-sharing', { enabled: false });await client.request('diagnostics');
  assert.equal((await client.request('status')).sharing.enabled, false);
});
