import test from 'node:test';
import assert from 'node:assert/strict';
import { makeCommand, hasBridge, callNative, createClient } from '../src/api.mjs';
import { readHistoryPage } from '../src/history-model.mjs';

test('selecting EasyTier preserves pairing, stays offline and never starts a second network', async () => {
  const client = createClient({ preview: true, usbPreview: true });
  assert.equal((await client.request('status')).mesh.engine, 'vnt');
  await client.request('create-mesh');
  const code = (await client.request('pairing-code')).code;
  let s = await client.request('set-network-engine', {engine:'easytier'});
  assert.equal(s.mesh.engine, 'easytier');
  assert.equal(s.mesh.running, false);
  assert.equal(s.sharing.enabled, false);
  await assert.rejects(client.request('set-network-engine', {engine:'unsupported'}), /不支持/);
  s = await client.request('set-sharing-mode', {mode:'lan'});
  assert.equal(s.mesh.engine, 'easytier');
  assert.equal((await client.request('pairing-code')).code,code);
  assert.equal((await client.request('set-network-engine', {engine:'vnt'})).mesh.engine, 'vnt');
});

test('pending snapshot is distinct from a confirmed status or an operation failure', async () => {
  const scope = { ksu: { exec(command, options, callback) {
    queueMicrotask(() => scope[callback](1, JSON.stringify({ ok: false, code: 'STATUS_PENDING', error: '同步中' }), ''));
  } } };
  await assert.rejects(callNative('status', {}, scope), { code: 'STATUS_PENDING', message: '同步中' });
  await assert.rejects(callNative('set-sharing', { enabled: false }, scope), error => error.message === '同步中' && !error.code);
});

test('untrusted Unicode input reaches shell only as base64', () => {
  const payload = { code: "手机'; $(touch /data/fail) `id`\n\"网络" };
  const command = makeCommand('join-mesh', payload);
  const match = command.match(/^\/data\/adb\/modules\/usblink-mobile\/bin\/usblinkctl join-mesh '([A-Za-z0-9+/=]+)'$/);
  assert.ok(match);
  assert.deepEqual(JSON.parse(Buffer.from(match[1], 'base64').toString('utf8')), payload);
  assert.throws(() => makeCommand('status; reboot', {}), /不支持/);
  assert.throws(() => makeCommand('join-mesh', { code: 'a'.repeat(9000) }), /过长/);
});

test('ordinary browser cannot control service or pretend success', async () => {
  assert.equal(hasBridge({}), false);
  const client = createClient({ scope: {}, disconnectPreview: true });
  assert.equal(client.available, false);
  await assert.rejects(client.request('status'), /普通浏览器无法控制/);
  await assert.rejects(createClient({ scope: {}, historyPreview: true }).request('history'), /普通浏览器无法控制/);
  await assert.rejects(createClient({ scope: {}, networkPreview: 'degraded' }).request('status'), /普通浏览器无法控制/);
});

test('sharing mode uses the existing native command channel with exact arguments', () => {
  for(const mode of ['auto','lan']) {
    const command=makeCommand('set-sharing-mode',{mode});
    const encoded=command.match(/set-sharing-mode '([A-Za-z0-9+/=]+)'$/)?.[1];
    assert.deepEqual(JSON.parse(Buffer.from(encoded,'base64').toString('utf8')),{mode});
  }
});

test('degraded network observations are distinct from active sharing and cannot undo explicit off', async () => {
  const client = createClient({ preview: true, usbPreview: true, networkPreview: 'degraded' });
  await client.request('create-mesh');
  let status = await client.request('set-sharing', { enabled: true });
  assert.equal(status.sharing.active, true);
  assert.equal(status.appSession.ready, true);
  assert.equal(status.mesh.statusDegraded, true);
  assert.equal(status.mesh.running, false, 'unconfirmed relay cannot be reported connected');
  assert.deepEqual(status.mesh.peers, []);
  assert.match(status.mesh.problem, /共享保持运行/);
  status = await client.request('set-sharing', { enabled: false });
  assert.equal(status.sharing.active, false);
  assert.equal(status.mesh.paused, true);
  assert.equal(status.mesh.statusDegraded, false);
});

