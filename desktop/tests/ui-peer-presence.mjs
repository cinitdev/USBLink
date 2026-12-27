import { desktopOrigin, mockWebView } from './webview-fixture.mjs';
import assert from "node:assert/strict";
import { createRequire } from "node:module";
import { mkdir } from "node:fs/promises";
const require = createRequire(import.meta.url);
const { chromium } = require(process.env.PLAYWRIGHT_MODULE || "playwright");
const browser = await chromium.launch({ channel: process.env.PLAYWRIGHT_CHANNEL || "msedge", headless: true });
const page = await browser.newPage({ viewport: { width: 820, height: 600 } });
const errors = [];
page.on("pageerror", error => errors.push(error.message));
await mockWebView(page);
await page.addInitScript(() => {
  localStorage.setItem("usblink.autoRefresh", "false");
  const peer = { ip: "10.126.126.2", name: "HOST-PC", os: "windows", usbKind: "usbip", online: true, usbReady: true, problem: null, latency: "4", tunnel: "udp" };
  const phone = { busId: "3-2", vidPid: "18d1:4ee7", name: "测试手机", detail: "Android", friendlyName: true, shared: true, attached: false };
  const serial = { ...phone, busId: "3-3", name: "测试串口", host: peer.ip, port: 1, attached: true, enumeration: {state: "ready"} };
  const state = window.presenceTest = { peer, phone, serial, peers: [peer], peersKnown: true, calls: {}, deferRemote: false, mounted: [serial] };
  window.mockDesktop = { async invoke(command) {
    state.calls[command] = (state.calls[command] || 0) + 1;
    switch (command) {
      case "get_sharing_session": return { phase: "ready", ready: true, problem: null };
      case "get_environment_status": return { computerName: "TEST-PC", usbipdInstalled: true, usbipInstalled: true, usbipSafe: true, easytierVersion: "2.6.4" };
      case "get_mesh_status": return { configured: true, running: true, localIp: "10.126.126.1", networkName: "presence-test", relay: "tcp://183.230.36.171:11010", peers: structuredClone(state.peers), peersKnown: state.peersKnown, peerCount: state.peers.filter(p => p.online).length, problem: null, needsRepair: false };
      case "ensure_mesh_service_current": return false;
      case "list_local_devices": return [];
      case "list_remote_devices":
        if (state.deferRemote) { state.deferRemote = false; return new Promise(resolve => { state.finishRemote = () => resolve([phone, serial]); }); }
        return [phone, serial];
      case "list_attached_devices": return state.mounted;
      case "detach_all_devices": state.mounted = []; return;
      default: throw new Error("Unexpected command: " + command);
    }
  } };
});

