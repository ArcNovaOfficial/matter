# Building and testing MATTER

These are the same build and test entry points used for the shipped **2.13.0** build on Windows 11 (x64). The build scripts keep the original workstation's absolute toolchain paths; edit those for your machine. No compiler, SDK or prebuilt libraries are included.

## Windows (native)

Requirements: a C11 compiler (the release uses **w64devkit GCC**) and **raylib 6.2** for Windows (`include/` + `lib/`).

```powershell
build.bat
```

Or directly:

```powershell
gcc src\main.c src\common.c src\matter.c src\menu.c src\sim_music.c -o build\Matter.exe `
  -std=c11 -O2 -Wall -Wextra -Wno-unused-parameter -DMAT_ENABLE_THREADS=1 `
  -I C:\Dev\lib\raylib\include -L C:\Dev\lib\raylib\lib `
  -lraylib -lopengl32 -lgdi32 -lwinmm -lole32 -static -mwindows
```

`build.bat` expects `C:\Dev\tools\w64devkit\bin\gcc.exe` and `C:\Dev\lib\raylib`; edit `GCC` / `RAYLIB` at the top if your tools live elsewhere. Output: `build\Matter.exe`.

The simulation and art are generated in code; `matter.cfg` is written next to the executable. On Windows, saves live in the working directory (`verify\matter_world.prim` by default).

## WebAssembly (browser)

Requirements: Emscripten 6.0.13, raylib 6.2 built for the web (GLES2), and the UI font in `web\assets\ui.ttf`. Edit the tool paths in `tools\wasm\env.ps1` if needed.

```powershell
powershell -ExecutionPolicy Bypass -File web\build_web.ps1
```

Output: `web\dist\index.html`, `index.js`, `index.wasm`, `index.data`. The build script is the release wrapper with its env lookup pointed at `tools\wasm\env.ps1` in this repository.

## Android

Requirements: Android SDK build-tools 35.0.0, NDK 28.2.13676358, a JDK, and raylib 6.2 static libraries for `x86_64` and `arm64-v8a`. The paths are in `tools\android\env.ps1` and `tools\android\build_apk.ps1` (the original `C:\Dev\tools\android` layout).

```powershell
powershell -ExecutionPolicy Bypass -File android\build_apk.ps1
```

Output: `android\dist\Matter.apk`, debug-signed, no Gradle. It uses the same five shared source files plus the Android assets under `android\assets\fonts\`.

## Tests

Run from the repository root. Reports are written under `verify\`.

| Command | What it covers |
|---|---|
| `build\Matter.exe --selftest` | Headless checks: simulation/physics, accuracy, caps, save/config, layout, achievements, music, etc (266 checks at release). |
| `build\Matter.exe --tooltest` | Tool and brush behaviour (76 checks). |
| `build\Matter.exe --numtest` | Numeric field editing and clamping (19 checks). |
| `build\Matter.exe --layouttest` | Panel layout/drag/scale/snap proof (64 checks). |
| `build\Matter.exe --uibench 200` | UI layout matrix: pristine 60 cases, saved-placed 110 cases, painted audit 16 cases. |
| `build\Matter.exe --shots` | Hidden-window screenshot tour (30 PNGs into `shots\`). |
| `tests\build_turn55.bat` then `tests\turn55_audit.exe` | 135-check emit/preset/key/guide audit. |
| `tests\build_turn56.bat` then `tests\turn56_audit.exe` | 6 checks + 4800 layout geometry cases for the cursor/display release. |
| `tests\build_probe.bat` | Builds the `final_probe.c` engine/audit probe. |

The self-tests use hidden windows or headless state and never edit the real `matter.cfg`. Build the test executables with the batch files; they use the same GCC/raylib paths as the release scripts. The `*.exe` files are not checked in.

## Source notes

- `src\matter.c` is the particle model and lab UI; `main.c` is the main loop, window/fullscreen handling, native software cursor and screenshot tour; `menu.c` holds settings/guide/music/credits; `common.c/.h` hold drawing/UI helpers; `sim_music.c/.h` the synth.
- `tools\` contains the shared helper scripts copied from the original build kit. Edit their absolute toolchain paths for your machine.
- `docs\DEVELOPMENT_NOTES.md` and `docs\PROJECT_REPORT.md` are historical working notes; `README.md` is the maintained overview.
