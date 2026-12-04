#!/bin/sh
set -eu
test_source=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)/adbd-bind-flags.cpp
test_dir=$(mktemp -d /tmp/usblink-bind-check.XXXXXX)
cleanup() {
    case "$test_dir" in /tmp/usblink-bind-check.*) rm -rf -- "$test_dir";; esac
}
trap cleanup EXIT
g++ -std=c++17 -Wall -Wextra -Werror "$test_source" -o "$test_dir/check"
unshare --mount --propagation private "$test_dir/check" "$test_dir"