try {
  await page.goto(desktopOrigin);
  await page.getByRole("button", { name: "连接", exact: true }).click();
  const table = page.getByRole("region", { name: "共享的 USB 设备" });
  const source = page.getByRole("button", { name: "查看 HOST-PC 10.126.126.2 的设备" });
  const networkTab = page.getByRole("tab", { name: /^网络设备/ });
  const mountedTab = page.getByRole("tab", { name: /^已连接/ });
  const imported = page.getByRole("region", { name: "已连接到本机的 USB" });
  const attach = page.getByRole("button", { name: "连接所选设备", exact: true });
  const noAvailableAction = async () => {
    // Clearing the selection removes the bulk action entirely in the new UI.
    assert.equal(await attach.count(), 0);
    assert.equal(await table.getByRole("button", { name: /^连接 /, disabled: false }).count(), 0);
  };
  await source.getByText("已连接到本机", { exact: true }).waitFor();
  await page.getByText(/1 台设备在线/).waitFor();
  await table.getByRole("checkbox", { name: "选择 测试手机" }).check();
  assert.equal(await attach.isEnabled(), true);
  await page.evaluate(() => { window.presenceTest.deferRemote = true; });
  await page.getByRole("button", { name: "刷新连接状态", exact: true }).click();
  await page.waitForFunction(() => !!window.presenceTest.finishRemote);
  // Presence must keep polling even when automatic USB device refresh is off.
  await page.evaluate(() => { const s = window.presenceTest; s.peers = [{ ...s.peer, online: false, usbReady: false, problem: "对方电脑离线或网络不可达" }]; });
  await source.getByText("离线", { exact: true }).waitFor();
  await page.getByText(/0 台设备在线/).waitFor();
  await table.getByText("对方离线", { exact: true }).waitFor();
  await noAvailableAction();
  assert.equal(await table.getByText("已连接", { exact: true }).count(), 0);
  assert.equal(await table.locator(".cx-usb-row").count(), 0, "offline exports are removed; driver mounts only remain in the mounted section");
  await mountedTab.click();
  await imported.getByText("对方 USBLink 未运行或不可达", { exact: true }).waitFor();
  await networkTab.click();
  await page.evaluate(() => window.presenceTest.finishRemote());
  await table.getByText("对方离线", { exact: true }).waitFor();
  await noAvailableAction();
  assert.equal(await table.locator(".cx-usb-row").count(), 0, "late discovery cannot resurrect offline exports");
  assert.equal(await table.getByText("可连接", { exact: true }).count(), 0);

  // Only a failed discovery may retain a stale peer. A confirmed empty
  // snapshot must still leave the independently managed USB import visible.
  await page.evaluate(() => { window.presenceTest.peers = []; window.presenceTest.peersKnown = false; window.dispatchEvent(new Event("focus")); });
  await page.getByText(/对方 USBLink 未运行或已离开当前连接/).waitFor();
  await source.getByText("HOST-PC", { exact: true }).waitFor();
  await mkdir("artifacts/test-results", { recursive: true });
  await page.screenshot({ path: "artifacts/test-results/peer-offline-820.png" });
  assert.equal(await page.evaluate(() => document.documentElement.scrollWidth > innerWidth), false);

  await page.evaluate(() => { window.presenceTest.peersKnown = true; window.dispatchEvent(new Event("focus")); });
  await page.getByText("等待设备加入", { exact: true }).waitFor();
  assert.equal(await source.count(), 0);
  await mountedTab.click();
  await imported.getByText("对方状态待确认", { exact: true }).waitFor();
  await imported.getByText("测试串口", { exact: true }).waitFor();
  await networkTab.click();
  await page.evaluate(() => { const s = window.presenceTest; s.peers = [{ ...s.peer, usbReady: false, problem: "电脑在线，但 USB 共享服务不可达" }]; window.dispatchEvent(new Event("focus")); });
  await page.getByText(/1 台设备在线/).waitFor();
  await source.getByText("共享未就绪", { exact: true }).waitFor();
  await noAvailableAction();
  await mountedTab.click();
  await imported.getByText("共享服务不可达", { exact: true }).waitFor();
  await page.evaluate(() => { const s = window.presenceTest; s.peers = [s.peer]; window.dispatchEvent(new Event("focus")); });
  await imported.getByText("已连接", { exact: true }).waitFor();
  await networkTab.click();
  await table.getByRole("checkbox", { name: "选择 测试手机" }).check();
  assert.equal(await attach.isEnabled(), true);
  assert.equal(await page.evaluate(() => window.presenceTest.calls.attach_devices || 0), 0, "recovery never reconnects USB automatically");
  await mountedTab.click();
  await imported.getByRole("button", { name: "断开全部", exact: true }).click();
  await imported.getByText("还没有连接 USB 设备", { exact: true }).waitFor();
  assert.equal(await imported.locator(".cx-mount-row").count(), 0);
  assert.deepEqual(errors, []);
  console.log("PASS: live peer -> stale route offline -> peer removed -> online without USB service -> recovery; retained mounts, late results, no automatic attach, 820px layout");
} finally { await browser.close(); }
