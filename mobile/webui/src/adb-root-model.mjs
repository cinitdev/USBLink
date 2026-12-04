const states = new Set(['off', 'on', 'external', 'unknown', 'error', 'unsupported', 'changing']);

export function validateAdbdRoot(value) {
  if (!value || !states.has(value.state) || ![true, false, null].includes(value.active)
    || typeof value.owned !== 'boolean' || typeof value.supported !== 'boolean'
    || typeof value.enabled !== 'boolean' || !['ksu', 'portable', null].includes(value.provider)
    || !(value.problem == null || typeof value.problem === 'string')) {
    throw new Error('无法确认 adbd 权限，请更新模块后重新检测。');
  }
  if (value.state === 'external' && (value.active !== true || value.owned)
    || value.state === 'on' && value.active !== true
    || value.state === 'off' && value.active !== false) {
    throw new Error('adbd 权限观察不一致，请重新检测。');
  }
  return { state: value.state, active: value.active, owned: value.owned, supported: value.supported,
    provider: value.provider, enabled: value.enabled, problem: value.problem || '' };
}

// Actual daemon privilege is distinct from the saved preference and WebUI shell UID.
export function adbdRootActions(value, { fresh = false, busy = false, available = true } = {}) {
  const external = value?.active === true && value?.owned === false;
  const changing = busy || value?.state === 'changing';
  return {
    external,
    checked: fresh && value?.active === true && value?.owned === true,
    enable: available && !changing && fresh && !external && value?.supported === true
      && value?.active === false && value?.state === 'off' && !value?.owned,
    // A lost observation must not strand our own recovery. The daemon verifies
    // ownership again before changing anything; a known external owner always wins.
    disable: available && !changing && !external && value?.owned === true,
  };
}
