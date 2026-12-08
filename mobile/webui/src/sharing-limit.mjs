export function sharingLimitClock(sharing, age, stale) {
  const timing = sharing?.timing;
  if (!sharing?.enabled || !timing || !(timing.limitMinutes > 0)) return null;
  if (stale || !Number.isFinite(age) || age < 0 || age > 10000 || !Number.isFinite(timing.elapsedMs) || !Number.isFinite(timing.remainingMs) || timing.remainingMs < 0) return { state: 'stale' };
  const remainingMs = Math.max(0, timing.remainingMs - age);
  return { state: remainingMs ? 'active' : 'expired', elapsedMs: timing.elapsedMs + age, remainingMs };
}
