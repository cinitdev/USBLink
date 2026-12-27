# Pinned build inputs are cached only in desktop/native/build/deps.
param([Parameter(Mandatory)][string]$Directory)
$ErrorActionPreference = 'Stop'
function Get-VerifiedNativeInput([string]$Relative, [string]$Url, [string]$Hash) {
    $path = Join-Path $Directory $Relative
    $algorithm = if ($Hash.Length -eq 128) { 'SHA512' } else { 'SHA256' }
    if (Test-Path -LiteralPath $path -PathType Leaf) {
        if ((Get-FileHash -LiteralPath $path -Algorithm $algorithm).Hash -eq $Hash) { return }
        throw "Unexpected cached file hash: $path"
    }
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $path) | Out-Null
    # Keep interrupted downloads between builds (the portable Perl ZIP alone
    # is about 288 MiB). Only promote a completed, verified dependency.
    $partial = "$path.part"
    for ($attempt = 1; $attempt -le 4; $attempt++) {
        $resume = (Test-Path -LiteralPath $partial -PathType Leaf) -and (Get-Item -LiteralPath $partial).Length -gt 0
        if ($resume -and (Get-FileHash -LiteralPath $partial -Algorithm $algorithm).Hash -eq $Hash) { break }
        $options = @('-fsSL', '--connect-timeout', '30', '--max-time', '600')
        if ($resume) { $options += @('--continue-at', '-') }
        if ($attempt -lt 4) { $options += @('--speed-limit', '65536', '--speed-time', '30') }
        Write-Output "Downloading $Relative (attempt $attempt, resume=$resume)"
        & curl.exe @options --output $partial $Url
        $code = $LASTEXITCODE
        if (!$code -and (Get-FileHash -LiteralPath $partial -Algorithm $algorithm).Hash -eq $Hash) { break }
        if (!$code -or ($resume -and $code -in 22,33,36)) {
            # The server refused ranges or our partial file was invalid.
            Remove-Item -LiteralPath $partial -Force
        }
        if ($attempt -eq 4) { throw "Download or checksum failed: $Relative (curl $code)" }
    }
    Move-Item -LiteralPath $partial -Destination $path
}
Push-Location $Directory
try {
    Get-VerifiedNativeInput 'nlohmann/json.hpp' 'https://raw.githubusercontent.com/nlohmann/json/v3.12.0/single_include/nlohmann/json.hpp' 'AAF127C04CB31C406E5B04A63F1AE89369FCCDE6D8FA7CDDA1ED4F32DFC5DE63'
    Get-VerifiedNativeInput 'LICENSE-json.txt' 'https://raw.githubusercontent.com/nlohmann/json/v3.12.0/LICENSE.MIT' '46A65CFFD1EA955132D95A8DD921640714A8D6B537D2E4E482D31145AE95B603'
    Get-VerifiedNativeInput 'webview.zip' 'https://api.nuget.org/v3-flatcontainer/microsoft.web.webview2/1.0.3650.58/microsoft.web.webview2.1.0.3650.58.nupkg' '911A472128C82AC8BAA0C486C23342CC9DD6E7DC50D754E676726642CA065C60'
    if (!(Test-Path 'webview/build/native/x64/WebView2LoaderStatic.lib')) {
        New-Item -ItemType Directory -Force -Path webview | Out-Null
        & tar.exe -xf webview.zip -C webview
        if ($LASTEXITCODE) { throw 'WebView2 extraction failed' }
    }
    Get-VerifiedNativeInput 'openssl.tar.gz' 'https://github.com/openssl/openssl/releases/download/openssl-3.5.10/openssl-3.5.10.tar.gz' '809C73022DFBDA5DC7C6C6908CB838D59CBBACE61C02F4E6B5CBF0B3C456CA03'
    if (!(Test-Path 'openssl-3.5.10/libcrypto.lib')) {
        Get-VerifiedNativeInput 'perl.zip' 'https://github.com/StrawberryPerl/Perl-Dist-Strawberry/releases/download/SP_54201_64bit/strawberry-perl-5.42.0.1-64bit-portable.zip' 'e78fc86eb76dc34f2fd8a911537b20378e1ce486a3ea1a167001fd040c2468e8db5e711a895314e7ead3511f3caafccc1ffbfd0bd4096c0360d712a9668fe69b'
        & tar.exe -xf perl.zip perl/bin perl/lib
        if ($LASTEXITCODE) { throw 'Perl extraction failed' }
        & tar.exe -xf openssl.tar.gz
        if ($LASTEXITCODE) { throw 'OpenSSL extraction failed' }
        $savedPath = $env:Path
        $savedLocale = $env:LC_ALL
        try {
            $env:Path = "$Directory/perl/bin;$env:Path"
            $env:LC_ALL = 'C'
            Set-Location openssl-3.5.10
            & "$Directory/perl/bin/perl.exe" Configure VC-WIN64A no-asm no-shared no-tests no-apps no-module no-legacy no-docs
            if ($LASTEXITCODE) { throw 'OpenSSL configure failed' }
            & nmake.exe /nologo /s build_generated
            if ($LASTEXITCODE) { throw 'OpenSSL headers failed' }
            & nmake.exe /nologo /s libcrypto.lib
            if ($LASTEXITCODE) { throw 'OpenSSL build failed' }
        } finally {
            $env:Path = $savedPath
            $env:LC_ALL = $savedLocale
        }
    }
} finally { Pop-Location }
