import React, { createContext, useContext, useEffect, useId, useRef } from 'react';
import { Dismiss20Regular, ChevronRight20Regular } from '@fluentui/react-icons';
export const OperationContext = createContext({ error: '', busy: '' });

/** A local task sheet. Native dialog supplies focus containment and Escape;
 * dismissing it never cancels/replays an already submitted backend operation. */
export function Sheet({ open, title, children, onClose }) {
  const operation = useContext(OperationContext);
  const dialog = useRef(null), titleId = useId(), close = useRef(onClose);
  close.current = onClose;
  useEffect(() => {
    const element = dialog.current;
    if (!open) { if (element.open) element.close(); return; }
    const previous = document.activeElement;
    element.showModal();
    element.scrollTop = 0;
    const overflow = document.body.style.overflow;
    document.body.style.overflow = 'hidden';
    return () => {
      element.close();
      document.body.style.overflow = overflow;
      if (previous?.isConnected) previous.focus({ preventScroll: true });
    };
  }, [open]);
  return <dialog ref={dialog} className="task-sheet" aria-labelledby={titleId}
    onCancel={event => { event.preventDefault(); close.current(); }}
    onClick={event => { if (event.target === dialog.current) { const r = dialog.current.getBoundingClientRect(); if (event.clientX < r.left || event.clientX > r.right || event.clientY < r.top || event.clientY > r.bottom) close.current(); } }}>
    <header className="sheet-heading"><h2 id={titleId}>{title}</h2><button className="icon-button" onClick={onClose} aria-label={`关闭${title}`}><Dismiss20Regular /></button></header>
    <div className="sheet-content">{open && <>{operation.error && <p className="message error" role="alert">{operation.error}</p>}{operation.busy && <p className="operation-status" role="status">{operation.busy}</p>}{children}</>}</div>
  </dialog>;
}
export function ActionRow({ icon: Icon, title, detail, value, onClick, disabled, danger = false }) {
  return <button type="button" className={`action-row ${danger ? 'danger' : ''}`} disabled={disabled} onClick={onClick}>
    {Icon && <span className="row-icon"><Icon /></span>}<span className="action-row-copy"><strong>{title}</strong>{detail && <small>{detail}</small>}</span>
    {value && <span className="action-row-value">{value}</span>}<ChevronRight20Regular className="row-chevron" />
  </button>;
}
export function Segments({ label, options, value, onChange }) {
  const id = useId();
  return <div className="segments" role="tablist" aria-label={label}>{options.map((item, index) => <button key={item.id} id={`${id}-${item.id}`} role="tab" type="button" aria-selected={value === item.id} tabIndex={value === item.id ? 0 : -1} onClick={() => onChange(item.id)} onKeyDown={event => {
    const next = event.key === 'ArrowRight' ? (index + 1) % options.length : event.key === 'ArrowLeft' ? (index + options.length - 1) % options.length : event.key === 'Home' ? 0 : event.key === 'End' ? options.length - 1 : null;
    if (next !== null) { event.preventDefault(); onChange(options[next].id); document.getElementById(`${id}-${options[next].id}`)?.focus(); }
  }}>{item.label}{item.count != null && <span>{item.count}</span>}</button>)}</div>;
}
