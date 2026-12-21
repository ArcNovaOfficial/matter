<!-- Historical developer notes from the private working tree. Some paths refer to
     internal QA folders (verify_turn*, docs/verify*) that are not included in this
     source release. See the top-level README.md and BUILDING.md for the public overview. -->

# MATTER

> **Shipping build:** `dist\Matter_v2.1_itch.zip` is the itch.io-ready package
> (exe + player README + licence + screenshots). See `dist\HOW_TO_PUBLISH.md`.

**A standalone particle-physics laboratory — split out of PRIMORDIA and rebuilt.**

MATTER used to be one of two engines inside *PRIMORDIA*, sharing `src/common.c/.h`
with the LIFE automata engine. This repository is the standalone program the owner
asked for: LIFE is gone, MATTER is the only mode, and the whole particle force model
was rewritten from scratch (mass, real collisions, charge, spring bonds, cohesion,
pressure, restitution/friction and a proper temperature thermostat).

Version 2.1 adds the owner's window ergonomics: the DATA / PHYSICS / WORLD panels are
now draggable by the title bar, resizable with a corner grip (0.85–1.50× content
scale), snapping to the canvas, HUD bars and each other, and their position, scale and
collapse state persist in `matter.cfg`.  It also adds the **MUSIC** jukebox (every
generated track, a now-playing panel and the auto-cycle chips), **exclusive pointer
ownership** (one press moves exactly one panel, even when two title bars overlap),
**bar-aware press routing** (bar controls win their click, the rest of a bar lets the
panel underneath be dragged out, and a panel whose title is hidden can be dragged by
its body) and a **softened high end** on the generated tracks.  `docs\PROJECT_REPORT.md`
explains the whole project; `docs\verify_layout\REPORT.md`,
`docs\verify_music\SOFTENING.md` and `docs\verify_drag\REPORT.md` are the evidence.

**Turn-50 UI revamp (v2.10):** the whole interface — title, SETTINGS, MUSIC, FIELD
GUIDE, CREDITS, PAUSE, F1 help, the top bar, the bottom tool bars and the DATA /
PHYSICS / WORLD panels — now uses one type scale (`UI_T_*` in `src\common.h`: 15 px
body / values, 17.5 px settings rows, 20–26 px headings, 34 px headlines, nothing
essential below 12.5 px design size), a brighter `dim` palette for secondary text
(~9.9:1 on the ABYSS panel), 36 px slider rows with tinted values, grouped cards and
more padding. Colour is never the only status cue, and the accent palette pairs
blue / violet against warm hues instead of red against green (phase, tool and
parameter colours included). The base UI scale has a **0.90 readability floor**
shared by the native window (`ui_set_view`) and the web canvas (`ui_fit_scale` /
`ui_set_web_ui_scale`), so a 1024×576 or 1280×720 window no longer draws 7–9 px text:
the lab's auto layout falls back to a centred DATA | PHYSICS | WORLD row and only
fits panels down when the arrangement still cannot fit. `F11` and SETTINGS >
FULLSCREEN toggle **borderless-windowed fullscreen** (`ToggleBorderlessWindowed`,
not the topmost flip-mode `ToggleFullscreen`), so the window is a normal composited
window (since turn-56 the pointer itself is the game's own software cursor - see the
turn-56 paragraph below); the web build keeps raylib's browser
fullscreen. CREDITS lists the two dated DeepSeek V4.1 Flash builds that worked on
MATTER, with the dates each was in use: **DeepSeek V4.1 Flash 1017**
(17 Oct – 14 Dec 2026) and **DeepSeek V4.1 Flash 1214** (14 Dec 2026 – present),
as co-designers and programmers next to ArcNovaOfficial.
Evidence and the before/after screenshot set:
`docs\verify_turn50\REPORT.md`.

**Turn-51 visual polish (v2.12):** a calm polish pass on the turn-50 readability
foundation — the type scale, 15 px body text, 12.5 px floor and layout are unchanged.
The title screen gains a depth gradient, an accent bloom behind a gradient-lit
`MATTER` wordmark, a glowing three-orbit mark, a ruler-ticked rule and a large
low-alpha orbital "matter field" reticle on the right (`FIG. 01 — LIVE MATTER FIELD`);
the scrim releases sooner so the attract world keeps more of its theme colour.
Every panel header now has a vector glyph (DATA bars, PHYSICS sliders, WORLD lattice),
a lit gradient strip and round drag dots; buttons are lit glass keycaps with hover
outlines, slider knobs carry a soft halo and accent ring on the active row, and the
SETTINGS toggles became real pill switches. The DATA speed trace is a layered glowing
ribbon (halo strip, two-layer area fill, hot core, haloed live tip) on a 4×4 grid with
HUD corner ticks; the top and bottom bars get a lit gradient wash, a leading accent
rail and a graded accent edge; the RATE cell sits in its own card; the toast is a
shadowed pill with a diamond glyph and accent bar; the F1 card gained a header wash,
gradient strip and diamond section bullets. All **five themes** were captured on
title / lab / settings / guide and all **four particle styles** (DOTS, SQUARES,
RINGS, SOFT) on the lab; WCAG contrast was re-measured for every palette (text
≥ 16.5:1, dim ≥ 9.9:1, accent ≥ 6.2:1 on the panel, dark-on-accent labels ≥ 6.3:1,
tinted panel-header titles ≥ 4.9:1). Evidence and contact sheets:
`docs\verify_turn51\REPORT.md`.

**Turn-52 UI-scale overlap fix (v2.12.1):** owner testing of 2.12 at larger UI SCALE
values exposed overlapping chrome, most visibly on the web canvas. The bottom tool
bar now reflows into two rows (switches + EMIT/CHARGE/RESET on the first; POUR /
WALL / ERASE + BRUSH + RATE on the second, with the ERASE TARGET row below when
ERASE is lit) and scales down uniformly only when even two rows are wider than the
canvas; the top-bar status lines are collision-guarded and fall back to a compact
world/cap line or are dropped; the F1 controls card now wraps its rows and fits its
scale to the window; guide headings shrink to their column and the guide footer
fits its two labels. The auto layout tries a wide two-column PHYSICS panel
(MASS…RESTITUTION | FRICTION…BRUSH SIZE) and keeps it when it gives a larger
effective scale, so a 1024×576 canvas at 145 % shows the panels at ~0.93 scale
(was 0.61 — higher UI SCALE used to shrink panel text). The native window now uses
the same base-scale rule as the web canvas. CREDITS now lists only the two dated
  DeepSeek V4.1 Flash builds (1017 and 1214), with the desktop row pitch widened to
  46 px (Android 72 dp). Evidence: `docs\verify_turn52\REPORT.md`.

**Turn-53 saved/placed layout scaling fix (silent update):** the remaining larger-window /
raised-UI-SCALE problem was in the user-arranged panel path, not the pristine auto layout. Saved
panel positions are absolute canvas pixels; the placed branch kept them fixed while panel sizes
grew with the window (`h/900`) and UI SCALE, so the owner's real `panel_data` / `panel_phys` /
`panel_world` records overlapped at 1920x1200 and 2560x1440 (DATA over WORLD) and, at 145 %, put
PHYSICS at y=0 behind the top bar and under the bottom bar. Placed panels now store a responsive
`home` position (`home_x/home_y`); `layout_ui()` keeps the saved layout unchanged when valid,
slides it the minimum distance when only slightly too large, and otherwise reflows through the
auto stack / under / row arrangements with per-panel layout-only fit and wide two-column PHYSICS
enabled for placed layouts too. RESET LAYOUT still restores the pristine auto layout, dragging
still works, and saved homes are never rewritten by adaptation. `--uibench` now also runs the
real saved config geometry over 22 sizes x 5 UI scales (110 cases) plus a painted-pixel audit of
real panels drawn alone and together (pixel-identical, inside own box, no stray paint). Evidence:
`docs\verify_turn53\REPORT.md`.

**Turn-55 guide / preset / shortcut audit (silent update):** a fresh audit of the FIELD GUIDE,
the F1 controls card, every preset and every documented shortcut. One real behaviour bug was found
and fixed: **RADIAL and VORTEX pours drew a second independent random vector for their direction**,
so both were statistically identical to CLOUD (and to each other) — no outward pour and no swirl.
`spawn_at()` now draws the spawn offset first and heads RADIAL along it and VORTEX a quarter-turn
around it (measured mean radial velocity 26.0 for RADIAL, 0.0 for VORTEX; tangential 0.0 / 26.4;
CLOUD stays mean 0). Stale text was corrected: the F1 card called `[ ]` the simulation rate (it is
brush size; rate is 9 / 0) and quoted pre-neighbour-fix step timings; the guide/README brush
paragraphs claimed pour widens with the brush and that brush 1 is one grid cell (it is 1 + brush²/8
particles in a fixed ±2.4 u box; wall/erase reach 2×brush, blast radius 60 + 2×brush); the guide
said the boot calibration is 200 steps (it is 260: 170 warm-up + three 30-step blocks); README and
PROJECT_REPORT still said the pair pass visits a 3×3 neighbourhood (it is ±2 cells = 5×5). New
white-box regression probe `tests\turn55_audit.c` (135 checks, all pass) drives the real key/mouse
handlers for all 4 presets × 3 sizes, 5 themes, 4 styles, 4 emit patterns, 3 tools and 3 erase
targets, the bottom/top bar and panel hit-boxes, the settings/guide layout and the music keys.
Evidence: `docs\verify_turn55\REPORT.md`.

**Turn-56 software cursor + desktop resolution audit (v2.13.0):** the pointer was
still reported missing in F11 fullscreen after the borderless-windowed switch, so
MATTER now draws its own cursor: a white arrow with a dark ink keyline and a small
cyan atom accent (orbit ring + nucleus + two electrons), scaled 0.90x..1.60x with
the UI scale (22 px tall at 1600x900, 29 px at 1920x1200 100 %, capped at 1.60x),
hotspot exactly at `GetMousePosition()`.  It is drawn as the LAST element of the UI
render target every native desktop frame, in screen space, above menus, scrims,
panels, F1 help, toasts and the TAB overlay - so no window mode or scrim can hide
it, and it appears in F12 screenshots.  The OS arrow is hidden with `HideCursor()`
(not `DisableCursor`, no mouse lock; coordinates and hit boxes are untouched),
shown again on focus loss and at exit, and re-asserted after F11 / SETTINGS >
FULLSCREEN switches.  Web and Android are unchanged.  A 20-resolution x 5-UI-scale
desktop audit (800x480 .. 3840x2160, 3440x1440 ultrawide, 900x1200 portrait; title,
settings + numeric editor, music, guide top/end, credits, pause, lab auto + the
owner's saved placed layout, F1 help) found and fixed narrow-portrait @ raised UI
SCALE breakage: at 900x1200 115-145 % settings labels collided with their values
and the footnote left the panel (the settings page now width-fits; label/value
rows and prose shrink-to-fit), MUSIC's transport row ran off the panel (music page
now width-fits), CREDITS' CRAFT list ran into BACK (credits now measures its
wrapped content and fits its scale like the F1 card), the FIELD GUIDE was 33 %
larger than the rest of the UI on portrait and its intro / PARAMS rows overflowed
(`guide_s()` now uses the same width-guarded base scale; the intro wraps), the
title focus description touched the footer rule on short windows (title cap now
includes the footer strip), and the title reticle caption ran off the right edge
at 900x1200 @ 145 % (the motif is skipped unless ring + caption fit).  Evidence:
`docs\verify_turn56\REPORT.md` (+ 308 rendered PNGs in `docs\verify_turn56\sb\reshots`).

