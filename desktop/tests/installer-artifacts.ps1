$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot '../../scripts/build-windows.ps1')
Import-Module (Join-Path $PSHOME 'Modules/Microsoft.PowerShell.Security/Microsoft.PowerShell.Security.psd1') -Force

function Assert-Check([bool]$Condition, [string]$Message) {
    if (-not $Condition) { throw $Message }
}

function Expect-Failure([scriptblock]$Action, [string]$Reason) {
    $failure = $null
    try { & $Action } catch { $failure = $_ }
    Assert-Check ($null -ne $failure) "Expected failure: $Reason"
    if ($failure.Exception.Message -notmatch $Reason) { throw $failure }
}

$projectRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../..'))
$testRoot = Join-Path $projectRoot ('artifacts/test-results/installer-artifacts-' + [Guid]::NewGuid().ToString('N'))
$sourceDirectory = Join-Path $testRoot ([regex]::Unescape('\u6784\u5efa output'))
$releaseDirectory = Join-Path $testRoot ([regex]::Unescape('\u4ea4\u4ed8 release'))
$source = Join-Path $sourceDirectory 'USBLink-test.exe'
$destination = Join-Path $releaseDirectory 'USBLink-test-Setup.exe'
$sourceHash = $null

try {
    foreach ($directory in @($sourceDirectory, $releaseDirectory)) {
        [IO.Directory]::CreateDirectory($directory) | Out-Null
        & "$env:WINDIR\System32\icacls.exe" $directory /setintegritylevel '(OI)(CI)L' | Out-Null
        if ($LASTEXITCODE -ne 0) { throw 'Cannot prepare the isolated Low-label fixture.' }
    }
    # This is inert fixture data; no test executable is launched.
    [IO.File]::WriteAllBytes($source, [Text.Encoding]::UTF8.GetBytes('USBLink installer artifact fixture'))
    [IO.File]::Copy($source, $destination)
    $sourceHash = (Get-FileHash -LiteralPath $source -Algorithm SHA256).Hash
    $sourceDacl = (Get-Acl -LiteralPath $source).Sddl
    $checksum = "$($sourceHash.ToLowerInvariant())  $([IO.Path]::GetFileName($destination))`n"
    [IO.File]::WriteAllText("$destination.sha256", $checksum)
    $label = [USBLink.InstallerIntegrity]::Read($source)
    Assert-Check ($label.Sid -eq 'S-1-16-4096' -and $label.Inherited) 'The fixture must reproduce inherited Low integrity.'
    Expect-Failure { Assert-InstallerArtifacts $source $destination } 'INSTALLER_INTEGRITY'
    Assert-Check ([USBLink.InstallerIntegrity]::Read($source).Sid -eq 'S-1-16-4096') 'Read-only check changed the label.'
    Write-Host 'PASS: matching hashes cannot hide inherited Low labels; checking changes nothing.'

    Publish-InstallerArtifacts $source $destination
    Assert-InstallerArtifacts $source $destination
    Assert-Check ((Get-FileHash -LiteralPath $source -Algorithm SHA256).Hash -eq $sourceHash) 'Source bytes changed.'
    Assert-Check ((Get-Acl -LiteralPath $source).Sddl -eq $sourceDacl) 'Source DACL changed.'
    foreach ($directory in @($sourceDirectory, $releaseDirectory)) {
        Assert-Check ([USBLink.InstallerIntegrity]::Read($directory).Sid -eq 'S-1-16-4096') 'Parent directory label changed.'
    }
    Write-Host 'PASS: both EXEs have explicit Medium labels; bytes, access rules and parent labels are preserved.'

    [IO.File]::WriteAllBytes($source, [Text.Encoding]::UTF8.GetBytes('USBLink installer artifact fixture version two'))
    $lockedInstaller = [IO.File]::Open($destination, [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]::Read)
    try {
        Expect-Failure { Publish-InstallerArtifacts $source $destination } 'INSTALLER_COPY'
    } finally { $lockedInstaller.Dispose() }
    Assert-Check ((Get-FileHash -LiteralPath $destination -Algorithm SHA256).Hash -eq $sourceHash) 'A locked delivery was changed.'
    Assert-Check ([IO.File]::ReadAllText("$destination.sha256") -ceq $checksum) 'A failed copy updated the checksum.'
    Write-Host 'PASS: a locked installer stops delivery without changing its bytes or checksum.'

    Publish-InstallerArtifacts $source $destination
    Assert-InstallerArtifacts $source $destination
    $deliveredHash = (Get-FileHash -LiteralPath $destination -Algorithm SHA256).Hash
    Assert-Check ($deliveredHash -ne $sourceHash) 'An updated artifact was not copied.'
    Publish-InstallerArtifacts $source $destination
    Assert-InstallerArtifacts $source $destination
    Write-Host 'PASS: updates and repeated finalization preserve verified delivery.'

    [IO.File]::WriteAllText("$destination.sha256", 'incorrect checksum')
    Expect-Failure { Assert-InstallerArtifacts $source $destination } 'INSTALLER_HASH'
    Publish-InstallerArtifacts $source $destination
    [IO.File]::WriteAllText($destination, 'different installer bytes')
    Expect-Failure { Assert-InstallerArtifacts $source $destination } 'INSTALLER_HASH'
    Publish-InstallerArtifacts $source $destination
    Write-Host 'PASS: stale checksums and mismatched release bytes are rejected.'

    Expect-Failure { Publish-InstallerArtifacts (Join-Path $sourceDirectory 'missing.exe') $destination } 'Cannot read installer integrity'
    Assert-Check ((Get-FileHash -LiteralPath $destination -Algorithm SHA256).Hash -eq $deliveredHash) 'Missing input damaged the existing delivery.'
    Assert-InstallerArtifacts $source $destination
    Write-Host 'PASS: missing input stops finalization and preserves the existing delivery.'
} finally {
    # Only remove this test's known files; unexpected content prevents directory removal.
    foreach ($file in @($source, $destination, "$destination.sha256")) {
        if ([IO.File]::Exists($file)) { [IO.File]::Delete($file) }
    }
    foreach ($directory in @($sourceDirectory, $releaseDirectory, $testRoot)) {
        if ([IO.Directory]::Exists($directory)) { [IO.Directory]::Delete($directory, $false) }
    }
}
