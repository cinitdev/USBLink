#!/usr/bin/env bash
set -eu
# Test the exact exchange syscall against disposable directories, never /data.
source_dir=$(CDPATH= cd -- "$(dirname -- "$0")/../module-update" && pwd)
fixture=$(mktemp -d /tmp/usblink-module-swap.XXXXXX)
case "$fixture" in /tmp/usblink-module-swap.*) ;; *) exit 1;; esac
trap 'rm -rf -- "$fixture"' EXIT
sed "s@/data/adb@$fixture/adb@g" "$source_dir/swap.cpp" > "$fixture/swap.cpp"
c++ -std=c++17 -Wall -Wextra -Werror "$fixture/swap.cpp" -o "$fixture/swap"
live=$fixture/adb/modules/usblink-mobile
next=$fixture/adb/usblink/runtime/module-update/candidate
mkdir -p "$live" "$next"
printf old > "$live/payload"
printf new > "$next/payload"
"$fixture/swap" check
"$fixture/swap" exchange
[ "$(cat "$live/payload")" = new ] && [ "$(cat "$next/payload")" = old ]
"$fixture/swap" exchange
[ "$(cat "$live/payload")" = old ] && [ "$(cat "$next/payload")" = new ]
mv "$next" "$next-saved"
ln -s "$next-saved" "$next"
if "$fixture/swap" exchange; then echo 'Symlink accepted' >&2; exit 1; fi
if "$fixture/swap" exchange arbitrary; then echo 'Unexpected arguments accepted' >&2; exit 1; fi
printf 'PASS: native atomic exchange, rollback, symlink and argument guards\n'
