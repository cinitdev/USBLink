// Only the source phone's fresh, authenticated observation can mark a remote
// owner. Names/mesh IPs alone never prove ownership or a local driver mount.
export function usbOccupancy(peer, localIdentity, now = Date.now()) {
  const info = peer?.sharingInfo, value = info?.occupancy;
  if (peer?.os !== 'android' || peer?.usbKind !== 'android-adb-experimental') return null;
  // Missing metadata is a failed observation. A valid legacy response that
  // lacks this optional field keeps its existing single-import behavior.
  if (!info) return { blocked:true, state:'unknown', label:'占用状态待确认', detail:'等待手机重新确认设备占用状态', own:false };
  if (!value) return null;
  const age = now - info.sampledAt;
  if (!peer.online || !Number.isFinite(age) || age < 0 || age > 15000 || !['free','connecting','connected','releasing'].includes(value.state)) {
    return { blocked:true, state:'unknown', label:'占用状态待确认', detail:'等待手机重新确认设备占用状态', own:false };
  }
  if (value.state === 'free') return { blocked:false, state:'free', label:'可连接', detail:'', own:false };
  const verified = /^[a-fA-F0-9]{64}$/.test(value.computerId || '');
  const own = verified && value.computerId === localIdentity;
  const name = typeof value.computerName === 'string' && value.computerName.trim() && value.computerName.length <= 160 && !/[\u0000-\u001f\u007f]/.test(value.computerName) ? value.computerName : '';
  const owner = own ? '本机' : verified && name ? name : '另一台电脑';
  return {
    blocked:!own, state:value.state, own,
    label:value.state === 'connecting' ? '正在连接' : value.state === 'releasing' ? '正在释放占用' : own ? '本机会话待确认' : '其他电脑使用中',
    detail:value.state === 'connecting' ? `「${owner}」正在连接此设备` : value.state === 'releasing' ? `「${owner}」正在释放设备占用` : `已被「${owner}」连接`,
  };
}

export function canConnectUsbPeer(peer, localIdentity, now = Date.now()) {
  return !usbOccupancy(peer, localIdentity, now)?.blocked;
}
