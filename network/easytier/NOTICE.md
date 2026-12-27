# EasyTier 2.6.4

USBLink uses the unmodified `easytier-core` and `easytier-cli` programs from the official EasyTier releases for Windows x64 and Android ARM64. They run as separate processes. The Android package excludes the upstream module's installer, routing changes, wake lock, web service and hotspot forwarding.

- Copyright: EasyTier contributors.
- License: GNU Lesser General Public License v3.0. See `LICENSE-EasyTier.txt` and the incorporated GNU GPL v3 in `LICENSE-GPL-3.0.txt`.
- Project and corresponding source: <https://github.com/EasyTier/EasyTier/tree/v2.6.4>
- Source archive: <https://github.com/EasyTier/EasyTier/archive/refs/tags/v2.6.4.tar.gz>
- Official binary release: <https://github.com/EasyTier/EasyTier/releases/tag/v2.6.4>
- Android archive: `Easytier-Magisk-v2.6.4.zip` (`android.json`).
- Windows archive: `easytier-windows-x86_64-v2.6.4.zip` (`windows.json`).

The platform manifests record archive URLs, sizes and SHA-256 digests of the archives and selected files. To reproduce extraction, run `network/easytier/fetch.ps1 -Target windows` or `network/easytier/fetch.ps1 -Target android`. Use a compatible protocol and CLI version when replacing the helpers. No restriction on reverse engineering for debugging changes to these libraries is added by USBLink.

When distributing a release, retain this notice and license files and ensure corresponding EasyTier source remains available alongside the release or through the referenced source archive. Any future binary modifications require corresponding modified source and notices.
