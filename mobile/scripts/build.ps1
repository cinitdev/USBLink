param([switch]$SkipTests, [Alias('ExperimentalUsb')][switch]$UsbAdb, [string]$AndroidSdk = $env:ANDROID_HOME)
$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSHOME 'Modules/Microsoft.PowerShell.Utility/Microsoft.PowerShell.Utility.psd1') -ErrorAction Stop
$MobileRoot = Split-Path $PSScriptRoot -Parent
$RepoRoot = Split-Path $MobileRoot -Parent
if (-not $AndroidSdk) { $AndroidSdk = Join-Path $env:LOCALAPPDATA 'Android/Sdk' }
$AndroidJar = Join-Path $AndroidSdk 'platforms/android-35/android.jar'
$D8 = Join-Path $AndroidSdk 'build-tools/35.0.0/d8.bat'
if (-not (Test-Path $AndroidJar) -or -not (Test-Path $D8)) { throw 'Install Android SDK platform 35 and build-tools 35.0.0, or supply -AndroidSdk.' }
$BuildRoot = Join-Path $MobileRoot $(if ($UsbAdb) { 'build/usb-module' } else { 'build' })
$Classes = Join-Path $BuildRoot 'classes'
$TestClasses = Join-Path $BuildRoot 'test-classes'
$Dex = Join-Path $BuildRoot 'dex'
$Staging = Join-Path $BuildRoot 'module'
# Only generated directories under mobile/build are replaced.
foreach ($directory in @($Classes, $TestClasses, $Dex, $Staging)) {
  $FullTarget = [IO.Path]::GetFullPath($directory)
  if (-not $FullTarget.StartsWith([IO.Path]::GetFullPath($BuildRoot) + [IO.Path]::DirectorySeparatorChar, [StringComparison]::OrdinalIgnoreCase)) { throw 'Invalid build output path.' }
  if (Test-Path -LiteralPath $FullTarget) { Remove-Item -LiteralPath $FullTarget -Recurse -Force }
  New-Item -ItemType Directory -Path $FullTarget -Force | Out-Null
}
function Invoke-Checked([string]$Program, [string[]]$Arguments) {
  # Windows PowerShell 5 treats redirected stderr (including JVM warnings)
  # as terminating errors under Stop. Capture both streams and check the exit.
  $Executable = (Get-Command $Program -CommandType Application -ErrorAction Stop | Select-Object -First 1).Source
  $PreviousPreference = $ErrorActionPreference
  try {
    $ErrorActionPreference = 'Continue'
    $global:LASTEXITCODE = $null
    $Lines = & $Executable @Arguments 2>&1
    $Result = $LASTEXITCODE
  } finally { $ErrorActionPreference = $PreviousPreference }
  $Lines | ForEach-Object { Write-Output ([string]$_) }
  if ($Result -ne 0 -or ($Lines -join "`n") -match '(?m)(^|\s)(error:|Exception in thread|java\.nio\.file\.AccessDeniedException)') { throw "Build command failed: $Program" }
}
$Sources = @(Get-ChildItem (Join-Path $MobileRoot 'daemon/src') -Recurse -Filter '*.java' | ForEach-Object { $_.FullName })
if ($UsbAdb) {
  $Sources += @(Get-ChildItem (Join-Path $MobileRoot 'transport/usb/src') -Recurse -Filter '*.java' | ForEach-Object { $_.FullName })
} else {
  $Sources += @(Get-ChildItem (Join-Path $MobileRoot 'transport/tcp/src') -Recurse -Filter '*.java' | ForEach-Object { $_.FullName })
}
if (-not $SkipTests) {
  Invoke-Checked 'node' @((Join-Path $MobileRoot 'tests/root-managers.mjs'))
  Invoke-Checked 'node' @((Join-Path $MobileRoot 'tests/state-organize.mjs'))
  Invoke-Checked 'node' @((Join-Path $MobileRoot 'tests/script-lifecycle.mjs'))
  Invoke-Checked 'node' @((Join-Path $MobileRoot 'tests/wrapper-lifecycle.mjs'))
  Invoke-Checked 'node' @((Join-Path $MobileRoot 'tests/action-lifecycle.mjs'))
  Invoke-Checked 'node' @((Join-Path $MobileRoot 'tests/hot-update.mjs'))
  $HostSources = @($Sources | Where-Object { [IO.Path]::GetFileName($_) -notin @('Main.java', 'AndroidPlatform.java', 'AndroidAdbdRootAccess.java', 'AndroidHistoryDatabase.java') })
  $TestLibraries = & (Join-Path $PSScriptRoot 'history-test-libs.ps1')
  $TestClasspath = $TestClasses + [IO.Path]::PathSeparator + $TestLibraries
  $Tests = @(Get-ChildItem (Join-Path $MobileRoot 'daemon/test') -Recurse -Filter '*.java' | ForEach-Object { $_.FullName })
  if ($UsbAdb) { $Tests += @(Get-ChildItem (Join-Path $MobileRoot 'transport/usb/test') -Recurse -Filter '*.java' | ForEach-Object { $_.FullName }) }
  Invoke-Checked 'javac' (@('--release', '11', '-encoding', 'UTF-8', '-d', $TestClasses) + $HostSources + $Tests)
  Invoke-Checked 'java' @('-cp', $TestClasspath, 'io.usblink.mobile.TestMain')
  Invoke-Checked 'java' @('-cp', $TestClasspath, 'io.usblink.mobile.ModuleBuildTestMain')
  Invoke-Checked 'java' @('-cp', $TestClasspath, 'io.usblink.mobile.MeshTestMain')
  Invoke-Checked 'java' @('-cp', $TestClasspath, 'io.usblink.mobile.EmbeddedNetworkTestMain')
  Invoke-Checked 'java' @('-cp', $TestClasspath, 'io.usblink.mobile.MeshObservationTestMain')
  Invoke-Checked 'java' @('-cp', $TestClasspath, 'io.usblink.mobile.LanDiscoveryTestMain')
  Invoke-Checked 'java' @('-cp', $TestClasspath, 'io.usblink.mobile.SharingModeTestMain')
  Invoke-Checked 'java' @('-cp', $TestClasspath, 'io.usblink.mobile.DeviceNamesTestMain')
  Invoke-Checked 'java' @('-cp', $TestClasspath, 'io.usblink.mobile.PresenceTestMain')
  Invoke-Checked 'java' @('-cp', $TestClasspath, 'io.usblink.mobile.TcpAdbTestMain')
  Invoke-Checked 'java' @('-cp', $TestClasspath, 'io.usblink.mobile.SharingStartupTestMain')
  Invoke-Checked 'java' @('-cp', $TestClasspath, 'io.usblink.mobile.UsbDebuggingTestMain')
  Invoke-Checked 'java' @('-cp', $TestClasspath, 'io.usblink.mobile.AdbdRootTestMain')
  Invoke-Checked 'java' @('-cp', $TestClasspath, 'io.usblink.mobile.AdbdRootControllerTestMain')
  Invoke-Checked 'java' @('-cp', $TestClasspath, 'io.usblink.mobile.ConnectionHealthTestMain')
  Invoke-Checked 'java' @('-cp', $TestClasspath, 'io.usblink.mobile.SharingAccessTestMain')
  Invoke-Checked 'java' @('-cp', $TestClasspath, 'io.usblink.mobile.AdbHistoryTestMain')
  Invoke-Checked 'java' @('-cp', $TestClasspath, 'io.usblink.mobile.HistorySqlTestMain')
  Invoke-Checked 'java' @('-cp', $TestClasspath, 'io.usblink.mobile.StateLayoutTestMain')
  Invoke-Checked 'java' @('-cp', $TestClasspath, 'io.usblink.mobile.AdbResponseTestMain')
  if ($UsbAdb) {
    Invoke-Checked 'java' @('-cp', $TestClasspath, 'io.usblink.mobile.usbip.ProtocolTest')
    Invoke-Checked 'java' @('-cp', $TestClasspath, 'io.usblink.mobile.UsbModuleTest')
    Invoke-Checked 'java' @('-cp', $TestClasspath, 'io.usblink.mobile.DesktopOwnerTestMain')
    Invoke-Checked 'java' @('-cp', $TestClasspath, 'io.usblink.mobile.usbip.OwnerLifecycleTest')
    Invoke-Checked 'java' @('-cp', $TestClasspath, 'io.usblink.mobile.usbip.OccupancyTest')
    Invoke-Checked 'java' @('-cp', $TestClasspath, 'io.usblink.mobile.OccupancyModuleTest')
  }
  $WebTests = @(Get-ChildItem (Join-Path $MobileRoot 'webui/tests') -Filter '*.test.mjs' | ForEach-Object { $_.FullName })
  Invoke-Checked 'node' (@('--test') + $WebTests)
}
Invoke-Checked 'javac' (@('--release', '11', '-encoding', 'UTF-8', '-classpath', $AndroidJar, '-d', $Classes) + $Sources)
$ClassJar = Join-Path $BuildRoot 'classes.jar'
Invoke-Checked 'jar' @('--create', '--file', $ClassJar, '-C', $Classes, '.')
Invoke-Checked $D8 @('--release', '--min-api', '31', '--lib', $AndroidJar, '--output', $Dex, $ClassJar)
$DexJar = Join-Path $BuildRoot 'usblink-daemon.jar'
Invoke-Checked 'jar' @('--create', '--file', $DexJar, '-C', $Dex, '.')
# Recovery metadata is added after hashing the immutable runtime files.
$ModuleRoot = Join-Path $MobileRoot 'module'
foreach ($item in 'action.sh','bin','customize.sh','module.prop','service.sh','uninstall.sh') {
  Copy-Item -LiteralPath (Join-Path $ModuleRoot $item) -Destination $Staging -Recurse -Force
}
if (-not $UsbAdb) {
  Copy-Item (Join-Path $MobileRoot 'transport/tcp/module.prop') (Join-Path $Staging 'module.prop')
}
New-Item -ItemType Directory (Join-Path $Staging 'lib') -Force | Out-Null
Copy-Item $DexJar (Join-Path $Staging 'lib/usblink-daemon.jar')
$NativeRoot = Join-Path $MobileRoot 'build/adb-root-native-v3'
& (Join-Path $PSScriptRoot 'build-adb-root.ps1') -AndroidSdk $AndroidSdk -Output $NativeRoot
if ($LASTEXITCODE -ne 0) { throw 'Native adbd Root adapter build failed.' }
Copy-Item (Join-Path $NativeRoot 'adbd-root-bridge'), (Join-Path $NativeRoot 'adbd-wrapper') (Join-Path $Staging 'bin')
Copy-Item (Join-Path $NativeRoot 'libusblink-adbd.so') (Join-Path $Staging 'lib')
$UpdateNative = Join-Path $MobileRoot 'build/module-update-native'
& (Join-Path $PSScriptRoot 'build-module-update.ps1') -AndroidSdk $AndroidSdk -Output $UpdateNative
if ($LASTEXITCODE -ne 0) { throw 'Module update helper build failed.' }
Copy-Item (Join-Path $UpdateNative 'module-swap') (Join-Path $Staging 'bin')
New-Item -ItemType Directory (Join-Path $Staging 'sources/module-update') -Force | Out-Null
Copy-Item (Join-Path $MobileRoot 'native/module-update/swap.cpp') (Join-Path $Staging 'sources/module-update/swap.cpp')
New-Item -ItemType Directory (Join-Path $Staging 'sources/adb-root') -Force | Out-Null
Copy-Item (Join-Path $MobileRoot 'native/adb-root/*') (Join-Path $Staging 'sources/adb-root')
Copy-Item (Join-Path $PSScriptRoot 'build-adb-root.ps1') (Join-Path $Staging 'sources/adb-root/build-adb-root.ps1')
& powershell.exe -NoProfile -ExecutionPolicy Bypass -File (Join-Path $RepoRoot 'network/build.ps1') -Target android -AndroidSdk $AndroidSdk
if ($LASTEXITCODE) {throw 'Embedded network build failed'}
Copy-Item (Join-Path $RepoRoot 'network/build/android/usblink-net') (Join-Path $Staging 'bin/usblink-net')
Copy-Item (Join-Path $RepoRoot 'network/build/android/usblink-vnt') (Join-Path $Staging 'bin/usblink-vnt')
$EasyTierManifest = Join-Path $RepoRoot 'network/easytier/android.json'
$Manifest = Get-Content -LiteralPath $EasyTierManifest -Raw | ConvertFrom-Json
foreach ($asset in $Manifest.files) {
    $tool = Join-Path $RepoRoot "network/build/android/$($asset.name)"
    if ((Get-FileHash -LiteralPath $tool).Hash -ne $asset.sha256) { throw "EasyTier checksum mismatch: $($asset.name)" }
    Copy-Item -LiteralPath $tool -Destination (Join-Path $Staging "bin/$($asset.name)")
}
New-Item -ItemType Directory (Join-Path $Staging 'licenses') -Force | Out-Null
Copy-Item -LiteralPath $EasyTierManifest -Destination (Join-Path $Staging 'licenses/easytier-manifest.json')
Copy-Item (Join-Path $MobileRoot 'native/adb-root/COPYING') (Join-Path $Staging 'licenses/adbd-root-GPL-3.0.txt')
Copy-Item (Join-Path $MobileRoot 'native/adb-root/NOTICE.md') (Join-Path $Staging 'licenses/adbd-root-NOTICE.md')
Copy-Item (Join-Path $RepoRoot 'network/build/android/NETWORK-LICENSES.txt') (Join-Path $Staging 'licenses')
$PackageReadme = if ($UsbAdb) { 'README.md' } else { 'transport/tcp/README.md' }
Copy-Item (Join-Path $MobileRoot $PackageReadme) (Join-Path $Staging 'README.md')
Invoke-Checked 'node' @((Join-Path $RepoRoot 'node_modules/vite/bin/vite.js'), 'build', '--config', (Join-Path $MobileRoot 'webui/vite.config.mjs'))
if (-not (Test-Path (Join-Path $MobileRoot 'webui/dist/index.html'))) { throw 'WebUI build is missing.' }
New-Item -ItemType Directory (Join-Path $Staging 'webroot') -Force | Out-Null
Copy-Item (Join-Path $MobileRoot 'webui/dist/*') (Join-Path $Staging 'webroot') -Recurse -Force
# Android init/manager scripts must use LF, regardless of Windows checkout settings.
$Utf8NoBom = New-Object Text.UTF8Encoding($false)
Get-ChildItem $Staging -Recurse -File | Where-Object { $_.Extension -in @('.sh', '.prop') -or $_.Name -eq 'usblinkctl' } | ForEach-Object {
  [IO.File]::WriteAllText($_.FullName, ([IO.File]::ReadAllText($_.FullName) -replace "`r`n", "`n"), $Utf8NoBom)
}
Add-Type -AssemblyName System.IO.Compression
Add-Type -AssemblyName System.IO.Compression.FileSystem
$ReleaseRoot = Join-Path $RepoRoot 'release'
New-Item -ItemType Directory $ReleaseRoot -Force | Out-Null
$ModuleVersion = [regex]::Match([IO.File]::ReadAllText((Join-Path $Staging 'module.prop')), '(?m)^version=(\d+\.\d+\.\d+)\r?$').Groups[1].Value
if ($ModuleVersion -notmatch '^\d+\.\d+\.\d+$') { throw 'Invalid module version.' }
$BuildId = [Guid]::NewGuid().ToString('N')
[IO.File]::WriteAllText((Join-Path $Staging 'build.prop'), "version=$ModuleVersion`nbuildId=$BuildId`nupdateFormat=1`n", $Utf8NoBom)
# Managers remove customize.sh and README.md after installation. Only immutable
# runtime payload goes into this manifest; no private state is part of the ZIP.
$Payload = @(Get-ChildItem -LiteralPath $Staging -Recurse -File | Where-Object { $_.FullName -notin @((Join-Path $Staging 'customize.sh'), (Join-Path $Staging 'README.md')) } | Sort-Object FullName | ForEach-Object {
  $Relative = $_.FullName.Substring($Staging.Length + 1).Replace('\', '/')
  if ($Relative -notmatch '^[A-Za-z0-9_./-]+$') { throw "Unsupported payload path: $Relative" }
  (Get-FileHash -LiteralPath $_.FullName -Algorithm SHA256).Hash.ToLowerInvariant() + '  ' + $Relative
})
[IO.File]::WriteAllText((Join-Path $Staging 'payload.sha256'), (($Payload -join "`n") + "`n"), $Utf8NoBom)
# Magisk excludes META-INF during installation. Keep the two Recovery files
# at the ZIP root and never require a manager to install them into MODPATH.
$MetaDir = 'META-INF/com/google/android'
$RecoveryFiles = @("$MetaDir/update-binary", "$MetaDir/updater-script")
New-Item -ItemType Directory -Path (Join-Path $Staging $MetaDir) -Force | Out-Null
foreach ($relative in $RecoveryFiles) {
  $sourceFile = Join-Path $ModuleRoot $relative
  $contents = [IO.File]::ReadAllText($sourceFile).Replace("`r`n", "`n")
  [IO.File]::WriteAllText((Join-Path $Staging $relative), $contents, $Utf8NoBom)
}
$ZipPath = Join-Path $ReleaseRoot ("USBLink-Mobile-$ModuleVersion-arm64.zip")
$OutStream = [IO.File]::Open($ZipPath, [IO.FileMode]::Create)
$Archive = New-Object IO.Compression.ZipArchive($OutStream, [IO.Compression.ZipArchiveMode]::Create, $false)
try {
  Get-ChildItem $Staging -Recurse -File | Sort-Object FullName | ForEach-Object {
    $Relative = $_.FullName.Substring($Staging.Length + 1).Replace('\', '/')
    $Entry = $Archive.CreateEntry($Relative, [IO.Compression.CompressionLevel]::Optimal)
    if ($Relative -ceq "$MetaDir/update-binary") { $Entry.ExternalAttributes = (0x81ED -shl 16) } # regular file, 0755
    if ($Relative -ceq "$MetaDir/updater-script") { $Entry.ExternalAttributes = (0x81A4 -shl 16) } # regular file, 0644
    $Entry.LastWriteTime = [DateTimeOffset]'2026-10-05T00:00:00Z'
    $InputFile = [IO.File]::OpenRead($_.FullName)
    $OutputFile = $Entry.Open()
    try { $InputFile.CopyTo($OutputFile) } finally { $InputFile.Dispose(); $OutputFile.Dispose() }
  }
} finally { $Archive.Dispose(); $OutStream.Dispose() }
# Always verify the actual ZIP, including repack-only builds.
& (Join-Path $PSScriptRoot 'verify-module.ps1') -ZipPath $ZipPath
Get-Item $ZipPath | Select-Object FullName, Length
$Checksum = (Get-FileHash $ZipPath -Algorithm SHA256).Hash.ToLowerInvariant()
[IO.File]::WriteAllText($ZipPath + '.sha256', $Checksum + '  ' + [IO.Path]::GetFileName($ZipPath) + "`n", $Utf8NoBom)
Write-Output "SHA256: $Checksum"
