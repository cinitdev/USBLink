import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { spawnSync } from 'node:child_process';
import { fileURLToPath } from 'node:url';

// Run action.sh with fixture clocks, process identity and control responses.
// No daemon or phone process is started, queried, or stopped by this test.
const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const bash = process.env.USBLINK_TEST_BASH || (process.platform === 'win32' ? 'C:/Program Files/Git/bin/bash.exe' : 'bash');
const posix = value => process.platform === 'win32'
  ? value.replaceAll('\\', '/').replace(/^([A-Za-z]):/, (_, drive) => '/' + drive.toLowerCase())
  : value;
const quote = value => "'" + value.replaceAll("'", "'\\''") + "'";
const original = (await fs.readFile(path.join(root, 'module/action.sh'), 'utf8')).replaceAll('\r\n', '\n');
assert.ok(original.includes('launcher=$(launch_supervisor)'), 'Action uses the independent service launcher');
assert.ok(original.includes('state_live startup.error'), 'Startup errors use the resolved state path');
await fs.mkdir(path.join(root, 'build'), { recursive: true });

const scenarios = [
  { name: 'ready', readyAt: 1, reads: 1, sleeps: 0, starts: 0, success: true },
  { name: 'later-ready', readyAt: 4, reads: 4, sleeps: 2, starts: 1, success: true },
  { name: 'killed-worker-recovery', readyAt: 18, reads: 18, sleeps: 16, starts: 1, success: true },
  { name: 'existing-supervisor', launcherAlive: false, readyAt: 4, reads: 4, sleeps: 2, starts: 1, success: true },
  { name: 'stale-startup-error', startupError: '旧启动失败', readyAt: 4, reads: 4, sleeps: 2, starts: 1, success: true },
  { name: 'never-ready', reads: 47, sleeps: 45, starts: 1, pending: true },
  { name: 'startup-error', launcherAlive: false, workerAlive: false, reads: 2, sleeps: 0, starts: 1, startupError: '无法保存守护进程状态，启动已取消。' },
  { name: 'daemon-fixed-error', launcherAlive: false, workerAlive: false, reads: 2, sleeps: 0, starts: 1, daemonError: true },
  { name: 'timeout', reads: 13, sleeps: 11, starts: 1, timeout: true, pending: true },
  { name: 'not-json-success', reads: 47, sleeps: 45, starts: 1, misleading: true, pending: true },
  { name: 'failed-exit-with-json', reads: 47, sleeps: 45, starts: 1, failedSuccess: true, pending: true },
  { name: 'disabled', reads: 0, sleeps: 0, starts: 0, flag: 'disable' },
  { name: 'removed', reads: 0, sleeps: 0, starts: 0, flag: 'remove' },
  { name: 'flock-unavailable', reads: 0, sleeps: 0, starts: 0, noFlock: true },
];