```
build\Matter.exe            standalone program
dist\                       itch.io package (Matter_v2.1_itch.zip), player README/LICENSE,
                            five 1600x900 store screenshots, package.ps1 / verify_package.ps1
                            and PROOF.txt
src\main.c                  shell: ui layout, mode plumbing, tour/probe/bench/perf/selftest/layouttest,
                            frame scheduler (render once, budgeted catch-up)
src\common.c/.h             rng, camera, palettes, fonts, movable/resizable snapping ui panels,
                            trace, offscreen capture, 2-level bloom, high-resolution timer
src\matter.c/.h             the engine: physics, rendering, panels, interaction,
                            phase profiler, settings (cap / accuracy) and the
                            block-parallel FAST pair pass
src\menu.c/.h               title, pause, settings, guide, credits + matter.cfg
shots\                      screenshot tour produced by --shots
docs\PROJECT_REPORT.md      readable engineering report: code size, physics, rendering,
                            interface, measured numbers, file/line references
docs\verify_layout\         this pass: headless layout test, interactive drag/resize/snap/
                            persistence captures and REPORT.md
docs\verify\                 headless reports, interactive PostMessage evidence, drive scripts
docs\verify_menu\            menu/settings drive scripts, screenshots and report
docs\verify_perf\            before/after benchmarks, determinism hashes, auto-cycle proof
docs\verify_settings\        previous pass: frame-time probes, hardware calibration log,
                            FAST drift table, screenshots and REPORT.md
docs\verify_settings2\       editable 64k cap, numeric-field proof,
                            20k/40k benchmarks, interactive captures and REPORT.md
docs\verify_music\           MUSIC jukebox captures, double-drag proof (real window +
                            cfg positions), before/after spectral analysis and SOFTENING.md
docs\verify_drag\            under-bar recovery: real-window captures, cfg positions,
                            driver log, headless reports and REPORT.md
verify_perf\                 compatibility junction -> docs\verify_perf (expected evidence path)
saves\                       runtime save slots (matter_world.prim etc.)
web\                         WebAssembly build: build_web.ps1, shell.html, shoot_web.mjs,
                             assets\ui.ttf (OFL) and dist\index.html + index.js + index.wasm
docs\verify_web\             web port evidence: 1280x720 headless shots, native regression
                             logs and REPORT.md
```

---

## Build

Requirements: the same toolchain PRIMORDIA uses — `C:\Dev\tools\w64devkit`
(gcc) and `C:\Dev\lib\raylib` (raylib 6.2 MinGW static build).

```
build.bat
```

build.bat compiles

```
gcc src\main.c src\common.c src\matter.c src\menu.c src\sim_music.c -o build\Matter.exe ^
    -std=c11 -O2 -Wall -Wextra -Wno-unused-parameter -DMAT_ENABLE_THREADS=1 ^
    -I C:\Dev\lib\raylib\include -L C:\Dev\lib\raylib\lib ^
    -lraylib -lopengl32 -lgdi32 -lwinmm -lole32 -static -mwindows
```

