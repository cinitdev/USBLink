import test from 'node:test';
import assert from 'node:assert/strict';
import { adbdRootActions, validateAdbdRoot } from '../src/adb-root-model.mjs';
import { callNative, createClient, makeCommand } from '../src/api.mjs';

const off = { state: 'off', active: false, owned: false, supported: true, provider: 'ksu', enabled: false, problem: null };

test('Root authorization requires a fresh actual daemon observation, not Shell UID or saved intent', () => {
  assert.throws(() => validateAdbdRoot({ shellUid: 0 }), /无法确认/);
  for (const invalid of [{ ...off, active: 'false' }, { ...off, owned: 'true' }, { ...off, state: 'on' }, { ...off, state: 'external' }]) assert.throws(() => validateAdbdRoot(invalid));
  assert.equal(adbdRootActions(off).enable, false);
  assert.equal(adbdRootActions(off, { fresh: true }).enable, true);
  assert.equal(adbdRootActions(off, { fresh: true, busy: true }).enable, false);
  assert.equal(adbdRootActions(off, { fresh: true, available: false }).enable, false);
  assert.equal(adbdRootActions({ ...off, state: 'unknown', active: null, enabled: true }, { fresh: true }).checked, false);
  assert.equal(adbdRootActions({ ...off, state: 'unknown', active: null, enabled: true }, { fresh: true }).enable, false);
});

test('External Root cannot be taken over; owned failed transitions keep explicit recovery', () => {
  const external = validateAdbdRoot({ ...off, state: 'external', active: true, provider: null });
  const actions = adbdRootActions(external, { fresh: true });
  assert.deepEqual(actions, { external: true, checked: false, enable: false, disable: false });
  const failed = { ...off, state: 'error', active: null, enabled: true, owned: true, supported: false };
  assert.equal(adbdRootActions(failed).disable, true, 'unknown actual UID must not remove owned recovery entry');
  assert.equal(adbdRootActions(failed).enable, false);
  assert.equal(adbdRootActions(failed).checked, false, 'saved intent alone is not effective root');
  assert.equal(adbdRootActions(failed, { busy: true }).disable, false);
});

test('Only explicit preview simulates root; default is off and root switching preserves pairing and sharing intent', async () => {
  const client = createClient({ preview: true, usbPreview: true });
  assert.equal((await client.request('get-adbd-root')).active, false);
  await client.request('create-mesh');
  const before = await client.request('set-sharing', { enabled: true });
  const on = await client.request('set-adbd-root', { enabled: true });
  assert.equal(on.adbRoot.active, true); assert.equal(on.adbRoot.owned, true);
  assert.equal(on.sharing.enabled, before.sharing.enabled); assert.equal(on.mesh.networkName, before.mesh.networkName);
  assert.deepEqual(await client.request('get-adbd-root'), on.adbRoot);
  const after = await client.request('set-adbd-root', { enabled: false });
  assert.equal(after.adbRoot.active, false); assert.equal(after.adbRoot.owned, false);
  assert.equal(after.sharing.enabled, true); assert.equal(after.mesh.configured, true);
  assert.equal((await client.request('environment')).shellUid, 0, 'WebUI Shell authorization is independent');
  await assert.rejects(createClient({ scope: {}, rootPreview: 'on' }).request('get-adbd-root'), /普通浏览器无法控制/);
});

test('External and unsupported preview reject privilege mutations, owned error permits explicit cleanup', async () => {
  for (const rootPreview of ['external', 'unsupported']) {
    const client = createClient({ preview: true, rootPreview });
    for (const enabled of [true, false]) await assert.rejects(client.request('set-adbd-root', { enabled }), /不由本模块管理或不支持/);
  }
  const recovery = createClient({ preview: true, rootPreview: 'error' });
  assert.equal((await recovery.request('set-adbd-root', { enabled: false })).adbRoot.state, 'off');
});

test('Native privilege switch is allow-listed, failures never replay the mutation', async () => {
  assert.match(makeCommand('get-adbd-root'), /usblinkctl get-adbd-root 'e30='/);
  assert.match(makeCommand('set-adbd-root', { enabled: true }), /usblinkctl set-adbd-root '[A-Za-z0-9+/=]+'/);
  let calls = 0;
  const scope = { ksu: { exec(command, options, callback) {
    calls++; assert.match(command, /set-adbd-root/);
    queueMicrotask(() => scope[callback](0, '{"ok":false,"error":"adbd 权限切换未完成"}'));
  } } };
  await assert.rejects(callNative('set-adbd-root', { enabled: true }, scope), /权限切换未完成/);
  assert.equal(calls, 1);
});
