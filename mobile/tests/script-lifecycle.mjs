import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import {spawnSync} from 'node:child_process';
import {fileURLToPath} from 'node:url';

// Run the real helper functions against fixture /proc and network commands.
// No phone, host process, routing table, or firewall is touched.
const root=path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const bash=process.env.USBLINK_TEST_BASH || (process.platform==='win32'?'C:/Program Files/Git/bin/bash.exe':'bash');
const posix=p=>process.platform==='win32'?p.replaceAll('\\','/').replace(/^([A-Za-z]):/,(_,d)=>'/'+d.toLowerCase()):p;
const quote=s=>"'"+s.replaceAll("'","'\\''")+"'";
await fs.mkdir(path.join(root,'build'),{recursive:true});
const temp=await fs.mkdtemp(path.join(root,'build','script-test-'));
const dir=posix(temp);
await fs.mkdir(path.join(temp,'state'));
await fs.mkdir(path.join(temp,'proc'));
let common=await fs.readFile(path.join(root,'module/bin/common.sh'),'utf8');
common=common.replace('STATE=/data/adb/usblink','STATE='+quote(dir+'/state'))
  .replaceAll('/proc/',dir+'/proc/').replaceAll('/system/bin/iptables','fake_iptables').replaceAll('/system/bin/ip ','fake_ip ')
  .replace('/system/bin/app_process / --nice-name=usblink-restore',quote(dir+'/app-process')+' / --nice-name=usblink-restore');
