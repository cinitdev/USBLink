import test from 'node:test';
import assert from 'node:assert/strict';
import { usbOccupancy, canConnectUsbPeer } from '../../src/usb-occupancy.mjs';
import { canUsePeer, mergePeerPresence } from '../../src/peer-state.mjs';
import { sourceDeviceRows } from '../../src/network-devices.mjs';

const now=20000, local='a'.repeat(64), other='b'.repeat(64);
const phone=(ip,state='connected',id=other,name='工作电脑')=>({ip,peerId:ip,os:'android',usbKind:'android-adb-experimental',online:true,usbReady:true,
  sharingInfo:{sampledAt:now,occupancy:{state,computerId:id,computerName:name}}});

test('three phones keep independent occupancy while one computer owns two',()=>{
  const peers=[phone('10.0.0.2'),phone('10.0.0.3'),phone('10.0.0.4','free')];
  assert.deepEqual(peers.map(peer=>canConnectUsbPeer(peer,local,now)),[false,false,true]);
  assert.equal(usbOccupancy(peers[0],local,now).detail,'已被「工作电脑」连接');
  assert.ok(peers.every(canUsePeer),'occupied exports remain browsable');
  assert.equal(canConnectUsbPeer(phone('10.0.0.2','free'),local,now),true,'fresh release unlocks without reconnecting');
});
test('owner identity preserves local mounts and the manual stale-session recovery path',()=>{
  const peer=phone('10.0.0.2','connected',local);
  assert.equal(canConnectUsbPeer(peer,local,now),true);
  assert.equal(usbOccupancy(peer,local,now).own,true);
  const mount={host:peer.ip,busId:'99-1',vidPid:'18d1:4ee7',port:1};
  assert.equal(sourceDeviceRows(peer.ip,{host:peer.ip,devices:[]},[mount])[0].attached,true);
  assert.equal(usbOccupancy(phone(peer.ip,'connected',other,'我的电脑'),local,now).own,false,'same name never proves local ownership');
});
test('pending, releasing, unknown and stale observations cannot be shown as free',()=>{
  for(const state of ['connecting','releasing','unknown'])assert.equal(canConnectUsbPeer(phone('10.0.0.2',state),local,now),false);
  assert.equal(usbOccupancy(phone('10.0.0.2','free'),local,now+15001).label,'占用状态待确认');
  const peer=phone('10.0.0.2');peer.online=false;
  assert.equal(usbOccupancy(peer,local,now).state,'unknown');
  assert.equal(canConnectUsbPeer({...peer,online:true,sharingInfo:null},local,now),false,'failed metadata query is not a free device');
  const [offline]=mergePeerPresence([phone('10.0.0.2')],[],{configured:true,running:true,sameNetwork:true,peersKnown:false});
  assert.equal(usbOccupancy(offline,local,now).state,'unknown');
});
test('legacy metadata remains compatible and unverified names are never presented as owners',()=>{
  const peer=phone('10.0.0.2');delete peer.sharingInfo.occupancy;
  assert.equal(usbOccupancy(peer,local,now),null);
  assert.equal(usbOccupancy(phone(peer.ip,'connected',null,'fake name'),local,now).detail,'已被「另一台电脑」连接');
  assert.equal(usbOccupancy(phone(peer.ip,'connected',other,'bad\nname'),local,now).detail,'已被「另一台电脑」连接');
});
