import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import crypto from 'node:crypto';
import { spawnSync } from 'node:child_process';
import { fileURLToPath } from 'node:url';

// Exercise the production transaction with ordinary fixture directories. Only
// Android process/manager calls and the native atomic syscall are substituted.
const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const bash = process.env.USBLINK_TEST_BASH || (process.platform === 'win32' ? 'C:/Program Files/Git/bin/bash.exe' : 'bash');
const posix = value => process.platform === 'win32' ? value.replaceAll('\\', '/').replace(/^([A-Za-z]):/, (_, d) => '/' + d.toLowerCase()) : value;
const quote = value => "'" + value.replaceAll("'", "'\\''") + "'";
const original = (await fs.readFile(path.join(root, 'module/bin/hot-update.sh'), 'utf8')).replaceAll('\r\n', '\n');
const customize = (await fs.readFile(path.join(root, 'module/customize.sh'), 'utf8')).replaceAll('\r\n', '\n');
await fs.mkdir(path.join(root, 'build'), { recursive: true });
const oldId = 'a'.repeat(32), nextId = 'b'.repeat(32);
let cases = ['flash-only', 'pending-0.3.48', 'ksu', 'legacy-active', 'first-install', 'first-install-again', 'same-version', 'repeat-zip', 'ksu-newer-install',
  'offline', 'image-manager', 'manager-failure', 'incomplete-stage', 'corrupt-payload', 'stop-failure', 'startup-failure', 'swap-failure',
  'partial-copy-resume', 'interrupted-after-swap', 'update-busy', 'disabled', 'symlink-payload', 'label-failure'];
if (process.platform === 'linux') cases.push('installer-exit');
if (process.argv[2]) cases = cases.filter(name => name === process.argv[2]);
assert.ok(cases.length > 0, 'Unknown update scenario or unsupported host');
const shell = quote(posix(bash));
const managerShell = process.platform === 'linux' && spawnSync('busybox', ['ash', '-c', ':']).status === 0
  ? 'busybox ash' : shell;
