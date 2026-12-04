param([string]$AndroidSdk = "$env:LOCALAPPDATA/Android/Sdk", [string]$Output)
$ErrorActionPreference = 'Stop'
$Source = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../native/adb-root'))
if (-not $Output) { $Output = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../build/adb-root-native-v3')) }
$Ndk = Get-ChildItem (Join-Path $AndroidSdk 'ndk') -Directory | Sort-Object { [version]$_.Name } -Descending | Select-Object -First 1
if (-not $Ndk) { throw 'Android NDK is required for the adbd Root compatibility layer.' }
$Compiler = Join-Path $Ndk.FullName 'toolchains/llvm/prebuilt/windows-x86_64/bin/clang++.exe'
New-Item -ItemType Directory -Force $Output | Out-Null
foreach ($Target in @(
  @{ Source = 'bridge.cpp'; Name = 'adbd-root-bridge'; Flags = @('-static') },
  @{ Source = 'wrapper.cpp'; Name = 'adbd-wrapper'; Flags = @('-static') },
  @{ Source = 'preload.cpp'; Name = 'libusblink-adbd.so'; Flags = @('-shared', '-fPIC', '-ldl', '-nostdlib++', '-fno-exceptions', '-fno-rtti', '-fno-threadsafe-statics', '-fvisibility=hidden') }
)) {
  & $Compiler '--target=aarch64-linux-android31' '-std=c++17' '-O2' '-Wall' '-Wextra' '-Werror' '-Wl,-s,-z,relro,-z,now' '-Wl,-z,max-page-size=16384' @($Target.Flags) (Join-Path $Source $Target.Source) '-o' (Join-Path $Output $Target.Name)
  if ($LASTEXITCODE -ne 0) { throw "Native compile failed: $($Target.Source)" }
}
