import React from 'react';
import { Phone48Regular, Power24Regular, ChevronRight20Regular, Desktop24Regular } from '@fluentui/react-icons';

// The saved preference and verified runtime state intentionally remain separate.
export function DeviceOverview({ device, sharing, stale, disabled, busy, busyMessage, usbMode, sessions, statusLabel, onConnections, onToggle, enableBlocked = '' }) {
  return <section className="device-stage" aria-label="本机设备概览">
    <span className={`phone-emblem ${sharing.active && !stale ? 'active' : ''}`}><Phone48Regular aria-hidden="true" /></span>
    <h2>{device?.model || '等待手机信息'}</h2>
    <p className="device-subtitle">Android {device?.androidVersion || '—'}{device?.modelCode && device.modelCode !== device.model ? ` · ${device.modelCode}` : ''}</p>
    <p className={`runtime-pill ${stale || sharing.state === 'error' ? 'uncertain' : sharing.active ? 'ready' : ''}`}><i />{stale ? '状态未确认' : statusLabel}</p>
    <div className="share-action">
      <button className={`share-button ${sharing.enabled ? 'enabled' : ''}`} role="switch" aria-checked={!!sharing.enabled} aria-busy={busy === 'set-sharing'} aria-label={usbMode ? '共享这台手机' : '共享本机调试'} disabled={disabled || (!sharing.enabled && !!enableBlocked)} onClick={onToggle}>
        {busy === 'set-sharing' ? <span className="progress-ring" /> : <Power24Regular />}<span>{busy === 'set-sharing' ? '正在处理…' : sharing.enabled ? '关闭共享' : '开启共享'}</span>
      </button>
      <p>{busy === 'set-sharing' ? busyMessage : sharing.enabled ? '已保存开启偏好 · 关闭后保留配对' : enableBlocked || '开启后，这台手机可被远程连接'}</p>
    </div>
    <button className="session-link" onClick={onConnections} aria-label="查看远程连接"><Desktop24Regular /><span>{stale || !device ? '连接状态待确认' : sessions.length ? `${sessions.length} 个远程会话` : '等待电脑连接'}</span><ChevronRight20Regular /></button>
  </section>;
}
