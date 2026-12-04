import React, { useEffect, useRef, useState } from 'react';
import { Timer24Regular, Desktop24Regular, ShieldCheckmark24Regular } from '@fluentui/react-icons';

const format = ms => { const s = Math.max(0, Math.floor(ms / 1000)); return `${Math.floor(s / 3600).toString().padStart(2, '0')}:${Math.floor(s / 60 % 60).toString().padStart(2, '0')}:${(s % 60).toString().padStart(2, '0')}`; };
export function SharingLimit({ sharing, stale, disabled, run }) {
  const timing = sharing?.timing;
  const [minutes, setMinutes] = useState('0'), [edited, setEdited] = useState(false), [age, setAge] = useState(0);
  useEffect(() => { if (!edited) setMinutes(String(timing?.limitMinutes || 0)); }, [timing?.limitMinutes, edited]);
  useEffect(() => {
    const start = Date.now(); setAge(0);
    const timer = setInterval(() => { if (!document.hidden) setAge(Date.now() - start); }, 1000);
    return () => clearInterval(timer);
  }, [timing]);
  const fresh = !stale && age <= 10000;
  const elapsed = format((timing?.elapsedMs || 0) + (sharing?.enabled ? age : 0));
  const remaining = Math.max(0, (timing?.remainingMs || 0) - age);
  return <><div className="section-heading"><h2>限时共享</h2><span>到期自动关闭</span></div><section className="group sharing-limit">
    <div className="row"><span className="row-icon"><Timer24Regular /></span><div className="row-content"><strong>{!fresh ? '共享时间待同步' : sharing?.enabled ? `已共享 ${elapsed}` : timing?.expired ? '限时共享已结束' : '下次共享时生效'}</strong><span>{!timing ? '当前模块暂未提供限时设置' : sharing?.enabled && timing.remainingMs >= 0 ? remaining ? `剩余 ${format(remaining)}` : '已到期，正在确认停止状态' : '未设置结束时间'}</span></div></div>
    <form className="sharing-limit-form" onSubmit={async event => { event.preventDefault(); const result = await run('set-sharing-limit', { minutes: Number(minutes) }, Number(minutes) ? '限时时长已保存。' : '已取消限时，当前共享继续。'); if (result) setEdited(false); }}>
      <label htmlFor="share-minutes">共享时长（分钟，0 为不限时）</label><div className="limit-presets">{[0, 30, 60, 120].map(value => <button type="button" key={value} className={Number(minutes) === value ? 'selected' : ''} disabled={disabled || !timing} onClick={() => { setMinutes(String(value)); setEdited(true); }}>{value ? `${value} 分钟` : '不限时'}</button>)}</div>
      <div className="limit-input"><input id="share-minutes" type="number" min="0" max="10080" step="1" required value={minutes} disabled={disabled || !timing} onChange={event => { setMinutes(event.target.value); setEdited(true); }} /><button className="secondary-button" disabled={disabled || !edited || !timing}>保存</button></div>
      <p className="quiet-note">共享中保存时，从现在开始计算剩余时间。到期断开电脑并关闭网络，保留配对码；关闭页面或重启不会重置截止时间。</p>
    </form></section></>;
}

