param([switch]$Launch,[switch]$Tests)
$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSHOME 'Modules/Microsoft.PowerShell.Utility/Microsoft.PowerShell.Utility.psd1') -ErrorAction Stop
$projectRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
Push-Location $projectRoot
try {
    $version = (Get-Content -LiteralPath package.json -Raw -Encoding UTF8 | ConvertFrom-Json).version
    if ($version -notmatch '^\d+\.\d+\.\d+$') { throw 'Invalid project version' }
    & npm.cmd run build
    if ($LASTEXITCODE) { throw 'React build failed' }
    if (!$Tests) {
        & powershell.exe -NoProfile -ExecutionPolicy Bypass -File network/build.ps1 -Target windows
        if ($LASTEXITCODE) { throw 'Network components failed' }
    }
    . "$PSScriptRoot/msvc.ps1"
    New-Item -ItemType Directory -Force -Path $deps | Out-Null
    $out = Join-Path $nativeRoot 'build/out'
    $release = Join-Path $nativeRoot 'build/release'
    $env:TEMP = (New-Item -ItemType Directory -Path "$nativeRoot/build/tmp" -Force).FullName
    $env:TMP = $env:TEMP
    & "$PSScriptRoot/native-deps.ps1" -Directory $deps
    & cmake.exe -S $nativeRoot -B $out -G Ninja -DCMAKE_BUILD_TYPE=Release "-DUSBLINK_VERSION=$version"
    if ($LASTEXITCODE) { throw 'CMake configure failed' }
    $targets = @(if ($Tests) { 'USBLinkTests' } else { 'USBLink','USBLinkSetupHelper','VerifyResources' })
    & cmake.exe --build $out --parallel 5 --target @targets
    if ($LASTEXITCODE) { throw 'Native build failed' }
    if ($Tests) {
        & ctest.exe --test-dir $out --output-on-failure -C Release
        if ($LASTEXITCODE) { throw 'Native tests failed' }
        return
    }
    & "$out/VerifyResources.exe" "$release/USBLink.exe" "$projectRoot/desktop/dist" "$projectRoot/network/build/windows"
    if ($LASTEXITCODE) { throw 'Embedded payload mismatch' }
    $licenses = New-Item -ItemType Directory -Force -Path "$release/licenses"
    Copy-Item -LiteralPath 'THIRD_PARTY_NOTICES.md' -Destination $release -Force
    Copy-Item -LiteralPath 'network/build/windows/NETWORK-LICENSES.txt','desktop/installer/LICENSE-TAURI-TEMPLATE.txt',"$deps/LICENSE-json.txt" -Destination $licenses.FullName -Force
    Copy-Item -LiteralPath "$deps/webview/LICENSE.txt" -Destination "$licenses/LICENSE-WebView2.txt" -Force
    Copy-Item -LiteralPath "$deps/webview/NOTICE.txt" -Destination "$licenses/NOTICE-WebView2.txt" -Force
    Copy-Item -LiteralPath "$deps/openssl-3.5.10/LICENSE.txt" -Destination "$licenses/LICENSE-OpenSSL.txt" -Force
    if ($Launch) {
        Start-Process -FilePath "$release/USBLink.exe" -WorkingDirectory $release
        return
    }
    $compiler = (Get-Command makensis.exe -ErrorAction SilentlyContinue).Source
    if (!$compiler) {
        $compiler = @("${env:ProgramFiles(x86)}/NSIS/makensis.exe", "$env:ProgramFiles/NSIS/makensis.exe", "$env:LOCALAPPDATA/tauri/NSIS/makensis.exe") |
            Where-Object { Test-Path -LiteralPath $_ -PathType Leaf } | Select-Object -First 1
    }
    if (!$compiler) { throw 'Install NSIS 3 with makensis.exe in PATH' }
    & "$projectRoot/desktop/installer/build.ps1" -Version $version -Compiler $compiler
} finally { Pop-Location }
