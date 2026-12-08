import React, { useState } from 'react';
import { Globe24Regular, Wifi124Regular, Checkmark20Regular } from '@fluentui/react-icons';
import { ActionRow, Sheet } from './ui.jsx';
export const sharingModes = { auto: '自动', lan: '仅局域网' };

export function SharingModeControl({ mesh, sharing, stale, disabled, run }) {
  const [open,setOpen]=useState(false),[selected,setSelected]=useState('auto'),[confirm,setConfirm]=useState(false);
  const current=mesh?.sharingMode, known=current in sharingModes;
  const save=async()=>{
    if(await run('set-sharing-mode',{mode:selected},'共享方式已保存，配对码不变。')){setOpen(false);setConfirm(false);}
  };
  return <><section className="group sharing-mode">
    <ActionRow icon={current==='lan'?Wifi124Regular:Globe24Regular} title="共享方式" value={stale?'待同步':sharingModes[current]||'需更新模块'} detail={current==='lan'?'同一 Wi-Fi／热点内使用，无需互联网':'局域网优先，同时支持异地连接'} onClick={()=>{setSelected(known?current:'auto');setConfirm(false);setOpen(true);}} />
    {mesh?.modeBlocked && <p className="field-error">方式切换未完成，请重新选择并保存。</p>}
  </section><Sheet open={open} title="共享方式" onClose={()=>{setOpen(false);setConfirm(false);}}>
    <p className="sheet-note">两种方式沿用同一配对码，已批准的电脑保持不变。</p>
    <div className="sharing-mode-options" role="radiogroup" aria-label="共享方式">{['auto','lan'].map(mode=>{const Icon=mode==='lan'?Wifi124Regular:Globe24Regular;return <button key={mode} className={`mode-option ${selected===mode?'selected':''}`} type="button" role="radio" aria-checked={selected===mode} disabled={disabled||!known||stale} onClick={()=>{setSelected(mode);setConfirm(false);}}><Icon/><span><strong>{sharingModes[mode]}</strong><small>{mode==='lan'?'仅允许局域网直连，不连接公共中继':'优先准备局域网，互联网在后台独立连接'}</small></span>{selected===mode&&<Checkmark20Regular/>}</button>;})}</div>
    {!known&&<p className="field-error">当前模块不支持切换，请先更新模块。</p>}
    {confirm?<div className="confirm-box"><p>切换会重新准备设备网络并断开当前调试连接；完成后请在电脑手动点击连接。配对码和共享时限不变。</p><div className="button-row"><button className="secondary-button" disabled={disabled} onClick={()=>setConfirm(false)}>取消</button><button className="primary-button" disabled={disabled} onClick={save}>确认切换</button></div></div>:<button className="primary-button full" disabled={disabled||stale||!known||selected===current&&!mesh?.modeBlocked} onClick={()=>sharing?.enabled?setConfirm(true):save()}>保存共享方式</button>}
  </Sheet></>;
}