test('history pages and clear preserve sharing and reject stale cursors', async () => {
  const client = createClient({ preview: true, usbPreview: true, historyPreview: true });
  await client.request('create-mesh');
  let status = await client.request('set-sharing', { enabled: true });
  assert.equal(status.history.count, 125);
  assert.equal(status.history.limit, 200);
  const epoch = status.history.epoch;
  const read = payload => client.request('history', payload);
  const first = await readHistoryPage(read, { before: 0, epoch, filter: 'all', query: '' }, status.history);
  assert.equal(first.entries.length, 50);
  const older = await readHistoryPage(read, { before: first.entries.at(-1).id, epoch, filter: 'all', query: '' });
  assert.equal(older.entries.length, 50); assert.equal(older.hasMore, true);
  const last = await readHistoryPage(read, { before: older.entries.at(-1).id, epoch, filter: 'all', query: '' });
  assert.equal(last.entries.length, 25); assert.equal(last.hasMore, false);
  assert.ok(first.entries.every(item => item.partial && !item.response?.stdout));
  const detail = await client.request('history', { epoch, id: first.entries[0].id });
  assert.equal(detail.detail, true); assert.equal(detail.entries[0].partial, false);
  assert.ok(detail.entries[0].response);
  assert.equal(new Set([...first.entries, ...older.entries, ...last.entries].map(item => item.id)).size, 125);
  status = await client.request('clear-history');
  assert.equal(status.sharing.active, true); assert.equal(status.mesh.running, true);
  assert.equal(status.history.count, 0); assert.deepEqual(status.history.entries, []);
  await assert.rejects(client.request('history', { before: 5, epoch }), /历史记录已更新/);
});

test('native callback uses official errno/stdout contract and cleans up', async () => {
  const scope = { ksu: { exec(command, options, callback) {
    assert.equal(options, '{}');
    assert.match(command, /usblink-mobile/);
    queueMicrotask(() => scope[callback](0, JSON.stringify({ ok: true, data: { value: 1 } }), ''));
  } } };
  assert.deepEqual(await callNative('status', {}, scope), { value: 1 });
  assert.deepEqual(Object.keys(scope), ['ksu']);
});

test('legacy exec-only host keeps three-argument compatibility without retrying a denied operation', async () => {
  let calls = 0;
  // Models the Java-injected KsuWebUI interface, which also exposes other exec overloads.
  const scope = { ksu: { exec(...args) {
    calls++;
    assert.equal(args.length, 3, 'Never fall back to synchronous exec or resubmit a mutation');
    const [command, options, callback] = args;
    assert.equal(options, '{}');
    assert.match(command, /usblinkctl set-sharing '[A-Za-z0-9+/=]+'$/);
    queueMicrotask(() => scope[callback](1, '', 'su: denied PRIVATE_SENTINEL'));
  } } };
  assert.equal(hasBridge(scope), true);
  await assert.rejects(callNative('set-sharing', { enabled: true }, scope), error => {
    assert.match(error.message, /KsuWebUI.*授权/);
    assert.doesNotMatch(error.message, /PRIVATE_SENTINEL/);
    return true;
  });
  assert.equal(calls, 1);
  assert.deepEqual(Object.keys(scope), ['ksu']);
});

function spawnHost() {
  let callback, calls = 0, execCalls = 0;
  const scope = { ksu: {
    spawn(command, args, options, name) {
      calls++; callback = name;
      assert.match(command, /^\/data\/adb\/modules\/usblink-mobile\/bin\/usblinkctl /);
      assert.equal(args, '[]'); assert.equal(options, '{}');
    },
    exec() { execCalls++; throw new Error('must not replay through exec'); },
  } };
  return { scope, receiver: () => scope[callback], counts: () => [calls, execCalls] };
}