const selected = process.argv[2] ? scenarios.filter(item => item.name === process.argv[2]) : scenarios;
assert.ok(selected.length > 0, 'Unknown action scenario');
for (const scenario of selected) {
  const temp = await fs.mkdtemp(path.join(root, 'build', 'action-test-'));
  const directory = posix(temp);
  const module = directory + '/module';
  const state = directory + '/state';
  await fs.mkdir(path.join(temp, 'module/bin'), { recursive: true });
  await fs.mkdir(path.join(temp, 'state'));
  await fs.writeFile(path.join(temp, 'state/uptime'), '0.00 0.00\n');
  if (scenario.flag) await fs.writeFile(path.join(temp, 'module', scenario.flag), '');
  if (scenario.startupError) await fs.writeFile(path.join(temp, 'state/startup.error'), scenario.startupError + '\n');
  const fixedDaemonError = '{"ok":false,"error":"控制服务已经运行"}';
  if (scenario.daemonError) {
    await fs.writeFile(path.join(temp, 'state/daemon.log'),
      'RUNTIME_PRIVATE_SENTINEL runtime detail must not appear in the UI\n' + fixedDaemonError + '\nSECOND_PRIVATE_SENTINEL\n');
  }

  const common = `STATE=${quote(state)}
echo() {
  case "$*" in *USBLink*|*正在*) printf '%s\\n' progress >> "$STATE/order";; esac
  builtin echo "$@"
}
state_live() { printf '%s/%s\\n' "$STATE" "$1"; }
BUSYBOX=fake_busybox
find_flock() {
  echo flock >> "$STATE/order"
  [ ${scenario.noFlock ? '1' : '0'} -eq 0 ] || { echo '模拟：管理器缺少 BusyBox flock' >&2; return 1; }
}
launch_supervisor() { echo start >> "$STATE/order"; printf '42\\n'; }
owned_record() {
  [ "$1" = "$STATE/supervisor.lock/pid" ] && [ "$2" = supervisor ] && [ ${scenario.workerAlive === false ? '0' : '1'} -eq 1 ]
}
kill() {
  [ "$1" = -0 ] || { echo 'Action must not signal any process' >&2; exit 93; }
  [ ${scenario.launcherAlive === false ? '0' : '1'} -eq 1 ]
}
advance_clock() {
  read -r clock ignored < "$STATE/uptime"
  clock=\${clock%%.*}
  printf '%s.00 0.00\\n' "$((clock+$1))" > "$STATE/uptime"
}
sleep() {
  [ "$#" -eq 1 ] && [ "$1" = 1 ] || { echo 'Unexpected sleep' >&2; exit 91; }
  echo sleep >> "$STATE/order"
  advance_clock 1
}
fake_busybox() {
  [ "$#" -eq 4 ] && [ "$1" = timeout ] && [ "$2" = 3 ] && [ "$3" = "$MODDIR/bin/usblinkctl" ] && [ "$4" = status ] || {
    echo 'Unexpected native command' >&2; return 92;
  }
  echo read >> "$STATE/order"
  count=0
  [ ! -f "$STATE/reads" ] || read -r count < "$STATE/reads"
  count=$((count+1))
  printf '%s\\n' "$count" > "$STATE/reads"
  [ ${scenario.timeout ? '1' : '0'} -eq 0 ] || { advance_clock 3; return 124; }
  if [ ${scenario.failedSuccess ? '1' : '0'} -eq 1 ]; then
    printf '%s\\n' '{"ok":true,"data":{"sharing":{"enabled":false}}}'
    return 1
  elif [ ${scenario.readyAt || '999'} -le "$count" ]; then
    printf '%s\\n' '{"ok":true,"data":{"sharing":{"enabled":false}}}'
  elif [ ${scenario.misleading ? '1' : '0'} -eq 1 ]; then
    printf '%s\\n' 'requested start; ok=true but no daemon has answered'
  else
    printf '%s\\n' '{"ok":false,"error":"模块控制服务未运行，请在 APatch 模块页点击操作启动"}'
    return 1
  fi
}
`;
  await fs.writeFile(path.join(temp, 'module/bin/common.sh'), common);
  const script = original.replace('#!/system/bin/sh', '#!/bin/sh')
    .replace('/proc/uptime', quote(state + '/uptime'))
    .replaceAll('/data/adb/', directory + '/adb/')
    .replaceAll('/system/bin/sh', quote(posix(bash)));
  assert.ok(!script.includes('/system/bin/'), 'Fixture must contain no Android executable path');
  assert.ok(!script.includes('/data/adb/'), 'Fixture must contain no real module/data path');
  await fs.writeFile(path.join(temp, 'module/action.sh'), script);

  const run = spawnSync(bash, ['--noprofile', '--norc', module + '/action.sh'], { encoding: 'utf8', timeout: 5000 });
  assert.ifError(run.error);
  const detail = `${scenario.name}\n${run.stdout}\n${run.stderr}`;
  if (scenario.name === 'killed-worker-recovery') assert.equal(run.status, 0, detail);
  const order = (await fs.readFile(path.join(temp, 'state/order'), 'utf8').catch(() => '')).trim().split('\n').filter(Boolean);
  if (!scenario.flag && !scenario.noFlock) {
    assert.ok(order.indexOf('progress') >= 0 && order.indexOf('progress') < order.indexOf('read'),
      'The manager must receive progress before action.sh waits for service readiness');
  }
  assert.equal(order.filter(item => item === 'read').length, scenario.reads, detail);
  assert.equal(order.filter(item => item === 'sleep').length, scenario.sleeps, detail);
  assert.equal(order.filter(item => item === 'start').length, scenario.starts, detail);
  assert.doesNotMatch(run.stdout, /RUNTIME_PRIVATE_SENTINEL|SECOND_PRIVATE_SENTINEL/, 'Raw daemon output must remain private');
  if (scenario.success) {
    assert.equal(run.status, 0, detail);
    assert.match(run.stdout, /USBLink 控制服务已就绪/, detail);
    assert.doesNotMatch(run.stdout, /启动未确认|未能就绪/, detail);
    const operations = order.filter(item => item !== 'progress');
    assert.equal(operations[0], 'flock', detail);
    assert.equal(operations.at(-1), 'read', 'Return immediately after actual readiness, without an extra sleep');
    if (scenario.sleeps > 10) assert.ok(order.filter(item => item === 'progress').length > 4, 'Long recovery keeps reporting progress');
  } else {
    assert.equal(run.status, 1, detail);
    assert.doesNotMatch(run.stdout, /控制服务已就绪/, 'A launch request, failed ctl call, or timeout must never count as readiness');
    if (scenario.startupError) {
      assert.ok(run.stdout.includes(scenario.startupError), detail);
    } else if (scenario.flag) {
      assert.match(run.stdout, /模块已禁用或待卸载/, detail);
      assert.deepEqual(order, [], detail);
    } else if (scenario.noFlock) {
      assert.match(run.stderr, /缺少 BusyBox flock/, detail);
      assert.deepEqual(order.filter(item => item !== 'progress'), ['flock'], detail);
    } else if (scenario.pending) {
      assert.match(run.stdout, /仍在启动或恢复中，尚未确认就绪/, detail);
      assert.doesNotMatch(run.stdout, /后台启动已退出|"ok":false/, detail);
      const elapsed = Number((await fs.readFile(path.join(temp, 'state/uptime'), 'utf8')).split(' ')[0]);
      assert.ok(elapsed <= 50, 'A slow status call cannot multiply a 45-second readiness deadline');
    } else {
      assert.match(run.stdout, /后台启动已退出/, detail);
      if (scenario.daemonError) assert.ok(run.stdout.includes(fixedDaemonError), detail);
    }
  }
}
console.log(`PASS: ${selected.length} action readiness lifecycle scenarios`);
