import React, { useEffect, useState } from 'react';
import { Phone24Regular, ShieldCheckmark24Regular, Link24Regular, ArrowSync20Regular, Info20Regular, UsbPlug24Regular, Settings24Regular } from '@fluentui/react-icons';
import { Sheet, ActionRow } from './ui.jsx';
import { DiagnosticsPanel } from './connection-health.jsx';

export function SettingsPage({ status, stale, disabled, busy, client, run }) {
  const [panel, setPanel] = useState(''), [relay, setRelay] = useState(''), [edited, setEdited] = useState(false), [error, setError] = useState('');
  useEffect(() => { if (!edited) setRelay(status?.settings?.relay || ''); }, [status?.settings?.relay, edited]);
  const close = () => { setPanel(''); setError(''); setEdited(false); };
  return <div className="settings-page">
    <div className="settings-identity"><span><UsbPlug24Regular /></span><div><h2>USBLink Mobile</h2><p>版本 {status?.version || '—'}</p></div><span className={`service-status ${!stale && status ? 'ready' : ''}`}>{stale ? '待同步' : status ? '服务已响应' : '未连接'}</span></div>
    <div className="section-heading"><h2>连接与服务</h2></div><div className="group settings-menu">
      <ActionRow icon={ShieldCheckmark24Regular} title="连接诊断" detail="检查服务，导出诊断报告" onClick={() => setPanel('diagnostics')} />
      <ActionRow icon={Link24Regular} title="网络中继" value="配置" onClick={() => setPanel('relay')} />
      <ActionRow icon={ArrowSync20Regular} title="共享与同步" onClick={() => setPanel('behavior')} />
    </div>
    <div className="section-heading"><h2>关于</h2></div><div className="group settings-menu">
      <ActionRow icon={Phone24Regular} title="设备信息" value={status?.device?.model || '待确认'} onClick={() => setPanel('device')} />
      <ActionRow icon={Settings24Regular} title="运行环境" value="Root 模块" onClick={() => setPanel('environment')} />
      <ActionRow icon={Info20Regular} title="支持范围与隐私" onClick={() => setPanel('about')} />
    </div>
    <footer className="settings-footnote">USBLink<span>让设备连接到一起</span></footer>
    <Sheet open={!!panel} title={{ diagnostics: '连接诊断', relay: '网络中继', behavior: '共享与同步', device: '设备信息', environment: '运行环境', about: '支持范围与隐私' }[panel] || ''} onClose={close}>
      {panel === 'diagnostics' && <DiagnosticsPanel embedded client={client} disabled={!!busy || !client.available} />}
      {panel === 'relay' && <form onSubmit={async event => { event.preventDefault(); if (!/^(tcp|udp):\/\/[^\s/:]+:\d{1,5}$/.test(relay.trim())) { setError('请输入 tcp://地址:端口 或 udp://地址:端口。'); return; } if (await run('set-relay', { relay: relay.trim() }, '中继地址已保存。')) close(); }}><p className="sheet-note">中继用于建立异地设备网络。共享开启时更改可能中断当前会话；共享关闭时只保存配置。</p><label htmlFor="relay">中继地址</label><input id="relay" inputMode="url" autoComplete="off" autoCapitalize="off" spellCheck="false" value={relay} disabled={disabled} onChange={event => { setRelay(event.target.value); setEdited(true); }} />{error && <p className="field-error" role="alert">{error}</p>}<button className="primary-button full" disabled={disabled || !edited || !relay.trim()}>{busy === 'set-relay' ? '正在保存…' : '保存中继地址'}</button></form>}
      {panel === 'behavior' && <div className="explanation-list"><section><h3>后台自动同步</h3><p>共享时每 2 秒、关闭时每 5 秒更新状态。页面回到前台立即同步，后台暂停页面刷新。</p></section><section><h3>记住共享偏好</h3><p>关闭共享会断开网络并保留配对码；再次开启使用原网络。限时设置到期后自动停止，重启不会延长截止时间。</p></section><section><h3>手动重新连接</h3><p>网络中断或权限切换后，电脑需要手动连接，不会自动重新挂载 USB。</p></section></div>}
      {panel === 'device' && <div className="detail-pairs"><div><span>设备名称</span><strong>{status?.device?.model || '待确认'}</strong></div><div><span>型号</span><strong>{status?.device?.modelCode || '—'}</strong></div><div><span>Android</span><strong>{status?.device?.androidVersion || '—'}</strong></div><div><span>状态</span><strong>{stale ? '上次观察，待同步' : '已同步'}</strong></div></div>}
      {panel === 'environment' && <div className="explanation-list"><section><h3>本机后台服务</h3><p>DEX JAR 由 app_process 运行。关闭 WebUI 不会停止后台共享；禁用模块时执行清理。</p></section><section><h3>Root 管理器</h3><p>Magisk、APatch、KernelSU 使用同一模块包。Magisk 用户通过已获 Root 授权的 KsuWebUI 打开。</p></section><section><h3>系统调试权限</h3><p>Shell Root 与 adbd Root 分别检测，不会把 WebUI 的权限当作远程 ADB 的权限。外部提供的 adbd Root 不由 USBLink 接管。</p></section></div>}
      {panel === 'about' && <div className="explanation-list"><section><h3>支持 Android USB ADB</h3><p>要求 Android 12+、ARM64、Root。电脑使用现有 ADB / Android Studio。暂不支持 MTP 便携设备、Fastboot、外接 U 盘或外接手机。</p></section><section><h3>授权由你决定</h3><p>保留 Android RSA 认证与 SELinux。配对码只提供给信任的设备，配对不代替调试授权。</p></section><section><h3>记录只留在本机</h3><p>历史保留 200 条可观察的命令及有界返回，不采集传输文件、认证材料或交互式按键。诊断报告排除配对信息、网络地址、序列号和 ADB 历史。</p></section></div>}
    </Sheet>
  </div>;
}