test('native spawn returns before completion, assembles lines and never calls blocking exec', async () => {
  const host = spawnHost();
  let done = false;
  const result = callNative('set-sharing', { enabled: true }, host.scope).then(value => { done = true; return value; });
  await new Promise(resolve => setTimeout(resolve, 0));
  assert.equal(done, false, 'event loop can run while the native command is pending');
  for (const line of ['{', '"ok":true,', '"data":{"model":"手机","text":"hello\\nworld"}', '}']) host.receiver().stdout.emit('data', line);
  host.receiver().stderr.emit('data', 'PRIVATE_SENTINEL');
  assert.equal(done, false, 'stdout alone does not confirm command completion');
  host.receiver().emit('exit', 0);
  assert.deepEqual(await result, { model: '手机', text: 'hello\nworld' });
  assert.deepEqual(host.counts(), [1, 0]);
  assert.deepEqual(Object.keys(host.scope), ['ksu']);
});

test('spawn-only hosts are recognized and backend denial is preserved through exit then error', async () => {
  const host = spawnHost(); delete host.scope.ksu.exec;
  assert.equal(hasBridge(host.scope), true);
  const result = callNative('set-sharing', { enabled: true }, host.scope);
  host.receiver().stdout.emit('data', '{"ok":false,"error":"请先开启 USB 调试"}');
  host.receiver().emit('exit', 1);
  host.receiver().emit('error', { exitCode: 1, message: 'PRIVATE_SENTINEL' });
  await assert.rejects(result, /请先开启 USB 调试/);
  assert.deepEqual(host.counts(), [1, 0]);
  assert.deepEqual(Object.keys(host.scope), ['ksu']);
});

test('spawn errors and synchronous bridge exceptions never expose native details or retry', async () => {
  for (const synchronous of [false, true]) {
    const host = spawnHost();
    if (synchronous) {
      const native = host.scope.ksu.spawn;
      host.scope.ksu.spawn = (...args) => { native(...args); throw new Error('PRIVATE_SENTINEL'); };
    }
    const result = callNative('set-sharing', { enabled: false }, host.scope);
    if (!synchronous) host.receiver().emit('error', { message: 'PRIVATE_SENTINEL', exitCode: -1 });
    await assert.rejects(result, error => {
      assert.doesNotMatch(error.message, /PRIVATE_SENTINEL/); return true;
    });
    host.receiver().stdout.emit('data', '{"ok":true,"data":{}}');
    host.receiver().emit('exit', 0);
    assert.deepEqual(host.counts(), [1, 0]);
    assert.deepEqual(Object.keys(host.scope), ['ksu']);
  }
});

test('spawn timeout ignores late output and completion without replaying a sharing operation', async () => {
  const host = spawnHost();
  await assert.rejects(callNative('set-sharing', { enabled: true }, host.scope, 5), /操作结果尚未确认/);
  host.receiver().stdout.emit('data', '{"ok":true,"data":{}}');
  host.receiver().stderr.emit('data', 'PRIVATE_SENTINEL');
  host.receiver().emit('exit', 1);
  host.receiver().emit('error', { exitCode: 1 });
  assert.deepEqual(host.counts(), [1, 0]);
  assert.deepEqual(Object.keys(host.scope), ['ksu']);
});

test('spawn rejects oversized or malformed replies instead of confirming success', async () => {
  for (const oversized of [false, true]) {
    const host = spawnHost();
    const result = callNative('status', {}, host.scope);
    host.receiver().stdout.emit('data', oversized ? 'a'.repeat(128 * 1024) : 'PRIVATE_SENTINEL');
    host.receiver().emit('exit', 0);
    await assert.rejects(result, oversized ? /过长/ : /无法识别/);
    assert.deepEqual(host.counts(), [1, 0]);
    assert.deepEqual(Object.keys(host.scope), ['ksu']);
  }
});

