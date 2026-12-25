param([string]$AndroidSdk = "$env:LOCALAPPDATA/Android/Sdk", [string]$Output)
$ErrorActionPreference = 'Stop'
if (-not $Output) { $Output = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../build/module-update-native')) }
$Ndk = Get-ChildItem (Join-Path $AndroidSdk 'ndk') -Directory | Sort-Object { [version]$_.Name } -Descending | Select-Object -First 1
if (-not $Ndk) { throw 'Android NDK is required for the module update helper.' }
$Compiler = Join-Path $Ndk.FullName 'toolchains/llvm/prebuilt/windows-x86_64/bin/clang++.exe'
New-Item -ItemType Directory -Path $Output -Force | Out-Null
& $Compiler --target=aarch64-linux-android31 -std=c++17 -O2 -Wall -Wextra -Werror -static '-Wl,-s,-z,relro,-z,now' '-Wl,-z,max-page-size=16384' (Join-Path $PSScriptRoot '../native/module-update/swap.cpp') -o (Join-Path $Output 'module-swap')
if ($LASTEXITCODE -ne 0) { throw 'Module exchange helper build failed.' }
