export function clockText(ms) {
  const seconds = Math.max(0, Math.floor(ms / 1000));
  return `${Math.floor(seconds / 3600).toString().padStart(2, '0')}:${Math.floor(seconds / 60 % 60).toString().padStart(2, '0')}:${(seconds % 60).toString().padStart(2, '0')}`;
}
export function sharingTime(info, now, fresh = true) {
  // Unlimited sharing has no visible clock, including an old/offline observation.
  if (!info || info.remainingMs < 0 || info.limitMinutes === 0) return null;
  const age = now - info.sampledAt;
  if (!fresh || !Number.isFinite(age) || age < 0 || age > 15000 || !Number.isFinite(info.elapsedMs) || !Number.isFinite(info.remainingMs)) return { state: 'stale', label: '共享时间待同步' };
  if (!info.enabled) return null;
  const elapsed = clockText(info.elapsedMs + age);
  const remaining = Math.max(0, info.remainingMs - age);
  return { state: remaining ? 'active' : 'expired', elapsed, remaining: clockText(remaining), label: remaining ? '' : '已到期，等待确认' };
}