The build is warning-free (`-Wall -Wextra`). The default simulation is the
**single-threaded, bit-exact serial pass** (SIM ACCURACY = EXACT). The build
compiles the worker pool with `-DMAT_ENABLE_THREADS=1`; the menu's FAST mode
uses it at runtime (up to 8 threads). `build\Matter.exe` owns its own
`shots\`, `README.md` and a headless `--selftest`.

## Web build (WebAssembly)

The same sources build for the browser with Emscripten + the raylib 6.2 web
library; the kit lives in `..\Tools\wasm\` and `web\build_web.ps1` dot-sources
its `env.ps1`:

```
powershell -ExecutionPolicy Bypass -File web\build_web.ps1
python -m http.server 8242 --bind 127.0.0.1      (from web\dist)
http://127.0.0.1:8242/index.html
```

`web\dist\` is three files — `index.html` (the kit shell, titled MATTER),
`index.js`, `index.wasm` — 880 KB in total (0.86 MiB); the UI font is embedded
in the wasm. The port is deliberately different from the Windows build in six
places, all guarded by `__EMSCRIPTEN__` in `src\`:

* **no threads**: `MAT_ENABLE_THREADS` is not defined, the worker pool and
  every Win32 call are compiled out, and the serial pair pass is the only
  path. SIM ACCURACY keeps its switch, but on web FAST and EXACT run the same
  serial physics (FAST only selects the >16 k batched LOD renderer);
* **hardware detection is stubbed** (4 logical cores, 2 GB) and the boot
  calibration loop is skipped — a blocking 260-step timing block would freeze
  the page and would measure the browser, not the machine. The recommendation
  is the fixed, measured web value (8 000);
* **web defaults**: MAX PARTICLES 8 000, SIM ACCURACY FAST, world MEDIUM
  (native stays 20 000 / EXACT / MEDIUM). Both remain editable in SETTINGS;
* **config**: `matter.cfg` is a plain relative file in the Emscripten MEMFS
  and the shell mirrors it to `localStorage`, so settings and panel layout
  survive a reload. Save/world files (`verify\matter_world.prim`, F12 shots)
  live in MEMFS for the session only — there is no download path;
* **frame loop**: on web `main()` hands `app_frame()` to
  `emscripten_set_main_loop` (raylib's canonical browser pattern) instead of
  the blocking `while` loop, so the build needs no `-sASYNCIFY`. Native keeps
  the while loop unchanged;
* **QUALITY setting**: SETTINGS gains a QUALITY row (AUTO / HIGH / MEDIUM /
  LOW / MINIMUM, default AUTO, persisted as `quality=0..4`). AUTO targets
  30 fps and only steps down past 45 ms for 3 s, with a MEDIUM floor; picking
  a fixed level turns AUTO off until AUTO is selected again. The world is
  rendered into an offscreen target at 100/92/85/80 % and upscaled, while the
  panels, HUD and menus are always drawn at canvas native resolution, so low
  quality can never blur the UI. The web UI scale uses the same readability floor
  as the native window: `clamp(h / 900, 0.90, 1.60)` times UI SCALE (capped by
  width on a very narrow canvas), so a small browser window no longer falls to
  0.72 and 7–9 px text — the lab reflows instead (centred DATA | PHYSICS | WORLD
  row when the right stack does not fit). See `docs\verify_turn50\REPORT.md`.

`docs\verify_web\QUALITY.md` is the design / thresholds / level-table /
evidence document for the QUALITY pass; `PERF_WEAK.md` covers the earlier
weak-device performance pass and `REPORT.md` the original port (build sizes,
guards/stubs map, measured browser numbers, screenshot evidence, limits).

## Run modes

| command | what it does |
|---|---|
| `build\Matter.exe` | title screen -> interactive program (1600×900 window, resizable, vsync) |
| `build\Matter.exe --selftest` | **headless** physics/camera/UI/cap/layout assertions, now including 40 000 particles + bonds, the panel layout suite, exclusive pointer ownership with bar-aware press routing / hidden-title body drag, and the generated music/jukebox checks, prints `result: PASS`, exit 0 |
| `build\Matter.exe --layouttest` | **headless** panel-layout proof: drag to every canvas edge, resize the content rect, snap to another panel's edge/midline and the HUD bar, persistence round-trip and RESET LAYOUT, plus the pointer-ownership suite: overlap, bar control vs. pass-through, under-bar drag recovery and hidden-title body drag -> `verify\layouttest_report.txt`, exit 0 |
| `build\Matter.exe --numtest` | headless numeric-field proof: types `45000`, rejects letters, clamps `999999`, restores on ESC, checks the world capacities -> `verify\numtest_report.txt`, exit 0 |
| `build\Matter.exe --musictest [calm]` | headless music render/listing: prints every track's name, BPM, mood and rendered loop length (and dumps WAVs when `SM_DUMP` is set); `calm` selects the PRIMORDIA-style table for comparison |
| `build\Matter.exe --shots` | hidden-window screenshot tour -> `shots\*.png` (30 shots, menus, the MUSIC jukebox and the panel layout included), exit 0 |
| `build\Matter.exe --bench [n] [steps]` | headless step-throughput benchmark (default 20000 particles, 300 steps) -> `verify\bench_report.txt`, with the per-phase breakdown; `n` may be up to 64 000 (the bench raises its own cap unless `--cap` bounds it) |
| `build\Matter.exe --perf [steps]` | headless sweep at 3 000 / 12 000 / 20 000 / 40 000 particles + the bonded case -> `verify\perf_report.txt` and `verify_perf\perf_report.txt`; rows above the configured cap are reported as skipped |
| `build\Matter.exe --probe [frames] [--probe-n N] [--ratesweep]` | hidden-window frame probe: mean/**p95** frame, paused render-only split (draw / UI / present), in-process step, the 100/200/300/400 % rate sweep with **achieved** steps/frame and the max sustainable rate at 60 fps |
| `build\Matter.exe --uibench [reps]` | hidden-window **UI micro-benchmark** -> `verify\uibench_report.txt`: the legacy per-call panel measurement vs the cached layout, raw `MeasureTextEx` vs the `ui_w()` memo, and the legacy per-sample trace graph vs the batched triangle strips — one binary runs both variants back to back |
| `build\Matter.exe --hwinfo` | headless hardware detection + boot calibration: physical/logical cores, installed RAM, measured ms/step, compaction margin, hardware caps and the RECOMMENDED particle count (also writes `verify\hw_calibration.txt`) |
| `build\Matter.exe --accuracytest [steps]` | headless EXACT vs FAST comparison: trajectory hashes and the mean-speed / crystallinity / coordination / bond-count / bond-strain drift table (default 3000 steps, also writes `verify\accuracy_report.txt`) |
| `--seed N` | deterministic seed (default 1337) |
| `--size WxH` | initial window size |
| `--exact-size` | keep exactly `--size` even when it does not fit the monitor (verification) |
| `--cap N` | verification override: set MAX PARTICLES for this run (up to the new 64 000 hard ceiling; `--bench`/`--perf`/`--probe`/interactive) |
| `--fast` | verification override: start in FAST accuracy |
| `--rate N` | verification override: start at N % simulation rate |
| `--hidden` | start with the window hidden |
| `MATTER_THREADS=8` | environment override for the block-parallel pool (FAST also sets this internally) |
| `MATTER_EXACT_THREADS=8` | opt-in exact round-scheduled pass (bit-identical, but slower on dense worlds) |

Screenshots written while running (F12) land in `shots\matter_NNN.png`; F5/F9 save and
load `verify\matter_world.prim`.

---

## Controls

**Navigate**

| input | action |
|---|---|
| wheel / `+` / `-` | zoom around the pointer |
| right or middle drag | pan |
| `O` | refit + recentre the world |
| `F11` | fullscreen (refits) |
| `F1` / `H` | help overlay (also the HELP button) |

**Frame and panels**

| input | action |
|---|---|
| `F2` / `F3` / `F4` | toggle DATA / PHYSICS / WORLD panel |
| frame buttons `DATA PHYSICS WORLD` | the same toggles, clickable |
| drag a panel title bar | move that panel; snapping shows a guide line |
| drag a panel's bottom-right grip | scale its content and box (85–150 %) |
| `-` / `+` title glyph | collapse / expand that panel |
| `CTRL+TAB` | choose the keyboard layout target (DATA → PHYSICS → WORLD) |
| `CTRL+arrow` | move the target panel by 12 px, with snapping |
| `CTRL+SHIFT+LEFT/RIGHT` or `CTRL+PAGEUP/PAGEDOWN` | scale the target panel |
| `CTRL+ENTER` | collapse / expand the target panel |
| `T` / THEME button | cycle palette |
| `SPACE` | pause |
| `TAB` | performance overlay: frame/sim/draw/UI/present split, rate and accuracy |
| `.` | single step while paused |
| `ESC` | pause menu (RESUME / SETTINGS / MUSIC / GUIDE / RESTART / QUIT TO TITLE) |
| top bar `MENU` | the pause menu, clickable |

**Menus**

| input | action |
|---|---|
| `UP` / `DOWN` or mouse hover | move the focus |
| `ENTER` or click | activate the focused row (`MAX PARTICLES` opens its text field) |
| `LEFT` / `RIGHT` | adjust sliders and cycle rows in SETTINGS; on `MAX PARTICLES` step 1 000 (100 with `SHIFT`) |
| digits / `BACKSPACE` / `ENTER` / `ESC` | edit `MAX PARTICLES`: type a value, delete, commit, cancel |
| `ESC` | back out one level (pause -> play, page -> its parent) |
| wheel / drag | scroll the guide, drag a settings slider |

**Sculpt the world**

| input | action |
|---|---|
| left drag | use the lit brush: POUR / WALL / ERASE |
| `CTRL` + left drag | paint wall and erase whatever it touches |
| `SHIFT` + left drag | erase with the current ERASE TARGET |
| right click | blast at the pointer |
| `V` | emit a burst at the pointer (keyboard equivalent of a pour) |
| `X` | blast at the pointer |
| `E` | erase at the pointer (uses the ERASE TARGET) |
| `P` | brush charge: MIX -> (+) -> (-) |
| `J` | emit pattern: CLOUD -> RADIAL -> VORTEX -> DRAG |

**Erase target:** with the ERASE chip lit, the bottom bar's second line becomes
`ERASE TARGET  PARTICLES / WALLS / BOTH` (on Android the RATE cell becomes a
`TAP TO CHANGE` target button while ERASE is selected). `PARTICLES` is the
original erase; `WALLS` clears painted wall cells and frees anything the wall
enclosed while leaving matter untouched; `BOTH` clears matter and wall
together. A particle trapped inside a wall cell (only possible through a save
or a very fast tunnelling hit) is removed when that cell is opened, so nothing
is left stuck in a wall.

**Physics toggles:** `G` gravity, `L` bonds, `F` freeze, `B` bounce, `W` wrap.
The same five are clickable toggle buttons in the bottom bar.

**Parameters:** the PHYSICS panel has twelve sliders. Drag or wheel them with the
mouse, or use `UP`/`DOWN` to select a slider and `LEFT`/`RIGHT` to adjust it.
`[` / `]` change the brush size; `9` / `0` change the simulation rate (the RATE
slider in the bottom bar does too).

**World:** `1`–`4` particle style, `F6` pixel size, `F7` starting world,
`F8` world size, `R` reset with the same seed, `N` new seed, `C` clear trails,
`F12` screenshot, `F5`/`F9` save/load.

---

## Window UI

The old UI had free-floating drag-me windows with fixed rectangles. This build has
the layout the owner asked for, and the panels stay the owner's:

* **Toggle buttons live in the frame.** The top bar holds `DATA`, `PHYSICS`, `WORLD`
  buttons (lit while the panel is shown) plus `THEME`, `HELP` and `MENU`.
* **Panels are auto-sized to their contents.** DATA starts on the left; PHYSICS and
  WORLD stack on the right under the top bar. A panel's width/height is measured
  from its contents (label widths, slider rows, button rows, footer hints) — there
  are no fixed rectangles to maintain — and the measurement is memoised until the
  UI scale (or a slider value) changes. If the right column gets too tall, WORLD
  falls back beneath DATA in the left column. If neither two-column arrangement
  fits (a high UI SCALE on a smaller window), the three untouched panels switch to
  one centred row — DATA | PHYSICS | WORLD — and if even that row is taller or wider
  than the work area they are fitted down together by a layout-only factor
  (`UiPanel.fit`, never saved to matter.cfg, 1.00 = not fitted). So at 1280×720,
  1600×900 or 1920×1080 with UI SCALE 145 % the WORLD panel no longer lands on top
  of the PHYSICS sliders. Dragging any panel pins it (`placed`) and opts it out of
  this auto layout. That is the default layout, not a cage.
* **Movable:** drag a panel by its title bar. The dotted grip in the title bar is the
  affordance; the `-` / `+` glyph still collapses and expands.
* **Resizable:** drag the visible bottom-right corner grip. It scales the panel and
  its *content* (text, sliders, buttons) from **0.85× to 1.50×**; the width and
  height follow the same factor. `UI SCALE` in SETTINGS multiplies on top of the
  per-panel scale, so 110 % UI scale + 1.25× panel = 1.375× rendered content.
* **Snapping:** while dragging or resizing, a panel snaps (11 px magnet) to:
  the canvas edges, the top/bottom HUD bars, and every other visible panel's left,
  right, centre, top, middle and bottom lines. A thin accent guide line marks the
  active snap while the button is held.
* **Keyboard path:** `CTRL+TAB` picks the layout target (toast names it),
  `CTRL+arrows` move it, `CTRL+SHIFT+LEFT/RIGHT` (or `CTRL+PAGEUP/PAGEDOWN`) scale it,
  `CTRL+ENTER` collapses/expands it. Every move goes through the same snapping code.
* **Persistence:** each panel's position, scale and collapsed state is written to
  `matter.cfg` as `panel_data=x,y,scale,collapsed,placed` (same for `panel_phys`,
  `panel_world`) and restored at boot. `SETTINGS > RESET LAYOUT` restores the default
  columns; `RESET DEFAULTS` also resets the layout. The parser is backward
  compatible: an older matter.cfg without `panel_*` lines boots into the defaults.
* **Bottom bar keeps the essentials:** GRAVITY / BONDS / FREEZE / WRAP / BOUNCE
  buttons, EMIT pattern, CHARGE mix, RESET, the RATE slider and the interaction hints.
* **Exclusive pointer ownership (overlapping panels).** One mouse press belongs to
  exactly one panel for the whole press-drag-release gesture. On the press, the
  layout registers the visible panels in **draw order** (DATA, PHYSICS, WORLD; last =
  topmost) and the topmost box under the cursor becomes the owner. Every other panel
  ignores the press — including its content widgets — so two overlapping title bars can
  no longer start two drags.
* **Bar controls win, the rest of a bar does not.** The top/bottom HUD bars are painted
  above the panels, but only their **real controls** (the DATA / PHYSICS / WORLD /
  THEME / HELP / MENU tabs, the GRAVITY…BOUNCE chips, EMIT / CHARGE / RESET and the
  RATE slider) are opaque to the pointer. A press on one of those belongs to the
  chrome; a press on any other part of a bar falls through to the topmost panel under
  it, so a panel that has slid under a bar can be grabbed and pulled back out. A bar
  press with no panel underneath still does nothing. `main.c` supplies the control
  rectangles through `ui_pointer_set_chrome_hit()` (a `chrome_wants_mouse()` predicate
  the pointer manager consults), so no bar coordinates are hard-coded in `common.c`.
* **Recovering a panel whose title is hidden.** If a panel's title bar is completely
  behind a HUD bar, its visible body becomes the drag handle: press and drag the body
  (the body press is a drag, not a widget click) and the panel comes back into reach.
  The fallback only applies while the title has no visible pixel left, so ordinary
  slider/button clicks in the body behave normally when any part of the title shows.
  `SETTINGS > RESET LAYOUT` is always the last resort.
* This is routing only: panels still clamp to the canvas (0…W, 0…H), not to
  a work area, so the existing behaviour of sliding under the top and bottom bars is
  preserved. `--layouttest`/`--selftest` drive the same code with injected pointer
  events: press in the overlap → exactly one drag, release → press the lower panel's
  exposed title bar → it moves; bar control → chrome; empty bar over a panel → that
  panel moves; empty bar with no panel → nothing; hidden title → body drag recovers.
* All panels and bars set the UI capture flag, so pouring/wall painting underneath
  them never steals clicks, and the pointer is mapped through the canvas
  (`ui_mouse`) so drags stay under the cursor at any window size or UI scale.

---

## Menus

The program opens on a title screen with the attract simulation running dimmed behind
it. The title, pause menu, settings, guide and credits are all drawn with the same
palette and text helpers as the lab; nothing is an image asset.

| screen | contents |
|---|---|
| **TITLE** | drawn `MATTER` wordmark with an animated orbit mark, two-line tagline, and PLAY / SETTINGS / MUSIC / GUIDE / CREDITS / QUIT. The focused row slides and each row has a one-line descriptor. The current music track and version sit in the footer. |
| **PAUSE** (`ESC` or the top-bar `MENU` button) | RESUME / SETTINGS / MUSIC / GUIDE / RESTART / QUIT TO TITLE, plus live particle, bond and phase counts. `.` still single-steps while paused. |
| **MUSIC** (title or pause) | the jukebox: all six generated tracks with mood, BPM and length, the currently playing row highlighted, a now-playing panel (name, mood, BPM, length, position bar, loop state, auto-cycle state), a description strip with each track's character and where it is heard, PREV / NEXT / MUTE, the volume slider and the OFF / 60 S / 120 S / TRACK END auto-cycle chips. Mouse click, hover, wheel and keyboard all work; ESC backs out. |
| **SETTINGS** | MUSIC VOLUME (0–12, shown as %), MUSIC MUTE, **AUTO-CYCLE MUSIC** (OFF / 60 S / 120 S / TRACK END), UI SCALE (85–145%), THEME, FULLSCREEN, FRAME LIMIT (60 / 120 / 144 / VSYNC), **QUALITY** (web build only: AUTO / HIGH / MEDIUM / LOW / MINIMUM, default AUTO, auto-fitted UI scale; see `docs\verify_web\QUALITY.md`), **MAX PARTICLES** (editable number 3 000–64 000; click/ENTER, digits, caret, BACKSPACE, ENTER commits, ESC cancels; LEFT/RIGHT step 1 000 or 100 with SHIFT), **CAP PRESETS** (3 000 / 8 000 / 12 000 / 16 000 / 20 000 / 24 000 / 32 000 / 40 000 / 48 000 / 64 000), **USE RECOMMENDED** (the boot-measured value), **SIM ACCURACY** (EXACT / FAST), **RESET LAYOUT** (panel positions/scale/collapse back to the defaults), RESET DEFAULTS and BACK. Mouse drag, wheel, arrow keys and ENTER all work. |
| **GUIDE** | a two-column, scrollable field guide (wheel, drag, arrows, PageUp/Down, Home/End). The left column leads with the first six PHYSICS sliders, the right column with the other six; prose on the lab, pour/wall/erase, the brush, gravity and the global toggles, bonds and phase states, worlds/sizes/styles, music and the menu tree follows. |
| **CREDITS** | the co-designers and programmers: **DeepSeek V4.1 Flash 1017** (17 Oct – 14 Dec 2026) and **DeepSeek V4.1 Flash 1214** (14 Dec 2026 – present) — usage dates shown as a smaller second line under each name (built with DeepSeek Harness — co-wrote the simulation, UI, music engine and tests with the owner), then ArcNovaOfficial — concept, direction, playtesting and design — plus engine, interface, generative music, toolchain, words and thanks. |

Every slider row in the GUIDE is generated by `matter_param_info()` from the same
`PARAMS` table that draws the PHYSICS panel (label, range, live value and description
included), so the guide cannot drift from the code. The `SETTINGS` page persists
`music_volume`, `music_muted`, `music_autocycle`, `ui_scale`, `theme`, `fullscreen`,
`fps_limit`, `max_particles`, `sim_accuracy`, `quality` (web only) and each panel's
`panel_*=x,y,scale,collapsed,placed` layout record in `matter.cfg` next to the executable
and reloads it at boot (the simulation world is still only saved on quit / F5, as
before). MAX PARTICLES stores the **configured** value (even when the current world's
density capacity limits the live cap), clamps the live count immediately and is
re-applied when the world size changes. SIM ACCURACY applies live. RESET LAYOUT clears
the layout records back to the default columns.

UI SCALE (85–145 %) multiplies the whole interface: the title, pause, music, credits,
lab chrome and panels, **and the FIELD GUIDE** (its typography, clip rectangle, scroll
bar and scroll limits all follow the same factor). At 145 % the title list starts
higher so its description never lands on the footer rule, and the lab auto layout
switches to three columns or fits the auto panels down — see "Window UI" above. On the
first frame after any screen opens, hover-focus needs one real mouse movement
(a cursor that merely happens to rest on a row cannot steal the keyboard focus).

**Music:** `M` mutes, `BACKSPACE` skips to the next track and `,` goes back one. A
manual skip restarts the auto-cycle timer, so the two never fight. AUTO-CYCLE applies
live: it keeps its own elapsed-time clock, keeps counting while muted (the top bar
keeps naming the rotation), and is persisted as `music_autocycle=0|60|120|-1`
(`-1` = after each track ends).

**MUSIC screen:** reachable from the title and pause menus. UP/DOWN walks the rows,
ENTER plays the highlighted track, N/P (or the PREV/NEXT buttons) move the transport,
SPACE (or MUTE) toggles mute, LEFT/RIGHT set the volume (or step the auto-cycle when the
chips row is focused), the wheel adjusts volume over the slider and selects over the
list, and ESC backs out. Clicking a row selects and plays it. The list is generated from
`sm_track_count()` / `sm_track_*_at()`, so it always matches the engine; the selected
track's description strip carries its character line and its "heard in" line (one shared
title + pause + lab rotation, no phase-specific tracks). Setting the volume, mute or
auto-cycle here writes the same `matter.cfg` keys as SETTINGS.

Keyboard and mouse are both first-class: hover focuses a row, click activates it,
ENTER activates the focused row, ESC backs out exactly one level. Music keeps playing
through every screen because `sm_update()` is never suspended.

---

## Physics model

The model is a 2-D particle fluid/solid with real masses and momentum-conserving
pair interactions. Every step runs a counting-sorted uniform grid (cell 2 world
units) and only visits the ±2-cell (5×5) neighbourhood (since the neighbour-window
fix recorded below) — there is no O(n²) path anywhere.

**Particles.** Each particle carries `x,y,vx,vy`, `mass`, `rad`, `charge`.
Mass = `mass_scale/100 * 0.55 * size²` and radius = `0.42 * size`, with a per-spawn
size in [0.82, 1.26]; the MASS SCALE slider rescales every particle live.

**Contact.** Overlap is resolved with a soft-sphere penalty force (momentum
conserving) **plus** a mass-weighted restitution impulsed along the normal and a
Coulomb-type friction impulse clamped by `mu × jn`. Walls use the same restitution and
friction. No position-correction teleports are used — they pump energy into bonded
networks (this was measured and fixed during the revamp).

**Charge.** `F = k · q_i q_j / (d² + 0.8) · (1 − d/rc)²` with `rc = 2.4` world units
and a short ramp out of the contact shell. Like charges repel, opposite attract; the
force is central, so it conserves momentum.

**Bonds.** BONDS is no longer a line overlay: it creates real spring constraints
between neighbours (up to 4 per particle, 256 000 bond pool). Springs have rest lengths
just above contact, are created when pouring with BONDS on or when BONDS is engaged
(a one-off weld of nearby particles), and snap when stretched past `4·rest + 3`.
Bond force uses a central **dashpot** (viscosity along the bond) that damps
stretch/compression only: pure translation and pure rotation have zero normal relative
velocity, so a bonded cluster keeps its drift and spin and does not fall asleep, while
internal jiggle settles. A separate central liquid viscosity does the same job for the
unbonded fluid, so the explicit integrator cannot amplify compression waves.

**Cohesion / pressure.** Pressure is a soft pair repulsion for `d < rad_i+rad_j+2.0`
(pushing neighbours apart until the density is comfortable); cohesion is an attractive
ramp just outside contact for `d < rad_i+rad_j+3.0` with a peak at ~0.8 units so drops
hold together instead of boiling off as a gas. The two are balanced so the default
CLOT world settles into a breathing liquid droplet rather than collapsing or
evaporating.

**Temperature.** The TEMPERATURE slider is a set point, not a constant drag: it
random-walks the heading of every particle (agitation, no speed change), and when the
ensemble's mean speed falls below the set point (dissipation by inelastic collisions
and walls) the whole ensemble is scaled up gently. **Nothing is ever damped toward
zero** — this is what keeps persistent motion and bonded clusters alive. Temperature 0
turns the thermostat off completely.

**Integration.** Symplectic Euler at a fixed 1/60 s step, with per-particle substepping
for fast particles so nothing tunnels through the 2-unit wall paint. Fast pairs are
also checked with a swept (closest-approach) test, so two particles colliding at high
speed still bounce instead of passing through each other. Speed is clamped to 120 u/s,
which makes the swept test exact for the grid neighbourhood used.

**Global toggles.** GRAVITY (480 u/s² down), BONDS, FREEZE (velocities zeroed, physics
paused), WRAP (torus world) and BOUNCE (inelastic wall bounce; off = stick to walls).

### Parameters

| slider | default | meaning |
|---|---|---|
| MASS SCALE | 1.00× | scales every particle mass live (0.10–4.00×) |
| CHARGE | 85 | charge force strength (0 = neutral plasma) |
| BOND STIFFNESS | 100 | spring constant of the bond network (0–200) |
| PRESSURE | 70 | soft density repulsion strength |
| COHESION | 80 | liquid attraction strength (surface tension) |
| RESTITUTION | 68% | bounce factor on pair and wall collisions |
| FRICTION | 32% | tangential friction impulse limit on collisions |
| TEMPERATURE | 28 | thermal set point (`vt = 0.2 × value` u/s) |
| EMIT SPEED | 26 u/s | speed of newly poured particles |
| GLOW | 26% | bloom strength (0 = perfectly crisp) |
| TIME SCALE | 100% | simulation steps per frame (1–400%) |

The DATA panel shows particle count, mean-speed trace, physics steps/second, world
size, bond count and mean bond strain.

### Glow

The bloom is a two-level (½ and ¼ resolution) additive halo over the persistent ink
canvas. Its strength curve is `alpha = 235 · (pglow/100)^1.85`, so:

* `GLOW = 0` -> `alpha = 0`, no bloom at all, and the canvas texture switches to point
  filtering: the crisp hard-edged mode;
* the default is 26% (was 60% in PRIMORDIA): a soft glow instead of a washout;
* the curve starts at zero and rises smoothly, so small slider moves do not jump.

### Worlds, sizes, styles

| preset | what it is |
|---|---|
| CLOT | a droplet of particles in the middle (the default) |
| RAIN | a cloud falling from the top |
| RING | a rotating ring of particles |
| EMPTY | nothing, ready to be poured/painted |

Sizes and maximum live counts: SMALL 512×288 (preset ≈3 000, density capacity
7 000), MEDIUM 1024×576 (preset ≈12 000, capacity 28 000), LARGE 1536×864
(preset 20 000 by default, fills up to its configured cap, capacity 64 000).
The binding limit is **density**: `matter_world_capacity()` allows at most 0.0483
particles per world unit² (≈2.4× the preset density), so a 45 000 setting is legal
in LARGE but the live cap is 28 000 while MEDIUM is selected. Particle styles:
DOTS, SQUARES, RINGS, SOFT (pixel size 1–4 with `F6`). Emission patterns: CLOUD,
RADIAL, VORTEX, DRAG.

Changing size (or starting the app) refits the camera: the whole world is fitted into
the area between the top bar and the bottom bar with a small margin, centred and
letterboxed if the window aspect does not match the world's. The old build left the
view pinned at the top-left; this one re-centres on every size change and on startup.

---

## Performance

Measured on the development machine (Intel Core Ultra 7 255U, 12 cores / 14 threads,
32 GB RAM, 1600×900 hidden window, `-O2`).  The machine turbos and throttles by
±5–20%, so every figure below is from **interleaved warm runs in one session** and the
raw reports are kept in `docs\verify_settings\` and `docs\verify_perf\`.

### The frame-rate cliff (what was actually wrong)

The old loop accumulated simulation time and ran up to **16 steps before one render**.
RATE 400 % at 20 000 particles therefore asked for four full pair passes per frame
(4 × ~15 ms = 60 ms) before the frame was drawn, and the display fell to 13 fps.  The
renderer was not the trigger, but it amplified the cliff: every frame faded the whole
5.3 MB ink canvas on the CPU, uploaded the full 5.3 MB texture (even for a 1024×576
world) and rebuilt both bloom levels.

The fix is in two layers:

* **The display always renders exactly once per frame.**  `advance_sim()` caps the
  backlog at four steps, always allows the first step, and stops starting catch-up
  steps once the measured step cost would eat the 14 ms CPU budget (16.67 ms frame
  minus measured draw + UI and a jitter margin).  A rate that cannot be sustained is
  marked `(limited)` in the top bar and the achieved steps/s is shown; the frame rate
  no longer collapses.
* **The draw path is cheaper and LOD-able.**  The ink canvas is now allocated at the
  live world size (a 1024×576 world uploads 2.4 MB instead of 5.3 MB), the fade is a
  three-load/three-store 256-entry LUT (the old per-pixel multiply/shift/compare
  formula, exactly preserved), the default DOTS cross is one bounds check and five
  direct stores, bloom is refreshed every second frame, and **FAST above 16 000
  particles draws one batched quad layer instead of the canvas + bloom** (no trails,
  no 5.3 MB upload).  There is no per-particle draw call in any mode: the canvas path
  is two textured quads plus one bond line batch, and the LOD path is a single raylib
  immediate-mode batch (internally split only when the vertex buffer fills).

### Frame times before/after

Hidden window, 1600×900, 120 measured frames after a 150-step warm-up; **mean / p95
ms**, `--probe --ratesweep`.  "Achieved" is the actual steps/frame after the budget
scheduler (the requested rate is the slider value).

| particles | rate | before (mean/p95) | after EXACT | after FAST |
|---|---|---|---|---|
| 3 000 | 100 % | 3.60 / 4.65 | 3.15 / 4.08 | 3.14 / 4.16 |
| 3 000 | 200 % | 5.80 / 6.96 | 5.83 / 6.82 | 5.76 / 6.73 |
| 3 000 | 400 % | 11.47 / 12.74 | 11.99 / 12.95 (3.99×) | 12.02 / 13.15 (3.99×) |
| 12 000 | 100 % | 13.91 / 15.16 | 11.73 / 12.84 | 5.52 / 6.83 |
| 12 000 | 200 % | 25.30 / 28.27 | 12.35 / 13.45 (1×) | 10.01 / 11.22 (2.00×) |
| 12 000 | 400 % | 42.05 / 43.83 | 11.56 / 12.48 (1×) | 11.93 / 15.17 (2.36×) |
| 20 000 | 100 % | 20.51 / 21.91 | 17.05 / 18.32 | 9.00 / 11.72 |
| 20 000 | 200 % | 40.78 / 42.67 | 18.18 / 19.85 (1×) | 8.92 / 10.33 (1.03×) |
| 20 000 | 400 % | 73.77 / 76.91 | 19.47 / 21.16 (1×) | 8.83 / 9.96 (1.00×) |

**Corrected in the final audit (2026-10-21).** The neighbour search used a +/-1-cell
window, which was too small for the 4-unit swept-contact radius and the 2.4-3.0 force
ranges, so pairs 2-4 units away across a cell edge received no force. It now uses +/-2
cells; the table above predates that fix and is left as the historical measurement.
Same-source back-to-back `--bench` after the fix: 12k CLOT EXACT 5.49 -> **9.87 ms**
(101 steps/s), 20k CLOT EXACT 8.69 -> **15.95 ms** (63 steps/s), 20k CLOT FAST 4.50 ->
**6.59 ms** (152 steps/s). FAST is therefore the recommended mode above ~12k, EXACT at
20k sits at the 60 fps edge and reports `(limited)`, and the boot recommendation measures
the corrected cost, so `USE RECOMMENDED` still picks a cap that holds 60 fps. Full numbers
and the defect list: `docs\verify_final\REPORT.md`.
**Max sustainable rate at 60 fps** (achieved steps/frame under a p95 ≤ 16.67 ms rule):

| particles | before | EXACT | FAST |
|---|---|---|---|
| 3 000 | ~400 % (240 steps/s) | ~399 % (240 steps/s) | ~399 % (240 steps/s) |
| 12 000 | 100 % (60 steps/s) | 100 % (60 steps/s) | ~236 % (142 steps/s) |
| 20 000 | below 100 % (49 fps at 1×) | below 100 % (59 fps at 1×) | ~103 % (62 steps/s) |

The 12 k EXACT result is the honest ceiling for the bit-identical pass: one settled
step is ~10.5–11 ms, so 2× cannot fit.  FAST raises 12 k to ~2.4× the step rate at a
steady 60 fps.  At 20 k EXACT the display is ~59 fps at 1×; FAST holds 60 fps and
sustains one step per frame (occasionally two when the first step is cheap), about
60–62 steps/s, which is still the only way to keep 60 fps at all on this machine.
The interactive proof (`10_play_20k_4x_fps_overlay_1600x900.png`) shows 20 000 / FAST /
RATE 400 % at 60 fps (76 steps/s in that capture), with the top bar reading
`FAST (limited)`.

### The raised ceiling: 20 k and 40 k measured

This pass re-measured both the old ceiling and the new one.  Raw reports are in
`docs\verify_settings2\` (`bench_*`, `perf_*`, `probe_*`).  Headless `--bench`/`--perf`
values are after a warm-up and 300 timed steps; the probe is a hidden 1600×900 window,
90 frames, `--ratesweep`.

| particles | accuracy | CLOT ms/step | steps/s | bonded ms/step | free-cloud ms/step |
|---|---|---|---|---|---|
| 20 000 | EXACT | 10.76 | 93 | 15.75 (39 419 springs) | 4.31 |
| 20 000 | FAST | 5.54 | 181 | 6.59 (39 070 springs) | 2.73 |
| 40 000 | EXACT | 21.97 | 46 | 33.92 (78 870 springs) | 8.99 |
| 40 000 | FAST | 11.28 | 89 | 15.04 (78 243 springs) | 5.78 |

| particles | accuracy | fresh frame mean / p95 | fps | sustained 100 % sweep mean / p95 | fps |
|---|---|---|---|---|---|
| 20 000 | EXACT | 12.41 / 14.07 ms | 80.6 | 16.67 / 18.63 ms | 60.0 |
| 20 000 | FAST | 7.27 / 8.94 ms | 137.6 | 8.37 / 10.20 ms | 119.5 |
| 40 000 | EXACT | 23.57 / 26.15 ms | 42.4 | 34.39 / 37.11 ms | 29.1 |
| 40 000 | FAST | 16.07 / 19.88 ms | 62.2 | 18.92 / 24.18 ms | 52.9 |

40 k is exactly what the warning colour is for: EXACT cannot hold 60 fps (one step is
~22 ms; the sustained probe settles around 29 fps), and FAST is right at the edge —
62 fps on a fresh run, ~53 fps once the thin laptop has been at 40 k for a while.  The
interactive capture `docs\verify_settings2\09_play_40k_fps_overlay_1600x900.png` shows
40 000 / FAST / RATE 400 % at 55 fps, 54 steps/s, one step per frame, `(limited)`, with
`cap 40000` in the top bar.  The simulation is correct and stable at 40 k (77 k bonds;
selftest saves/loads it); the frame rate is simply the machine's answer, which is the
point of the editable cap and the warning.

### Where the frame time went (20 000 particles, 1×)

| component | before | after EXACT | after FAST |
|---|---|---|---|
| physics (1 step) | 14.62 ms | 14.62 ms | 7.19 ms |
| particle draw | ~5.9 ms (20.51 − step) | 2.00 ms | 1.42 ms (LOD batch, no canvas) |
| UI | included above | 0.18 ms | 0.24 ms |
| present | included above | 0.07 ms | 0.06 ms |
| frame | 20.51 ms | 17.05 ms | 9.00 ms |

The after draw split at 20 k EXACT is fade 0.89, splat 0.25, upload 0.40, bloom 0.44,
bonds 0. At 12 k the same split is 0.38 / 0.14 / 0.23 / 0.24 ms, and the total draw
cost fell from ~4.2 ms (before) to ~1.0 ms.  The two render changes that matter are the
exact-size canvas upload and the LUT fade; the LOD batch matters above 16 k in FAST.
`--probe` reports this split every run and `TAB` shows it live.

### Serial step profile (headless CLOT, fresh world, `--perf`)

| particles | ms/step | steps/s | neighbourhood | collisions | integrate | thermal |
|---|---|---|---|---|---|---|
| 3 000 | 1.99 | 503 | 0.16 (8.2%) | 1.79 (89.9%) | 0.031 (1.5%) | 0.008 (0.4%) |
| 12 000 | 7.17 | 140 | 0.25 (3.5%) | 6.75 (94.2%) | 0.126 (1.8%) | 0.038 (0.5%) |
| 20 000 | 12.53 | 80 | 0.34 (2.7%) | 11.89 (94.9%) | 0.230 (1.8%) | 0.070 (0.6%) |

The pair pass is still 90–95 % of a step, and the droplet compacts as it runs (a
settled 12 k CLOT step is ~10.5 ms rather than the fresh ~7 ms), which is why the
recommendation uses a compaction margin.

### MAX PARTICLES: editable number, 64 k ceiling and the recommendation

SETTINGS > MAX PARTICLES is a **typed numeric field**, not a ladder.  Clicking the
row (or pressing ENTER on it) opens an edit state with a visible blinking caret and
a highlighted field; the first digit overwrites the old value, digits are the only
accepted keys (6-character maximum), BACKSPACE/DELETE edit at the caret, LEFT/RIGHT
move the caret (or step 1 000 when not editing, 100 with SHIFT), ENTER commits, ESC
cancels.  `CAP PRESETS` keeps the ladder as one-click presets
(3 000 / 8 000 / 12 000 / 16 000 / 20 000 / 24 000 / 32 000 / 40 000 / 48 000 /
64 000); a typed value that is not on the ladder shows `CUSTOM` and the first preset
click snaps to the nearest rung.  The whole widget is `UiNumField` in
`common.c` (raylib-free, so `--numtest` drives the shipped state machine).

Rules:

* hard ceiling **64 000** (`MAT_MAXP`); default **20 000** (`MAT_CAP_DEFAULT`, the old
  comfortable ceiling); minimum 3 000;
* the **live cap** is additionally bounded by the world's density capacity:
  SMALL 7 000 / MEDIUM 28 000 / LARGE 64 000 (`matter_world_capacity()`, 0.0483
  particles per world unit², ≈2.4× the preset density); LARGE fills its configured
  cap (so 40 000 in LARGE really spawns 40 000), while SMALL/MEDIUM keep their preset
  counts and the cap clamps them down;
* the **configured** value is kept when the current world is too small, so a 45 000
  setting persists and becomes live as soon as LARGE is selected.  The row shows
  `MEDIUM holds 28 000 – live cap 28 000; select a larger world for the rest`;
* lowering the live cap truncates the count and removes bonds that point at the
  removed tail (also when a world-size change lowers the cap);
* above 1.25× the boot recommendation the number turns **amber**; above 1.5× it turns
  **red**, the row says `above this machine's recommendation (16 000) – expect < 60 fps`,
  and the first SETTINGS open of the session shows a one-time banner.  The value is
  allowed either way; the boot log is `verify\cap_warning.txt`;
