# =====================================================================
#  env.ps1 - Emscripten environment for the WASM builds
#  Dot-source it in a build script:   . "$PSScriptRoot\env.ps1"
# =====================================================================
$emsdk = "C:\Dev\tools\emsdk"
if (-not (Test-Path "$emsdk\upstream\emscripten\emcc.exe")) {
    throw "emsdk not found at $emsdk"
}
$env:EMSDK        = $emsdk
$env:EMSDK_PYTHON = "$emsdk\python\3.13.3_64bit\python.exe"
$env:EM_CONFIG    = "$emsdk\.emscripten"
$env:PATH         = "$emsdk\upstream\emscripten;$emsdk\upstream\bin;$env:PATH"

# raylib 6.2 built for the web (PLATFORM_WEB, GLES2)
$env:RAYLIB_WEB_SRC = "C:\Dev\tools\raylib-src\raylib-6.2\src"
$env:RAYLIB_WEB_LIB = "C:\Dev\tools\raylib-src\web-build\libraylib.web.a"

# helper: find the bundled python (used by the test scripts)
# Optional: set DSH_PY yourself if your local QA tools need a Python path.

# NOTE: the tool paths above were the author's Windows setup. Edit them for your machine.