await fs.writeFile(path.join(temp,'common.sh'),common);
// Keep test doubles inside the fixture shell. Spawning a second Git Bash for
// every ip/iptables query can consume the entire test budget on Windows.
const netCommands=`fake_ip() {
local IFS=' '
printf '%s\\n' "$*" >> ${quote(dir+'/ip.log')}
case "$*" in
  '-4 rule del '*) [ -f ${quote(dir+'/allow-delete')} ] || return 1
    rm -f ${quote(dir+'/rule-present')};;
  '-4 rule show') [ ! -f ${quote(dir+'/deny-network')} ] || return 1
    [ ! -f ${quote(dir+'/empty-network')} ] || return 0
    echo '0: from all lookup local'
    [ ! -f ${quote(dir+'/foreign')} ] || echo '17891: from all to 10.126.126.0/24 fwmark 1 lookup main'
    [ ! -f ${quote(dir+'/rule-present')} ] || echo '17891: from all to 10.126.126.0/24 lookup main';;
  *) return 1;;
esac
}
fake_iptables() {
local IFS=' '
printf '%s\\n' "$*" >> ${quote(dir+'/iptables.log')}
[ ! -f ${quote(dir+'/deny-network')} ] || return 4
return 0
}`;
await fs.writeFile(path.join(temp,'app-process'),`#!/bin/sh
printf '%s\\n' "$CLASSPATH" "$@" > ${quote(dir+'/restore.log')}
[ ! -f ${quote(dir+'/restore-failure')} ] || exit 1
`,{mode:0o755});
const harness=String.raw`#!/bin/bash
set -u
. SOURCE_FILE
NET_COMMANDS
MODDIR=/data/adb/modules/usblink-mobile
FIXTURE=FIXTURE_DIR
checks=0
check() { "$@" || { echo "FAIL ($checks): $*" >&2; exit 1; }; checks=$((checks+1)); }
no() { ! "$@"; }
sleep() { :; }
readlink() { local path; IFS= read -r path < "$1.target" && printf '%s\n' "$path"; }
make_stat() {
  printf '%s (name with ) spaces) %s' "$1" "$3" > "$FIXTURE/proc/$1/stat"
  local n=0
  while [ "$n" -lt 18 ]; do printf ' 0' >> "$FIXTURE/proc/$1/stat"; n=$((n+1)); done
  printf ' %s\n' "$2" >> "$FIXTURE/proc/$1/stat"
}
make_proc() {
  local pid=$1
  mkdir -p "$FIXTURE/proc/$1"
  make_stat "$1" "$2" S
  printf '%s\n' "$3" > "$FIXTURE/proc/$1/exe.target"
  shift 3
  printf '%s\0' "$@" > "$FIXTURE/proc/$pid/cmdline"
}
KILL_MODE=exit
kill() {
  [ "$1" != -0 ] || return 0
  printf '%s\n' "$*" >> "$FIXTURE/kills"
  [ "$KILL_MODE" != exit ] || make_stat "$2" 123 Z
  return 0
}

case "$1" in
launch)
make_proc 42 123 /system/bin/app_process64 /system/bin/app_process / --nice-name=usblink-mobile io.usblink.mobile.Main serve "$MODDIR" "$STATE"
check write_record "$STATE/daemon.pid" 42
check test "$(cat "$STATE/daemon.pid")" = '42 123'
check owned_record "$STATE/daemon.pid" daemon
printf 'usblink-mobile\0' > "$FIXTURE/proc/42/cmdline"
check owned_record "$STATE/daemon.pid" daemon
check stop_record "$STATE/daemon.pid" daemon
check test ! -f "$STATE/daemon.pid"
check test "$(cat "$FIXTURE/kills")" = '-TERM 42'

mkdir -p "$STATE/supervisor.lock"
make_proc 43 222 /system/bin/sh /system/bin/sh "$MODDIR/bin/supervise.sh" "$MODDIR"
check write_record "$STATE/supervisor.lock/pid" 43
make_proc 42 123 /system/bin/app_process64 usblink-mobile
check write_record "$STATE/daemon.pid" 42
build=0123456789abcdef0123456789abcdef
printf 'CLASSPATH=x\0USBLINK_BUILD_ID=%s\0' "$build" > "$FIXTURE/proc/42/environ"
check no daemon_started "$build" # Not the supervisor's child yet.
sed -i 's/) S 0 /) S 43 /' "$FIXTURE/proc/42/stat"
check daemon_started "$build"
check no daemon_started 00000000000000000000000000000000
: > "$STATE/stopping"
check no daemon_started "$build"
rm -f "$STATE/stopping" "$STATE/supervisor.lock/pid" "$STATE/daemon.pid"
make_stat 43 222 Z
: > "$FIXTURE/proc/43/cmdline"
: > "$FIXTURE/kills"
lock_fixture() {
  [ "$1" = daemon-owner ] || return 1
  local stat
  read -r stat < "$FIXTURE/proc/42/stat" || return 1
  case "$stat" in *') Z '*) echo 0;; *) echo 42;; esac
}
# A missing PID file must not race restore-adb while the Java lock is held.
check wait_daemon_exit lock_fixture "$STATE/daemon.pid"
check test "$(cat "$FIXTURE/kills")" = '-TERM 42'
make_proc 42 123 /system/bin/app_process64 usblink-restore
: > "$FIXTURE/kills"
check no wait_daemon_exit lock_fixture "$STATE/daemon.pid"
check test ! -s "$FIXTURE/kills"
check no wait_daemon_exit false "$STATE/daemon.pid"
;;
stop)
make_proc 42 999 /system/bin/app_process64 usblink-mobile
printf '42 123\n' > "$STATE/daemon.pid"
: > "$FIXTURE/kills"
check stop_record "$STATE/daemon.pid" daemon
check test ! -s "$FIXTURE/kills"
check test ! -f "$STATE/daemon.pid"

printf '0 123\n' > "$STATE/daemon.pid"
check no stop_record "$STATE/daemon.pid" daemon
check test -f "$STATE/daemon.pid"
check test ! -s "$FIXTURE/kills"

make_proc 42 123 /system/bin/app_process64 someone-else
printf '42 123\n' > "$STATE/daemon.pid"
check no stop_record "$STATE/daemon.pid" daemon
check test -f "$STATE/daemon.pid"
check test ! -s "$FIXTURE/kills"

make_proc 42 123 /system/bin/app_process64 usblink-mobile
KILL_MODE=ignore
check no stop_record "$STATE/daemon.pid" daemon
check test -f "$STATE/daemon.pid"
check test "$(cat "$FIXTURE/kills")" = $'-TERM 42\n-KILL 42'
KILL_MODE=exit
check stop_record "$STATE/daemon.pid" daemon

make_proc 42 123 /system/bin/sh /system/bin/sh "$MODDIR/bin/mesh-run.sh" "$MODDIR"
check write_record "$STATE/mesh.pid" 42
check owned_record "$STATE/mesh.pid" mesh
check no clear_rpc_rule
check test ! -f "$FIXTURE/iptables.log"
check stop_record "$STATE/mesh.pid" mesh
check clear_rpc_rule
check grep -Fq -- '-D OUTPUT -d 127.0.0.1/32 -p tcp --dport 15891 -m owner ! --uid-owner 0 -m comment --comment usblink-mobile-rpc -j REJECT' "$FIXTURE/iptables.log"
;;
routes)
mkdir -p "$STATE/runtime"
printf '%015d' 0 | tr '0' '\000' > "$STATE/runtime/mesh.route"
printf '%0463d' 0 | tr '0' '\000' > "$STATE/runtime/mesh.toml"
check clear_route
check test ! -e "$STATE/runtime/mesh.route"
check test "$(wc -c < "$STATE/runtime/mesh.toml")" -eq 463
check no grep -q 'rule del' "$FIXTURE/ip.log"
rm -f "$STATE/runtime/mesh.toml"
rmdir "$STATE/runtime"

for input in '' '10.126.' '0.0.0.0/0' '10.126.126.0/24'; do
  printf '%s' "$input" > "$STATE/mesh.route"
  check clear_route
  check test ! -e "$STATE/mesh.route"
done
check no grep -q 'rule del' "$FIXTURE/ip.log"
printf '\000\000' > "$STATE/mesh.route"
for marker in deny-network empty-network rule-present; do
  : > "$FIXTURE/$marker"
  check no clear_route
  check test -f "$STATE/mesh.route"
  rm -f "$FIXTURE/$marker"
done
: > "$FIXTURE/rule-present"
printf '10.126.\000126.0/24' > "$STATE/mesh.route"
check no clear_route
printf '0.0.0.0/0\n' > "$STATE/mesh.route"
check no clear_route
printf '10.126.126.0/24\n' > "$STATE/mesh.route"
: > "$FIXTURE/foreign"
check no clear_route
rm -f "$FIXTURE/rule-present"
check no clear_route
check no grep -q 'rule del' "$FIXTURE/ip.log"
rm -f "$FIXTURE/foreign"
: > "$FIXTURE/rule-present"
: > "$FIXTURE/allow-delete"
check clear_route
check test ! -f "$STATE/mesh.route"
check test "$(grep 'rule del' "$FIXTURE/ip.log")" = '-4 rule del priority 17891 to 10.126.126.0/24 lookup main'
rm -f "$FIXTURE/allow-delete"
printf '10.126.126.0/24\n' > "$STATE/mesh.route"
: > "$FIXTURE/rule-present"
check no clear_route
check test -f "$STATE/mesh.route"
: > "$FIXTURE/deny-network"
check no clear_rpc_rule
;;
recovery)
flock_calls=0
flock_fail=2
exec 8>"$FIXTURE/test-control.flock"
exec 9>"$FIXTURE/test-supervisor.flock"
check test -e "$FIXTURE/test-control.flock"
check test -e "$FIXTURE/test-supervisor.flock"
fake_busybox() {
  case "$1 $2 $3" in
    'flock -n 8') : >&8 || return 2;;
    'flock -n 9') : >&9 || return 2; return 0;;
    *) return 2;;
  esac
  flock_calls=$((flock_calls+1))
  [ "$flock_calls" -gt "$flock_fail" ]
}
BUSYBOX=fake_busybox
check lock_control
check test "$flock_calls" -eq 3
flock_calls=0; flock_fail=1000
check no lock_control
check test "$flock_calls" -eq 151
check "$BUSYBOX" flock -n 9 9>&9
check restore_adb
check test ! -f "$FIXTURE/restore.log"
: > "$STATE/adbd-tcp.json"
check restore_adb
check grep -Fxq -- "$MODDIR/lib/usblink-daemon.jar" "$FIXTURE/restore.log"
check grep -Fxq -- 'restore-adb' "$FIXTURE/restore.log"
check grep -Fxq -- "$STATE" "$FIXTURE/restore.log"
: > "$FIXTURE/restore-failure"
check no restore_adb
check test -f "$STATE/adbd-tcp.json"
rm -f "$STATE/adbd-tcp.json" "$FIXTURE/restore-failure" "$FIXTURE/restore.log"
mkdir -p "$STATE/runtime"
: > "$STATE/runtime/adbd-tcp.json"
check restore_adb
check grep -Fxq -- 'restore-adb' "$FIXTURE/restore.log"
rm -f "$STATE/runtime/adbd-tcp.json" "$FIXTURE/restore.log"
rmdir "$STATE/runtime"
rm -f "$STATE/runtime/adbd-tcp.json"

mkdir -p "$FIXTURE/proc/sys/kernel/random"
printf '%s\n' '11111111-1111-1111-1111-111111111111' > "$FIXTURE/proc/sys/kernel/random/boot_id"
printf '%s\n' '100.00 100.00' > "$FIXTURE/proc/uptime"
make_proc 42 123 /system/bin/app_process64 usblink-mobile
check write_record "$STATE/daemon.pid" 42
snapshot() {
  printf '42 %s %s %s\n%s\n' "$1" "$2" "$3" '{"ok":true,"data":{"sharing":{"enabled":false}}}' > "$STATE/status.snapshot"
}
snapshot 123 11111111-1111-1111-1111-111111111111 100
check test "$(read_status)" = '{"ok":true,"data":{"sharing":{"enabled":false}}}'
printf '%s\n' '110.00 110.00' > "$FIXTURE/proc/uptime"
check read_status
printf '%s\n' '111.00 111.00' > "$FIXTURE/proc/uptime"
check no read_status
printf '%s\n' '99.00 99.00' > "$FIXTURE/proc/uptime"
check no read_status
printf '%s\n' '100.00 100.00' > "$FIXTURE/proc/uptime"
snapshot 123 22222222-2222-2222-2222-222222222222 100
check no read_status
snapshot 999 11111111-1111-1111-1111-111111111111 100
check no read_status
snapshot 123 11111111-1111-1111-1111-111111111111 100
make_stat 42 999 S
check no read_status
make_stat 42 123 Z
check no read_status
make_proc 42 123 /system/bin/app_process64 another-app
check no read_status
make_proc 42 123 /system/bin/app_process64 usblink-mobile
: > "$STATE/stopping"
check no read_status
rm -f "$STATE/stopping"
printf '%s\n' '42 123 invalid incomplete' > "$STATE/status.snapshot"
check no read_status

# Corrupt records may be archived only after proving there is no module worker.
printf '\0\0\0\0' > "$STATE/daemon.pid"
printf '\0\0\0\0' > "$STATE/mesh.pid"
printf 'keep-pairing' > "$STATE/mesh.json"
printf 'keep-recovery' > "$STATE/adbd-tcp.json"
check no recover_runtime_records
check test -f "$STATE/daemon.pid"
make_proc 42 123 /system/bin/app_process64 another-app
check recover_runtime_records
check test ! -f "$STATE/daemon.pid"
check test ! -f "$STATE/mesh.pid"
check test ! -f "$STATE/status.snapshot"
check test "$(cat "$STATE/mesh.json")" = keep-pairing
check test "$(cat "$STATE/adbd-tcp.json")" = keep-recovery
check test "$(find "$STATE" -path '*/recovery-*/daemon.pid' | wc -l)" -eq 1

exec 8>&-
exec 9>&-
;;
*) exit 2;;
esac
echo "PASS: $checks module $1 checks"
`.replace('SOURCE_FILE',quote(dir+'/common.sh')).replace('FIXTURE_DIR',quote(dir)).replace('NET_COMMANDS',()=>netCommands);
await fs.writeFile(path.join(temp,'test.sh'),harness);
for(const name of ['common.sh','supervise.sh','stop.sh']) {
  const syntax=spawnSync(bash,['--noprofile','--norc','-n',posix(path.join(root,'module/bin',name))],{encoding:'utf8'});
  assert.equal(syntax.status,0,syntax.stderr || `Shell syntax: ${name}`);
}
// Bound each independent path, including all its subprocesses, on slow MSYS hosts.
for (const suite of ['launch','stop','routes','recovery']) {
  const run=spawnSync(bash,['--noprofile','--norc',posix(path.join(temp,'test.sh')),suite],{encoding:'utf8',timeout:15000});
  assert.ifError(run.error);
  assert.equal(run.status,0,suite+'\n'+run.stdout+'\n'+run.stderr);
  process.stdout.write(run.stdout);
}
