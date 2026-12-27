import React, { useCallback, useEffect, useLayoutEffect, useRef, useState } from 'react';
import { createRoot } from 'react-dom/client';
import { Phone24Regular, Phone24Filled, Link24Regular, Link24Filled, History24Regular, History24Filled, Settings24Regular, Settings24Filled, UsbPlug24Regular, ArrowSync20Regular, Checkmark20Regular, Dismiss20Regular, ChevronRight20Regular, Info20Regular } from '@fluentui/react-icons';
import { createClient } from './api.mjs';
import { createRequestFlow, createStatusPolling, pollDelay, sharingActionDisabled } from './request-flow.mjs';
import { CommandHistory } from './history.jsx';
import { HomeDebugControls } from './home-debug.jsx';
import { AdbdRootControl } from './adb-root.jsx';
import { DeviceOverview } from './device-overview.jsx';
import { SharingLimit } from './sharing-controls.jsx';
import { SharingModeControl } from './sharing-mode.jsx';
import { ConnectionsPage } from './connections-page.jsx';
import { SettingsPage } from './settings-page.jsx';
import { OperationContext } from './ui.jsx';
import './styles.css';

const client = createClient({ preview: new URLSearchParams(window.location.search).get('preview') === '1', scope: window, usbPreview: new URLSearchParams(window.location.search).get('usb') === '1', disconnectPreview: new URLSearchParams(window.location.search).get('interruption') === '1', historyPreview: new URLSearchParams(window.location.search).get('history') === '1', debugPreview: new URLSearchParams(window.location.search).get('debug'), networkPreview: new URLSearchParams(window.location.search).get('network'), rootPreview: new URLSearchParams(window.location.search).get('root') });
const pages = [
  { id: 'devices', label: '设备', title: '设备', icon: Phone24Regular, selectedIcon: Phone24Filled },
  { id: 'connections', label: '连接', title: '连接', icon: Link24Regular, selectedIcon: Link24Filled },
  { id: 'history', label: '历史', title: '历史记录', icon: History24Regular, selectedIcon: History24Filled },
  { id: 'settings', label: '设置', title: '设置', icon: Settings24Regular, selectedIcon: Settings24Filled },
];
const statusLabels = { off: '共享已关闭', starting: '正在启动调试服务', waiting_system: '等待系统启动就绪', waiting_network: '等待设备网络', sharing: '正在共享', error: '共享遇到问题' };

function SyncStatus({ observed, stale, busy, unavailable }) {
  const [stamp, setStamp] = useState(observed.current);
  useEffect(() => { const timer = setInterval(() => { if (!document.hidden) setStamp(observed.current); }, 1000); return () => clearInterval(timer); }, [observed]);
  const label = unavailable ? '服务未连接' : busy ? '正在处理操作' : stale ? '正在重新同步' : stamp ? '自动同步' : '正在同步';
  return <div className={`sync-status ${stale || unavailable ? 'is-stale' : ''}`}><span className="sync-dot" /><span>{label}</span>{stamp > 0 && !stale && !unavailable && <time dateTime={new Date(stamp).toISOString()}>{new Date(stamp).toLocaleTimeString('zh-CN', { hour12: false })}</time>}</div>;
}

