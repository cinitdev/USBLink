import React, { useEffect, useRef, useState } from 'react';
import { Desktop24Regular, History24Regular, ShieldCheckmark24Regular } from '@fluentui/react-icons';
import { rates, size, duration, peerQuality, eventLabels, reportText } from './connection-health-model.mjs';

function useVisible() {
  const [visible, setVisible] = useState(!document.hidden);
  useEffect(() => { const change = () => setVisible(!document.hidden); document.addEventListener('visibilitychange', change); return () => document.removeEventListener('visibilitychange', change); }, []);
  return visible;
}
export function ConnectionQuality({ status, stale, disabled, run }) {
  const visible = useVisible(), previous = useRef(new Map());
  const [speed, setSpeed] = useState({});
  const sessions = status?.sessions || [], fresh = !stale && visible;
  useEffect(() => {
    if (!fresh) { previous.current.clear(); setSpeed({}); return; }
    const next = new Map(), values = {};
    for (const row of sessions) { values[row.id] = rates(previous.current.get(row.id), row, status?.sampleMs); next.set(row.id, { ...row, sampleMs: status?.sampleMs }); }
    previous.current = next; setSpeed(values);
  }, [status, fresh]);
  return <><div className="section-heading"><h2>当前连接</h2><span>{stale ? '上次记录 · 待同步' : `${sessions.length} 个会话`}</span></div>
    <section className="group connection-quality">{sessions.length ? sessions.map(session => {
      const quality = peerQuality(status.mesh, session.peer, fresh), current = fresh ? speed[session.id] : null;
      return <article className="quality-session" key={session.id}>
        <div className="row"><span className="row-icon"><Desktop24Regular /></span><div className="row-content"><strong>{status.mesh?.peers?.find(peer => peer.ip === session.peer)?.name || session.peer || '远程电脑'}</strong><span>{fresh ? `${quality.path} · 已连接 ${duration(session.elapsedMs)}` : '状态待同步'}</span></div><button className="text-button danger" disabled={disabled} onClick={() => run('disconnect', { id: session.id }, '已断开指定会话。')}>断开</button></div>
        <dl className="quality-metrics"><div><dt>手机接收</dt><dd>{current ? `${size(current.received)}/s` : '—'}</dd></div><div><dt>手机发送</dt><dd>{current ? `${size(current.sent)}/s` : '—'}</dd></div><div><dt>组网延迟</dt><dd>{quality.latency}</dd></div></dl>
        <p className="quality-footnote">本次累计 {size(session.bytes)} · ADB 通道统计，含协议开销</p>
      </article>;
    }) : <div className="empty-state"><Desktop24Regular /><strong>暂无远程会话</strong><p>电脑连接后显示路径、时长和传输速度。</p></div>}</section></>;
}

export function ConnectionEventLog(props) {
  const [open, setOpen] = useState(false);
  return <details className="connection-help" open={open} onToggle={event => setOpen(event.currentTarget.open)}><summary><History24Regular />连接事件<span className="event-count">{props.summary?.count || 0} 条</span></summary>{open && <EventEntries {...props} />}</details>;
}
function EventEntries({ client, summary, disabled }) {
  const [page, setPage] = useState(null), [busy, setBusy] = useState(false), [error, setError] = useState(''), [confirm, setConfirm] = useState(false);
  const [filter, setFilter] = useState('all');const filterRef = useRef(filter);filterRef.current = filter;
  const visible = useVisible(), alive = useRef(true), pending = useRef(false);
  const current = useRef(null), dirty = useRef(false), revision = useRef('');
  useEffect(() => { alive.current = true; return () => { alive.current = false; }; }, []);
  const load = async (older = false, clear = false) => {
    if (pending.current) { dirty.current = true; return; }
    pending.current = true; setBusy(true);
    try {
      const old = current.current, selected = filterRef.current;
      const result = await client.request(clear ? 'clear-events' : 'connection-events', older ? { before: old.entries.at(-1)?.id || 0, epoch: old.epoch, filter: selected } : { filter: selected });
      if (!alive.current) return;
      if (selected !== filterRef.current) { dirty.current = true; return; }
      if (!Array.isArray(result?.entries) || typeof result.epoch !== 'string') throw new Error('事件记录格式无法确认，请更新模块');
      if (older && result.epoch !== old.epoch) throw new Error('记录已清空，请重新读取最新记录');
      const next = older ? { ...result, entries: [...old.entries, ...result.entries.filter(row => !old.entries.some(item => item.id === row.id))] } : result;
      current.current = next; setPage(next); setError(''); setConfirm(false);
      if (clear && selected !== 'all') dirty.current = true;
    } catch (cause) { if (alive.current) setError(cause.message); }
    finally { pending.current = false; if (alive.current) { setBusy(false); if (dirty.current && !document.hidden) { dirty.current = false; void load(); } } }
  };
  useEffect(() => {
    const key = `${summary?.epoch}:${summary?.revision}:${filter}`;
    if (!visible || disabled || !summary) return;
    if (key !== revision.current || !current.current) { revision.current = key; if (current.current?.epoch !== summary.epoch || current.current?.filter !== filter || (current.current?.entries.length || 0) <= 50) void load(); }
  }, [summary?.epoch, summary?.revision, visible, disabled, filter]);
  const entries = (page?.entries || []).filter(row => filter === 'all' || row.kind === filter);
  return <section className="event-panel"><div className="event-toolbar"><select aria-label="事件分类" value={filter} onChange={event => setFilter(event.target.value)}>{Object.entries({ all: '全部事件', connection: '连接 / 断开', network: '网络', sharing: '共享', root: 'Root', service: '服务' }).map(([value, text]) => <option key={value} value={value}>{text}</option>)}</select><span>{page?.count ?? summary?.count ?? 0} / 200 条</span><button className="text-button" disabled={busy || disabled} onClick={() => load()}>最新</button><button className="text-button danger" disabled={busy || disabled || !page?.count} onClick={() => setConfirm(true)}>清空</button></div>
      <p className="quality-footnote">独立于 ADB 历史 · 仅在状态变化时记录</p>
      {confirm && <div className="confirm-box"><p>清空连接事件？ADB 命令历史和当前连接不受影响。</p><div className="button-row"><button className="secondary-button" disabled={busy} onClick={() => setConfirm(false)}>取消</button><button className="danger-button" disabled={busy || disabled} onClick={() => load(false, true)}>确认清空事件</button></div></div>}
      {(error || page?.problem) && <p className="field-error" role="status">{error || page.problem}</p>}
      {entries.map(row => <div className="event-row" key={`${page.epoch}-${row.id}`}><History24Regular /><div><strong>{eventLabels[row.code] || row.code}</strong><time>{new Date(row.at).toLocaleString('zh-CN', { hour12: false })}{row.peer ? ` · ${row.peer}` : ''}</time><small>{row.code}</small></div></div>)}
      {!entries.length && <p className="event-empty">{busy ? '正在读取事件…' : filter === 'all' ? '暂无连接事件' : '暂无此类事件'}</p>}
      {page?.hasMore && <button className="secondary-button full" disabled={busy || disabled} onClick={() => load(true)}>{busy ? '读取中…' : '查询更早事件'}</button>}
    </section>;
}

