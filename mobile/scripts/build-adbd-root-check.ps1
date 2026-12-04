param([string]$AndroidSdk = "$env:LOCALAPPDATA/Android/Sdk")
$ErrorActionPreference = 'Stop'
$MobileRoot = Split-Path $PSScriptRoot -Parent
$Production = Join-Path $MobileRoot 'build/usb-module/classes.jar'
if (-not (Test-Path -LiteralPath $Production)) { throw 'Build the USB module first; this script never builds or installs a production module.' }
$AndroidJar = Join-Path $AndroidSdk 'platforms/android-35/android.jar'
$D8 = Join-Path $AndroidSdk 'build-tools/35.0.0/d8.bat'
$Output = Join-Path $MobileRoot 'build/adbd-root-device-check'
# A fresh output directory avoids packaging old test classes. No device commands are run.
$Build = Join-Path $Output ([Guid]::NewGuid().ToString('N'))
$Classes = Join-Path $Build 'classes'
$Dex = Join-Path $Build 'dex'
New-Item -ItemType Directory -Force $Classes, $Dex | Out-Null
& javac --release 11 -encoding UTF-8 -classpath ($AndroidJar + [IO.Path]::PathSeparator + $Production) -d $Classes (Join-Path $MobileRoot 'daemon/android-test/io/usblink/mobile/AdbdRootCycleMain.java')
if ($LASTEXITCODE -ne 0) { throw 'Device-check compile failed.' }
$ClassJar = Join-Path $Build 'check-classes.jar'
& jar --create --file $ClassJar -C $Classes .
if ($LASTEXITCODE -ne 0) { throw 'Device-check class JAR failed.' }
& $D8 --release --min-api 31 --lib $AndroidJar --output $Dex $Production $ClassJar
if ($LASTEXITCODE -ne 0) { throw 'Device-check DEX failed.' }
$CheckJar = Join-Path $Output 'adbd-root-device-check.jar'
& jar --create --file $CheckJar -C $Dex .
if ($LASTEXITCODE -ne 0) { throw 'Device-check JAR failed.' }
Get-Item -LiteralPath $CheckJar | Select-Object FullName, Length
