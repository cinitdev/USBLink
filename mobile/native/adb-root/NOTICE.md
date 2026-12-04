# USBLink adbd Root native components

License: GPL-3.0-or-later. See `COPYING`. Ship this notice, the license, all
native source files and `mobile/scripts/build-adb-root.ps1` with distributed binaries.

The wrapper/preload design derives from RikkaApps/Sui, revision
`2f5fd2a04bc061eb2a8431cc3ede9066954f5a7c`, Copyright (c) 2021 Sui Contributors.
`wrapper.cpp` retains this attribution. USBLink's initial independent reversible
mount helper was distributed in Mobile 0.3.17; this implementation replaces its
global root-property dependency and adds namespace and runtime ownership checks.

The process-local property lookup/callback approach also references KernelSU
`manager/app/src/main/cpp/adbroot.cc`, revision
`2a60b2893b8d0d885d1ceff2287d8ad854f0e0f4` (GPLv3):
https://github.com/tiann/KernelSU/blob/2a60b2893b8d0d885d1ceff2287d8ad854f0e0f4/manager/app/src/main/cpp/adbroot.cc

USBLink does not include KernelSU's kernel code, shell RC injection, or setcon
no-op. The independent backend needs an actual SELinux transition from adbd to
the current authorized manager domain. No authentication property, global
debuggable property, USB setting, or SELinux enforcement mode is changed.

USBLink changes Copyright (c) 2026 USBLink contributors. No Sui APK, Zygisk module
or desktop ADB binary is included.
