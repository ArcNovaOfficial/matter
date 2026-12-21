# =====================================================================
#  Tools\android\env.ps1 - Android build/test environment for this machine
#  Dot-source it at the top of a build or test script:
#      . "<repo>\tools\android\env.ps1"
# =====================================================================

$AndroidRoot = 'C:\Dev\tools\android'
$AndroidSdk  = Join-Path $AndroidRoot 'sdk'
$AndroidNdk  = Join-Path $AndroidSdk 'ndk\28.2.13676358'
$AndroidJdk  = Join-Path $AndroidRoot 'jdk'
$AndroidCmake = Join-Path $AndroidSdk 'cmake\3.31.6\bin'

$env:JAVA_HOME        = $AndroidJdk
$env:ANDROID_HOME     = $AndroidSdk
$env:ANDROID_SDK_ROOT = $AndroidSdk
$env:ANDROID_NDK_HOME = $AndroidNdk
$env:ANDROID_AVD_HOME = Join-Path $AndroidRoot 'avd'
$env:PATH = "$AndroidJdk\bin;$AndroidSdk\platform-tools;$AndroidSdk\emulator;$AndroidCmake;$env:PATH"

$Adb       = Join-Path $AndroidSdk 'platform-tools\adb.exe'
$Emulator  = Join-Path $AndroidSdk 'emulator\emulator.exe'
$Aapt2     = Join-Path $AndroidSdk 'build-tools\35.0.0\aapt2.exe'
$Zipalign  = Join-Path $AndroidSdk 'build-tools\35.0.0\zipalign.exe'
$Apksigner = Join-Path $AndroidSdk 'build-tools\35.0.0\apksigner.bat'
$AndroidJar = Join-Path $AndroidSdk 'platforms\android-35\android.jar'

# raylib 6.2 static libs for Android (built once, see Tools\android\README.md)
$RaylibAndroid = @{
    'x86_64'    = Join-Path $AndroidRoot 'raylib-android\x86_64\raylib\libraylib.a'
    'arm64-v8a' = Join-Path $AndroidRoot 'raylib-android\arm64-v8a\raylib\libraylib.a'
}
$RaylibSrc = 'C:\Dev\tools\raylib-src\raylib-6.2\src'

# The shared APK builder (no Gradle: aapt2 + zip + zipalign + apksigner)
$ApkBuilder = Join-Path $PSScriptRoot 'build_apk.ps1'

# NOTE: the Android SDK/NDK/JDK and raylib paths above were the author's Windows setup. Edit them for your machine.
