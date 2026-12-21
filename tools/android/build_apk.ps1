# =====================================================================
#  build_apk.ps1 - shared Android APK builder (raylib + NDK, no Gradle)
#
#  Compiles the game sources into libmain.so for one or more ABIs, then
#  packages a NativeActivity APK with aapt2, zipalign and apksigner.
#
#  usage:
#    powershell -File build_apk.ps1 -Project <dir> -Name <AppName> -Package <com.x.y>
#              -Sources <file1.c,...> -Include <dir,...>
#              -Abis x86_64,arm64-v8a -Out <dir>
#
#  The project dir must contain AndroidManifest.xml and res\values\strings.xml.
# =====================================================================
param(
    [Parameter(Mandatory=$true)][string]$Project,
    [Parameter(Mandatory=$true)][string]$Name,
    [Parameter(Mandatory=$true)][string]$Package,
    [Parameter(Mandatory=$true)][string[]]$Sources,
    [string[]]$Include = @(),
    [string[]]$Abis = @('x86_64','arm64-v8a'),
    [string]$Out = '',
    [string]$AppVersion = '1.0',
    [int]$VersionCode = 1
)
$ErrorActionPreference = 'Stop'
$root = 'C:\Dev\tools\android'
$ndk  = "$root\sdk\ndk\28.2.13676358"
$sdk  = "$root\sdk"
$java = "$root\jdk"
$env:JAVA_HOME = $java
$env:ANDROID_HOME = $sdk
$env:ANDROID_SDK_ROOT = $sdk
$env:PATH = "$java\bin;$sdk\platform-tools;$env:PATH"

$abiTarget = @{ 'x86_64' = 'x86_64-linux-android29'; 'arm64-v8a' = 'aarch64-linux-android29'; 'armeabi-v7a' = 'armv7a-linux-androideabi29' }
$apiLevel = 29
if (-not $Out) { $Out = Join-Path $Project 'dist' }
New-Item -ItemType Directory -Force -Path $Out | Out-Null
$work = Join-Path $Project 'build_apk_work'
Remove-Item $work -Recurse -Force -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force -Path $work | Out-Null