export function DiagnosticsPanel({ client, disabled }) {
  const [report, setReport] = useState(null), [busy, setBusy] = useState(''), [message, setMessage] = useState(''), [fallback, setFallback] = useState(false);
  const alive = useRef(true), pending = useRef(false);useEffect(() => { alive.current = true; return () => { alive.current = false; }; }, []);
  const diagnose = async () => {
    if (pending.current) return;pending.current = true;
    setBusy('check');setMessage('');setFallback(false);
    try { const result = await client.request('diagnostics'); if (!Array.isArray(result?.checks) || !Array.isArray(result?.events)) throw new Error('诊断格式无法确认，请更新模块'); if (alive.current) setReport(result); }
    catch (cause) { if (alive.current) setMessage(cause.message); }
    finally { pending.current = false;if (alive.current) setBusy(''); }
  };
  const exportReport = async () => {
    if (pending.current) return;pending.current = true;
    setBusy('export');setMessage('');
    try { const result = await client.request('export-diagnostics', { generatedAt: report.generatedAt }); if (alive.current) setMessage(`已保存：${result.path}`); }
    catch (cause) { if (alive.current) setMessage(cause.message); }
    finally { pending.current = false;if (alive.current) setBusy(''); }
  };
  return <><div className="section-heading"><h2>连接诊断</h2><span>按需检查</span></div><section className="group diagnostics-panel"><div className="row"><span className="row-icon"><ShieldCheckmark24Regular /></span><div className="row-content"><strong>一键诊断</strong><span>检查网络、adbd 与共享服务</span></div><button className="secondary-button" disabled={!!busy || disabled} onClick={diagnose}>{busy === 'check' ? '检查中…' : report ? '重新诊断' : '开始诊断'}</button></div>
    <p className="quality-footnote">只读取状态；检查过程中仍可切换页面。</p>
    {report && <><p className="quality-footnote">检查于 {new Date(report.generatedAt).toLocaleString('zh-CN')} · 此次结果不会自动刷新</p><div className="diagnostic-checks">{report.checks.map((row, index) => <div className="diagnostic-check" key={index}><div><strong>{row.title}</strong><p>{row.detail}</p></div><span className={`check-state ${row.state}`}>{{ pass: '正常', issue: '需处理', unknown: '待确认', info: '说明' }[row.state] || '待确认'}</span></div>)}</div><div className="button-row diagnostic-actions"><button className="secondary-button" disabled={!!busy} onClick={async () => { try { await navigator.clipboard.writeText(reportText(report)); setMessage('报告已复制'); } catch { setFallback(true); setMessage('当前宿主无法复制，可长按下方报告选择复制。'); } }}>复制报告</button><button className="secondary-button" disabled={!!busy || disabled} onClick={exportReport}>{busy === 'export' ? '保存中…' : '保存到下载目录'}</button></div><p className="quality-footnote">导出不含配对信息、网络地址、设备序列号及 ADB 命令内容。</p></>}
    {message && <p className="diagnostic-message" role="status">{message}</p>}
    {fallback && report && <textarea className="diagnostic-copy" aria-label="诊断报告内容" readOnly value={reportText(report)} />}
  </section></>;
}
