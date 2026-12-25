import test from 'node:test';
import assert from 'node:assert/strict';
import { mountedTabCount, networkDeviceRows, sourceDeviceRows, sourceDeviceKey, selectedSourceBusIds, previewNetworkPeers } from '../../src/network-devices.mjs';
import { mergePeerPresence, mountPresence } from '../../src/peer-state.mjs';

test('a failed virtual port stays disconnectable without borrowing a healthy identical phone', () => {
  const peers = previewNetworkPeers(2);
  const device = { busId: '99-1', vidPid: '18d1:4ee7' };
  const mounts = [
    { ...device, host: peers[0].ip, port: 1, enumeration: { state: 'failed', code: 43, repairable: true } },
    { ...device, host: peers[1].ip, port: 3, enumeration: { state: 'ready' } },
  ];
  assert.equal(mountPresence(mounts[0], peers, true), 'USB 错误 43');
  assert.equal(mountPresence(mounts[1], peers, true), '已连接');
  assert.notEqual(mountPresence({ ...mounts[0], enumeration: { state: 'pending' } }, peers, true), '已连接');
  const rows = networkDeviceRows(peers, mounts);
  assert.equal(rows[0].mountedCount, 1);
  assert.equal(rows[0].readyCount, 0);
  assert.equal(rows[1].readyCount, 1);
  assert.equal(mountedTabCount({ ready: true, devices: mounts }), '1 · 1 异常');
  assert.equal(mountedTabCount({ ready: true, devices: [mounts[0]] }), '0 · 1 异常');
  assert.equal(mountedTabCount({ ready: true, devices: [...mounts, { enumeration: { state: 'pending' } }] }), '1 · 1 异常 · 1 待确认');
  assert.equal(mountedTabCount({ ready: true, devices: mounts, problem: '读取失败' }), '待确认');
  const missingNode = { ...mounts[0], enumeration: { state: 'hubFailure' } };
  assert.equal(mountPresence(missingNode, peers, true), 'USB 枚举失败');
  assert.equal(mountedTabCount({ ready: true, devices: [missingNode] }), '0 · 1 异常');
  assert.equal(networkDeviceRows(peers, [missingNode])[0].mountProblem, 'USB 枚举失败');
  assert.equal(sourceDeviceRows(peers[0].ip, { host: peers[0].ip, devices: [device] }, mounts)[0].attached, true);
});

test('large mixed networks keep every source and independent mount counts', () => {
  const peers = previewNetworkPeers(80);
  const mounts = peers.flatMap(peer => Array.from({ length: 4 }, (_, index) => ({ host: peer.ip, busId: `99-${index + 1}`, vidPid: '18d1:4ee7', port: index + 1 })));
  const rows = networkDeviceRows(peers, mounts);
  assert.equal(rows.length, 80);
  assert.ok(rows.every(row => row.mountedCount === 4));
  assert.equal(networkDeviceRows(peers, mounts, peers[67].name)[0].ip, peers[67].ip);
  assert.equal(networkDeviceRows(peers, mounts, peers[67].ip)[0].ip, peers[67].ip);
  assert.equal(networkDeviceRows(peers, mounts, '没有此设备').length, 0);
  assert.equal(networkDeviceRows(peers, mounts, '').length, 80, 'Search does not discard sources');
});

test('switching sources never carries another phone export or selection identity', () => {
  const hosts = previewNetworkPeers(12).map(peer => peer.ip);
  const device = { busId: '99-1', vidPid: '18d1:4ee7', name: 'Phone' };
  const mounts = hosts.map((host, index) => ({ ...device, host, port: index + 1 }));
  for (const host of hosts) {
    const rows = sourceDeviceRows(host, { host: hosts[0], devices: [device, { ...device, busId: '99-2' }] }, mounts);
    assert.equal(rows.filter(row => row.attached).length, 1);
    assert.ok(rows.filter(row => row.attached).every(row => row.host === host || host === hosts[0]));
    if (host !== hosts[0]) assert.equal(rows.length, 1, 'Old exports cannot be offered on a newly selected host');
  }
  const remaining = mounts.filter(mount => mount.host !== hosts[7]);
  assert.equal(networkDeviceRows(previewNetworkPeers(12), remaining)[7].mountedCount, 0);
  assert.ok(networkDeviceRows(previewNetworkPeers(12), remaining).filter((_, index) => index !== 7).every(row => row.mountedCount === 1));
});

test('current offline sources stay visible, departed addresses disappear without deleting driver mounts', () => {
  const peers = previewNetworkPeers(40);
  const fresh = peers.filter((_, index) => index % 2 === 0).map((row, index) => index === 1 ? { ...row, online: false } : row);
  const remembered = mergePeerPresence(peers, fresh, { configured: true, running: true, sameNetwork: true });
  assert.equal(remembered.length, 20);
  assert.equal(remembered[1].online, false);
  const mounts = [{ host: peers[1].ip, busId: '99-1', vidPid: '18d1:4ee7', port: 1 }];
  assert.ok(networkDeviceRows(remembered, mounts).every(row => row.mountedCount === 0));
  assert.equal(mounts.length, 1, 'Mounts are managed independently of discovery');
  assert.deepEqual(mergePeerPresence(peers, [], { configured: true, running: true, sameNetwork: false }), []);
});

test('selection requires the same source and USB identity after a refresh', () => {
  const device = { busId: '99-1', vidPid: '18d1:4ee7' };
  const host = '10.0.0.2';
  const selected = new Set([sourceDeviceKey(host, device)]);
  assert.deepEqual([...selectedSourceBusIds(host, [device], selected)], ['99-1']);
  assert.equal(selectedSourceBusIds('10.0.0.3', [device], selected).size, 0);
  assert.equal(selectedSourceBusIds(host, [{ ...device, vidPid: '18d1:4ee8' }], selected).size, 0);
  assert.equal(selectedSourceBusIds(host, [{ ...device, attached: true }], selected).size, 0);
  assert.equal(selectedSourceBusIds(host, [], selected).size, 0);
  assert.equal(selectedSourceBusIds(host, [{ ...device, vidPid: '18D1:4EE7' }], selected).size, 1);
});
