# Import the x64 MSVC environment into this build process only.
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
$vsRoot = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (!$vsRoot) { throw 'Install Visual Studio Desktop development with C++ (x64).' }
$vcvars = Join-Path $vsRoot 'VC/Auxiliary/Build/vcvars64.bat'
$buildEnvironment = & $env:ComSpec /d /c "call `"$vcvars`" >nul && set"
if ($LASTEXITCODE) {throw 'Could not load MSVC x64 tools.'}
foreach ($entry in $buildEnvironment) {
    if ($entry -match '^([^=]+)=(.*)$') {
        [Environment]::SetEnvironmentVariable($Matches[1],$Matches[2],'Process')
    }
}
$nativeRoot = (Resolve-Path (Join-Path $PSScriptRoot '../desktop/native')).Path
$deps = Join-Path $nativeRoot 'build/deps'
$tools = Join-Path $vsRoot 'Common7/IDE/CommonExtensions/Microsoft/CMake'
$env:Path = "$tools/CMake/bin;$tools/Ninja;$env:Path"