function App() {
  const [page, setPage] = useState('devices');
  const [status, setStatus] = useState(null);
  const [usbDebugging, setUsbDebugging] = useState(null);
  const [busy, setBusy] = useState('');
  const [pendingEnabled, setPendingEnabled] = useState(false);
  const [refreshing, setRefreshing] = useState(false);
  const [loading, setLoading] = useState(true);
  const [error, setError] = useState('');
  const [actionError, setActionError] = useState('');
  const [stale, setStale] = useState(false);
  const [notice, setNotice] = useState('');
  const [guideOpen, setGuideOpen] = useState(false);
  const flow = useRef(null);
  const lastStatus = useRef(null);
  const lastStatusJson = useRef('');
  const failures = useRef(0);
  const pendingSnapshot = useRef(false);
  const manualRefresh = useRef(false);
  const wake = useRef(() => {});
  const observed = useRef(0);
  const refresh = useCallback(async () => {
    if (manualRefresh.current) return;
    manualRefresh.current = true; setRefreshing(true);
    try { await flow.current?.read(); }
    finally { manualRefresh.current = false; setRefreshing(false); }
  }, []);
  useEffect(() => {
    let polling;
    const requests = createRequestFlow((action, payload) => client.request(action, payload), {
      onStatus(next) {
        const json = JSON.stringify(next);
        // A heartbeat with unchanged data must not redraw every row and icon.
        if (json !== lastStatusJson.current) { lastStatusJson.current = json; setStatus(next); }
        lastStatus.current = next; failures.current = 0; pendingSnapshot.current = false;
        if (next.sharing.state === 'error') setNotice('');
        setStale(false); setError(''); setLoading(false);
        observed.current = Date.now(); polling?.confirmed();
      },
      onReadError(cause) {
        failures.current++;
        pendingSnapshot.current = cause.code === 'STATUS_PENDING';
        setNotice(''); setStale(true);
        if (pendingSnapshot.current && failures.current === 1) return;
        setError(cause.message); setLoading(false);
      },
      onPending(action, payload) {
        setBusy(action);
        if (action) { setPendingEnabled(payload.enabled === true); setActionError(''); setNotice(''); }
      },
      onActionError(cause) { setActionError(cause.message); setStale(true); },
      beforeAction: () => document.hidden ? Promise.resolve() : new Promise(resolve => requestAnimationFrame(() => setTimeout(resolve, 0))),
    });
    flow.current = requests;
    polling = createStatusPolling({
      read: requests.read, delay: () => pollDelay(lastStatus.current, failures.current, pendingSnapshot.current),
      visible: () => !document.hidden, available: () => client.available,
      expire: () => { setNotice(''); setStale(true); },
    });
    wake.current = () => polling.wake(2000);
    const onVisible = () => {
      if (!document.hidden) polling.wake();
      else polling.suspend();
    };
    // Missing native bridge remains an explicit error instead of an endless loading page.
    if (client.available) polling.start(); else void requests.read();
    document.addEventListener('visibilitychange', onVisible); window.addEventListener('focus', onVisible); window.addEventListener('pageshow', onVisible);
    return () => { polling.stop(); requests.dispose(); document.removeEventListener('visibilitychange', onVisible); window.removeEventListener('focus', onVisible); window.removeEventListener('pageshow', onVisible); };
  }, []);

  useEffect(() => { if (page !== 'connections') setGuideOpen(false); }, [page]);
  useLayoutEffect(() => { window.scrollTo({ top: 0, left: 0, behavior: 'instant' }); }, [page]);

  const run = async (action, payload = {}, success = '') => {
    const result = await flow.current?.run(action, payload);
    if (result) setNotice(success);
    wake.current();
    return result;
  };
  const unavailable = !client.available;
  const disabled = !!busy || !status || stale || unavailable;
  const s = status;
  const sharing = s?.sharing || {};
  const debug = s?.debug || {};
  const usbMode = debug.mode === 'usb-adb-experimental';
  const sessions = s?.sessions || [];
  const showGuide = () => { setGuideOpen(true); setPage('connections'); };
  const busyMessage = busy === 'set-sharing' ? pendingEnabled ? '正在准备共享通道…' : '正在停止共享、断开网络并恢复调试配置…' : ({ 'set-sharing-mode': '正在切换共享方式，配对码保持不变…', 'set-sharing-limit': '正在保存限时设置…', 'set-computer-access': '正在更新电脑访问规则…', 'edit-computer-access': '正在保存电脑访问设置…', 'set-adbd-root': '正在切换 adbd 权限并核验实际状态…', 'create-mesh': '正在创建网络…', 'join-mesh': '正在加入网络…', 'leave-mesh': '正在退出网络…', 'pairing-code': '正在读取网络配对码…', 'open-debug-settings': '正在打开系统设置…', 'set-relay': '正在保存中继地址…', disconnect: '正在断开会话…' }[busy] || '');

  const currentPage = pages.find(item => item.id === page);
  return <OperationContext.Provider value={{ error: actionError, busy: busyMessage }}><div className={'app-shell page-' + page}>
    <header className="topbar">
      <div className="brand"><UsbPlug24Regular /><span>USBLink</span></div>
      <SyncStatus observed={observed} stale={stale} busy={busy} unavailable={unavailable} />
    </header>
    {client.preview && <div className="preview-banner"><Info20Regular /><span>交互预览 · 示例数据，不会操作手机</span></div>}
    <main id="main-content">
      <div className="page-heading">
        <div><h1>{currentPage.title}</h1></div>
        <button className={'icon-button refresh ' + (loading || refreshing ? 'working' : '')} onClick={refresh} disabled={!!busy || loading || refreshing} aria-label="立即刷新状态" title="状态自动同步，也可立即刷新"><ArrowSync20Regular /></button>
      </div>
      {error && <div className="message error" role="alert"><Info20Regular /><div><strong>{unavailable ? '请在模块管理器中打开' : '暂时无法确认服务状态'}</strong><p>{error}</p>{!unavailable && <button className="text-button" disabled={!!busy} onClick={refresh}>重新读取状态</button>}</div></div>}
      {actionError && <div className="message error" role="alert"><Info20Regular /><div><strong>操作未完成</strong><p>{actionError}</p></div><button className="icon-button" aria-label="关闭操作错误" onClick={() => setActionError('')}><Dismiss20Regular /></button></div>}
      {busyMessage && <div className="operation-status" role="status"><span className="progress-ring" />{busyMessage}<span>可以切换页面</span></div>}
      {notice && <div className="message notice" role="status"><Checkmark20Regular /><span>{notice}</span><button className="icon-button" aria-label="关闭提示" onClick={() => setNotice('')}><Dismiss20Regular /></button></div>}
      {loading && !status ? <div className="loading-state"><ArrowSync20Regular /><p>正在读取手机服务…</p></div> : <>
        {page === 'devices' && <>
          <DeviceOverview
            enableBlocked={usbDebugging === true ? '' : usbDebugging === false ? '请先开启下方 USB 调试，再开启共享' : '正在确认 USB 调试，确认开启后才能共享'}
            device={s?.device} sharing={sharing} stale={stale} disabled={sharingActionDisabled(s, stale, busy, unavailable)}
            busy={busy} busyMessage={busyMessage} usbMode={usbMode} sessions={sessions}
            statusLabel={statusLabels[sharing.state] || '服务不可用'}
            onConnections={() => setPage('connections')}
            onToggle={() => run('set-sharing', { enabled: !sharing.enabled }, sharing.enabled ? '共享和网络已关闭，配对码已保留。' : '已保存开启状态，请查看下方准备情况。')}
          />

          <p className="quiet-note">自动保存开关。切换共享可能中断现有调试。</p>
          <SharingModeControl mesh={s?.mesh} sharing={sharing} stale={stale} disabled={disabled} run={run} />
          {sharing.problem && <div className={`message ${sharing.state === 'error' ? 'error' : 'notice'}`} role="status"><Info20Regular /><div><p>{sharing.problem}</p>{sharing.state === 'error' && <button className="text-button" disabled={!!busy || unavailable} onClick={() => run('set-sharing', { enabled: false }, '共享和网络已关闭，调试配置已恢复，配对码已保留。')}>关闭共享并重试恢复</button>}</div></div>}
          <HomeDebugControls client={client} disabled={disabled} busy={busy} run={run} onUsbDebugging={setUsbDebugging}>
            <AdbdRootControl client={client} status={s?.adbRoot} disabled={disabled} stale={stale} busy={busy} run={run} />
          </HomeDebugControls>
          <SharingLimit sharing={sharing} stale={stale} disabled={disabled} run={run} />
          <button className="guide-link" onClick={showGuide}><span className="row-icon"><Info20Regular /></span><span><strong>第一次使用？</strong><small>查看电脑连接与手机授权步骤</small></span><ChevronRight20Regular /></button>
          <p className="quiet-note feature-note"><Info20Regular /><span>当前仅共享本机 ADB，暂不支持 MTP、U 盘和外接手机。</span></p>
        </>}
        {page === 'connections' && <ConnectionsPage status={s} stale={stale} disabled={disabled} busy={busy} client={client} run={run} goHome={() => setPage('devices')} guideRequested={guideOpen} />}
        {page === 'history' && <CommandHistory history={s?.history} stale={stale} disabled={disabled} busy={busy} run={run} />}
        {page === 'settings' && <SettingsPage status={s} stale={stale} disabled={disabled} busy={busy} client={client} run={run} />}
      </>}
      <div className="page-bottom" aria-hidden="true" />
    </main>
    <nav className="bottom-nav" aria-label="主导航">{pages.map(({ id, label, icon, selectedIcon }) => { const Icon = page === id ? selectedIcon : icon; return <button key={id} className={page === id ? 'selected' : ''} onClick={() => setPage(id)} aria-current={page === id ? 'page' : undefined}><span><Icon /></span>{label}</button>; })}</nav>
  </div></OperationContext.Provider>;
}

const root = import.meta.hot?.data.root ?? createRoot(document.getElementById('root'));
if (import.meta.hot) import.meta.hot.data.root = root;
root.render(<App />);
