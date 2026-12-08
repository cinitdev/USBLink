import test from 'node:test';
import assert from 'node:assert/strict';
import {connectionPath} from '../../src/connection-path.mjs';
test('labels require observed peer path, never inferred from relay availability or mode',()=>{
  assert.equal(connectionPath({online:true,path:'lan'}).label,'局域网直连');
  assert.equal(connectionPath({online:true,path:'internet'}).label,'互联网直连');
  assert.equal(connectionPath({online:true,path:'internet-relay'}).label,'互联网中继');
  assert.equal(connectionPath({online:true,relayConnected:false,sharingInfo:{sharingMode:'lan'}}).label,'路径待确认');
  assert.equal(connectionPath({online:false,path:'lan'}).label,'路径待确认');
});
