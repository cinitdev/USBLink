import React, { useState } from 'react';
import { Checkmark20Regular, Globe20Regular, NetworkCheck24Regular } from '@fluentui/react-icons';
import './network-engine.css';

export const engineName = engine => engine === 'easytier' ? 'EasyTier' : 'VNT';
const engines = [
  ['vnt', Globe20Regular, '默认使用 · 配对码免登录'],
  ['easytier', NetworkCheck24Regular, '使用相同配对码，支持直连与中继'],
];

export function NetworkEngine({ mesh, disabled, change, sharing = false }) {
  const [choice, setChoice] = useState('');
  const active = mesh.engine || 'vnt';
  const target = choice && choice !== active ? choice : '';
  const lan = mesh.sharingMode === 'lan';
  return <div className="engine-picker">
    {engines.map(([key, Icon, desc]) => <button key={key} type="button" className="engine-item"
      disabled={disabled || sharing} aria-pressed={active === key} onClick={() => setChoice(key)}>
      <Icon /><span><strong>{engineName(key)}</strong><small>{desc}</small></span>
      {active === key && <Checkmark20Regular aria-label="当前选择" />}
    </button>)}
    {target && !sharing && <div className="engine-choice">
      <p>切换到 {engineName(target)} 后，异地设备列表会更新。保留原配对码，不会自动连接 USB。</p>
      <button className="engine-btn" onClick={() => setChoice('')}>取消</button>
      <button className="engine-btn engine-primary" disabled={disabled} onClick={async () => {
        if (await change(target)) setChoice('');
      }}>确认切换</button>
    </div>}
    {sharing && <p className="engine-warning">请先在设备页关闭共享，再切换组网核心。</p>}
    <p>{lan ? '仅局域网模式下，不启动互联网组网核心。' :
      '异地连接时，双方需要选择相同的核心。局域网可离线使用。'}</p>
    {active === 'vnt' && !lan && <p>优先尝试直连。直连不通时使用 VNT 公共中继，传输速度可能受限。</p>}
  </div>;
}