* it persists as `max_particles=N` in `matter.cfg` (the configured value), reloads at
  boot and is re-clamped against the world size after every size change.

Memory at the ceiling: the arrays are sized for 64 000 up front (particles 2.0 MB,
previous positions 0.5 MB, grid items 0.26 MB, bond slots 1.0 MB, 256 000-record bond
pool 4 MB, fixed 768×432 occupancy grid ~2.9 MB) and the FAST pair pool adds ~16 MB of
pair tables plus one 2 MB body copy per thread (~18 MB at 9 threads); the ink canvas is
at most 5.3 MB.  That is < 60 MB total with FAST, and the 40 k selftest proves the
allocation, bond, statistics and save/load paths.

`USE RECOMMENDED` applies the boot measurement: physical/logical cores
(`GetLogicalProcessorInformation` / `GetSystemInfo`), installed RAM
(`GlobalMemoryStatusEx`), a 170-step warm-up plus **three 30-step best-of blocks** of
real `matter_step()`, a measured ×1.40 CLOT compaction margin, a 14 ms physics budget
of the 60 fps frame, hardware caps (cores and RAM, now up to 48 000) and finally a
round-down to the ladder.  On this machine the final log is:

```
CPU cores (physical/logical)  12 / 14
installed RAM                 32253 MB
measured step                 6.219 ms  (best block; 0.5182 ms per 1000)
compaction margin             x1.40  (settled CLOT estimate 0.7255 ms/1k)
physics budget                14.00 ms of a 60 fps frame
raw recommendation            19296 particles
hardware caps                 cores 48000, RAM 48000
RECOMMENDED                   16000 particles (cap ladder)
```

