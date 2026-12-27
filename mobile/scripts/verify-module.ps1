param([Parameter(Mandatory)][string]$ZipPath)
$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSHOME 'Modules/Microsoft.PowerShell.Utility/Microsoft.PowerShell.Utility.psd1') -ErrorAction Stop
Add-Type -AssemblyName System.IO.Compression.FileSystem

function Get-ModuleEntryHash($Entry) {
  $stream = $Entry.Open()
  try { (Get-FileHash -InputStream $stream -Algorithm SHA256).Hash.ToLowerInvariant() }
  finally { $stream.Dispose() }
}

$archive = [IO.Compression.ZipFile]::OpenRead((Resolve-Path -LiteralPath $ZipPath).Path)
try {
  $files = @{}
  foreach ($entry in $archive.Entries) {
    $name = $entry.FullName
    if ($name -notmatch '^[a-zA-Z0-9_./-]+$' -or $name -match '(^/|//|(^|/)\.{1,2}(/|$))' -or $files.ContainsKey($name)) {
      throw "Unsafe or duplicate module entry: $name"
    }
    $files[$name] = $entry
  }
  $base = 'META-INF/com/google/android'
  # Unmodified topjohnwu/Magisk module_installer.sh, and exactly "#MAGISK" + LF.
  $recovery = @{
    "$base/update-binary" = 'bcf4b1d9913f3af17755569c853e0b5a75b8005f6a18eb3f86dadcc0e968c29d'
    "$base/updater-script" = 'd2b8203193a083e43ad076fde01b9c7821e0aa521e1f8077b8628fb1cdb70c60'
  }
  foreach ($name in $recovery.Keys) {
    $entry = $archive.GetEntry($name)
    if (!$entry -or (Get-ModuleEntryHash $entry) -cne $recovery[$name]) { throw "Missing or invalid $name" }
    if ($name -ceq "$base/update-binary" -and !($entry.ExternalAttributes -band (0x40 -shl 16))) {
      throw 'Recovery installer is missing the executable bit'
    }
  }
  foreach ($name in 'module.prop','build.prop','action.sh','service.sh','customize.sh','bin/hot-update.sh','payload.sha256','lib/usblink-daemon.jar','webroot/index.html') {
    if (!$archive.GetEntry($name)) { throw "Missing module entry: $name" }
  }
  foreach ($name in @($recovery.Keys) + @('payload.sha256','customize.sh','README.md')) { $files.Remove($name) }
  $reader = [IO.StreamReader]::new($archive.GetEntry('payload.sha256').Open())
  try {
    while ($null -ne ($line = $reader.ReadLine())) {
      if ($line -cnotmatch '^([0-9a-f]{64})  (.+)$') { throw 'Invalid payload manifest' }
      $hash = $Matches[1]
      $name = $Matches[2]
      if (!$files.ContainsKey($name) -or $name -like 'META-INF/*' -or $files[$name].FullName -cne $name) {
        throw "Unexpected entry in runtime manifest: $name"
      }
      if ((Get-ModuleEntryHash $files[$name]) -cne $hash) { throw "Invalid runtime hash: $name" }
      $files.Remove($name)
    }
  } finally { $reader.Dispose() }
  if ($files.Count) { throw "Unlisted module files: $($files.Keys -join ', ')" }
  Write-Output "Verified Recovery installer and runtime manifest: $([IO.Path]::GetFileName($ZipPath))"
} finally { $archive.Dispose() }
