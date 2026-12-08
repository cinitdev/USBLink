import React, { useEffect, useRef, useState } from 'react';
import { ShieldCheckmark24Regular, ArrowSync20Regular, Info16Regular } from '@fluentui/react-icons';
import { Sheet } from './ui.jsx';
import { createStatusPolling } from './request-flow.mjs';
import { adbdRootActions, validateAdbdRoot } from './adb-root-model.mjs';

export function AdbdRootControl({ client, status, disabled, stale, busy, run }) {
  const [observation, setObservation] = useState({ value: null, confirmed: false, checking: true, error: '' });
  const [confirmation, setConfirmation] = useState(null);
  const [info, setInfo] = useState(false);
  const refresh = useRef(() => {});
  useEffect(() => {
    let disposed = false, generation = 0, reading = null, polling;
    const invalidate = (checking = false) => { ++generation; setObservation(previous => ({ ...previous, confirmed: false, checking })); };
    if (!client.available || busy) {
      setObservation(previous => ({ ...previous, confirmed: false, checking: false }));
      setConfirmation(null); refresh.current = () => {};
      return;
    }
    const read = () => {
      if (reading) return reading;
      const stamp = generation;
      const task = (async () => {
        try {
          const value = validateAdbdRoot(await client.request('get-adbd-root'));
          if (!disposed && stamp === generation && !document.hidden) {
            setObservation({ value, confirmed: true, checking: false, error: '' });
            polling.confirmed();
          }
        } catch (error) {
          if (!disposed && stamp === generation) setObservation(previous => ({ ...previous, confirmed: false, checking: false, error: error.message }));
        } finally {
          if (!disposed && stamp !== generation && !document.hidden) polling.wake();
        }
      })();
      reading = task;
      void task.finally(() => { if (reading === task) reading = null; });
      return task;
    };
    polling = createStatusPolling({ read, delay: () => 15000, visible: () => !document.hidden,
      expire: () => setObservation(previous => ({ ...previous, confirmed: false })), freshnessMs: 20000 });
    refresh.current = () => { invalidate(true); polling.wake(); };
    const onVisible = () => { invalidate(!document.hidden); setConfirmation(null); if (document.hidden) polling.suspend(); else polling.wake(); };
    const onFocus = () => polling.wake();
    const onHide = () => { invalidate(); setConfirmation(null); polling.suspend(); };
    document.addEventListener('visibilitychange', onVisible);
    window.addEventListener('focus', onFocus); window.addEventListener('pageshow', onFocus); window.addEventListener('pagehide', onHide);
    setObservation(previous => ({ ...previous, confirmed: false, checking: true }));
    polling.start();
    return () => {
      disposed = true; polling.stop(); refresh.current = () => {};
      document.removeEventListener('visibilitychange', onVisible);
      window.removeEventListener('focus', onFocus); window.removeEventListener('pageshow', onFocus); window.removeEventListener('pagehide', onHide);
    };
  }, [client, busy]);
  const fresh = observation.confirmed && !stale && !busy;
  // A successful direct observation wins. A supplied status may provide a
  // recovery entry before the first read, but never proves root is enabled.
  const value = observation.value || status;
  const actions = adbdRootActions(value, { fresh: fresh && !disabled, busy: !!busy, available: client.available });
  const label = !fresh ? observation.checking ? '正在检测 adbd…' : '权限状态待确认'
    : actions.external ? 'adbd 已有 Root 权限'
    : value?.state === 'on' ? '已开启 · 本模块管理'
    : value?.state === 'off' ? '未开启 · 当前以 Shell 身份运行'
    : value?.state === 'unsupported' ? '当前环境暂不支持'
    : value?.state === 'changing' ? '正在切换权限…'
    : value?.state === 'error' ? '权限切换未完成' : '权限状态待确认';
  const recovery = actions.disable && (!fresh || value?.state !== 'on');
  const confirmAllowed = confirmation === true ? actions.enable : confirmation === false && actions.disable;
  return <div className="adbd-root-entry" role="group" aria-label="adbd Root 运行模式">
    <div className="row adbd-root-row">
      <span className="row-icon"><ShieldCheckmark24Regular /></span>
      <div className="row-content"><button className="permission-title" onClick={() => setInfo(true)} aria-label="adbd Root 权限说明">adbd Root<Info16Regular /></button><span className={fresh && value?.active === true ? 'access-ok' : ''}>{busy === 'set-adbd-root' ? '正在切换权限…' : label}</span></div>
      {actions.external ? <span className={'badge ' + (fresh ? 'active' : '')}>{fresh ? '外部提供' : '待确认'}</span> : recovery
        ? <button className="text-button" disabled={!!busy} onClick={() => setConfirmation(false)}>关闭并恢复</button>
        : <button className="switch" role="switch" aria-label="adbd Root 运行模式" aria-checked={actions.checked} aria-busy={busy === 'set-adbd-root'} disabled={!actions.enable && !actions.disable} onClick={() => setConfirmation(!actions.disable)}><span /></button>}
    </div>
    <div className="panel-body adbd-root-details">
      {(observation.error || fresh && value?.problem) && <p className="field-error" role="status">{observation.error || value.problem}</p>}
      {confirmation !== null && <div className="confirm-box" role="group" aria-label="确认切换 adbd 权限">
        <p>{confirmation ? '开启' : '关闭'}会重启系统 adbd，当前 USB 和网络调试连接会断开，之后需在电脑手动连接。共享开关和配对信息保留，不会自动补试或挂载。</p>
        {!confirmAllowed && <p>当前权限状态已变化，请重新检测后操作。</p>}
        <div className="button-row"><button className="secondary-button" disabled={!!busy} onClick={() => setConfirmation(null)}>取消</button><button className="danger-button" disabled={!confirmAllowed} onClick={async () => {
          if (!confirmAllowed) return;
          const enabled = confirmation; setConfirmation(null);
          await run('set-adbd-root', { enabled }, client.preview ? '预览状态已切换，未操作手机。' : '权限操作已返回，实际权限以检测结果为准；电脑如已断开，请手动连接。');
          refresh.current();
        }}>{confirmation ? '确认开启' : '确认关闭'}</button></div>
      </div>}
    </div>
    <Sheet open={info} title="adbd Root" onClose={() => setInfo(false)}><p className="sheet-note">{fresh && actions.external ? '已有其他方式提供 adbd Root，USBLink 不接管或关闭它。' : '让远程 adb shell、push / pull 使用 adbd 的 Root 权限，与 WebUI Shell 授权分别管理。默认关闭，仅本次开机有效；停止模块或重启后不会自动赋予 Root。'}</p><p className="sheet-note">切换会重启系统 adbd 并中断调试，之后需在电脑手动连接。</p><button type="button" className="secondary-button full" disabled={!!busy || observation.checking || !client.available} onClick={() => refresh.current()}><ArrowSync20Regular />重新检测 adbd</button></Sheet>
  </div>;
}
