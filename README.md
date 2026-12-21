# MATTER

**A particle-physics laboratory in a single window.** Pour, charge, bond, freeze and heat up to 64,000 particles and watch the matter organise itself.

[Play on itch.io](https://arcnovaofficial.itch.io/matter) · [Changelog](CHANGELOG.md) · [Building & testing](BUILDING.md) · [License](LICENSE.md)

![MATTER lab](screenshots/02_lab.png)

MATTER is a standalone real-time physics sandbox written in **C11 with raylib 6.2**. Mass, charge, spring bonds, cohesion, pressure, temperature, restitution and friction all act together on a live particle field; paint different kinds of matter in, switch worlds, then turn the knobs while it runs. It ships for **Windows, browser and Android** from the same source, with every visual and sound generated at runtime.

**Current source version: 2.13.0**

## What is in the lab

- **Up to 64,000 live particles** — 12 physics sliders (mass scale, charge, bond stiffness, pressure, cohesion, restitution, friction, temperature, emit speed, glow, time scale and brush size), plus gravity, bonds, freeze, wrap and bounce toggles.
- **Four starting worlds** — **CLOT**, **RAIN**, **RING**, **EMPTY** — in three sizes (**SMALL, MEDIUM, LARGE**). Set **MAX PARTICLES** directly (3k–64k) and choose exact or fast simulation accuracy.
- **Four particle styles** — DOTS, SQUARES, RINGS, SOFT — five UI themes and six procedural music tracks.
- **Hands-on tools** — POUR, WALL and ERASE with three erase targets; brush charge MIX / (+) / (−); four emit patterns: CLOUD, RADIAL, VORTEX and DRAG; single-step, pause and a performance overlay.
- **A field guide built from the source** — every slider's range, value and description comes from the same `PARAMS` table that draws the PHYSICS panel. F1 adds the keyboard/control card.
- **Desktop quality of life** — MATTER's own atom-accented cursor in F11 fullscreen, draggable/resizable panels with snapping and saved layouts, and UI layouts audited from 800×480 through 3840×2160.

## A look at the lab

| | |
|---|---|
| ![MATTER title](screenshots/01_title.png) | ![Settings](screenshots/03_settings.png) |
| ![Field guide](screenshots/04_field_guide.png) | ![Music](screenshots/05_music.png) |
| ![Credits](screenshots/06_credits.png) | More screenshots in [`screenshots/`](screenshots) |

## Controls (desktop)

| Input | Action |
|---|---|
| Left drag | Use the active brush: POUR, WALL or ERASE |
| `CTRL`+left drag / `SHIFT`+left drag | Paint wall and erase what it touches / erase using the current ERASE TARGET |
| Right click, `X` | Blast at the pointer |
| `V` | Emit a burst at the pointer |
| `E` | Erase at the pointer (uses ERASE TARGET) |
| `P` / `J` | Cycle brush charge (MIX, +, −) / emit pattern (CLOUD, RADIAL, VORTEX, DRAG) |
| Wheel / `+` `-`; right/middle drag; `O` | Zoom around the pointer; pan; refit and recentre |
| `G` `L` `F` `B` `W` | Gravity, bonds, freeze, bounce, wrap |
| `SPACE` / `.` / `TAB` | Pause / single-step while paused / performance overlay |
| `F2` `F3` `F4` | Toggle DATA / PHYSICS / WORLD panels |
| `1`–`4`, `F6` | Particle style; pixel size |
| `F7`, `F8`, `R`, `N`, `C` | Starting world; world size; reset same seed; new seed; clear trails |
| `F1` or `H`, `T`, `F11` | Help card; cycle palette; fullscreen |
| `F5` / `F9`, `F12` | Save / load world; screenshot |

Panels can be dragged by their title bar and resized from the bottom-right grip; drag or wheel a slider, or focus it with the keyboard. The in-game FIELD GUIDE covers every control, and `docs/DEVELOPMENT_NOTES.md` has the full tables.

## Repository layout

| Path | Contents |
|---|---|
| `src/` | `main.c`, `matter.c/.h` (simulation), `menu.c/.h`, `common.c/.h`, `sim_music.c/.h` |
| `tests/` | `final_probe.c`, `turn55_audit.c`, `turn56_audit.c` and their batch builders |
| `web/` | Browser shell, `build_web.ps1`, UI font and licence |
| `android/` | Manifest, resources, fonts and `build_apk.ps1` |
| `tools/` | Shared build helpers (tools/README.md) |
| `screenshots/` | Six 1600×900 captures from the current release |
| `docs/` | Historical developer notes and the original engineering report |
| `build.bat` | Windows build entry point |

## Build and test

See [BUILDING.md](BUILDING.md). In short: `build.bat` builds the Windows executable with GCC and raylib 6.2; `web\build_web.ps1` builds the browser version with Emscripten; `android\build_apk.ps1` builds the APK with the NDK helper. The repo also ships the self-tests (`--selftest`, `--tooltest`, `--numtest`, `--layouttest`, `--uibench`) and the source-level audit probes in `tests/`.

## Credits

- **ArcNovaOfficial** — concept, direction, playtesting and design.
- **DeepSeek V4.1 Flash 1017** (17 Oct – 14 Dec 2026) and **DeepSeek V4.1 Flash 1214** (14 Dec 2026 – present) — co-designers and programmers.
- Built with [raylib](https://www.raylib.com/).
- Fonts: Anonymous Pro (UI) and DejaVu Sans Bold (body) — licences in [`web/assets/LICENSE-ui-font.txt`](web/assets/LICENSE-ui-font.txt) and [`android/assets/fonts/LICENSE-body-font.txt`](android/assets/fonts/LICENSE-body-font.txt).

Source is licensed under the [MIT License](LICENSE.md); third-party notices and asset terms are in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md). The compiled game is available on [itch.io](https://arcnovaofficial.itch.io/matter).
