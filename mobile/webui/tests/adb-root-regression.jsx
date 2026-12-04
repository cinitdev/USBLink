import React, { act } from 'react';
import { createRoot } from 'react-dom/client';
import { AdbdRootControl } from '../src/adb-root.jsx';

globalThis.IS_REACT_ACT_ENVIRONMENT = true;
Object.defineProperty(document, 'hidden', { configurable: true, value: false });
const fixture = document.getElementById('fixture'), result = document.getElementById('result');
const check = (value, message) => { if (!value) throw new Error(message); };
const tick = () => new Promise(resolve => setTimeout(resolve, 0));
const off = { state: 'off', active: false, owned: false, supported: true, provider: 'ksu', enabled: false, problem: null };
let current = off, reads = 0, writes = [], hold, holdReads = false, tree;
const client = { available: true, request(action) {
  check(action === 'get-adbd-root', '轮询不得执行权限切换'); reads++;
  return holdReads ? new Promise(resolve => { hold = resolve; }) : Promise.resolve(current);
} };
const run = async (action, payload) => { writes.push({ action, payload }); return { adbRoot: current }; };
const switchButton = () => fixture.querySelector('[role="switch"]');
const byText = value => [...fixture.querySelectorAll('button')].find(button => button.textContent.trim() === value);
async function mount(value, props = {}) {
  current = value; tree = createRoot(fixture);
  await act(async () => { tree.render(<AdbdRootControl client={client} status={value} run={run} {...props} />); await tick(); });
}
async function unmount() { await act(async () => { tree.unmount(); }); tree = null; }
try {
  await mount(off);
  check(!switchButton().disabled, '已确认普通 adbd 应允许手动开启');
  await act(async () => { switchButton().click(); });
  check(writes.length === 0, '首次点击只能打开确认提示');
  check(fixture.textContent.includes('当前 USB 和网络调试连接会断开'), '确认必须说明现有调试中断');
  await act(async () => { byText('取消').click(); });
  check(writes.length === 0 && !byText('确认开启'), '取消不能提交权限操作');
  await act(async () => { switchButton().click(); });
  await act(async () => { byText('确认开启').click(); await tick(); });
  check(writes.length === 1 && writes[0].action === 'set-adbd-root' && writes[0].payload.enabled === true, '确认仅提交一次开启');
  await unmount();
  await mount({ ...off, state: 'external', active: true, provider: null });
  check(!switchButton() && fixture.textContent.includes('adbd 已有 Root 权限'), '外部 Root 只读显示，不能显示开关');
  await unmount();
  await mount({ ...off, state: 'error', active: null, owned: true, enabled: true }, { stale: true, disabled: true });
  check(!byText('关闭并恢复').disabled, '拥有的失败状态即使其他状态过期仍保留恢复入口');
  await act(async () => { byText('关闭并恢复').click(); });
  await act(async () => { byText('确认关闭').click(); await tick(); });
  check(writes.length === 2 && writes[1].payload.enabled === false, '恢复只提交一次关闭');
  await unmount();
  await mount(off);
  holdReads = true;
  Object.defineProperty(document, 'hidden', { configurable: true, value: true });
  await act(async () => { document.dispatchEvent(new Event('visibilitychange')); await tick(); });
  check(switchButton().disabled, '隐藏后旧权限观察必须失效');
  Object.defineProperty(document, 'hidden', { configurable: true, value: false });
  await act(async () => { document.dispatchEvent(new Event('visibilitychange')); await tick(); await tick(); });
  check(switchButton().disabled && hold, '返回后必须等待新的权限检测');
  const oldReads = reads;
  await unmount();
  await act(async () => { hold(off); await tick(); });
  check(reads === oldReads && writes.length === 2, '离开页面的旧响应不能重新轮询或提交操作');
  result.textContent = 'PASS · 单次确认、取消、外部 Root、失败恢复、隐藏失效、卸载后旧响应隔离。';
} catch (error) { result.textContent = 'FAIL · ' + error.message + '\n' + fixture.textContent; }
finally { if (tree) await unmount(); delete document.hidden; globalThis.IS_REACT_ACT_ENVIRONMENT = false; }
