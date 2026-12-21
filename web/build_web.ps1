# =====================================================================
#  build_web.ps1 - MATTER -> WebAssembly (Emscripten + raylib web)
# ---------------------------------------------------------------------
#  Reproducible browser build.  Output:
#      MATTER\web\dist\index.html  index.js  index.wasm
#
#  The web build deliberately does NOT define MAT_ENABLE_THREADS: there is
#  no pthread/SharedArrayBuffer support in this toolchain, so the serial
#  pair pass is the only path.  Ledger of what is different on web:
#    * hardware detection is stubbed (4 cores / 2 GB) and the boot
#      calibration loop is skipped -> fixed recommendation 8 000
#    * MAX PARTICLES opens at 8 000, SIM ACCURACY at FAST, world MEDIUM
#    * matter.cfg is a relative MEMFS file ("/matter.cfg"), mirrored to
#      localStorage by web/shell.html
#    * the OFL ui font is embedded at /assets/ui.ttf
#    * boot is progressive: main() returns after allocating/spawning, then
#      the loading frames pump the 26-step world settle and the soundtrack
#      bake in ~30 ms slices (sim_music.c sm_bake_step, matter.c
#      matter_web_world_step).  No multi-second frozen first frame.
#    * SetAudioStreamBufferSizeDefault(8192) is set before the device opens.
#    * QUALITY setting (web only): AUTO / HIGH / MEDIUM / LOW / MINIMUM in
#      SETTINGS, persisted in matter.cfg + the localStorage mirror, default
#      AUTO.  AUTO targets 30 fps and only steps down past 45 ms for 3 s,
#      with a MEDIUM floor; the world is rendered into a reduced offscreen
#      target and the panels/HUD are drawn at canvas native resolution, so
#      low quality can never blur the UI (docs/verify_web/QUALITY.md).
#      Levers per level: bloom, ink trails/quad batch, cap ceiling, then
#      render scale (never below 0.80).  HUD shows AUTO <level> / QUALITY
#      <level>.  ?q=0..3 pins a level, ?quality=0..4 selects the setting,
#      ?qstart=0..3 starts AUTO on a rung (all harness hooks).
#  See docs/verify_web/REPORT.md, PERF_WEAK.md and QUALITY.md.
#
#  Usage:  powershell -ExecutionPolicy Bypass -File web\build_web.ps1
# =====================================================================
$ErrorActionPreference = 'Stop'
$Root = Split-Path -Parent $PSScriptRoot          # ...\MATTER
$Src  = Join-Path $Root 'src'
$Dist = Join-Path $PSScriptRoot 'dist'
$Shell = Join-Path $PSScriptRoot 'shell.html'
$Font = Join-Path $PSScriptRoot 'assets\ui.ttf'

# Emscripten 6.0.13 + raylib 6.2 web static lib (sets EMCC/raylib paths)
. (Join-Path $Root "tools\wasm\env.ps1")

if (-not (Test-Path $Font)) { throw "missing font asset: $Font" }
if (-not (Test-Path $env:RAYLIB_WEB_LIB)) { throw "missing raylib web lib: $($env:RAYLIB_WEB_LIB)" }

New-Item -ItemType Directory -Force -Path $Dist | Out-Null
foreach ($f in @('index.html', 'index.js', 'index.wasm', 'index.data')) {
    $p = Join-Path $Dist $f
    if (Test-Path $p) { Remove-Item $p -Force }
}

$sources = @(
    (Join-Path $Src 'main.c'),
    (Join-Path $Src 'common.c'),
    (Join-Path $Src 'matter.c'),
    (Join-Path $Src 'menu.c'),
    (Join-Path $Src 'sim_music.c')
)

$emccArgs = @(
    $sources
    $env:RAYLIB_WEB_LIB
    '-o', (Join-Path $Dist 'index.html')
    '-std=c11', '-O2', '-DPLATFORM_WEB'
    '-Wall', '-Wextra', '-Wno-unused-parameter'
    '-I', $Src
    '-I', $env:RAYLIB_WEB_SRC
    # raylib web: GLFW3 port, MEMFS + growth.
    # NOTE: no -sASYNCIFY.  src/main.c hands app_frame to
    # emscripten_set_main_loop on web (the native build keeps the while
    # loop), so there is no emscripten_sleep in the frame path.  That is
    # faster, and it removes the ASYNCIFY/virtual-time capture deadlock
    # documented in docs/verify_web/REPORT.md (section 6).  The screenshots
    # themselves are taken with web/shoot_web.mjs (real-time DevTools
    # capture) because Edge's --virtual-time-budget stalls on a page that
    # renders continuously under SwiftShader.
    '-s', 'USE_GLFW=3'
    '-s', 'FORCE_FILESYSTEM=1'
    '-s', 'ALLOW_MEMORY_GROWTH=1'
    '-s', 'EXPORTED_RUNTIME_METHODS=FS'
    '-s', 'ENVIRONMENT=web'
    # the ui font is baked into the wasm, so dist stays 3 files
    '--embed-file', "$Font@/assets/ui.ttf"
    '--shell-file', $Shell
)

Write-Host 'MATTER web build'
Write-Host ("  emcc   " + (Get-Command emcc).Source)
Write-Host ("  raylib " + $env:RAYLIB_WEB_LIB)
Write-Host ''

$sw = [System.Diagnostics.Stopwatch]::StartNew()
# Direct invocation (not Start-Process -RedirectStandardOutput): a redirected
# child deadlocks when the caller has no console (reproduced with the DSH
# background runner: emcc.exe sat at 0 % CPU and the build never returned).
# This way emcc's diagnostics go straight to the build log, which is what the
# warning-free check reads.
$emccExe = (Get-Command emcc).Source
& $emccExe @emccArgs
$code = $LASTEXITCODE
$sw.Stop()

if ($code -ne 0) { throw "emcc failed (exit $code)" }
if (-not (Test-Path (Join-Path $Dist 'index.wasm'))) { throw 'emcc reported success but index.wasm is missing' }

Write-Host ''
Write-Host ("  built in {0:N1} s" -f $sw.Elapsed.TotalSeconds)
Get-ChildItem $Dist | Where-Object { -not $_.PSIsContainer } |
    Sort-Object Name |
    ForEach-Object { Write-Host ("  {0,-12} {1,10:N0} bytes" -f $_.Name, $_.Length) }
$total = (Get-ChildItem $Dist | Where-Object { -not $_.PSIsContainer } | Measure-Object Length -Sum).Sum
Write-Host ("  {0,-12} {1,10:N0} bytes" -f 'total', $total)
Write-Host ''
Write-Host '  serve:  python -m http.server 8242 --bind 127.0.0.1  (from web\dist)'
Write-Host '  open:   http://127.0.0.1:8242/index.html'