20 000 EXACT measures 12.41 / 14.07 ms on a fresh probe and 16.67 / 18.63 ms in the
sustained sweep (60 fps mean, p95 just over the frame), while 16 000 is the honest
value with headroom; the recommendation still lands on 16 000.  Runs across the
session measured 6.21–6.61 ms and raw 18.2–19.3 k; all land on the same rung.  The boot
log is `verify\hw_calibration.txt`, printed by `--hwinfo`, and the value is shown in
SETTINGS as "16 000 for this machine".  Under sustained thermal load the calibration
can drop to 12 000; that is the machine, not a hardcoded number.

### SIM ACCURACY: EXACT vs FAST

EXACT (the default) is the original single-threaded pair pass.  FAST switches the same
pair pass to the block-parallel worker pool (up to 8 threads; each thread replays the
serial inner loop on a private body slice, then per-body deltas are merged with
block-Jacobi under-relaxation `alpha = 0.5`).  It is run-to-run deterministic for a
fixed thread count, but **not bit-identical**: the impulse order differs.  Over 3 000
steps at 12 000 CLOT (seed 4242, `--accuracytest 3000`):

| quantity | EXACT | FAST | delta |
|---|---|---|---|
| A mean speed (no bonds) | 5.637973 | 5.598658 | −0.70% |
| B mean speed (welded) | 5.595525 | 5.595769 | +0.004% |
| crystallinity | 0.979500 | 0.979250 | −0.03% |
| coordination | 3.899167 | 3.895000 | −0.11% |
| bond count | 23 395 | 23 370 | −0.11% |
| mean bond strain | 0.090441 | 0.081681 | −9.69% |
| phase | SOLID | SOLID | same |