test('backend failures are surfaced without raw shell stderr or invalid JSON', async () => {
  const scope = { ksu: { exec(command, options, callback) { queueMicrotask(() => scope[callback](1, JSON.stringify({ ok: false, error: '未开启共享' }), 'private shell output')); } } };
  await assert.rejects(callNative('set-sharing', { enabled: true }, scope), /未开启共享/);
  scope.ksu.exec = (command, options, callback) => queueMicrotask(() => scope[callback](0, 'malformed secret output', ''));
  await assert.rejects(callNative('status', {}, scope), /无法识别/);
});

test('late native callback after timeout does not resolve an unconfirmed operation', async () => {
  let callback;
  const scope = { ksu: { exec(command, options, name) { callback = name; } } };
  await assert.rejects(callNative('set-sharing', { enabled: false }, scope, 5), /操作结果尚未确认/);
  assert.equal(typeof scope[callback], 'function');
  scope[callback](0, '{"ok":true,"data":{}}', '');
  assert.equal(scope[callback], undefined);
});

test('explicit demo uses TCP mode, resets intent on leave, and revokes on stop', async () => {
  const client = createClient({ preview: true, scope: {} });
  let status = await client.request('set-sharing', { enabled: true });
  assert.equal(status.sharing.enabled, true);
  assert.equal(status.sharing.active, false);
  assert.equal(status.sharing.state, 'waiting_network');
  status = await client.request('create-mesh');
  assert.equal(status.sharing.active, true);
  assert.equal(status.debug.mode, 'system-tcp');
  assert.equal(status.debug.connectAddress, '10.126.126.1:3242');
  status = await client.request('set-sharing', { enabled: false });
  assert.equal(status.sharing.active, false);
  assert.equal(status.debug.connectAddress, '');
  assert.equal(status.debug.enabled, false);
  assert.equal(status.mesh.running, false);
  assert.equal(status.mesh.paused, true);
  assert.equal(status.mesh.configured, true);
  assert.equal(status.appSession.ready, false);
  await assert.rejects(client.request('set-pairing', { port: -1 }), /不支持/);
  await client.request('set-sharing', { enabled: true });
  status = await client.request('leave-mesh');
  assert.equal(status.sharing.enabled, false);
});

test('saved preview network stays offline until sharing, retaining pairing across toggles', async () => {
  const client = createClient({ preview: true, usbPreview: true, scope: {} });
  let status = await client.request('create-mesh');
  const code = (await client.request('pairing-code')).code;
  assert.equal(status.mesh.configured, true);
  assert.equal(status.mesh.running, false);
  assert.equal(status.mesh.paused, true);
  status = await client.request('set-sharing', { enabled: true });
  assert.equal(status.sharing.active, true);
  assert.equal(status.mesh.running, true);
  assert.equal(status.mesh.paused, false);
  await assert.rejects(client.request('set-network-engine', { engine: 'easytier' }), /关闭共享/);
  status = await client.request('set-sharing', { enabled: false });
  assert.equal(status.mesh.localIp, '');
  assert.equal(status.mesh.running, false);
  assert.equal((await client.request('pairing-code')).code, code);
  await assert.rejects(client.request('set-relay', { relay: 'tcp://example.org:11010' }), /不支持/);
  status = await client.request('set-sharing-mode', { mode: 'lan' });
  assert.equal(status.mesh.running, false);
  status = await client.request('set-sharing', { enabled: true });
  assert.equal(status.mesh.running, true);
  assert.equal(status.mesh.backend, 'LAN');
  assert.equal((await client.request('pairing-code')).code, code);
});

test('LAN preview keeps sharing ready without a relay and stops discovery on explicit off', async () => {
  const client = createClient({ preview: true, usbPreview: true, networkPreview: 'lan', scope: {} });
  await client.request('create-mesh');
  const before = (await client.request('pairing-code')).code;
  let status = await client.request('set-sharing', { enabled: true });
  assert.equal(status.mesh.running, true);
  assert.equal(status.mesh.relayConnected, false);
  assert.equal(status.mesh.lan.listening, true);
  assert.equal(status.sharing.active, true);
  status = await client.request('set-sharing', { enabled: false });
  assert.equal(status.mesh.lan.listening, false);
  assert.equal((await client.request('pairing-code')).code, before);
});
