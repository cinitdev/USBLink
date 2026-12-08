[CmdletBinding(DefaultParameterSetName = 'Build')]
param(
    [Parameter(ParameterSetName = 'Package')][switch]$PackageOnly,
    [Parameter(ParameterSetName = 'Check')][switch]$CheckOnly
)

$ErrorActionPreference = 'Stop'
# npm may inherit PSModulePath from PowerShell 7 while invoking Windows
# PowerShell 5.1. Load this host's modules instead of mixing their assemblies.
Import-Module (Join-Path $PSHOME 'Modules/Microsoft.PowerShell.Utility/Microsoft.PowerShell.Utility.psd1') -Force -ErrorAction Stop

# LABEL_SECURITY_INFORMATION reads mandatory labels without requesting the audit
# SACL privilege. Get-Acl and localized icacls text are insufficient for this check.
if (-not ('USBLink.InstallerIntegrity' -as [type])) {
    Add-Type -TypeDefinition @'
using System;
using System.ComponentModel;
using System.Runtime.InteropServices;
using System.Security.Principal;

namespace USBLink {
    public sealed class InstallerLabel {
        public string Sid;
        public bool Inherited;
    }

    public static class InstallerIntegrity {
        [DllImport("advapi32.dll", CharSet = CharSet.Unicode)]
        static extern uint GetNamedSecurityInfoW(string name, int type, uint information,
            out IntPtr owner, out IntPtr group, out IntPtr dacl, out IntPtr sacl, out IntPtr descriptor);
        [DllImport("advapi32.dll", SetLastError = true)]
        static extern bool GetAce(IntPtr acl, int index, out IntPtr ace);
        [DllImport("kernel32.dll")]
        static extern IntPtr LocalFree(IntPtr pointer);

        public static InstallerLabel Read(string path) {
            IntPtr owner, group, dacl, sacl, descriptor;
            uint error = GetNamedSecurityInfoW(path, 1, 0x10, out owner, out group,
                out dacl, out sacl, out descriptor);
            if (error != 0) throw new Win32Exception((int)error, "Cannot read installer integrity: " + path);
            try {
                InstallerLabel label = null;
                int count = sacl == IntPtr.Zero ? 0 : (ushort)Marshal.ReadInt16(sacl, 4);
                for (int i = 0; i < count; i++) {
                    IntPtr ace;
                    if (!GetAce(sacl, i, out ace)) throw new Win32Exception(Marshal.GetLastWin32Error());
                    if (Marshal.ReadByte(ace) != 0x11) continue; // SYSTEM_MANDATORY_LABEL_ACE
                    if (label != null) throw new InvalidOperationException("Multiple installer integrity labels: " + path);
                    label = new InstallerLabel {
                        Sid = new SecurityIdentifier(IntPtr.Add(ace, 8)).Value,
                        Inherited = (Marshal.ReadByte(ace, 1) & 0x10) != 0
                    };
                }
                return label;
            } finally { LocalFree(descriptor); }
        }
    }
}
'@
}

function Assert-InstallerPath([string]$Path) {
    $current = [IO.Path]::GetFullPath($Path)
    while ($current) {
        if (Test-Path -LiteralPath $current) {
            $item = Get-Item -LiteralPath $current -Force
            if ($item.Attributes -band [IO.FileAttributes]::ReparsePoint) {
                throw "INSTALLER_PATH: Refusing a linked artifact path: $current"
            }
        }
        $current = [IO.Path]::GetDirectoryName($current)
    }
}

function Assert-InstallerIntegrity([string]$Path) {
    $label = [USBLink.InstallerIntegrity]::Read($Path)
    if (-not $label -or $label.Sid -ne 'S-1-16-8192' -or $label.Inherited) {
        throw "INSTALLER_INTEGRITY: Installer needs an explicit Medium label: $Path"
    }
}