The A trajectory hash is `7a0abf367adff0c5` (EXACT) vs `54590aa242af5ba7` (FAST);
the bonded case is `c996b6b275f44258` vs `f6ce79c5d915de87` — chaotic divergence, as
expected.  EXACT's hashes are unchanged from the archived build, including the full
statistics (`StateHash_exact.exe`: `047ba00a747de58c` and `382785b367d71bb8` after 300
steps).  FAST is therefore a throughput mode, not a determinism claim.  Above 16 000
particles FAST additionally uses the direct batched-quad LOD (no trails/bloom), shown
in the 20 k screenshot.

Both modes are applied live and persisted: `sim_accuracy=0|1` in `matter.cfg`.  The
top bar and TAB overlay name the mode and thread count.

### Threading history

The exact round scheduler (`MATTER_EXACT_THREADS=8`) schedules each pair at
`round = max(last[i], last[j]) + 1`, which reproduces the serial arithmetic exactly
but needs ~3 500 barriers per step on a dense CLOT; it measured 9.36 ms vs 8.47 ms
serial at 12 k and was rejected as a production mode.  The block pass is the FAST
mode.  GPU compute was re-considered and remains out of scope: raylib 6.2 has no
compute path and the pair pass is branchy and order-dependent.  The serial CPU pass is
the honest ceiling.

---

## Verification

### `--selftest` (headless, no window)

266 assertions, all real checks on the running engine:

1. **worlds/presets/count bounds** — CLOT/RAIN/RING/EMPTY counts, spawns inside world,
   20 000 default cap.
2. **camera** — after every size change `fit_requested` is set and the app fit puts the
   world centre on the usable-viewport centre, fully inside it, letterboxing on a
   non-16:9 viewport.
3. **collisions** — momentum conserved in an elastic two-body collision; restitution
   0.5 halves relative speed; wall bounce reverses velocity and keeps the particle
   inside; a high-speed pair collides instead of tunnelling.
4. **charge** — like charges never approach; opposite charges attract into contact.
5. **bonds** — a bond pulls particles toward rest length, survives normal stretch and
   snaps when overstretched.
6. **bonded cluster persistence** — a 16×16 bonded lattice with 480 springs is given a
   rigid drift + spin (0.8 rad/s); after 600 steps mean speed is preserved within 20%,
   total momentum within 2%, angular momentum within 15%, it is still rotating, no
   bonds are lost, and the cluster keeps moving with the thermostat on.
7. **persistence/no damping** — free particles keep their speed to <0.1%; temperature
   heats a resting cloud; temperature 0 leaves it still.
8. **pressure** — contact spacing and pressure separation.
9. **stability** — 300 steps of CLOT with no NaNs and bounded particles; blast stays
   finite; 20 000 particles + 38 000 bonds run 120 steps with no NaNs, no bond-degree
   violations and a time budget.
10. **determinism/save-load** — same seed reproduces positions; save/load restores
    particles, bonds, positions and every knob.
11. **glow curve** — alpha(0) = 0, monotone, low end subtle, default soft.
12. **particle cap** — spawn past the default cap stops at exactly 20 000, erase frees them.
13. **MAX PARTICLES ladder** — all ten rungs apply; the five low rungs get the full
    world/clamp/spawn/step/erase treatment, lowering the cap under a 64 000 bonded
    LARGE world clamps the live count and drops bonds that point at the removed tail,
    and the high rungs (24 k–64 k) apply in LARGE.
14. **raised ceiling** — LARGE fills exactly 40 000 at a 40 000 cap, 77 000+ springs
    weld and survive 90 steps, every particle is finite and bounded, bond degrees stay
    legal, phase statistics are finite, the 40 000-particle world saves and loads
    exactly (count, bonds, positions), the 64 000 ceiling is accepted, and lowering to
    20 000 truncates + drops tail bonds.
15. **numeric cap field** — drives the shipped `UiNumField` state machine headlessly:
    typing `45000` overwrites the seeded value and sets the cap; letters/symbols are
    rejected without touching the buffer; ESC/cancel keeps the previous cap; `999999`
    clamps to 64 000; max length is enforced; BACKSPACE/DELETE/caret insertion work;
    SMALL/MEDIUM/LARGE limits are 7 000/28 000/64 000 and the configured value
    survives a size round trip; the warning level is 2 at 45 000 and 0 at the
    recommendation.
16. **panel layout** — the shipped drag/resize/snap/persistence code: drag to all four
    canvas edges (flush within 0.5 px), resize to 1.50× and 0.85× with the content
    rect following, snap to another panel's left edge and midline and to the top HUD
    bar with the guide active, save/reset/reload an exact `x,y,scale,collapsed,placed`
    record, RESET LAYOUT, the window→canvas mouse mapping, and per-panel scale
    composing with `UI SCALE`.
17. **exclusive pointer ownership + bar-aware recovery** — two overlapping panels
    registered in draw order: a press where both title bars are under the pointer is
    owned by the topmost panel, exactly one drag starts, the lower panel's box is
    unchanged and its content input is withheld; release clears the owner; a press on
    the lower panel's exposed title bar then moves only it. Bar contract: a press on a
    real bar control belongs to the chrome and moves no panel; a press on empty bar
    area with no panel under it does nothing; a press on empty bar area over a panel
    makes that panel the owner and it follows the drag; a panel whose title is entirely
    behind the top bar is dragged out by its visible body (and by a bar press on that
    body), while the body fallback stays off when the title is visible; the bottom bar
    follows the same rule; panels can still sit at y=0 and flush with the bottom canvas
    edge (no work-area re-clamp).
18. **music + jukebox** — renders the real tracks and checks six in range (name, mood,
    BPM 50–120, loop length 20–75 s), unique names, peak below full scale, RMS within
    the matched window, a click-free loop wrap, every listed track having a unique
    character line and a rotation line, and the MUSIC screen's transport/volume/mute/
    auto-cycle state machine (select, next/prev wrap, restart, volume clamps, mute
    round-trip, 60 s / track-end / 120 s auto-cycle).

`build\Matter.exe --selftest` prints every line and ends with `result: PASS`.
The report is also written to `verify\selftest_report.txt`.

### `--numtest` (headless numeric-field proof)

`UiNumField` (in `common.c/.h`) is the raylib-free state machine behind the
MAX PARTICLES text box: `begin` seeds it, the first digit overwrites the old value,
letters/symbols are rejected, BACKSPACE/DELETE/caret keys edit with a digit-only
filter and a 6-character maximum, ENTER/commit clamps to [3 000, 64 000] and ESC/cancel
leaves the applied cap untouched.  `--numtest` drives exactly that object:

* types `45000` over `20000` -> buffer `"45000"`, commit -> configured + live cap 45 000;
* rejects `a`, `-` and space without a single byte of drift;
* half-types `12000`, cancels -> the cap is still 45 000;
* types `999999`, commits -> 64 000 (the hard ceiling);
* types `123456789` -> the field stops at `123456`;
* exercises BACKSPACE, DELETE and insert-at-a-moved-caret;
* checks SMALL/MEDIUM/LARGE capacities 7 000/28 000/64 000 and that a 45 000 setting
  survives a size round trip (28 000 live in MEDIUM, 45 000 in LARGE);
* checks the warning level is 2 at 45 000 and 0 at the recommended value.

It prints `result: PASS`, exits 0 and writes `verify\numtest_report.txt`.  The same
suite is section [15] of `--selftest`, so a normal verification run already covers it.

### `--layouttest` (headless panel-layout proof)

`--layouttest` drives the same `UiPanel` geometry and drag/resize/snap functions the
window uses (they are raylib-free on purpose) at a 1600×900 canvas:

* drag a panel to the left / right / top / bottom canvas edges -> the box ends flush
  (0 px, 1600 px, 900 px) within 0.5 px;
* drag the bottom-right grip -> scale reaches 1.50×, the content rectangle and the box
  scale by the same factor, and the clamps stop at 0.85× / 1.50×;
* snap a panel's left edge to another panel's left edge, its centre to the other
  panel's centre line, and its top to the top HUD bar — with the guide line active in
  each case;
* persist position `123.5,77.25`, scale `1.25`, collapsed and placed, save ->
  reset -> reload -> the exact values come back (and an unknown panel key is ignored);
* RESET LAYOUT restores position, scale, collapse and visibility;
* the window -> canvas mouse mapping is exact for an 800×600 letterboxed window and a
  1920×1080 window; and per-panel scale composes with the in-game UI scale
  (1.20 × 1.25 = 1.50, and pops back to 1.20);
* exclusive pointer ownership + bar recovery (64 checks in `--layouttest`): two
  overlapping panels, press in the overlap → topmost owner, exactly one drag, lower
  panel frozen; release → press the lower panel's exposed title bar → it moves; a real
  bar control wins its press; empty bar over no panel does nothing; empty bar over a
  panel makes it the owner and it moves with the drag; a hidden-title panel is dragged
  out by its visible body (and by a bar press over that body), while a visible title
  keeps the body for its widgets; the bottom bar follows the same rule; under-bar
  panels still sit at y=0 / flush bottom.

