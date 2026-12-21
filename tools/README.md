# Build helpers

Small local helpers used by the web and Android build wrappers.

- `wasm/env.ps1` sets Emscripten and raylib-web paths for `web/build_web.ps1`.
- `android/env.ps1` and `android/build_apk.ps1` drive the Gradle-free NDK APK builder used by `android/build_apk.ps1`.

These were copied from the author's Windows build kit. The toolchain locations
(`C:\Dev\...`) are defaults for that machine: edit `env.ps1` (and `build_apk.ps1`)
if your SDK/Emscripten/raylib paths differ. No toolchain binaries are included.
