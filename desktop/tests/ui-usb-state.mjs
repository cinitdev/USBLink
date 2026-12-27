import { desktopOrigin, mockWebView } from './webview-fixture.mjs';
import assert from "node:assert/strict";
import { createRequire } from "node:module";
import { mkdir } from "node:fs/promises";

const require = createRequire(import.meta.url);
const { chromium } = require(process.env.PLAYWRIGHT_MODULE || "playwright");
const browser = await chromium.launch({ channel: process.env.PLAYWRIGHT_CHANNEL || "msedge", headless: true });
const page = await browser.newPage({ viewport: { width: 1180, height: 760 } });
const errors = [];
await mkdir("artifacts/test-results", { recursive: true });
page.on("pageerror", (error) => errors.push(error.message));
await mockWebView(page);
await page.addInitScript(() => {
  const phone = { busId: "3-2", vidPid: "18d1:4ee7", name: "Redmi K40", detail: "Android 设备", friendlyName: true, shared: true, attached: false };
  const peer = { name: "LAPTOP", ip: "10.126.126.2", os: "windows", usbKind: "usbip", online: true, usbReady: true, latency: "5", tunnel: "udp" };
  const mesh = { configured: true, running: true, localIp: "10.126.126.1", networkName: "test-network", relay: "tcp://127.0.0.1:11010", peerCount: 1, peers: [peer], needsRepair: false, problem: null };
  const environment = { computerName: "TEST-PC", usbipdInstalled: true, usbipInstalled: true, usbipSafe: true, meshConfigured: true, easytierVersion: "2.6.4", usbipVersion: "0.9.8.0" };
  const state = { phone, attached: [], remoteError: false, portError: false, noPeers: false, calls: {}, pendingAttach: null };
  window.usbTest = state;
  window.mockDesktop = {
    async invoke(command, args = {}) {
      state.calls[command] = (state.calls[command] || 0) + 1;
      switch (command) {
        case "get_sharing_session": return { phase: "ready", ready: true, problem: null };
        case "get_environment_status": return environment;
        case "get_mesh_status": return state.noPeers ? { ...mesh, running: false, peersKnown: false, peers: [], peerCount: 0, problem: "模拟网络查询失败" } : mesh;
        case "list_local_devices": return [{ ...phone, attached: true }];
        case "list_remote_devices":
          if (state.remoteError) throw new Error("模拟远程列表超时");
          return [phone];
        case "list_attached_devices":
          if (state.portError) throw new Error("模拟端口读取失败");
          return state.attached.map((device) => ({ ...device }));
        case "ensure_mesh_service_current": return false;
        case "ensure_usb_sharing_ready": return true;
        case "attach_devices":
          await new Promise((resolve) => { state.pendingAttach = resolve; });
          state.attached = [{ ...phone, host: peer.ip, port: 1, attached: true, enumeration: {state: "ready"} }];
          return state.attached.map(device => ({ ...device }));
        case "detach_all_devices": state.attached = []; return;
        case "detach_device":
          state.detachTarget = args.target;
          await new Promise((resolve, reject) => { state.finishDetach = success => success ? resolve() : reject(new Error("模拟单设备断开失败")); });
          state.attached = state.attached.filter(device => device.port !== args.target.port);
          return state.attached.map(device => ({ ...device }));
        default: throw new Error("Unexpected command: " + command);
      }
    },
  };
});
try {
  await page.goto(desktopOrigin);
  await page.getByText("正在被使用", { exact: true }).waitFor();
  assert.equal(await page.getByRole("button", { name: "停止共享", exact: true }).count(), 1);
  await page.getByRole("button", { name: "连接", exact: true }).click();
  const networkTab = page.getByRole("tab", { name: /^网络设备/ });
  const mountedTab = page.getByRole("tab", { name: /^已连接/ });
  const refresh = page.getByRole("button", { name: "刷新连接状态", exact: true });
  const phoneChoice = page.getByRole("checkbox", { name: "选择 Redmi K40", exact: true });
  const imported = page.getByRole("region", { name: "已连接到本机的 USB", exact: true });
  const mounts = imported.locator(".cx-mount-row");
  const confirmEmpty = async () => {
    await imported.getByText("还没有连接 USB 设备", { exact: true }).waitFor();
    assert.equal(await mounts.count(), 0);
    assert.equal(await imported.getByRole("button", { name: "断开全部" }).count(), 0);
  };
  await phoneChoice.click();
  await page.getByRole("button", { name: "连接所选设备", exact: true }).click();
  await page.waitForFunction(() => !!window.usbTest.pendingAttach);
  const remoteReads = await page.evaluate(() => window.usbTest.calls.list_remote_devices);
  await page.evaluate(() => { window.usbTest.remoteError = true; });
  assert.equal(await refresh.isDisabled(), true);
  await page.evaluate(() => window.dispatchEvent(new Event("focus")));
  assert.equal(await page.evaluate(() => window.usbTest.calls.list_remote_devices), remoteReads, "discovery waits for an in-progress import");
  assert.equal(await page.getByRole("button", { name: "正在连接…", exact: true }).isDisabled(), true);
  await page.evaluate(() => window.usbTest.pendingAttach());
  await page.getByRole("status").filter({ hasText: /模拟远程列表超时/ }).waitFor();
  assert.equal(await phoneChoice.isDisabled(), true);
  assert.equal(await page.getByRole("button", { name: "连接所选设备", exact: true }).count(), 0,
    "successful attach clears the bulk action even if the next export query fails");
  await mountedTab.click();
  await imported.getByText("Redmi K40", { exact: true }).waitFor();
  await imported.getByText("已连接", { exact: true }).waitFor();
  await page.screenshot({ path: "artifacts/test-results/ui-usb-connected.png" });

  await page.evaluate(() => { window.usbTest.noPeers = true; });
  await refresh.click();
  await imported.getByText("对方状态待确认", { exact: true }).waitFor();
  await imported.getByText(/来自 LAPTOP/).waitFor();
  assert.equal(await imported.getByText("Redmi K40", { exact: true }).count(), 1);
  await page.setViewportSize({ width: 820, height: 600 });
  await page.screenshot({ path: "artifacts/test-results/ui-usb-peer-query-failed-820.png" });
  const overflow = await page.evaluate(() => document.documentElement.scrollWidth > window.innerWidth);
  assert.equal(overflow, false, "No horizontal overflow at minimum window size");

  await page.evaluate(() => { window.usbTest.portError = true; });
  await refresh.click();
  await imported.getByRole("status").filter({ hasText: /无法读取挂载状态.*模拟端口读取失败/ }).waitFor();
  await imported.getByText("状态待确认", { exact: true }).waitFor();
  assert.equal(await imported.getByText("Redmi K40", { exact: true }).count(), 1);
  await page.screenshot({ path: "artifacts/test-results/ui-usb-unconfirmed-820.png" });

  await page.evaluate(() => { window.usbTest.portError = false; window.usbTest.noPeers = false; window.usbTest.remoteError = false; });
  await refresh.click();
  await imported.getByText("已连接", { exact: true }).waitFor();
  await networkTab.click();
  await phoneChoice.waitFor();
  assert.equal(await phoneChoice.isDisabled(), true);
  await mountedTab.click();
  await imported.getByRole("button", { name: "断开全部", exact: true }).click();
  await confirmEmpty();
  await networkTab.click();
  await page.getByText("可连接", { exact: true }).waitFor();
  assert.equal(await phoneChoice.isDisabled(), false);

  await page.evaluate(() => {
    const state = window.usbTest;
    state.attached = Array.from({ length: 6 }, (_, index) => ({ ...state.phone, name: "Redmi K40 " + (index + 1), host: "10.126.126." + (index + 2), port: index + 1, attached: true, enumeration: {state: "ready"} }));
  });
  await refresh.click();
  await mountedTab.click();
  await imported.getByText("Redmi K40 6", { exact: true }).waitFor();
  assert.equal(await imported.getByText("已连接", { exact: true }).count(), 1);
  assert.equal(await imported.getByText("对方状态待确认", { exact: true }).count(), 5);
  await page.screenshot({ path: "artifacts/test-results/ui-usb-six-devices-820.png" });
  const other = mounts.filter({ hasText: '本机端口 2' });
  const first = mounts.filter({ hasText: '本机端口 1' });
  const allCalls = await page.evaluate(() => window.usbTest.calls.detach_all_devices || 0);
  await other.getByRole('button', { name: /断开/ }).click();
  await page.waitForFunction(() => !!window.usbTest.finishDetach);
  assert.deepEqual(await page.evaluate(() => window.usbTest.detachTarget), { host: '10.126.126.3', port: 2, busId: '3-2', vidPid: '18d1:4ee7' });
  assert.equal(await other.getAttribute('aria-busy'), 'true');
  assert.equal(await first.getByRole('button', { name: /断开/ }).isDisabled(), true);
  assert.equal(await mounts.count(), 6);
  assert.equal(await refresh.isDisabled(), true);
  await page.evaluate(() => window.dispatchEvent(new Event('focus')));
  assert.equal(await other.getAttribute('aria-busy'), 'true');
  await page.screenshot({ path: 'artifacts/test-results/usb-single-disconnect-pending-820.png' });
  await page.evaluate(() => window.usbTest.finishDetach(true));
  await other.waitFor({ state: 'detached' });
  assert.equal(await mounts.count(), 5);
  assert.equal(await first.getByRole('button', { name: /断开/ }).isEnabled(), true);
  assert.equal(await page.evaluate(() => window.usbTest.calls.detach_all_devices || 0), allCalls);
  assert.equal(await page.evaluate(() => window.usbTest.calls.detach_device), 1);
  const failed = mounts.filter({ hasText: '本机端口 3' });
  await failed.getByRole('button', { name: /断开/ }).click();
  await page.waitForFunction(() => window.usbTest.detachTarget.port === 3);
  await page.evaluate(() => window.usbTest.finishDetach(false));
  await page.getByText(/模拟单设备断开失败$/).waitFor();
  assert.equal(await mounts.count(), 5);
  assert.equal(await failed.getByRole('button', { name: /断开/ }).isEnabled(), true);
  assert.equal(await page.evaluate(() => window.usbTest.calls.detach_device), 2);
  assert.equal(await page.evaluate(() => window.usbTest.calls.detach_all_devices || 0), allCalls);
  await page.setViewportSize({ width: 1180, height: 760 });
  await page.screenshot({ path: 'artifacts/test-results/usb-single-disconnect-1180.png' });
  await page.evaluate(() => { window.usbTest.attached = []; });
  await refresh.click();
  await confirmEmpty();
  assert.deepEqual(errors, []);
  console.log("PASS: attach, peer loss, port failure/recovery, detach-all, single disconnect pending/success/failure, six hosts and actual empty snapshot; no browser errors.");
} finally {
  await browser.close();
}