It prints `result: PASS`, exits 0 and writes `verify\layouttest_report.txt`. The same
suite is sections [16] and [17] of `--selftest` (266 checks total).

### `--shots` (hidden window tour)

30 screenshots in `shots\`: `00_overview`, `01_help`, the four particle styles,
the four starting worlds, LARGE and SMALL worlds (shows the camera re-centring),
bonds active, a blast, crisp `GLOW 0`, high-charge field, gravity rain, a painted
wall bowl, the tool shots (`19_tool_wall`, `20_tool_erase`, `21_tool_pour`,
`22_erase_walls`), the movable panel layout (`16_panels_layout`: DATA at 1.2×, PHYSICS
snapped to the right edge at 1.15×, WORLD collapsed above the bottom bar), and the
menu layer — `11_title`, `12_settings`, `17_music` / `18_music_next` (the jukebox with
a selected track and the now-playing panel), `13_guide`, `14_pause`, `15_credits` —
exits 0.

### Interactive proof

`docs\verify\drive.ps1` launches the real windowed program and drives it with
`PostMessage(WM_KEYDOWN/WM_KEYUP)` (synthetic mouse clicks are blocked on this
machine; mouse hover is done with `SetCursorPos`), capturing the actual window with
`PrintWindow(hwnd, dc, PW_RENDERFULLCONTENT=2)`. The result is 19 screenshots
`docs\verify\A01..A19*.png` covering launch, help, panel toggles, panel collapse, slider
hover, preset changes, style/physics toggles, theme, keyboard pour, blast, pause and
the F12 internal capture, plus `docs\verify\A*.png`, `docs\verify\drive_log.txt`,
`docs\verify\contact_interactive.png`, and a clean exit code 0.

`docs\verify\drive_size.ps1` is the focused interactive proof of feature 4: MEDIUM ->
`F8` -> LARGE (20000 particles, toast “world 1536x864 centred”, world centred) ->
`F8` -> SMALL -> `F8` -> MEDIUM; screenshots `docs\verify\B01..B04*.png`.

Both `docs\verify\drive*.ps1` scripts predate the title screen and are kept as the
historical play-UI interaction evidence; the menu layer is driven by
`docs\verify_menu\drive_menu.ps1` and `docs\verify_menu\drive_settings.ps1` below.

### Menu proof in `docs\verify_menu\`

`docs\verify_menu\drive_menu.ps1` runs the real window at 1280×720, 1600×900 and
1920×1080 (`--exact-size`) and captures title, title hover, guide, scrolled guide,
settings (volume, theme, reset), play, pause, pause→settings→pause,
pause→guide→pause, title again, credits and title final.
`docs\verify_menu\drive_settings.ps1` proves fullscreen on/off (1920×1200 panel), UI
scale 110%, frame limit 120, reset defaults, and writes `build\matter.cfg` then
relaunches to show the persisted volume and EMBER theme.
See `docs\verify_menu\REPORT.md` for the menu tree and every setting.

### Panel layout proof in `docs\verify_layout\`

`drive_layout.ps1` uses `PostMessage(WM_MOUSEMOVE/WM_LBUTTONDOWN/WM_LBUTTONUP)` for a
real **mouse drag** of the DATA title bar (with the snap guide captured while the
button is held) and a **mouse resize** of its corner grip, then the keyboard path
(`CTRL+TAB`, `CTRL+arrows`, `CTRL+PAGEUP`, `CTRL+ENTER`) to move PHYSICS flush to the
top bar and right canvas edge and scale it to 1.15×, collapse WORLD, open SETTINGS
and activate RESET LAYOUT, re-apply a layout, close the window so `matter.cfg` is
written, relaunch and capture the restored layout. The folder holds 12 interactive
captures (plus three tour crops), the drive log, the before/after/reloaded
`matter.cfg` copies, the `--layouttest` report and `REPORT.md`. Synthetic mouse input
**worked** on this run (the drag landed at
exactly x=204, y=238 and the resize at 1.25×); the keyboard path is kept as the
independent fallback.

### Under-bar recovery proof in `docs\verify_drag\`

This pass fixes the owner's follow-up: *"when the windows are underneath the UI border,
they become undraggable."* `drive_drag.ps1` drives the real 1600×900 window with the
same `PostMessage` mouse events and records `matter.cfg` on clean exit:

* session A drags DATA's title up behind the 64 px top bar and the exit config keeps
  `panel_data=14.00,20.00,1.0000,0,1` — the panel really is under the bar, with no
  work-area clamp;
* session B relaunches from that state. A click on the DATA tab **hides the panel**
  (shots 04/05) even though the panel is directly underneath, proving bar controls win.
  Then a press on the visible body (the title is completely hidden) drags the panel
  back out to `panel_data=14.00,120.00`;
* session C repeats the under-bar push and recovers it with a press on the **empty part
  of the bar** over the hidden title (not a control): the panel under the bar becomes
  the owner and moves to `panel_data=14.00,208.00`;
* session D presses the DATA tab and **drags 100 px across the bar**. The tab hides the
  panel, but `panel_data` stays at `14.00,20.00`: the chrome owned the whole gesture and
  no panel drag leaked out of it.

Ten 1600×900 captures, the four config snapshots, the driver log, the PASS verdict,
the 266-check selftest report, the 64-check layouttest report and the zero-warning build
log are in `docs\verify_drag\`; `REPORT.md` there has the screenshots, output excerpts
and the before/after config records.

### Performance/settings proof in `docs\verify_settings\`

`drive_settings.ps1` drives the real 1600×900 window with
`PostMessage`/`PrintWindow` and captures the SETTINGS page with MAX PARTICLES,
USE RECOMMENDED ("16 000 for this machine") and SIM ACCURACY, the cap
change/apply sequence, FAST selected, the 20 000 / FAST / RATE 400 % run with the TAB
overlay (60 fps, 60 steps/s, `(limited)`), and the persisted settings after relaunch.
`probe_matrix_final.txt` is the interleaved before/after/FAST frame-time matrix with
p95 and achieved steps; `probe_final_*.txt` are the raw probe reports.  `hw_calibration`
logs hold the hardware detection output, `fast_drift.txt` the 3 000-step EXACT/FAST
statistics, `hash_exact.txt` the matching state hash, and `REPORT.md` the full pass
report.  `baseline_src\` is the archived pre-change source tree plus the p95-instrumented
baseline probe, so the before column is reproducible.

### Editable 64k cap proof in `docs\verify_settings2\`

This pass (`REPORT.md` there) covers the owner's "type a cap, or push past 20 k"
request.  `drive_settings2.ps1` drives the real 1600×900 window with
`PostMessage(WM_CHAR/WM_KEYDOWN/WM_KEYUP)` and `PrintWindow`:

* enters PLAY, switches to LARGE, opens SETTINGS, focuses MAX PARTICLES and presses
  ENTER: the row enters edit mode with a visible caret and the seeded `20000`;
* types `45000` character by character -> captures the editable field mid-edit and
  the committed `45 000` with its red warning (recommendation 16 000);
* reopens SETTINGS to show the one-time "above this machine's recommendation -
  expect < 60 fps" banner;
* steps the cap down to `40000` with LEFT (1 000 per press), closes, resets the LARGE
  world and runs 40 000 particles with the TAB FPS overlay (`FAST (limited)`);
* relaunches and shows the persisted `max_particles=40000` in SETTINGS and in
  `build\matter.cfg`.

The folder also holds the four `--bench` reports (20 k/40 k × EXACT/FAST), the
`--perf` sweep at a 40 k cap, the four `--probe --ratesweep` reports, the selftest and
numtest logs, `hwinfo`, and `build_log.txt` (zero warnings).

### Reports in `docs\verify\`

`selftest_report.txt`, `bench_report.txt`, `bench_20000.txt`, `bench_12000.txt`,
`probe_12000.txt`, `probe_20000.txt`, `before_probe_report.txt` (archived PRIMORDIA
probe before the split), `drive_log.txt`, plus the interactive and tour contact sheets.

### Performance and determinism proof in `docs\verify_perf\`

`before_perf_report.txt` / `after_perf_report.txt` are the same phase-profiled sweep
of the archived pre-change sources and the final build; `final_bench_summary.txt` is
the interleaved best-of-five comparison; `after_bench_3000/12000/20000.txt` are the
`--bench` reports; `after_probe_12000.txt` and `after_probe_12000_ratesweep.txt` are
the frame-time probes.

`state_hash.c` is a tiny driver that links against either engine tree and prints an
FNV-1a digest of every particle field, bond record and the RNG state, plus the phase
statistics, after the same seed/steps.  `StateHash_before.exe` (archived sources) and
`StateHash_after.exe` (final sources) print the **identical** hashes after 300 steps:

```
A_clot  hash=047ba00a747de58c   B_bonds hash=382785b367d71bb8
```

`hash_before.txt` / `hash_after_final.txt` hold the full output.  The current build
also matches those hashes exactly (`docs\verify_settings\hash_exact.txt`).  FAST is
reproducible with `MATTER_THREADS=8` (block mode, run-to-run identical hashes in
`hash_block8_run1/2.txt`, but a different hash from serial) and
`MATTER_EXACT_THREADS=8` (round scheduler; the serial hash); the current
`--accuracytest 3000` output is in `docs\verify_settings\fast_drift.txt`.

### Auto-cycle music proof (1600×900)

`docs\verify_perf\drive_autocycle.ps1` drives the real window at 1600×900 with
`PostMessage(WM_KEYDOWN/WM_KEYUP)` and `PrintWindow` (the same technique as
`docs\verify_menu\drive_settings.ps1`): it opens SETTINGS, changes AUTO-CYCLE MUSIC to
`60 S`, captures `autocycle_02_settings_60s_1600x900.png`, starts PLAY, waits 68 s,
captures before/after top bars, and reads the log line the app writes on every track
change.  The captured evidence:

```
AUTO LOG: t= 64.22s  GLASS ORBIT -> FIELD LINES (relaxing dorian)  auto-cycle
MANUAL LOG: t= 76.37s  FIELD LINES -> RISING PHASE (inspiring major)  manual
config: music_autocycle=60
```

`autocycle_04_play_after_auto_1600x900.png` shows the top bar reading
`music: FIELD LINES … [,] prev auto: every 60 s`.  A manual BACKSPACE after the auto
change is logged as `manual` and the next auto line is not immediate: the manual skip
restarts the timer.  `autocycle_console.txt` is the full run log.

### MUSIC jukebox and pointer ownership in `docs\verify_music\`

This pass (`SOFTENING.md` plus the captures and logs below) covers the owner's
"music menu" and "when you drag a window, it drags both" requests at 1600×900.

**Jukebox captures.** `drive_music.ps1` launches the shipped window and drives it with
`PostMessage(WM_KEYDOWN/WM_KEYUP)` + `PrintWindow`:

* `01_title_music_row_1600x900.png` — the title now lists MUSIC;
* `02_music_current_track_1600x900.png` — MUSIC opened from the title: the current
  track is highlighted, the now-playing panel shows name / mood / BPM / length /
  position / `LOOP seamless` / `auto-cycle every 120 s`, and the selected-track strip
  carries the character line plus `HEARD IN … - slot 1 of 6`;
* `03_music_selected_track_1600x900.png` — CRYSTAL BED selected while GLASS ORBIT
  keeps playing: selection and now-playing are visibly independent;
* `04_music_now_playing_1600x900.png` — ENTER started CRYSTAL BED, position 0:03 / 0:36;
* `05_music_muted_1600x900.png` — MUTED, amber pause bars in the now-playing panel and
  on the playing row, MUTE reading UNMUTE;
* `06_music_volume_autocycle_1600x900.png` — volume 100 %, auto-cycle `60 S` selected;
* `07_music_from_pause_1600x900.png` — the same screen reached from PAUSE.

**Double-drag proof.** `drive_double_drag.ps1` performs real mouse drags with
`PostMessage(WM_MOUSEMOVE/WM_LBUTTONDOWN/WM_LBUTTONUP)` and records the panel records
on exit, so the result is objective, not just visual:

```
02_two_panels_overlapping_1600x900.png   PHYSICS dragged onto DATA (phys=110,74)
03_overlap_drag_one_panel_moved_...      press in the overlap -> drag
  panel_data=14.00,74.00,1.0000,0,0      unchanged
  panel_phys=190.00,156.00,1.0000,0,1    only the topmost panel moved
