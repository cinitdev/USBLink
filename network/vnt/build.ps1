param([Parameter(Mandatory)][ValidateSet('windows','android')][string]$Target,[string]$AndroidSdk)
$ErrorActionPreference='Stop'
# npm may launch Windows PowerShell from a PowerShell 7 environment.
Import-Module (Join-Path $PSHOME 'Modules/Microsoft.PowerShell.Utility/Microsoft.PowerShell.Utility.psd1') -ErrorAction Stop
$version='2.0.13'
$expected='7c090d49261bd50a630c1a93865ce376880e6f4c85a1fb66b16d91267396319b'
$out=(New-Item -Force -ItemType Directory (Join-Path $PSScriptRoot "../build/$Target")).FullName
$work=(New-Item -Force -ItemType Directory (Join-Path $out 'vnt')).FullName
$env:TEMP=(New-Item -Force -ItemType Directory (Join-Path $work 'tmp')).FullName
$env:TMP=$env:TEMP
$env:CARGO_TARGET_DIR=Join-Path $work 'target'
$env:CARGO_NET_GIT_FETCH_WITH_CLI='true'
$env:CARGO_PROFILE_RELEASE_STRIP='symbols'
$env:CARGO_PROFILE_RELEASE_OPT_LEVEL='2'
$source=Join-Path $work "vnt-$version"
$archive=Join-Path $work "vnt-$version.zip"
if (!(Test-Path $archive)) {
    curl.exe -fsSL --retry 2 --max-time 120 -o "$archive.part" "https://codeload.github.com/vnt-dev/vnt/zip/refs/tags/v$version"
    if ($LASTEXITCODE) {throw 'VNT source download failed'}
    Move-Item -LiteralPath "$archive.part" -Destination $archive -Force
}
if ((Get-FileHash -LiteralPath $archive).Hash -ne $expected) { throw 'VNT source hash mismatch' }
Add-Type -AssemblyName System.IO.Compression.FileSystem
$zip=[IO.Compression.ZipFile]::OpenRead($archive)
$utf8=New-Object Text.UTF8Encoding($false)
try {
    # Only generate the library workspace. Keep Cargo.lock and its git revisions.
    foreach ($entry in $zip.Entries) {
        if (!$entry.Name) {continue}
        $name=$entry.FullName.Substring($entry.FullName.IndexOf('/')+1)
        if ($name -notmatch '^(Cargo\.(toml|lock)|LICENSE|vnt-core/.*|vnt-(ipc|jni|web|desktop/src-tauri)/(Cargo.toml|src/.*\.rs)|src/.*\.rs)$') {continue}
        $path=Join-Path $source $name
        [void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($path))
        if ($name -notmatch '^vnt-core/src/(context/mod|api/mod|enhanced_tunnel/quic_over/boot)\.rs$') {
            if (!(Test-Path $path)) {[IO.Compression.ZipFileExtensions]::ExtractToFile($entry,$path)}
            continue
        }
        $reader=New-Object IO.StreamReader($entry.Open())
        try {$content=$reader.ReadToEnd()} finally {$reader.Dispose()}
        # Expose the virtual QUIC endpoint in no-device mode instead of accepting
        # peer-specified host/port mappings. Never start the generic proxy.
        switch ($name) {
            'vnt-core/src/context/mod.rs' {
                $content=$content.Replace('pub(crate) struct AppState {','pub(crate) struct AppState { pub(crate) streams: Arc<std::sync::OnceLock<quinn::Endpoint>>,')
            }
            'vnt-core/src/api/mod.rs' {
                $content=$content.Replace('impl VntApi {','impl VntApi { pub fn stream_endpoint(&self) -> Option<quinn::Endpoint> { self.app_state.streams.get().cloned() }')
            }
            'vnt-core/src/enhanced_tunnel/quic_over/boot.rs' {
                $content=$content.Replace('quic_server::server_listen(', 'if ip_stack.is_none() { app_state.streams.set(endpoint.clone()).map_err(|_| anyhow::anyhow!("duplicate stream endpoint"))?; } else { quic_server::server_listen(')
                $content=$content.Replace('let quic_client = QuicTunnelClient::new(', '} let quic_client = QuicTunnelClient::new(')
            }
        }
        if (!$content.Contains('streams')) {throw "Unexpected VNT source: $name"}
        $content="// Modified by USBLink to expose only its authenticated application streams." + [Environment]::NewLine + $content
        if (!(Test-Path $path) -or [IO.File]::ReadAllText($path) -cne $content) {[IO.File]::WriteAllText($path,$content,$utf8)}
    }
} finally {$zip.Dispose()}
$binDir=New-Item -Force -ItemType Directory (Join-Path $source 'vnt-core/src/bin')
$shim=Join-Path $PSScriptRoot 'main.rs'
$dest=Join-Path $binDir.FullName 'usblink-vnt.rs'
if (!(Test-Path $dest) -or (Get-FileHash $dest).Hash -ne (Get-FileHash $shim).Hash) {
    Copy-Item -LiteralPath $shim -Destination $dest -Force
}
$arch='x86_64-pc-windows-msvc'
$file='usblink-vnt.exe'
if ($Target -eq 'android') {
    $arch='aarch64-linux-android'
    $file='usblink-vnt'
    $ndk=Get-ChildItem (Join-Path $AndroidSdk 'ndk') -Directory | Sort-Object { [version]$_.Name } -Descending | Select-Object -First 1
    $bin=Join-Path $ndk.FullName 'toolchains/llvm/prebuilt/windows-x86_64/bin'
    $env:CC_aarch64_linux_android=Join-Path $bin 'aarch64-linux-android31-clang.cmd'
    $env:AR_aarch64_linux_android=Join-Path $bin 'llvm-ar.exe'
    $env:CARGO_TARGET_AARCH64_LINUX_ANDROID_LINKER=$env:CC_aarch64_linux_android
}
Push-Location $source
try {
    cargo build --release --locked --target $arch -p vnt-core --bin usblink-vnt --no-default-features --features quic -j 5
    if ($LASTEXITCODE) {throw "Cannot build VNT for $Target"}
    Copy-Item -LiteralPath (Join-Path $env:CARGO_TARGET_DIR "$arch/release/$file") -Destination (Join-Path $out $file) -Force
    $notices="VNT $version - https://github.com/vnt-dev/vnt - Apache-2.0. Modified by USBLink to handle only private USBLink streams." + [Environment]::NewLine + [IO.File]::ReadAllText((Join-Path $source 'LICENSE'))
    $licenses=[Text.StringBuilder]::new($notices)
    $cargoHome=if ($env:CARGO_HOME) {$env:CARGO_HOME} else {Join-Path $HOME '.cargo'}
    $packages=cargo tree --locked --target $arch -p vnt-core --no-default-features --features quic -e normal --prefix none --format '{p}'
    if ($LASTEXITCODE) {throw 'VNT dependency lookup failed'}
    $seen=@{}
    foreach ($item in $packages) {
        if ($item -notmatch '^([^ ]+) v([^ ]+)') {continue}
        $name=$Matches[1]
        $key="$name-$($Matches[2])"
        if ($name -eq 'vnt-core' -or $seen[$key]) {continue}
        $seen[$key]=$true
        $dirs=if ($name -eq 'rustp2p-core') {Join-Path $cargoHome 'git/checkouts/rustp2p-*/7d3ac1d'} else {Join-Path $cargoHome "registry/src/*/$key"}
        $folder=Get-Item -Path $dirs | Select-Object -First 1
        if (!$folder) {throw "Missing dependency files: $key"}
        [void]$licenses.AppendLine()
        [void]$licenses.AppendLine("===== $key =====")
        foreach ($notice in (Get-ChildItem -LiteralPath $folder.FullName -File | Where-Object Name -Match '^(LICENSE|COPYING|NOTICE)([.-].*)?$')) {
            [void]$licenses.AppendLine([IO.File]::ReadAllText($notice.FullName))
        }
    }
    [IO.File]::WriteAllText((Join-Path $out 'VNT-LICENSES.txt'),$licenses.ToString(),$utf8)
} finally {Pop-Location}
