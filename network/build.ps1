param([Parameter(Mandatory)][ValidateSet('windows','android')][string]$Target,[string]$AndroidSdk)
$ErrorActionPreference='Stop'
$vntArgs = @('-Target',$Target)
if ($Target -eq 'android') { $vntArgs += @('-AndroidSdk',$AndroidSdk) }
& powershell.exe -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot 'vnt/build.ps1') @vntArgs
if ($LASTEXITCODE) {throw 'Embedded VNT build failed'}
$env:GOTOOLCHAIN='go1.27.5'
$env:GOOS=$Target
$env:GOARCH='amd64'
$env:CGO_ENABLED='0'
$file='usblink-net.exe'
if ($Target -eq 'android') {
    $ndk=Get-ChildItem (Join-Path $AndroidSdk 'ndk') -Directory | Sort-Object { [version]$_.Name } -Descending | Select-Object -First 1
    $env:GOARCH='arm64'
    # Bionic provides Android's resolver. A static Linux build uses resolv.conf.
    $env:CGO_ENABLED='1'
    $env:CC=Join-Path $ndk.FullName 'toolchains/llvm/prebuilt/windows-x86_64/bin/aarch64-linux-android31-clang.cmd'
    $file='usblink-net'
}
Push-Location $PSScriptRoot
try {
    $out=New-Item -ItemType Directory -Force -Path "build/$Target"
    $env:GOTMPDIR=(New-Item -ItemType Directory -Force -Path "build/$Target/temp").FullName
    go build -mod=readonly -trimpath -ldflags='-s -w' -o (Join-Path $out.FullName $file) .
    if ($LASTEXITCODE) {throw "Network build failed for $Target"}
    if ($Target -eq 'windows') {
        foreach ($tool in @('easytier-core.exe','easytier-cli.exe')) {
            Copy-Item -LiteralPath (Join-Path $PSScriptRoot "../desktop/vendor/easytier/$tool") -Destination $out.FullName -Force
        }
    }
    $modules=go list -mod=readonly -deps -f '{{if .Module}}{{.Module.Path}}|{{.Module.Version}}|{{.Module.Dir}}{{end}}' .
    if ($LASTEXITCODE) {throw "Cannot identify network dependencies"}
    $licenses=[Text.StringBuilder]::new()
    foreach ($notice in @('NOTICE.md','LICENSE-EasyTier.txt','LICENSE-GPL-3.0.txt')) {
        [void]$licenses.AppendLine([IO.File]::ReadAllText((Join-Path $PSScriptRoot "../mobile/vendor/easytier/$notice")))
    }
    [void]$licenses.AppendLine([IO.File]::ReadAllText((Join-Path $out.FullName 'VNT-LICENSES.txt')))
    foreach ($item in ($modules | Sort-Object -Unique)) {
        if (!$item -or $item.StartsWith('usblink.local/')) {continue}
        $name,$version,$path=$item.Split('|')
        [void]$licenses.AppendLine("===== $name $version =====")
        $notices=Get-ChildItem -LiteralPath $path -File | Where-Object Name -Match '^(LICENSE|COPYING|NOTICE)([.-].*)?$'
        foreach ($notice in $notices) { [void]$licenses.AppendLine([IO.File]::ReadAllText($notice.FullName)) }
    }
    [void]$licenses.AppendLine([IO.File]::ReadAllText((Join-Path (go env GOROOT) 'LICENSE')))
    [IO.File]::WriteAllText((Join-Path $out.FullName 'NETWORK-LICENSES.txt'),$licenses.ToString(),[Text.UTF8Encoding]::new($false))
} finally {Pop-Location}
