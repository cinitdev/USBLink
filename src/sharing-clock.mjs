export function clockText(ms) {
  const seconds = Math.max(0, Math.floor(ms / 1000));
  return `${Math.floor(seconds / 3600).toString().padStart(2, '0')}:${Math.floor(seconds / 60 % 60).toString().padStart(2, '0')}:${(seconds % 60).toString().padStart(2, '0')}`;
}
export function sharingTime(info, now, fresh = true) {
  if (!info) return '';
  const age = now - info.sampledAt;
  if (!fresh || !Number.isFinite(age) || age < 0 || age > 15000) return '共享时间待同步';
  if (!info.enabled) return '共享已结束';
  const elapsed = clockText(info.elapsedMs + age);
  if (info.remainingMs < 0) return `已共享 ${elapsed}`;
  const remaining = Math.max(0, info.remainingMs - age);
  return `已共享 ${elapsed} · ${remaining ? `剩余 ${clockText(remaining)}` : '已到期 · 等待状态确认'}`;
}
