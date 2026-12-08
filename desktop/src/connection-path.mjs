export function connectionPath(peer) {
  if (!peer?.online) return {label:'路径待确认',local:false};
  const labels={lan:'局域网直连',internet:'互联网直连',relay:'中继连接','internet-relay':'互联网中继'};
  return {label:labels[peer.path]||'路径待确认',local:peer.path==='lan'};
}
