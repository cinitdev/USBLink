param(
    [Parameter(Mandatory)][ValidatePattern('^\d+\.\d+\.\d+$')][string]$Version,
    [Parameter(Mandatory)][string]$Compiler
)
$ErrorActionPreference = 'Stop'
$compilerPath = (Get-Item -LiteralPath $Compiler).FullName
$payload = (Get-Item -LiteralPath (Join-Path $PSScriptRoot '../native/build/release')).FullName
$generated = (New-Item -ItemType Directory -Force -Path (Join-Path $payload 'nsis/x64')).FullName
$bundle = (New-Item -ItemType Directory -Force -Path (Join-Path $payload 'bundle/nsis')).FullName
$output = Join-Path $bundle "USBLink_${Version}_x64-setup.exe"
$script = Join-Path $generated 'installer.nsi'
$utf8 = [Text.UTF8Encoding]::new($true)

# Only package runtime files. Build/test binaries and private state must never
# be swept up by a recursive File instruction over the build output.
$resources = @(
    'THIRD_PARTY_NOTICES.md',
    'licenses\NETWORK-LICENSES.txt',
    'licenses\LICENSE-TAURI-TEMPLATE.txt',
    'licenses\LICENSE-json.txt',
    'licenses\LICENSE-WebView2.txt',
    'licenses\NOTICE-WebView2.txt',
    'licenses\LICENSE-OpenSSL.txt'
)

$size = 0L
foreach ($file in @('USBLink.exe', 'USBLinkSetupHelper.exe') + $resources) {
    $item = Get-Item -LiteralPath (Join-Path $payload $file)
    if ($item.PSIsContainer -or $item.Length -lt 1 -or ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
        throw "Invalid installer payload: $file"
    }
    if ($file -ne 'USBLinkSetupHelper.exe') { $size += $item.Length }
}
$install = @('  CreateDirectory "$INSTDIR\licenses"')
$remove = @()
foreach ($file in $resources) {
    $install += '  File /a "/oname=' + $file + '" "' + (Join-Path $payload $file).Replace('$','$$') + '"'
    $remove += '  Delete "$INSTDIR\' + $file + '"'
}

$bindings = @{
    VERSION = $Version
    KIB = [string][Math]::Ceiling($size / 1KB)
    SOURCE = $PSScriptRoot.Replace('$','$$')
    GENERATED = $generated.Replace('$','$$')
    PAYLOAD = $payload.Replace('$','$$')
    OUTPUT = $output.Replace('$','$$')
    INSTALL = $install -join "`r`n"
    REMOVE = $remove -join "`r`n"
}
$source = [IO.File]::ReadAllText((Join-Path $PSScriptRoot 'installer-template.nsi'))
foreach ($name in $bindings.Keys) { $source = $source.Replace("@@$name@@", $bindings[$name]) }
if ($source -match '@@[A-Z]+@@') { throw "Unresolved installer setting: $($Matches[0])" }
foreach ($include in @('installer-zh.nsh', 'utils.nsh', 'installer-hooks.nsh')) {
    $content = [IO.File]::ReadAllText((Join-Path $PSScriptRoot $include))
    [IO.File]::WriteAllText((Join-Path $generated $include), $content, $utf8)
}
[IO.File]::WriteAllText($script, $source, $utf8)
$started = [DateTime]::UtcNow
& $compilerPath /V2 $script
if ($LASTEXITCODE -ne 0) { throw "NSIS failed with exit code $LASTEXITCODE" }
$built = Get-Item -LiteralPath $output
if (!$built.Length -or $built.LastWriteTimeUtc -lt $started.AddSeconds(-2)) { throw 'No fresh installer was produced.' }
Write-Output "Created $output"
