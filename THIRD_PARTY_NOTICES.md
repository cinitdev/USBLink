# Third-Party Notices

## Tauri NSIS installer template and Chinese translation

USBLink adapts the Tauri CLI 2.11.4 NSIS installer template and Simplified Chinese strings for retryable shutdown checks and in-place upgrades.

- Source: https://github.com/tauri-apps/tauri/tree/tauri-cli-v2.11.4/crates/tauri-bundler/src/bundle/windows/nsis
- Copyright (c) 2017 - Present Tauri Apps Contributors
- License used: MIT
- Included license is in `desktop/installer/LICENSE-TAURI-TEMPLATE.txt` and is installed as `licenses/LICENSE-TAURI-TEMPLATE.txt`.
- The local NSIS implementation and upgrade behavior are documented in `desktop/installer/INSTALLER.md`.

## Windows C++20 client

- [Microsoft WebView2 SDK 1.0.3650.58](https://www.nuget.org/packages/Microsoft.Web.WebView2/1.0.3650.58) supplies the static loader. The package includes `licenses/LICENSE-WebView2.txt` and `licenses/NOTICE-WebView2.txt`.
- [JSON for Modern C++ 3.12.0](https://github.com/nlohmann/json/tree/v3.12.0) is used under the MIT license in `licenses/LICENSE-json.txt`.
- [OpenSSL 3.5.10](https://github.com/openssl/openssl/tree/openssl-3.5.10) supplies the static cryptography library under the Apache License 2.0 in `licenses/LICENSE-OpenSSL.txt`.

## VNT and Rust dependencies

USBLink 0.4.2 includes a separate network helper built from [VNT 2.0.13](https://github.com/vnt-dev/vnt/tree/v2.0.13) under [Apache-2.0](https://github.com/vnt-dev/vnt/blob/v2.0.13/LICENSE). USBLink adapts the no-device mode to expose the virtual QUIC endpoint exclusively to USBLink and disables the general-purpose proxy. Both packages include the license and dependency notices in `licenses/NETWORK-LICENSES.txt`.

## EasyTier 2.6.4 and network dependencies

USBLink runs the original EasyTier 2.6.4 core and CLI on demand as separate processes on Windows x64 and Android ARM64.

- Project: https://github.com/EasyTier/EasyTier
- Exact source revision: https://github.com/EasyTier/EasyTier/tree/8428a89d2dabc94c97d370ec607c6ca142473626
- Release: https://github.com/EasyTier/EasyTier/releases/tag/v2.6.4
- License: GNU Lesser General Public License v3.0
- License texts: [LGPL v3](network/easytier/LICENSE-EasyTier.txt) and [GPL v3](network/easytier/LICENSE-GPL-3.0.txt).
- Official archives and per-file checksums: [Windows](network/easytier/windows.json) and [Android](network/easytier/android.json).

The [build helper](network/easytier/fetch.ps1) verifies the original archive and the two selected executables. The repository excludes downloaded binaries. Both packages include the [notice](network/easytier/NOTICE.md) and license texts in `licenses/NETWORK-LICENSES.txt`.

## Magisk Recovery installer

The module ZIP includes the unmodified [Magisk module installer](https://github.com/topjohnwu/Magisk/blob/cf47214ee4912ed1538fbea3d09ba9dd9b5746b0/scripts/module_installer.sh) by topjohnwu and Magisk contributors as `META-INF/com/google/android/update-binary`. The shell script is its own source. The [GPL v3 license](network/easytier/LICENSE-GPL-3.0.txt) is also included in the ZIP under `licenses/NETWORK-LICENSES.txt`. USBLink installation logic remains in `customize.sh`.