export function ComputerAccess({ summary, client, disabled, run }) {
  const [open, setOpen] = useState(false), [page, setPage] = useState(null), [query, setQuery] = useState(''), [loading, setLoading] = useState(false), [error, setError] = useState(''), [confirm, setConfirm] = useState(false);
  const generation = useRef(0);
  const load = async (older = false) => {
    const stamp = ++generation.current; setLoading(true);
    try { const value = await client.request('computer-access', { query, after: older ? page?.entries.at(-1)?.seq || 0 : 0 }); if (stamp !== generation.current) return; if (!Array.isArray(value.entries)) throw new Error('电脑访问记录无法确认，请更新模块'); setPage(old => older ? { ...value, entries: [...(old?.entries || []), ...value.entries] } : value); setError(''); }
    catch (cause) { if (stamp === generation.current) setError(cause.message); }
    finally { if (stamp === generation.current) setLoading(false); }
  };
  useEffect(() => { if (open && !document.hidden) void load(); return () => { generation.current++; }; }, [open, summary?.revision]);
  const edit = async (row, decision, remark) => { const result = await run('edit-computer-access', { identity: row.identity, decision, remark }, decision === 'allowed' ? '已允许访问，请在电脑手动点击连接。' : decision === 'blocked' ? summary?.enabled ? '已禁止该电脑，并断开其会话。' : '禁止记录已保存，开启访问管理后生效。' : '电脑备注已保存。'); if (result) await load(); return result; };
  return <><div className="section-heading"><h2>电脑访问</h2><span>{summary?.pending ? `${summary.pending} 台待批准` : '独立管理每台电脑'}</span></div><section className="group computer-access">
    <div className="row"><span className="row-icon"><ShieldCheckmark24Regular /></span><div className="row-content"><strong>仅允许批准的电脑</strong><span>{summary?.enabled ? '新电脑需在这里批准后连接' : '关闭时，同一配对网络内的电脑可请求连接'}</span></div><button className={`switch ${summary?.enabled ? 'on' : ''}`} role="switch" aria-checked={!!summary?.enabled} aria-label="仅允许批准的电脑" disabled={disabled || !summary?.available} onClick={() => setConfirm(true)}><span /></button></div>
    {confirm && <div className="confirm-box"><p>{summary?.enabled ? '关闭后，同一配对网络内的电脑可请求连接，系统 RSA 授权仍保留。' : '开启后，未批准电脑的当前会话会断开。请先在列表允许你正在使用的电脑。'}</p><div className="button-row"><button className="secondary-button" onClick={() => setConfirm(false)}>取消</button><button className="primary-button" disabled={disabled} onClick={async () => { if (await run('set-computer-access', { enabled: !summary.enabled }, '电脑访问设置已保存。')) setConfirm(false); }}>确认{summary?.enabled ? '关闭' : '开启'}</button></div></div>}
    {summary?.problem && <p className="message error">{summary.problem}</p>}
    <button className="access-expand" aria-expanded={open} onClick={() => setOpen(!open)}><Desktop24Regular />{open ? '收起电脑列表' : '管理电脑与访问申请'}<span>{open ? '−' : '+'}</span></button>
    {open && <div className="access-list"><form className="limit-input" onSubmit={event => { event.preventDefault(); void load(); }}><input aria-label="搜索电脑" placeholder="搜索名称、备注或地址" value={query} maxLength={80} onChange={event => setQuery(event.target.value)} /><button className="secondary-button" disabled={loading || disabled}>搜索</button></form>
      <p className="quiet-note">电脑打开 USBLink 后会出现。批准依据独立身份密钥，重启电脑不失效；重新安装或更换 Windows 用户可能需要重新批准。名称由电脑提供，请核对身份指纹。</p>
      {error && <p className="message error" role="alert">{error}</p>}{page?.entries.map(row => <AccessRow key={row.identity} enforced={summary?.enabled} row={row} disabled={disabled || loading} edit={edit} />)}
      {!page?.entries.length && <p className="quiet-note">{loading ? '正在读取…' : '暂无匹配的电脑，先让电脑在同一网络查看此手机。'}</p>}
      <div className="button-row"><button className="text-button" disabled={disabled || loading} onClick={() => load()}>{loading ? '正在同步…' : '刷新列表'}</button>{page?.hasMore && <button className="secondary-button" disabled={disabled || loading} onClick={() => load(true)}>更多电脑</button>}</div>
    </div>}</section></>;
}
function AccessRow({ row, disabled, edit, enforced }) {
  const [remark, setRemark] = useState(row.remark || ''), [confirm, setConfirm] = useState(false);
  return <article className="access-computer"><div className="access-computer-heading"><strong>{row.remark || row.name || 'Windows 电脑'}</strong><span className={`access-decision ${row.decision}`}>{({ allowed: '已允许', blocked: '已禁止', pending: '待批准' })[row.decision]}</span></div><p>{row.name} · {row.peer}</p><small title={row.identity}>身份指纹 {row.identity.slice(0, 24).match(/.{1,4}/g)?.join(' ')}…</small><small>最近出现 {new Date(row.seen).toLocaleString('zh-CN')}</small>
    <form className="limit-input" onSubmit={event => { event.preventDefault(); void edit(row, row.decision, remark); }}><input aria-label={`备注 ${row.name}`} maxLength={80} placeholder="给电脑添加备注" value={remark} onChange={event => setRemark(event.target.value)} disabled={disabled} /><button className="text-button" disabled={disabled || remark.trim() === row.remark}>保存备注</button></form>
    <div className="button-row">{row.decision !== 'allowed' && <button className="secondary-button" disabled={disabled} onClick={() => edit(row, 'allowed', remark)}>允许访问</button>}{row.decision !== 'blocked' && <button className="text-button danger" disabled={disabled} onClick={() => setConfirm(true)}>禁止访问</button>}</div>
    {confirm && <div className="confirm-box"><p>{enforced ? '禁止此电脑会立即断开它的远程会话。' : '当前访问管理已关闭，禁止记录将在开启后生效。'}</p><div className="button-row"><button className="secondary-button" onClick={() => setConfirm(false)}>取消</button><button className="danger-button" disabled={disabled} onClick={async () => { if (await edit(row, 'blocked', remark)) setConfirm(false); }}>确认禁止</button></div></div>}
  </article>;
}
