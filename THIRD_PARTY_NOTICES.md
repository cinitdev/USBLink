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

USBLink 0.3.x redistributed unmodified Windows binaries from EasyTier 2.6.4 as a separately executed networking component.

- Project: https://github.com/EasyTier/EasyTier
- Exact source revision: https://github.com/EasyTier/EasyTier/tree/8428a89d2dabc94c97d370ec607c6ca142473626
- Release: https://github.com/EasyTier/EasyTier/releases/tag/v2.6.4
- License: GNU Lesser General Public License v3.0
- The Windows copy of the license is in `desktop/vendor/easytier/LICENSE-EasyTier.txt`.
- Official release archive SHA-256: `27AF91E270E554709B048BD32327FEFD2DFCE5062AE1E8701AF7550C6F525F84`

The EasyTier files are not linked into USBLink and are not modified. USBLink 0.4.3 launches the original core and CLI on demand. Both packages include the license texts in `licenses/NETWORK-LICENSES.txt`.

The Android companion also redistributes the unmodified ARM64 `easytier-core` and `easytier-cli` from the official `Easytier-Magisk-v2.6.4.zip`. Its original module scripts are not used. Archive and individual binary hashes, LGPL/GPL license texts, and the corresponding source archive are documented in [the Android notice](mobile/vendor/easytier/NOTICE.md) and included in the module's `licenses` directory. Fetch verified development binaries with `mobile/scripts/fetch-easytier.ps1`; generated binaries are excluded from Git.