# ---------------------------------------------------------------- native libs
$libs = @()
foreach ($abi in $Abis) {
    if (-not $abiTarget.ContainsKey($abi)) { throw "unsupported abi $abi" }
    $cc  = "$ndk\toolchains\llvm\prebuilt\windows-x86_64\bin\$($abiTarget[$abi])-clang.cmd"
    $outDir = Join-Path $work "lib\$abi"
    New-Item -ItemType Directory -Force -Path $outDir | Out-Null
    $so = Join-Path $outDir 'libmain.so'
    $libray = "$root\raylib-android\$abi\raylib\libraylib.a"
    if (-not (Test-Path $libray)) { throw "missing raylib for $abi : $libray (build raylib-android first)" }
    $inc = @("-I", "C:\Dev\tools\raylib-src\raylib-6.2\src") + ($Include | ForEach-Object { @('-I', $_) })
    $args = @(
        '--target=' + $abiTarget[$abi],
        '-std=c11', '-O2', '-fPIC', '-shared', '-fvisibility=hidden',
        '-w',
        '-o', $so
    ) + $inc + $Sources + @(
        $libray,
        '-lm', '-lc', '-llog', '-landroid', '-lEGL', '-lGLESv2', '-lOpenSLES', '-ldl',
        '-u', 'ANativeActivity_onCreate',
        '-Wl,--wrap=fopen', '-Wl,--no-undefined', '-Wl,-z,noexecstack'
    )
    Write-Host "  compiling $abi -> libmain.so"
    & cmd /c "`"$cc`" $($args -join ' ')" 2>&1 | Select-Object -Last 12 | ForEach-Object { "    $_" }
    if ($LASTEXITCODE -ne 0 -or -not (Test-Path $so)) { throw "native build failed for $abi" }
    $libs += $so
    Write-Host ("    {0} {1} KB" -f $abi, [math]::Round((Get-Item $so).Length/1KB))
}

# ---------------------------------------------------------------- keystore
$ks = "$root\debug.keystore"
if (-not (Test-Path $ks)) {
    & cmd /c "`"$java\bin\keytool.exe`" -genkeypair -keystore `"$ks`" -alias androiddebugkey -storepass android -keypass android -keyalg RSA -keysize 2048 -validity 10000 -dname `"CN=Android Debug,O=Android,C=US`"" 2>&1 | Select-Object -Last 2
}

# ---------------------------------------------------------------- apk base
# Resource table is compiled only when the project has res\ (launcher icons,
# colours).  Label and icon are referenced from the manifest.  No Gradle.
$aapt2 = "$sdk\build-tools\35.0.0\aapt2.exe"
$androidJar = "$sdk\platforms\android-35\android.jar"
$assets = Join-Path $Project 'assets'
$baseApk = Join-Path $work 'base.apk'
$link = @(
    'link', '--manifest', (Join-Path $Project 'AndroidManifest.xml'),
    '-I', $androidJar, '-o', $baseApk,
    '--min-sdk-version', "$apiLevel",
    '--target-sdk-version', '34',
    '--version-code', "$VersionCode",
    '--version-name', "$AppVersion"
)
$res = Join-Path $Project 'res'
if (Test-Path $res) {
    $resZip = Join-Path $work 'res.zip'
    Write-Host "  aapt2 compile resources"
    & cmd /c "`"$aapt2`" compile --dir `"$res`" -o `"$resZip`"" 2>&1 | Select-Object -Last 6 | ForEach-Object { "    $_" }
    if ($LASTEXITCODE -ne 0) { throw "aapt2 compile failed" }
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $flatDir = Join-Path $work 'res_flat'
    Remove-Item $flatDir -Recurse -Force -ErrorAction SilentlyContinue
    [System.IO.Compression.ZipFile]::ExtractToDirectory($resZip, $flatDir)
    $flats = @(Get-ChildItem $flatDir -Recurse -Filter '*.flat' | ForEach-Object { $_.FullName })
    if ($flats.Count -eq 0) { throw "no compiled resources in $flatDir" }
    $link += $flats
}
if (Test-Path $assets) { $link += @('-A', $assets) }
Write-Host "  aapt2 link"
& cmd /c "`"$aapt2`" $($link -join ' ')" 2>&1 | Select-Object -Last 8 | ForEach-Object { "    $_" }
if ($LASTEXITCODE -ne 0 -or -not (Test-Path $baseApk)) { throw "aapt2 link failed" }
# ---------------------------------------------------------------- add native libs
Add-Type -AssemblyName System.IO.Compression.FileSystem
$zip = [System.IO.Compression.ZipFile]::Open($baseApk, 'Update')
try {
    foreach ($abi in $Abis) {
        $entryPath = "lib/$abi/libmain.so"
        $so = Join-Path $work "lib\$abi\libmain.so"
        $existing = $zip.GetEntry($entryPath)
        if ($existing) { $existing.Delete() }
        [System.IO.Compression.ZipFileExtensions]::CreateEntryFromFile($zip, $so, $entryPath, [System.IO.Compression.CompressionLevel]::NoCompression) | Out-Null
    }
} finally { $zip.Dispose() }

# ---------------------------------------------------------------- align + sign
$unsigned = Join-Path $work 'unsigned.apk'
Copy-Item $baseApk $unsigned -Force
$aligned = Join-Path $work 'aligned.apk'
$zipalign = "$sdk\build-tools\35.0.0\zipalign.exe"
& cmd /c "`"$zipalign`" -f -p 4 `"$unsigned`" `"$aligned`"" 2>&1 | Select-Object -Last 2
if ($LASTEXITCODE -ne 0) { throw "zipalign failed" }

$apkName = ($Name -replace '[^A-Za-z0-9_.-]', '_') + '.apk'
$final = Join-Path $Out $apkName
$apksigner = "$sdk\build-tools\35.0.0\apksigner.bat"
& cmd /c "`"$apksigner`" sign --ks `"$ks`" --ks-pass pass:android --key-pass pass:android --out `"$final`" `"$aligned`"" 2>&1 | Select-Object -Last 4
if ($LASTEXITCODE -ne 0 -or -not (Test-Path $final)) { throw "apksigner failed" }
Write-Host ("  APK: {0} ({1} KB)" -f $final, [math]::Round((Get-Item $final).Length/1KB))
Write-Host ("  SHA-256: {0}" -f (Get-FileHash $final -Algorithm SHA256).Hash)
return $final
