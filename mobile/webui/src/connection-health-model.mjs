export const eventLabels = {
  SHARING_MODE_CHANGED: '共享方式已切换，等待手动连接',
  SHARING_EXPIRED: '限时共享已到期', ACCESS_REVOKED: '访问或共享方式条件已变化',
  SERVICE_STARTED: '模块服务已启动', SERVICE_STOPPED: '模块服务正在退出', CONNECTED: '电脑已建立传输会话', TRANSPORT_CLOSED: '调试传输会话已结束',
  SHARING_ENABLE_REQUESTED: '请求开启共享', SHARING_DISABLE_REQUESTED: '请求关闭共享', SHARING_SWITCH_FAILED: '共享切换失败',
  SHARING_OFF: '共享已关闭', SHARING_SHARING: '共享已就绪', SHARING_STARTING: '正在准备调试服务', SHARING_WAITING_NETWORK: '正在等待设备网络', SHARING_WAITING_SYSTEM: '正在等待系统就绪', SHARING_ERROR: '共享检查失败',
  NETWORK_PAUSED: '网络已暂停', NETWORK_READY: '设备网络已就绪', NETWORK_UNCONFIRMED: '网络状态暂时无法确认', RELAY_UNAVAILABLE: '中继尚未就绪', NETWORK_UNAVAILABLE: '设备网络不可用',
  ROOT_ENABLE_REQUESTED: '请求开启 adbd Root', ROOT_DISABLE_REQUESTED: '请求关闭 adbd Root', ROOT_ENABLED: 'adbd Root 已开启', ROOT_DISABLED: '本模块 adbd Root 已关闭', ROOT_SWITCH_FAILED: 'adbd Root 切换失败',
  CLIENT_TRANSPORT_GONE: '电脑已确认旧连接结束，已释放会话', DESKTOP_REPLACED: '电脑程序退出或更新，已释放旧会话', CLIENT_CLOSED: '电脑连接结束或网络中断', CLIENT_IO: '电脑侧读写中断',
  ADB_CLOSED: '系统 adbd 结束了连接', ADB_IO: '系统 adbd 读写中断', INVALID_USB: 'USB 请求不受支持', INVALID_ADB: '调试数据格式无效', QUEUE_LIMIT: '传输等待队列超限',
  NETWORK_PROCESS_EXITED: '加密网络进程退出', NETWORK_INTERFACE_LOST: '虚拟网络接口或地址发生变化', NETWORK_ROUTE_UNAVAILABLE: '网络路由无法确认', NETWORK_ROUTE_QUERY_FAILED: '网络路由查询失败', NETWORK_ROUTE_MISSING: '缺少网络路由或规则', NETWORK_ROUTE_CONFLICT: '网络路由规则冲突', NETWORK_STATUS_UNCONFIRMED: '网络地址未确认',
  ADB_UNAVAILABLE: '系统调试服务暂不可用', LISTENER_CHANGED: '共享监听发生变化', USER_DISCONNECT: '已在手机断开会话', ADB_ROOT_CHANGED: '权限切换结束了旧连接', SHARING_STOPPED: '共享服务已停止',
};
export function rates(previous, current, sampleMs) {
  if (!previous || previous.id !== current.id || !Number.isFinite(sampleMs) || sampleMs <= previous.sampleMs || sampleMs - previous.sampleMs > 15000) return null;
  const seconds = (sampleMs - previous.sampleMs) / 1000;
  const received = current.receivedBytes - previous.receivedBytes, sent = current.sentBytes - previous.sentBytes;
  return Number.isFinite(received) && received >= 0 && Number.isFinite(sent) && sent >= 0 ? { received: received / seconds, sent: sent / seconds } : null;
}
export function size(value) { if (!Number.isFinite(value) || value < 0) return '—'; if (value >= 1048576) return `${(value / 1048576).toFixed(1)} MiB`; if (value >= 1024) return `${(value / 1024).toFixed(1)} KiB`; return `${Math.round(value)} B`; }
export function duration(value) { if (!Number.isFinite(value) || value < 0) return '—'; const seconds = Math.floor(value / 1000); return seconds >= 3600 ? `${Math.floor(seconds / 3600)} 小时 ${Math.floor(seconds % 3600 / 60)} 分` : seconds >= 60 ? `${Math.floor(seconds / 60)} 分 ${seconds % 60} 秒` : `${seconds} 秒`; }
const paths = {
  lan: { kind: 'lan', label: '局域网直连', detail: '手机通过当前局域网直接连接这台电脑。' },
  internet: { kind: 'internet', label: '互联网直连', detail: '手机通过公网地址直接连接这台电脑。' },
  'internet-relay': { kind: 'internet-relay', label: '互联网中继', detail: '手机通过互联网中继转发到这台电脑。' },
  relay: { kind: 'relay', label: '中继连接', detail: '当前经过其他节点转发，尚未确认中继是否走互联网。' },
};
const unknownPath = { kind: 'unknown', label: '路径待确认', detail: '暂时无法确认实际路径，状态更新后会自动显示。' };
function observedPeer(mesh, peer, fresh, now) {
  const age = now - mesh?.observedAt;
  if (!fresh || mesh?.statusDegraded || !Number.isFinite(age) || age < 0 || age > 15000) return null;
  return mesh.peers?.find(item => item.ip === peer) || null;
}
export function peerPath(mesh, peer, fresh, now = Date.now()) {
  return paths[observedPeer(mesh, peer, fresh, now)?.path] || unknownPath;
}
export function peerQuality(mesh, peer, fresh, now = Date.now()) {
  const match = observedPeer(mesh, peer, fresh, now);
  return { path: (paths[match?.path] || unknownPath).label, latency: typeof match?.latency === 'number' && Number.isFinite(match.latency) && match.latency >= 0 ? `${match.latency.toFixed(1)} ms` : '—' };
}
export function reportText(report) {
  return `USBLink 诊断报告\n版本：${report.version} · Android API ${report.sdk}\n检查时间：${new Date(report.generatedAt).toLocaleString('zh-CN')}\n\n` +
    report.checks.map(row => `[${{ pass: '正常', issue: '需处理', unknown: '待确认', info: '说明' }[row.state] || '待确认'}] ${row.title}：${row.detail}`).join('\n') +
    '\n\n最近连接事件\n' + report.events.map(row => `${new Date(row.at).toLocaleString('zh-CN')} ${eventLabels[row.code] || row.code} ${row.peer}`).join('\n') + `\n\n${report.note}\n`;
}