05_exposed_lower_drag_one_panel_moved    press DATA's exposed title bar -> drag
  panel_data=14.00,208.00,1.0000,0,1     the lower panel moves
  panel_phys=110.00,74.00,1.0000,0,1     and the top panel stays put
result: PASS
```

`double_drag_result.txt` is the verdict file; `matter_cfg_double_drag_A/B/O.txt` hold the
full records. The headless suites ([17] in selftest, `--layouttest`) prove the same
decision path without a window, including the bar-control/pass-through cases and that a
panel can still sit at `y=0` / flush with the bottom canvas edge (no work-area re-clamp).
The follow-up under-bar recovery pass is proven separately in `docs\verify_drag\`.

**Softening numbers.** `analyze_music.py` measures the old and new renders
(`before/`, `after/`; the CALM table is in `before_calm/` / `after_calm/`). Every MATTER
track keeps its exact pre-softening stereo RMS and length, while the high end drops:

| track | centroid before → after | 3–9 kHz share before → after | RMS |
|---|---|---|---|
| GLASS ORBIT | 403.2 → 369.6 Hz (-8.3 %) | 0.037 % → 0.014 % (-62 %) | -14.24 dBFS |
| FIELD LINES | 278.4 → 257.8 Hz (-7.4 %) | 0.004 % → 0.001 % (-75 %) | -14.42 dBFS |
| RISING PHASE | 390.2 → 361.4 Hz (-7.4 %) | 0.013 % → 0.007 % (-46 %) | -14.26 dBFS |
| CRYSTAL BED | 436.6 → 397.5 Hz (-9.0 %) | 0.049 % → 0.017 % (-65 %) | -15.20 dBFS |
| SLOW CURRENT | 267.3 → 246.8 Hz (-7.7 %) | 0.005 % → 0.001 % (-80 %) | -14.72 dBFS |
| BRIGHT FIELD | 459.3 → 418.0 Hz (-9.0 %) | 0.048 % → 0.017 % (-65 %) | -15.53 dBFS |

Peaks stay at or below -3.01 dBFS, loop lengths are unchanged to the sample, and the
selftest's wrap/seam check passes for all six. The full method, the CALM comparison and
the exact filter/harmonic changes are in `docs\verify_music\SOFTENING.md`.

---

## Notes / limits

* The hard ceiling is **64 000** particles (`MAT_MAXP`); the boot default is the old
  comfortable **20 000** (`MAT_CAP_DEFAULT`).  The editable field, `--cap` and
  `--bench` can all use the full range; the live cap is additionally bounded by the
  selected world's density capacity (SMALL 7 000 / MEDIUM 28 000 / LARGE 64 000).
  At the ceiling the arrays are ~8 MB (particles, previous positions, grid items,
  bond slots, 4 MB bond pool), the pair pool is ~16 MB of pair tables plus 16 MB of
  per-thread body copies, and the ink canvas is at most 5.3 MB.  The 40 k selftest
  runs 77 k springs and saves/loads the world, so the raised ceiling is covered by
  tests rather than assumed.
* The **display always renders once per frame**.  A high RATE is a request, not a
  promise: when the next catch-up step would not fit the measured 14 ms CPU budget the
  scheduler drops it, the top bar says `(limited)` and the achieved steps/s is shown.
  This is what keeps the frame rate near 60 while the simulation runs as fast as the
  machine can.
* MAX PARTICLES / RECOMMENDED: the recommendation is measured at boot (cores, RAM,
  260 real steps (170-step warm-up + three 30-step blocks), ×1.40 compaction margin,
  14 ms physics budget).  On the development
  box it lands on 16 000; under sustained thermal load the same rule measures 12 000.
  That is the hardware responding, not a fixed number.  A configured cap above 1.25×
  the recommendation turns the value amber, and above 1.5× it turns red, is called out
  in a one-time boot warning + SETTINGS banner, and is still allowed.  The log is
  `verify\hw_calibration.txt` and `--hwinfo`.
* EXACT is the default and remains bit-identical (proved by the state hash); FAST is
  the block-parallel throughput mode and is *not* bit-identical.  Above 16 000
  particles FAST also trades the ink trails/bloom for the direct batched-quad LOD to
  keep the frame budget; EXACT and every world ≤ 16 k keep the full look.
* Speeds are clamped to 120 u/s so the grid + swept collision test can always see a
  collision; the EMIT SPEED slider tops out at 120 for the same reason.
* Temperature is a set point with no downward drag — fast material keeps its motion
  (persistence requirement), while slow/dissipating material is gently re-energised.
* No external assets, one window, offscreen framebuffer capture throughout. The
  soundtrack is synthesised at boot; there are no one-shot SFX, so the AUDIO group
  needs only volume, mute, auto-cycle and the MUSIC jukebox.  The rest of SETTINGS is
  interface, display and performance (QUALITY on web / MAX PARTICLES / CAP PRESETS /
  USE RECOMMENDED / SIM ACCURACY).
* `MATTER_EXACT_THREADS=8` keeps the archived exact round-scheduled experiment
  (bit-identical, slower); `MATTER_THREADS=8` is the environment equivalent of FAST's
  pool.  A release build without `-DMAT_ENABLE_THREADS=1` falls back to serial even if
  FAST is selected.
* GPU compute is not used: raylib 6.2 exposes no compute path, and the pair pass is
  branchy and strictly order-dependent, so a separate GL 4.3 compute context would be
  a high-risk rewrite for little expected gain.



## Brush sizes

One BRUSH value (1–64, default 8) is shared by every tool, shown in the bottom
bar and on the PHYSICS panel's BRUSH SIZE slider. The ring under the pointer
shows the real reach of the active tool (`brush_reach_world()` in `matter.c`,
the same function the input path uses):

* `[` / `]` step the value - linearly below 10, proportionally above - from
  **1** to **64**;
* **pour** emits `1 + brush²/8` particles (1 / 9 / 129 / 513 at brush 1 / 8 /
  32 / 64) but always scatters them inside the same ±2.4 u box; its ring is the
  fixed 2.8 u scatter reach, not the brush number;
* **wall paint** reaches `max(2, 2×brush)` world units and **erase**
  `max(4, 2×brush)`; at brush 1 that is 2 / 4 u (the painted block is 21 2-u
  cells, so brush 1 is not a single cell);
* the **blast** (right click / X) has radius `60 + 2×brush` world units
  (power 180), so it grows with the brush on top of a fixed 60 u core;
* the simulation RATE is on 9 / 0 (and the slider) - deliberately not on
  the bracket keys, which belong to the brush.

## Emergent phases

Bonds are no longer static. Each step, cold and slow neighbours **weld**
together (nucleation: the probability rises with pressure and falls with local
kinetic energy), and hot or overstretched bonds **break**. The result is a real
phase transition:

| temperature | what you see |
|---|---|
| low | particles nucleate into a lattice that grows and keeps its shape |
| medium | a gel: connected clusters that flow and rearrange |
| high | a gas: everything unbound and ballistic |

The DATA panel reports the order parameters - **PHASE**, **crystallinity**
(fraction of particles welded with three or more neighbours) and **mean
coordination** - so the state is measurable, not just a feeling.

`Matter.exe --phasetest` proves it headlessly: the same sample at heat 6 welds
to crystallinity 0.83 and reports SOLID, and at heat 200 melts to 0.02 and
reports LIQUID/GAS.

## Music and interface

The lab composes its own soundtrack at boot: six written themes, three moods -
**wondrous** (GLASS ORBIT, CRYSTAL BED: lydian and mixolydian, wide open
voicings), **relaxing** (FIELD LINES, SLOW CURRENT) and **inspiring** (RISING
PHASE, BRIGHT FIELD: rising fourths, anthemic). Each is a short diatonic piece
with one melody stated twice and answered. `M` mutes, `BKSP` skips, `,` goes back a
track, and the current track is named in the top bar.  SETTINGS > AUTO-CYCLE MUSIC
moves the rotation on by itself: OFF, every 60 s, every 120 s (the default) or after
each track ends.  A manual skip restarts the auto-cycle clock, and the timer keeps
running while muted, so toggling mute never leaves the setting in an odd state.

The title and pause menus also open the **MUSIC** jukebox: every generated track is
listed with its mood, BPM and length; the playing row is highlighted and the now-playing
panel shows the name, mood, BPM, length, position, loop state and auto-cycle state; a
description strip gives each track's character and its rotation slot; PREV / NEXT /
MUTE, the volume slider and the OFF / 60 S / 120 S / TRACK END chips are all mouse and
keyboard reachable.  The track table comes from `sim_music` accessors
(`sm_track_count`, `sm_track_name_at` / `_mood_at` / `_bpm_at` / `_length_at`,
`sm_track_index`, `sm_play_track`), so the screen cannot drift from the engine.

The high end was softened in 2.1 (the owner's "high tone synths … softened a bit"):
the bell octave harmonic and pad third harmonic were reduced, the lead/arp, phrase-bell,
intro-bell and ninth-pad low-pass corners were lowered, and the delay was made less
bright.  Normalisation now matches each track's pre-softening RMS (with a peak ceiling),
so the mix keeps its balance.  Measured with `docs\verify_music\analyze_music.py`, the
spectral centroid falls by 7–9 % and the 3–9 kHz share by 46–80 % on every track; the
before/after renders and the full table are in `docs\verify_music\`.

Panels are content-sized by default, toggled from the top bar, and now movable,
resizable and snapping; `F10` cycles the UI size
(85 % / 100 % / 115 % / 130 % / 145 %), the window is resizable and the pointer
is mapped into canvas space so controls stay under the cursor at any size.  Each
panel's own scale multiplies the UI size, and `SETTINGS > RESET LAYOUT` puts the
default columns back.