function Set-InstallerIntegrity([string]$Path) {
    Assert-InstallerPath $Path
    if ([IO.Directory]::Exists($Path) -or [IO.Path]::GetExtension($Path) -ine '.exe') {
        throw "INSTALLER_PATH: Only an individual installer EXE can be normalized: $Path"
    }
    $label = [USBLink.InstallerIntegrity]::Read($Path)
    if ($label -and $label.Sid -eq 'S-1-16-8192' -and -not $label.Inherited) { return }
    if ($label -and $label.Sid -notin @('S-1-16-0', 'S-1-16-4096', 'S-1-16-8192')) {
        throw "INSTALLER_INTEGRITY: Unexpected label $($label.Sid); refusing to change it: $Path"
    }
    $beforeHash = (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash
    $output = & "$env:WINDIR\System32\icacls.exe" $Path /setintegritylevel M 2>&1
    if ($LASTEXITCODE -ne 0) {
        throw "INSTALLER_INTEGRITY: Cannot normalize the installer label. Run this packaging step in an authorized Windows user session; no automatic elevation is attempted. $Path`n$output"
    }
    Assert-InstallerIntegrity $Path
    if ((Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash -ne $beforeHash) {
        throw "INSTALLER_HASH: Installer contents changed while normalizing its label: $Path"
    }
}

function Assert-InstallerArtifacts([string]$Source, [string]$Destination) {
    foreach ($path in @($Source, $Destination, "$Destination.sha256")) { Assert-InstallerPath $path }
    Assert-InstallerIntegrity $Source
    Assert-InstallerIntegrity $Destination
    $hash = (Get-FileHash -LiteralPath $Source -Algorithm SHA256).Hash.ToLowerInvariant()
    if ((Get-FileHash -LiteralPath $Destination -Algorithm SHA256).Hash.ToLowerInvariant() -ne $hash) {
        throw 'INSTALLER_HASH: Build output and release installer differ.'
    }
    $checksum = "$hash  $([IO.Path]::GetFileName($Destination))"
    if ([IO.File]::ReadAllText("$Destination.sha256").TrimEnd("`r", "`n") -cne $checksum) {
        throw 'INSTALLER_HASH: Release checksum does not match the installer.'
    }
}

function Publish-InstallerArtifacts([string]$Source, [string]$Destination) {
    foreach ($path in @($Source, $Destination, "$Destination.sha256")) { Assert-InstallerPath $path }
    Set-InstallerIntegrity $Source
    $hash = (Get-FileHash -LiteralPath $Source -Algorithm SHA256).Hash.ToLowerInvariant()
    [IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($Destination)) | Out-Null
    # Avoid touching a byte-identical installer that may be open in the wizard.
    if (-not [IO.File]::Exists($Destination) -or
        (Get-FileHash -LiteralPath $Destination -Algorithm SHA256).Hash.ToLowerInvariant() -ne $hash) {
        try { [IO.File]::Copy($Source, $Destination, $true) }
        catch {
            throw "INSTALLER_COPY: Cannot replace $Destination. If an installer window is open, close it and run npm run installer:package again. $($_.Exception.Message)"
        }
    }
    # Copying into a sandbox directory can reintroduce its inherited Low label.
    Set-InstallerIntegrity $Destination
    if ((Get-FileHash -LiteralPath $Destination -Algorithm SHA256).Hash.ToLowerInvariant() -ne $hash) {
        throw 'INSTALLER_HASH: Release copy verification failed.'
    }
    [IO.File]::WriteAllText("$Destination.sha256", "$hash  $([IO.Path]::GetFileName($Destination))`n", [Text.UTF8Encoding]::new($false))
    Assert-InstallerArtifacts $Source $Destination
}

# Tests import the same finalization functions without building or installing.
if ($MyInvocation.InvocationName -eq '.') { return }

try {
    $projectRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
    if ($env:OS -ne 'Windows_NT') { throw 'This installer build requires Windows.' }
    if ($env:CARGO_TARGET_DIR -or $env:CARGO_BUILD_TARGET) {
        throw 'This delivery entry uses the standard Windows x64 target directory; unset CARGO_TARGET_DIR/CARGO_BUILD_TARGET for this command.'
    }
    $package = Get-Content -LiteralPath (Join-Path $projectRoot 'package.json') -Raw -Encoding UTF8 | ConvertFrom-Json
    $config = Get-Content -LiteralPath (Join-Path $projectRoot 'desktop/src-tauri/tauri.conf.json') -Raw -Encoding UTF8 | ConvertFrom-Json
    if ($package.version -notmatch '^\d+\.\d+\.\d+$' -or $package.version -ne $config.version) {
        throw 'Package and Tauri release versions must match.'
    }
    $buildStarted = $null
    if (-not $PackageOnly -and -not $CheckOnly) {
        $buildStarted = [DateTime]::UtcNow
        Push-Location (Join-Path $projectRoot 'desktop')
        try {
            & node (Join-Path $projectRoot 'node_modules/@tauri-apps/cli/tauri.js') build --bundles nsis
            if ($LASTEXITCODE -ne 0) { throw "Tauri build failed with exit code $LASTEXITCODE; installer delivery was not run." }
        } finally { Pop-Location }
    }
    $source = Join-Path $projectRoot "desktop/src-tauri/target/release/bundle/nsis/USBLink_$($package.version)_x64-setup.exe"
    $destination = Join-Path $projectRoot "release/USBLink-$($package.version)-x64-Setup.exe"
    if ($buildStarted -and (Get-Item -LiteralPath $source).LastWriteTimeUtc -lt $buildStarted.AddSeconds(-2)) {
        throw 'The build did not produce a fresh installer at the expected path; refusing to deliver an older file.'
    }
    $versionInfo = (Get-Item -LiteralPath $source -Force).VersionInfo
    if ($versionInfo.ProductName -ne 'USBLink' -or $versionInfo.ProductVersion -ne $package.version) {
        throw 'The installer product/version does not match this checkout.'
    }
    if ($CheckOnly) { Assert-InstallerArtifacts $source $destination }
    else { Publish-InstallerArtifacts $source $destination }
    Write-Host "Verified installer: $destination"
    Write-Host 'Build and release labels: explicit Medium; SHA-256: matched. No installation was performed.'
} catch {
    Write-Error $_ -ErrorAction Continue
    exit 1
}
