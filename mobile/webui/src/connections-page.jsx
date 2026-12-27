import React, { useEffect, useRef, useState } from 'react';
import { Link24Regular, Desktop24Regular, Copy20Regular, Checkmark20Regular, ChevronRight20Regular, Info20Regular, Add20Regular, Key24Regular } from '@fluentui/react-icons';
import { Sheet, Segments, ActionRow } from './ui.jsx';
import { ConnectionQuality, ConnectionEventLog } from './connection-health.jsx';
import { ComputerAccess } from './sharing-controls.jsx';
import { ConnectionPathLabel } from './connection-path.jsx';
import { peerPath, peerQuality } from './connection-health-model.mjs';

export function CopyField({ label, value }) {
  const [copied, setCopied] = useState(false), [error, setError] = useState('');
  useEffect(() => { setCopied(false); setError(''); }, [value]);
  useEffect(() => { if (copied) { const timer = setTimeout(() => setCopied(false), 2000); return () => clearTimeout(timer); } }, [copied]);
  return <div className="copy-group"><label>{label}</label><div className="copy-field"><code tabIndex="0">{value}</code><button className="icon-button" aria-label={`复制${label}`} onClick={async () => { try { await navigator.clipboard.writeText(value); setCopied(true); setError(''); } catch { setError('当前宿主无法复制，请长按配对码选择复制。'); } }}>{copied ? <Checkmark20Regular /> : <Copy20Regular />}</button></div>{error && <p className="field-error" role="status">{error}</p>}</div>;
}
function InternetStatus({ mesh, stale }) {
  if (mesh.sharingMode === 'lan' || !mesh.configured || mesh.paused || stale || mesh.backend === 'Running') return null;
  const name = mesh.engine === 'easytier' ? 'EasyTier' : 'VNT';
  return <div className="message notice"><Info20Regular /><div>
    <strong>{mesh.backend === 'Error' ? name + ' 核心未能运行' : mesh.backend === 'Starting' ? '正在加入 ' + name + ' 网络' : name + ' 公共服务暂未连接'}</strong>
    <p>可先使用局域网。异地连接请确认电脑也选择了 {name}，并使用同一个配对码。</p>
  </div></div>;
}
export function ConnectionsPage({ status, stale, disabled, busy, run, client, goHome, guideRequested = false }) {
  const mesh = status?.mesh || {}, sharing = status?.sharing || {};
  const [view, setView] = useState('sessions'), [panel, setPanel] = useState(guideRequested ? 'guide' : '');
  const [code, setCode] = useState(''), [join, setJoin] = useState(''), [confirmLeave, setConfirmLeave] = useState(false);
  const alive = useRef(true), generation = useRef(0), panelRef = useRef(panel); panelRef.current = panel;
  useEffect(() => { alive.current = true; return () => { alive.current = false; generation.current++; }; }, []);
  useEffect(() => { if (guideRequested) setPanel('guide'); }, [guideRequested]);
  useEffect(() => { const hide = () => { if (document.hidden) { generation.current++; setCode(''); setJoin(''); } }; document.addEventListener('visibilitychange', hide); return () => document.removeEventListener('visibilitychange', hide); }, []);
  const open = name => { generation.current++; setCode(''); setJoin(''); setConfirmLeave(false); setPanel(name); };
  const close = () => open('');
  const reveal = async () => {
    if (code) { setCode(''); return; }
    const stamp = ++generation.current, result = await run('pairing-code');
    if (result?.code && alive.current && stamp === generation.current && panelRef.current === 'network' && !document.hidden) setCode(result.code);
  };
  const paused = mesh.paused && !mesh.problem && !sharing.enabled;
  const state = stale || mesh.statusDegraded ? '待确认' : mesh.running ? '网络已就绪' : mesh.problem ? '准备中' : paused ? '已暂停' : mesh.configured ? '准备中' : '未配置';
  return <div className="connections-page">
    <button className="network-strip" onClick={() => open('network')} aria-label="管理设备网络"><span className="network-strip-icon"><Link24Regular /></span><span><strong>{mesh.configured ? '我的设备网络' : '连接你的电脑'}</strong><small>{mesh.configured ? mesh.localIp || (mesh.lan?.listening ? '局域网直连可用' : '配对信息已保存') : '创建网络或输入配对码'}</small></span><span className={`network-state ${mesh.running && !stale && !mesh.statusDegraded ? 'ready' : ''}`}>{state}</span><ChevronRight20Regular /></button>
    {mesh.problem && <div className="message notice" role="status"><Info20Regular /><p>{mesh.problem}</p></div>}
    {mesh.configured && <div className="network-capabilities"><span>共享方式<strong>{mesh.sharingMode==='lan'?'仅局域网':'自动 · 局域网优先'}</strong></span><span>局域网发现<strong>{stale?'待确认':mesh.lan?.listening?'已开启':paused?'已暂停':'准备中'}</strong></span><span>{mesh.engine==='easytier'?'EasyTier':'VNT'}<strong>{mesh.sharingMode==='lan'?'未启用':stale?'待确认':mesh.backend==='Running'?'已连接':paused?'已暂停':'未连接'}</strong></span></div>}
    <InternetStatus mesh={mesh} stale={stale} />
    {mesh.lan?.problem && <p className="field-error" role="status">{mesh.lan.problem}</p>}
    {sharing.enabled && status?.appSession?.problem && status.appSession.problem !== mesh.problem && <div className="message notice" role="status"><Info20Regular /><p>{status.appSession.problem}</p></div>}
    <Segments label="连接管理视图" value={view} onChange={setView} options={[{ id: 'sessions', label: '当前会话', count: status?.sessions?.length || 0 }, { id: 'access', label: '电脑访问', count: status?.access?.pending || undefined }]} />
    {view === 'sessions' ? <div className="connection-view">
      <ConnectionQuality status={status} stale={stale} disabled={disabled} run={run} />
      {status?.lastDisconnect && !status.lastDisconnect.intentional && <details className="connection-help"><summary><Info20Regular />上次连接中断<ChevronRight20Regular /></summary><div className="panel-body"><p>{status.lastDisconnect.message}</p><p className="quiet-note">{new Date(status.lastDisconnect.at).toLocaleString('zh-CN')} · {status.lastDisconnect.code}</p></div></details>}
      <ConnectionEventLog client={client} summary={status?.events} disabled={disabled} />
      <div className="section-heading"><h2>连接工具</h2></div><div className="group"><ActionRow icon={Add20Regular} title="添加电脑" detail="让电脑加入同一网络" onClick={() => open('network')} /><ActionRow icon={Info20Regular} title="连接指南" onClick={() => open('guide')} />{(mesh.peers || []).length > 0 && <ActionRow icon={Desktop24Regular} title="同一网络的设备" value={`${mesh.peers.length} 台`} onClick={() => open('members')} />}</div>
    </div> : <ComputerAccess expanded summary={status?.access} client={client} disabled={disabled} run={run} />}
    <Sheet open={!!panel} title={{ network: '设备网络', guide: '连接指南', members: '网络设备' }[panel] || ''} onClose={close}>
      {panel === 'network' && (mesh.configured ? <>
        <div className="sheet-intro"><span className="sheet-symbol"><Key24Regular /></span><h3>把电脑加入进来</h3><p>在电脑 USBLink 中选择“加入网络”，使用这里的配对码。</p></div>
        <div className="detail-pairs"><div><span>网络</span><strong>{mesh.networkName || '我的设备网络'}</strong></div><div><span>手机地址</span><strong>{mesh.localIp || '等待网络就绪'}</strong></div><div><span>连接状态</span><strong>{state}</strong></div></div>
        <button className="primary-button full" disabled={disabled} onClick={reveal}>{code ? '隐藏配对码' : busy === 'pairing-code' ? '正在读取…' : '显示配对码'}</button>
        {code && <CopyField label="网络配对码" value={code} />}
        <p className="sheet-note">同一 Wi-Fi／热点内无需互联网。先让电脑使用这个配对码加入，再开启手机共享；电脑需使用支持局域网发现的新版 USBLink。配对不代替 RSA 调试授权，关闭共享会停止发现并保留配对码。</p>
        <button className="text-button danger full" disabled={disabled} onClick={() => setConfirmLeave(true)}>退出这个网络</button>
        {confirmLeave && <div className="confirm-box"><h3>退出网络？</h3><p>当前会话会断开，本机配对信息会清除。</p><div className="button-row"><button className="secondary-button" onClick={() => setConfirmLeave(false)}>取消</button><button className="danger-button" disabled={disabled} onClick={async () => { if (await run('leave-mesh', {}, '已退出网络。')) close(); }}>确认退出</button></div></div>}
      </> : <>
        <div className="sheet-intro"><span className="sheet-symbol"><Link24Regular /></span><h3>连接，从一个网络开始</h3><p>手机和电脑使用同一个配对码。局域网可离线使用。异地连接选择相同的组网核心，VNT 和 EasyTier 均无需登录。</p></div>
        <button className="primary-button full" disabled={disabled} onClick={() => run('create-mesh', {}, '网络已创建，可以显示配对码。')}>{busy === 'create-mesh' ? '正在创建…' : '创建我的网络'}</button>
        <div className="or-divider">或加入已有网络</div><form onSubmit={async event => { event.preventDefault(); if (await run('join-mesh', { code: join.trim() }, '配对信息已保存。')) setJoin(''); }}><label htmlFor="join-code">电脑上的配对码</label><textarea id="join-code" value={join} onChange={event => setJoin(event.target.value)} maxLength={7000} autoCapitalize="off" autoComplete="off" spellCheck="false" placeholder="粘贴配对码" disabled={disabled} /><button className="secondary-button full" disabled={disabled || !join.trim()}>{busy === 'join-mesh' ? '正在加入…' : '加入网络'}</button></form>
      </>)}
      {panel === 'guide' && <><ol className="guide-steps"><li><strong>开启 USB 调试</strong><p>在手机开发者选项中开启普通 USB 调试，无需开启无线调试或插 USB 线。</p><button className="text-button" disabled={disabled} onClick={() => run('open-debug-settings')}>打开开发者设置</button></li><li><strong>开启手机共享</strong><p>手机和电脑加入同一网络，然后开启“共享这台手机”。</p><button className="text-button" onClick={() => { close(); goHome(); }}>前往共享开关</button></li><li><strong>电脑连接，手机授权</strong><p>{status?.debug?.mode === 'usb-adb-experimental' ? '电脑 USBLink 选择此手机，点击连接设备。手机解锁后确认 RSA 授权，Android Studio 即可使用现有 ADB。' : '在电脑现有 ADB 中连接下方地址，并在手机确认 RSA 授权。'}</p>{status?.debug?.mode !== 'usb-adb-experimental' && status?.debug?.connectAddress && sharing.active && !stale && <CopyField label="ADB 连接命令" value={`adb connect ${status.debug.connectAddress}`} />}<p>如果开启了电脑访问限制，请先在手机批准这台电脑。</p></li></ol><p className="sheet-note">仅共享 ADB，不支持 MTP 文件浏览、Fastboot 或外接 USB。掉线后需要在电脑手动重新连接。</p></>}
      {panel === 'members' && <><p className="sheet-note">每台设备分别显示手机发往它的实际路径。网络可达不代表已连接 USB 或已获得调试授权。</p><div className="group network-members">{mesh.peers.map((peer, i) => {
        const fresh = !stale && !document.hidden, path = peerPath(mesh, peer.ip, fresh), quality = peerQuality(mesh, peer.ip, fresh);
        return <div className="row" key={peer.ip || i}><span className="row-icon"><Desktop24Regular /></span><div className="row-content"><strong>{peer.name || '网络设备'}</strong><span>{peer.ip || '地址未知'}</span><ConnectionPathLabel path={path} /></div><span className="path-latency">{quality.latency}</span></div>;
      })}</div></>}
    </Sheet>
  </div>;
}