for (const name of cases) {
  const temp = await fs.mkdtemp(path.join(root, 'build', 'hot-update-test-'));
  const dir = posix(temp), active = dir + '/adb/modules/usblink-mobile', pending = dir + '/adb/modules_update/usblink-mobile';
  const state = dir + '/adb/usblink', work = state + '/runtime/module-update';
  const write = async (file, value) => { await fs.mkdir(path.dirname(file), { recursive: true }); await fs.writeFile(file, value, { mode: 0o755 }); };
  const local = value => process.platform === 'win32' ? value.replace(/^\/([a-z])\//, (_, d) => d.toUpperCase() + ':/') : value;
  const interruptionPoint = 'if [ -d "$WORK/candidate" ]; then\n  restore_origin';
  assert.equal(original.split(interruptionPoint).length, 2, 'Interrupt immediately after the real exchange');
  let androidShell = shell;
  if (process.platform === 'win32') {
    // An Android shell can rename the directory containing its open script.
    // Git Bash holds a Windows sharing lock. Load the same script first while
    // preserving its original $0, arguments, and every filesystem operation.
    await write(path.join(temp, 'android-sh'), `#!/bin/sh
script=$1; shift
exec ${shell} --noprofile --norc -c 'program=$(cat "$0") || exit 1; eval "$program"' "$script" "$@"
`);
    androidShell = quote(dir + '/android-sh');
  }
  const adapt = value => value.replaceAll('/data/adb', dir + '/adb').replaceAll('/system/bin/sh', androidShell);
  const code = adapt(original).replace('/proc/mounts', quote(dir + '/mounts'))
    .replace(interruptionPoint, `if [ -f ${quote(state + '/interrupt-swap')} ]; then rm -f ${quote(state + '/interrupt-swap')}; exit 137; fi\n${interruptionPoint}`);
  await write(path.join(temp, 'mounts'), '');
  const realRuntime = name === 'installer-exit';
  let common = `STATE=${quote(state)}
id() { printf '0\\n'; }
chcon() { [ ! -f ${quote(state + '/label-fail')} ]; }
stat() { if [ "$1" = -c ] && [ "$2" = %u ]; then printf '0\\n'; elif [ "$2" = %d ] && [ "$3" = ${quote(active)} ] && [ -f ${quote(state + '/image')} ]; then printf 'foreign\\n'; else command stat "$@"; fi; }
find_flock() { BUSYBOX=${quote(dir + '/busybox')}; }
write_record() { printf '%s 123\\n' "$2" > "$1"; }
lock_control() { return 0; }
runtime_workers_absent() { [ ! -f ${quote(state + '/workers-alive')} ]; }
state_live() { printf '%s/%s\\n' "$STATE" "$1"; }
owned_record() { [ -f ${quote(state + '/running')} ]; }
`;
  await write(path.join(temp, 'busybox'), `#!/bin/sh
case "$1" in
 flock) [ ! -f ${quote(state + '/busy')} ];;
 timeout) shift 2; "$@";;
 *) command "$@";;
esac
`);
  let action = `#!/bin/sh
build=$(sed -n 's/^buildId=//p' "\${0%/*}/build.prop")
[ "$build" != ${quote(nextId)} ] || [ ! -f ${quote(state + '/start-fail')} ] || exit 1
printf '%s\\n' "$build" > ${quote(state + '/running')}
printf 'service started\\n'
`;
  let stop = `#!/bin/sh
printf 'stop\\n' >> ${quote(state + '/operations')}
[ ! -f ${quote(state + '/stop-fail')} ] || exit 1
rm -f ${quote(state + '/running')} ${quote(state + '/workers-alive')}
`;
  const swap = `#!/bin/sh
if [ "$1" = watch-ksud ]; then
  printf '%s\\n' "$2" "$3" > ${quote(state + '/watch')}
  exit $?
fi
[ "$1" != check ] || exit 0
[ "$1" = exchange ] || exit 2
[ ! -f ${quote(state + '/swap-fail')} ] || exit 4
mv ${quote(active)} ${quote(work + '/exchange-temp')} && mv ${quote(work + '/candidate')} ${quote(active)} && mv ${quote(work + '/exchange-temp')} ${quote(work + '/candidate')} || exit 4
`;
  let status = `#!/bin/sh
[ -f ${quote(state + '/running')} ] || exit 1
build=$(cat ${quote(state + '/running')})
printf '{"ok":true,"data":{"buildId":"%s"}}\\n' "$build"
`;
  const isKsu = ['ksu', 'ksu-newer-install'].includes(name);
  const nativeKsu = (isKsu || realRuntime) && process.platform === 'linux' && process.getuid() === 0;
  let supervisor = '#!/bin/sh\n';
  let service = '#!/bin/sh\n';
  if (realRuntime) {
    assert.equal(process.getuid(), 0, 'Run the Linux process fixture as root in an isolated directory');
    const bashPath = await fs.realpath('/bin/bash');
    const pythonPath = await fs.realpath('/usr/bin/python3');
    await write(path.join(temp, 'busybox'), '#!/bin/sh\nexec "$@"\n');
    const source = async file => (await fs.readFile(path.join(root, 'module', file), 'utf8')).replaceAll('\r\n', '\n');
    const platform = text => text.replaceAll('/data/adb', dir + '/adb').replaceAll('/system/bin/sh', bashPath)
      .replaceAll('/system/bin/app_process64', pythonPath).replaceAll('/system/bin/app_process32', pythonPath)
      .replaceAll('/system/bin/app_process', pythonPath);
    common = platform(await source('bin/common.sh')) + `
find_flock() { BUSYBOX=${quote(dir + '/busybox')}; }
chcon() { return 0; }
clear_rpc_rule() { return 0; }
`;
    action = platform(await source('action.sh'));
    stop = platform(await source('bin/stop.sh'));
    status = platform(await source('bin/usblinkctl'));
    service = platform(await source('service.sh'));
    supervisor = platform(await source('bin/supervise.sh')).replaceAll(pythonPath + ' / --nice-name=usblink-mobile',
      pythonPath + ' ' + quote(dir + '/daemon.py') + ' / --nice-name=usblink-mobile');
    await write(path.join(temp, 'daemon.py'), `import json, os, pathlib, sys, time
module, state = map(pathlib.Path, sys.argv[-2:])
pid = os.getpid()
stamp = pathlib.Path(f"/proc/{pid}/stat").read_text().rsplit(") ", 1)[1].split()[19]
boot = pathlib.Path("/proc/sys/kernel/random/boot_id").read_text().strip()
build = dict(line.split("=", 1) for line in (module / "build.prop").read_text().splitlines())["buildId"]
snapshot = state / "runtime/status.snapshot"
while True:
    uptime = int(float(pathlib.Path("/proc/uptime").read_text().split()[0]))
    tmp = snapshot.with_suffix(".new")
    tmp.write_text(f"{pid} {stamp} {boot} {uptime}\\n" + json.dumps({"ok": True, "data": {"buildId": build}}, separators=(",", ":")) + "\\n")
    tmp.replace(snapshot)
    time.sleep(0.1)
`);
  }
  if (nativeKsu) {
    const src = await fs.readFile(path.join(root, 'native/module-update/swap.cpp'), 'utf8');
    await write(path.join(temp, 'swap.cpp'), src.replaceAll('/data/adb', dir + '/adb').replaceAll('/system/bin/sh', '/bin/bash'));
    const compiled = spawnSync('c++', ['-std=c++17', '-Wall', '-Wextra', '-Werror', path.join(temp, 'swap.cpp'), '-o', path.join(temp, 'native-swap')], { encoding: 'utf8' });
    assert.equal(compiled.status, 0, compiled.stderr);
  }
  async function packageAt(base, id, version) {
    const payload = {
      'module.prop': `id=usblink-mobile\nversion=${version}\n`,
      'build.prop': `version=${version}\nbuildId=${id}\nupdateFormat=1\n`,
      'action.sh': action, 'service.sh': service, 'uninstall.sh': '#!/bin/sh\n',
      'bin/common.sh': common, 'bin/stop.sh': stop, 'bin/supervise.sh': supervisor,
      'bin/usblinkctl': status, 'bin/module-swap': swap, 'bin/hot-update.sh': code,
      'lib/usblink-daemon.jar': id, 'webroot/index.html': id,
    };
    for (const [file, data] of Object.entries(payload)) await write(local(base + '/' + file), data);
    if (nativeKsu) {
      await fs.copyFile(path.join(temp, 'native-swap'), local(base + '/bin/module-swap'));
      payload['bin/module-swap'] = await fs.readFile(path.join(temp, 'native-swap'));
    }
    const manifest = Object.entries(payload).sort(([a], [b]) => a.localeCompare(b)).map(([file, data]) => crypto.createHash('sha256').update(data).digest('hex') + '  ' + file).join('\n') + '\n';
    await write(local(base + '/payload.sha256'), manifest);
    await write(local(base + '/customize.sh'), '#!/bin/sh\n');
    await write(local(base + '/README.md'), 'fixture readme');
  }
  const version = '0.3.50', oldVersion = name === 'same-version' ? version : '0.3.47';
  const live = file => local(active + '/' + file);
  const staged = file => local(pending + '/' + file);
  const data = file => local(state + '/' + file);
  const read = file => fs.readFile(file, 'utf8');
  const absent = file => assert.rejects(fs.access(file), { code: 'ENOENT' });
  const flash = () => {
    const result = spawnSync(bash, ['--noprofile', '--norc', dir + '/manager.sh'], { encoding: 'utf8', timeout: 60000, detached: realRuntime,
      env: { ...process.env, MSYS2_ARG_CONV_EXCL: '*', MSYS_NO_PATHCONV: '1' } });
    assert.ifError(result.error);
    return result;
  };
  const firstInstall = name === 'first-install' || name === 'first-install-again';
  if (!firstInstall) {
    await packageAt(active, oldId, oldVersion);
    await write(data('running'), oldId + '\n');
  }
  if (name === 'first-install-again') {
    await write(live('module.prop'), 'id=usblink-mobile\nversion=0.3.49\n');
    await write(live('update'), '');
  }
  if (name === 'legacy-active') {
    for (const file of ['build.prop', 'payload.sha256', 'bin/hot-update.sh', 'bin/module-swap']) await fs.rm(live(file));
  }
  if (name === 'pending-0.3.48') {
    const origin = data('runtime/update-origin');
    await fs.mkdir(origin, { recursive: true });
    for (const f of ['module.prop', 'action.sh']) await fs.copyFile(live(f), path.join(origin, f));
    await write(path.join(origin, 'jar.sha256'), crypto.createHash('sha256').update(oldId).digest('hex') + '\n');
    await write(live('action.sh'), '#!/bin/sh\nexit 89\n');
    await write(live('module.prop'), 'id=usblink-mobile\nversion=0.3.48\n');
    await write(live('update'), '');
  }
  const extract = async () => {
    await packageAt(pending, nextId, version);
    await write(staged('customize.sh'), adapt(customize));
  };
  await extract();
  await write(data('config/sharing.json'), 'keep-sharing');
  await write(data('history/adb-history.db'), 'keep-history');
  await write(local(dir + '/adb/modules/another-module/update'), 'other-module');
  const flags = { 'stop-failure': 'stop-fail', 'startup-failure': 'start-fail', 'swap-failure': 'swap-fail',
    'interrupted-after-swap': 'interrupt-swap', 'update-busy': 'busy', 'label-failure': 'label-fail', 'image-manager': 'image' };
  if (flags[name]) await write(data(flags[name]), '');
  if (name === 'disabled') await write(live('disable'), '');
  if (name === 'corrupt-payload') await write(staged('lib/usblink-daemon.jar'), 'corrupt');
  if (name === 'partial-copy-resume') await write(local(work + '/candidate/partial'), 'interrupted');
  if (name === 'symlink-payload') {
    const link = spawnSync(bash, ['-c', `ln -s ${quote(active + '/module.prop')} ${quote(pending + '/extra-link')}`], { encoding: 'utf8' });
    assert.equal(link.status, 0, link.stderr);
  }
  const managerEnv = isKsu ? 'KSU=true' : name === 'legacy-active' ? 'MAGISK_VER_CODE=30400' : 'APATCH=true';
  const env = `ARCH=arm64\nAPI=35\n${managerEnv}\nBOOTMODE=${name !== 'offline'}\nMODPATH=${quote(pending)}`;
  // Source customize.sh just like the real installer. Its EXIT hook must run
  // after the manager's copy and cleanup, including a nonzero installer exit.
  await write(path.join(temp, 'shell-install.sh'), `${env}
ui_print() { printf '%s\\n' "$1"; }
abort() { printf '%s\\n' "$1" >&2; exit 23; }
set_perm_recursive() { :; }
set_perm() { :; }
. "$MODPATH/customize.sh"
${name === 'incomplete-stage' ? 'exit 0' : ''}
mkdir -p ${quote(active)}
: > ${quote(active + '/update')}
cp -p "$MODPATH/module.prop" ${quote(active + '/module.prop')} || exit 24
rm -f "$MODPATH/customize.sh" "$MODPATH/README.md"
exit ${name === 'manager-failure' ? 27 : 0}
`);
  const laterWrite = `
# ksud first waits for its installer shell, then copies the staged prop and marks update.
[ "$(cat ${quote(state + '/running')})" = ${quote(nextId)} ] || exit 72
cp -p ${quote(pending + '/module.prop')} ${quote(active + '/module.prop')} || exit 73
${name === 'ksu-newer-install' ? `printf '99 456\\n' > ${quote(pending + '/.usblink-installing')}` : ''}
: > ${quote(active + '/update')}
${nativeKsu ? '' : `{ read -r build && read -r generation; } < ${quote(state + '/watch')} || exit 74
${shell} ${quote(active + '/bin/hot-update.sh')} finish-ksud "$build" "$generation"`}
`;
  await write(path.join(temp, 'manager.sh'), `${realRuntime ? `exec 12>${quote(state + '/manager-descriptor')}\ncd ${quote(pending)}\n` : ''}${managerShell} ${quote(dir + '/shell-install.sh')} || exit $?\n${isKsu ? laterWrite : ''}`);

  let result = flash();
  if (realRuntime) {
    const observe = () => spawnSync(bash, [live('bin/usblinkctl'), 'status'], { encoding: 'utf8' });
    const stopService = () => {
      const stopped = spawnSync(bash, [live('bin/stop.sh'), active], { encoding: 'utf8', timeout: 10000 });
      assert.equal(stopped.status, 0, stopped.stdout + stopped.stderr);
    };
    try {
      assert.equal(result.status, 0, result.stdout + result.stderr);
      // Managers may close their session/process group after the install shell.
      // Exercise actual action/supervise/status scripts across that boundary.
      try { process.kill(-result.pid, 'SIGHUP'); } catch (error) { if (error.code !== 'ESRCH') throw error; }
      await new Promise(resolve => setTimeout(resolve, 1800));
      const observed = observe();
      assert.equal(observed.status, 0, 'The updated service must stay available after installer exit\n' + observed.stdout + observed.stderr);
      assert.equal(JSON.parse(observed.stdout).data.buildId, nextId);
      const pid = (await read(data('runtime/supervisor.lock/pid'))).split(' ')[0];
      assert.equal(await fs.readlink('/proc/' + pid + '/cwd'), '/');
      const descriptors = await fs.readdir('/proc/' + pid + '/fd');
      for (const fd of descriptors) {
        const target = await fs.readlink('/proc/' + pid + '/fd/' + fd).catch(error => {
          if (error.code === 'ENOENT') return '';
          throw error;
        });
        assert.notEqual(target, state + '/manager-descriptor', 'The service must close inherited installer descriptors');
      }
      stopService();
      const boot = spawnSync(bash, [live('service.sh')], { encoding: 'utf8', timeout: 5000 });
      assert.equal(boot.status, 0, boot.stderr);
      let bootStatus;
      for (let count = 0; count < 50; count++) {
        bootStatus = observe();
        if (bootStatus.status === 0) break;
        await new Promise(resolve => setTimeout(resolve, 100));
      }
      assert.equal(bootStatus.status, 0, 'The normal boot service must start the same independent backend');
      assert.equal(JSON.parse(bootStatus.stdout).data.buildId, nextId);
    } finally {
      stopService();
    }
    await fs.rm(temp, { recursive: true });
    continue;
  }
  if (name === 'interrupted-after-swap') {
    assert.notEqual(result.status, 0);
    assert.equal(await read(live('lib/usblink-daemon.jar')), nextId);
    await extract(); // User flashes the same ZIP again, never invokes an action.
    result = flash();
  } else if (name === 'repeat-zip') {
    assert.equal(result.status, 0, result.stderr);
    await extract();
    result = flash();
  }
  const detail = name + '\n' + result.stdout + result.stderr;
  const failures = ['manager-failure', 'incomplete-stage', 'corrupt-payload', 'stop-failure', 'startup-failure', 'swap-failure', 'update-busy', 'disabled', 'symlink-payload', 'label-failure'];
  if (firstInstall) {
    assert.equal(result.status, 0, detail);
    assert.match(result.stdout, /首次安装.*重启/, detail);
    await absent(live('lib/usblink-daemon.jar'));
    await absent(data('running'));
    await absent(data('operations'));
    await fs.access(staged('lib/usblink-daemon.jar'));
    await fs.access(live('update'));
  } else if (name === 'ksu-newer-install') {
    assert.equal(await read(staged('.usblink-installing')), '99 456\n', detail);
    await fs.access(live('update'));
    assert.match(result.stderr, /已经不是本次暂存包/, detail);
  } else if (['offline', 'image-manager'].includes(name)) {
    assert.equal(result.status, 0, detail);
    assert.equal(await read(live('lib/usblink-daemon.jar')), oldId);
    await fs.access(staged('lib/usblink-daemon.jar'));
    await absent(data('operations'));
  } else if (failures.includes(name)) {
    assert.notEqual(result.status, 0, detail);
    assert.equal(await read(live('lib/usblink-daemon.jar')), oldId, detail);
    if (name === 'manager-failure') assert.equal(result.status, 27);
    if (name === 'startup-failure') {
      assert.match(result.stderr, /已恢复刷入前的文件/, detail);
      assert.equal(await read(live('module.prop')), `id=usblink-mobile\nversion=${oldVersion}\n`);
      assert.equal(await read(data('running')), oldId + '\n');
      await absent(local(pending)); // A reboot cannot reinstall the rejected generation.
      await fs.access(local(work + '/candidate'));
    }
    if (!['stop-failure', 'startup-failure', 'swap-failure'].includes(name)) await absent(data('operations'));
  } else {
    assert.equal(result.status, 0, detail);
    assert.equal(await read(live('lib/usblink-daemon.jar')), nextId, detail);
    assert.equal(await read(live('webroot/index.html')), nextId, detail);
    assert.equal(await read(data('running')), nextId + '\n', detail);
    if (name !== 'first-install') {
      assert.equal(await read(data('backups/module-update/previous/lib/usblink-daemon.jar')), oldId, detail);
      assert.equal(await read(data('backups/module-update/previous/module.prop')), `id=usblink-mobile\nversion=${oldVersion}\n`);
    }
    await absent(local(pending));
    await absent(live('update'));
    await absent(live('customize.sh'));
    await absent(local(work));
  }
  assert.equal(await read(data('config/sharing.json')), 'keep-sharing');
  assert.equal(await read(data('history/adb-history.db')), 'keep-history');
  assert.equal(await read(local(dir + '/adb/modules/another-module/update')), 'other-module');
  await fs.rm(temp, { recursive: true });
}
console.log(`PASS: ${cases.length} manager flash, late-marker, rollback and recovery scenarios`);
