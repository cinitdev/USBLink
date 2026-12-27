import test from 'node:test';
import assert from 'node:assert/strict';
import { createInvoker } from '../../src/native.mjs';

test('WebView2 responses stay bound to the page and the original operation', async () => {
  const sent = [];
  let reply;
  const invoke = createInvoker({
    addEventListener(name, callback) { assert.equal(name, 'message'); reply = callback; },
    postMessage(request) { sent.push(request); }
  });
  const first = invoke('attach_devices', { host: '127.40.3.4' });
  const second = invoke('get_mesh_status');
  reply({ data: { id: 'another-page:1', result: true } });
  reply({ data: { id: sent[1].id, result: { running: true } } });
  reply({ data: { id: sent[0].id, error: '未确认挂载' } });
  reply({ data: { id: sent[0].id, result: true } });
  await assert.rejects(first, e => e === '未确认挂载');
  assert.deepEqual(await second, { running: true });
  assert.deepEqual(sent.map(x => x.command), ['attach_devices', 'get_mesh_status']);
});
