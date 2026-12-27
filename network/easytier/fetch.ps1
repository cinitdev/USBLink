param([Parameter(Mandatory)][ValidateSet('windows','android')][string]$Target, [switch]$Offline)
$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSHOME 'Modules/Microsoft.PowerShell.Utility/Microsoft.PowerShell.Utility.psd1') -ErrorAction Stop
$Manifest = Get-Content (Join-Path $PSScriptRoot "$Target.json") -Raw | ConvertFrom-Json
$BuildRoot = Join-Path $PSScriptRoot '../build'
$DownloadDir = Join-Path $BuildRoot 'downloads'
$BinDir = Join-Path $BuildRoot $Target
New-Item -ItemType Directory $DownloadDir, $BinDir -Force | Out-Null
$ZipPath = Join-Path $DownloadDir $Manifest.archive
function Test-EasyTierFile([string]$Path, [long]$Size, [string]$Sha256) {
  return (Test-Path -LiteralPath $Path -PathType Leaf) -and
    (Get-Item -LiteralPath $Path).Length -eq $Size -and
    (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash -eq $Sha256
}
if (!(Test-EasyTierFile $ZipPath $Manifest.archiveSize $Manifest.archiveSha256)) {
  if ($Offline) { throw "Missing or invalid EasyTier archive: $ZipPath" }
  $download = "$ZipPath.$PID.partial"
  try {
    & curl.exe -fsSL --proto '=https' --retry 2 --max-time 180 -o $download $Manifest.url
    if ($LASTEXITCODE -or !(Test-EasyTierFile $download $Manifest.archiveSize $Manifest.archiveSha256)) {
      throw "EasyTier download or checksum failed for $Target"
    }
    Move-Item -LiteralPath $download -Destination $ZipPath -Force
  } finally {
    if (Test-Path -LiteralPath $download) { Remove-Item -LiteralPath $download -Force }
  }
}
Add-Type -AssemblyName System.IO.Compression.FileSystem
$Archive = [IO.Compression.ZipFile]::OpenRead($ZipPath)
try {
  foreach ($Asset in $Manifest.files) {
    if ($Asset.name -notmatch '^easytier-(core|cli)(\.exe)?$') { throw 'Unsupported EasyTier asset' }
    $Entry = $Archive.GetEntry([string]$Manifest.prefix + $Asset.name)
    if (-not $Entry -or $Entry.Length -ne $Asset.size) { throw "Invalid EasyTier archive entry: $($Asset.name)" }
    $Destination = Join-Path $BinDir $Asset.name
    if (!(Test-EasyTierFile $Destination $Asset.size $Asset.sha256)) {
      $Temporary = "$Destination.$PID.partial"
      try {
        [IO.Compression.ZipFileExtensions]::ExtractToFile($Entry, $Temporary)
        if (!(Test-EasyTierFile $Temporary $Asset.size $Asset.sha256)) { throw "EasyTier binary verification failed: $($Asset.name)" }
        Move-Item -LiteralPath $Temporary -Destination $Destination -Force
      } finally {
        if (Test-Path -LiteralPath $Temporary) { Remove-Item -LiteralPath $Temporary -Force }
      }
    }
    Write-Output "Verified official $($Asset.name) $($Manifest.version)"
  }
} finally { $Archive.Dispose() }
