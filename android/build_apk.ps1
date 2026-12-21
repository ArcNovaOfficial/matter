# =====================================================================
#  build_apk.ps1 - MATTER -> Android APK
# ---------------------------------------------------------------------
#  Thin wrapper around the shared, Gradle-free APK builder:
#      tools\android\env.ps1        (SDK / NDK / JDK / raylib paths)
#      tools\android\build_apk.ps1  ($ApkBuilder)
#
#  The game sources are the SAME five C files the desktop (build.bat) and
#  web (web\build_web.ps1) builds use; the Android-specific behaviour is
#  guarded by #if defined(__ANDROID__) inside them.  Output:
#      MATTER\android\dist\Matter.apk   (x86_64 emulator + arm64-v8a phones)
#
#  Usage:  powershell -ExecutionPolicy Bypass -File MATTER\android\build_apk.ps1
#  Fast iteration:  ... -Abis x86_64     (emulator only)
# =====================================================================
param(
    [string[]]$Abis = @('x86_64', 'arm64-v8a')
)
$ErrorActionPreference = 'Stop'

$Root = Split-Path -Parent $PSScriptRoot              # ...\MATTER
$Tools = Join-Path $Root 'tools\android\env.ps1'
if (-not (Test-Path $Tools)) { throw "missing Android kit: $Tools" }
. $Tools

$Src = Join-Path $Root 'src'
$sources = @(
    (Join-Path $Src 'main.c'),
    (Join-Path $Src 'common.c'),
    (Join-Path $Src 'matter.c'),
    (Join-Path $Src 'menu.c'),
    (Join-Path $Src 'sim_music.c')
)
foreach ($s in $sources) { if (-not (Test-Path $s)) { throw "missing source: $s" } }

$assetFont = Join-Path $PSScriptRoot 'assets\fonts\ui.ttf'
if (-not (Test-Path $assetFont)) { throw "missing font asset: $assetFont" }

$dist = Join-Path $PSScriptRoot 'dist'
New-Item -ItemType Directory -Force -Path $dist | Out-Null

Write-Host 'MATTER Android build'
Write-Host ("  ndk     " + $AndroidNdk)
Write-Host ("  sources " + ($sources.Count) + ' files from ' + $Src)
Write-Host ''

$apk = & $ApkBuilder -Project $PSScriptRoot -Name 'Matter' -Package 'com.arcnova.matter' `
    -Sources $sources `
    -Include @($Src, (Join-Path $AndroidNdk 'sources\android\native_app_glue')) `
    -Abis $Abis -Out $dist `
    -AppVersion '2.1' -VersionCode 1
$apk = @($apk)[-1]

Write-Host ''
Write-Host ("  APK     " + $apk)
Write-Host ("  size    " + [math]::Round((Get-Item $apk).Length / 1KB) + " KB")
Write-Host ''
Write-Host ("  install:  adb -s emulator-5554 install -r " + $apk)
Write-Host '  launch:   adb -s emulator-5554 shell am start -n com.arcnova.matter/android.app.NativeActivity'
return $apk
