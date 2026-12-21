# MATTER — project report

**A standalone 2-D particle-physics laboratory in C11 and raylib.**
Version 2.1 · 2026-10-20 · `build\Matter.exe`

This is the engineering report the owner asked for: what the program is, how it
plays, how the simulation and renderer work, what the interface contains, and the
numbers this machine actually measures.  It is written to be read top to bottom,
honest about what is fast and what is not, and precise enough to find the code.

> **2.1 addendum (music / pointer pass):** after this report was written, the MUSIC
> jukebox, exclusive pointer ownership for overlapping panels and the high-tone
> softening described in `README.md` and `docs\verify_music\REPORT.md` were added.
> A follow-up pointer pass then made the HUD bars selectively transparent: real bar
> controls keep their clicks, the rest of a bar falls through to a panel underneath,
> and a panel whose title is hidden behind a bar can be dragged out by its body
> (`docs\verify_drag\REPORT.md`).  The report's line counts and "not touched in this
> pass" notes refer to the earlier layout/settings passes.

> **Round-55 audit addendum (silent update):** a guide / preset / shortcut audit
> found and fixed one behaviour bug - RADIAL and VORTEX pours used a second
> independent random vector as their heading, so both behaved like CLOUD;
> `spawn_at()` now aims RADIAL along the spawn offset and VORTEX a quarter turn
> around it (measured radial 26.0 / tangential 0.0 for RADIAL, radial 0.0 /
> tangential 26.4 for VORTEX).  Stale text was corrected as well: the F1 card's
> `[ ] simulation rate` (it is brush size; rate is 9 / 0) and its pre-fix step
> timings, the brush paragraphs (pour = 1 + brush²/8 particles in a fixed ±2.4 u
> box; wall/erase reach 2×brush; blast radius 60 + 2×brush), the 260-step boot
> calibration count, and the neighbour window below (now ±2 cells = 5×5).  The new
> `tests\turn55_audit.c` probe (135 checks) is the evidence; see
> `docs\verify_turn55\REPORT.md` for the full claim checklist.

---

## Contents

1. [What MATTER is](#1-what-matter-is)
2. [How it plays](#2-how-it-plays)
3. [Codebase size and shape](#3-codebase-size-and-shape)
4. [Build](#4-build)
5. [How the simulation works](#5-how-the-simulation-works)
6. [How the rendering works](#6-how-the-rendering-works)
7. [The music engine](#7-the-music-engine)
8. [The interface](#8-the-interface)
9. [Measured numbers](#9-measured-numbers)
10. [Verification](#10-verification)
11. [Honest limits](#11-honest-limits)
12. [Appendix: file/line map and config format](#12-appendix)

---

## 1. What MATTER is

MATTER is a desktop particle laboratory.  It puts up to **64 000** interacting
particles in a 2-D world, lets you pour them, paint walls, blast them apart, weld
them into solids, heat them into gas, and tune the forces while it runs.  There is no
goal, no score and no level: it is a physical instrument you play with.

The forces are real pair interactions, not an animation:

* mass-weighted, momentum-conserving contact with restitution and Coulomb friction;
* inverse-square-ish charge with a smooth cutoff;
* soft pressure repulsion and liquid cohesion;
* spring bonds with a real degree limit (4 per particle), thermal nucleation and
  melting;
* a temperature set point that agitates but never damps motion to zero;
* gravity, wall paint, wrap, bounce and freeze as global toggles.

It is a standalone split from **PRIMORDIA**; the old LIFE automata engine and the
shared menu shell are gone.  There are no image, audio or font assets — the fonts are
loaded from Windows, the soundtrack is synthesised at boot, and every menu is drawn
with rectangles and text.

The default window is 1600×900, resizable, vsync, with a title screen in front of a
dimmed attract simulation.

---

## 2. How it plays

The flow is deliberately small:

```
TITLE ── PLAY ────────────────────────────────────────────────────────────┐
  │  SETTINGS   audio · interface · display · performance · layout         │
  │  GUIDE      every control and every slider, generated from the code   │
  │  CREDITS    the two co-designers + the craft notes                    │
  │  QUIT                                                                 │
  └───────────────────────────────────────────────────────────────────────┘
                                   │
                                   ▼
   PLAY:  pour (left drag) · paint wall (CTRL+drag) · erase (SHIFT+drag)
          blast (right click / X) · emit burst (V) · charge mix (P)
          emit pattern (J) · brush size ([ ]) · rate (9 / 0, RATE slider)
          physics: G gravity · L bonds · F freeze · B bounce · W wrap
          panels: F2/F3/F4 toggle · drag title · drag corner · SETTINGS >
          RESET LAYOUT · everything persists in matter.cfg
          views: wheel zoom · right/middle drag pan · O refit · F11 fullscreen
          ESC pause menu · SPACE pause · . single step · TAB performance
```

The default world (`CLOT`) starts as a compact droplet that breathes: cohesion and
pressure are balanced so it neither collapses nor evaporates.  `RAIN` drops a cloud,
`RING` spins an annulus, `EMPTY` gives a clean canvas for painting walls and pouring.
Three sizes (SMALL 512×288, MEDIUM 1024×576, LARGE 1536×864) change both the visible
area and the density capacity.

The satisfying loop is: pour → watch a droplet find a shape → turn BONDS on and watch
it weld → heat it and watch it melt → paint a bowl and let gravity collect it →
switch to EXACT/FAST and watch the performance story change.

---

## 3. Codebase size and shape

Line counts are `(Get-Content file).Count` on the final tree:

| file | lines | responsibility |
|---|---:|---|
| `src/main.c` | **3 107** | app shell: UI layout, panel draw/input, mode plumbing, title/menu actions, frame scheduler, screenshot tour, `--probe`/`--bench`/`--perf`, selftest, layout test, `main()` |
| `src/matter.c` | **3 107** | the engine: particle/bond state, spatial grid, pair forces, integration, thermal model, bond chemistry, ink canvas, bloom/LOD draw, panels, bar, save/load, hardware calibration |
| `src/menu.c` | **2 010** | title, pause, settings, guide, credits, the shared row/menu layout, `matter.cfg` load/save |
| `src/common.c` | **1 303** | RNG, camera, palettes, fonts, UI primitives, sliders, numeric field, movable/snapping panels, trace graph, framebuffer capture, bloom, high-resolution timer |
| `src/sim_music.c` | **572** | six-theme generative music, rendered to in-memory WAVs at boot |
| `src/matter.h` | 312 | engine types, caps and public API |
| `src/common.h` | 303 | shared types, `UiPanel`, `UiNumField`, panel-layout API |
| `src/sim_music.h` | 40 | music API |
| `src/menu.h` | 62 | menu screens and actions |
| **total** | **10 816** | **10 099 C + 717 header lines** |

Other numbers on the final build:

| artefact | size |
|---|---:|
| `build\Matter.exe` (static MinGW build, `-O2`, raylib/GL linked) | **1 943 488 bytes** (1.94 MB) |
| `README.md` | 927 lines |
| `docs\PROJECT_REPORT.md` | this file |
| `docs\verify_layout\` | this pass's evidence + `REPORT.md` |

Shape of the code (rough call graph):

```
main.c
 ├─ common.c   camera · fonts · ui widgets · panels · bloom · capture
 ├─ matter.c   Matter M (one static instance)  ← matter_state()
 │    ├─ build_grid() → pair_forces() → bond_forces() → integrate_and_bounds()
 │    │                 └─ dynamic_bonds() (second grid build) → thermal()
 │    ├─ matter_draw()  ink canvas · wall texture · bloom · bonds · LOD
 │    └─ matter_save/load()
 ├─ menu.c     menu_update()/menu_draw() → matter_param_info() for the guide
 └─ sim_music.c sm_update() (once per frame, never suspended by a menu)
```

The engine is one static `Matter M` (`src/matter.c:53`), not a scene graph.  There is
no allocation in the hot path: every array is allocated once at the ceiling in
`matter_init` (`src/matter.c:571`).

---

## 4. Build

Requirements: `C:\Dev\tools\w64devkit` (gcc 16.2.0) and
`C:\Dev\lib\raylib` (raylib 6.2 MinGW static).  `build.bat` runs:

```
gcc src\main.c src\common.c src\matter.c src\menu.c src\sim_music.c -o build\Matter.exe ^
    -std=c11 -O2 -Wall -Wextra -Wno-unused-parameter -DMAT_ENABLE_THREADS=1 ^
    -I C:\Dev\lib\raylib\include -L C:\Dev\lib\raylib\lib ^
    -lraylib -lopengl32 -lgdi32 -lwinmm -lole32 -static -mwindows
```

The final build is **warning-free** under `-Wall -Wextra`
(`docs\verify_layout\build_log.txt`).  `-DMAT_ENABLE_THREADS=1` compiles the worker
pool used by `SIM ACCURACY = FAST`; EXACT remains the serial path.

---

## 5. How the simulation works

### 5.1 Particle state and data layout

```
MatP  (32 bytes)                 MatBond (16 bytes)
┌────────────────────┐           ┌──────────────────────┐
│ x, y               │ position  │ a, b        int,int  │ particle indices
│ vx, vy             │ velocity  │ rest        float    │ spring rest length
│ mass, inv_mass     │ contact   │ pa, pb      uint8    │ slot in a/b bond list
│ rad                │ radius    │ pad         uint16   │
│ charge             │ -1..+1    └──────────────────────┘
└────────────────────┘
```

`MatP` is `src/matter.h:66`; `MatBond` is `src/matter.h:74`.  The `Matter` struct
(`src/matter.h:81`) owns flat arrays sized for `MAT_MAXP = 64 000`:

```
M.p         MatP[64000]          2.0 MB
M.px, M.py  float[64000] × 2     0.5 MB   (previous positions for wall recovery)
M.g_off     int[768*432 + 1]     1.33 MB  counting-sort offsets
M.g_cur     int[768*432]         1.33 MB  per-cell cursor
M.g_items   int[64000]           0.26 MB  particle index by cell
M.bond      MatBond[256000]      4.0 MB   4 bonds × 64k bodies
M.blist     int[64000*4]         1.0 MB   per-body bond ids
M.bdeg      uint8[64000]         64 KB    per-body degree
M.wall      uint8[768*432]       0.33 MB  2-unit wall paint cells
M.canvas    w*h*4                5.3 MB max  persistent ink canvas
```

The live cap `M.cap` is the configured `M.cap_want` clamped by the world's density
capacity (`matter_world_capacity`, `src/matter.c:153`): 0.0483 particles per unit²,
rounded to 1 000 → SMALL 7 000, MEDIUM 28 000, LARGE 64 000.  Lowering the cap
truncates the count and removes bonds that point at the removed tail
(`apply_cap_effective`, `src/matter.c:346`).

### 5.2 Creating a world

`matter_reset` (`src/matter.c:775`) does it in three phases:

1. **Positions only.**  CLOT: a disc of radius `sqrt(n / (0.55π))` with a vertical
   squash; RAIN: a top cloud; RING: an annulus.  Velocities stay zero.
2. **Relax the packing.**  `relax_packing(8)` (`src/matter.c:695`) runs 8
   position-only overlap iterations, then `settle_packing(18)`
   (`src/matter.c:741`) runs the *real* integrator with velocity ×0.45 and no thermal
   kicks so the world finds its own equilibrium spacing.  Doing this before assigning
   velocities is what stops a fresh pour from behaving like a pressure bomb.
3. **Assign persistent motion.**  Every particle gets a random heading at
   `max(emit_speed,14)` × [0.85, 1.15], or the RAIN/RING pattern.  If BONDS is on,
   `matter_weld_bonds()` welds the initial network.

### 5.3 The neighbour grid (no O(n²))

Every step builds a counting-sorted uniform grid with cell size **2 world units**
(`build_grid`, `src/matter.c:555`):

```
cell_of(x,y) = clamp(y/2, 0, 431) * 768 + clamp(x/2, 0, 767)

1. zero 768*432+1 offsets
2. count cells
3. prefix sum                     g_off[c+1] += g_off[c]
4. copy offsets to cursors
5. scatter particle ids           g_items[g_cur[cell]++] = i
```

The pair pass (`pair_forces`, `src/matter.c:1642`) visits each particle's ±2-cell
(5×5) neighbourhood (GRID_SPAN 2, widened by the neighbour-window fix) and only pairs
with `j > i`, so every pair is considered once.  Typical
density is ~31 candidate visits per particle at 12 000, and the swept radius
(`SWEEP_RC = 4`) screens most of them before any square root.

### 5.4 The pair-force loop

For a candidate pair `(a,b)`, `d2 = dx² + dy²`; if `d2 > 16` it is skipped.  Outside
the charge range (`d > 2.4`) only the swept collision test runs.  Inside, the loop
does, in order:

| stage | formula / code | what it does |
|---|---|---|
| **contact** | soft-sphere penalty `dv = 700 · overlap · m_eff · dt`, then restitution impulse `jn = -(1+e)·v_n/w_sum`, then friction `jt` clamped by `μ·jn` | momentum-conserving bounce + grip; no position teleports |
| **dashpot** | `dv = 14 · m_eff · v_rel_n · dt`, capped ±1.2 | damps compression waves without killing rigid drift/spin |
| **bond hold** | `hold = 0.22` if both bodies bonded, else 1 | the spring network carries the load, so bulk pressure/charge is attenuated |
| **pressure** | `dv = 1.8·pressure · hold · (1 - dsub/2) · m_eff · dt` | soft density repulsion for `d < rsum+2` |
| **cohesion** | `dv = 2.6·cohesion · hold · ramp · (1 - dsub/3) · m_eff · dt` | attraction just outside contact, peak ~0.8 units |
| **charge** | `F = 1.3·charge_str · hold · ramp · q_a q_b / (d²+0.8) · (1-d/2.4)²` | inverse-square-ish with smooth cutoff |

`contact_impulse_v` is `src/matter.c:1096`; the swept test is
`src/matter.c:1126`.  The swept test solves the closest approach in one step
(`t = -(d·Δv)/|Δv|²`), so a fast pair that would tunnel is still resolved.  Speeds are
clamped to **120 u/s** (`VMAX`, `src/matter.c:72`), which makes that test reliable.

Important detail: the pair loop keeps `a`'s velocity in registers for the whole cell
scan and writes it back after the scan; everything is FP-identical to the archived
build (the state hash is used as the regression proof in
`docs\verify_perf\state_hash.c`).

### 5.5 Integration, walls and bounds

`integrate_and_bounds` (`src/matter.c:1923`) is symplectic Euler at a fixed
`DT = 1/60 s`:

```
v += gravity if enabled
sub = 1 + (int)(|v|·DT), capped 8      // fast particles substep
for k in sub:
    x += vx·(DT/sub); y += vy·(DT/sub)
    bounds_one()                        // bounce / stick / wrap
speed_clamp(120)
```

`bounds_one` (`src/matter.c:1890`) handles the outer world bounds (bounce off, stick
with `v=0`, or wrap into a torus) and then asks `wall_at()` whether the particle is
inside painted wall.  `resolve_wall` (`src/matter.c:1847`) finds the nearest free side
of the wall cell, pushes the particle out, applies restitution along the normal and
half the friction tangentially.  If a particle is fully enclosed it is restored from
its previous position with a small random offset and bounced (a safety net; the paint
brush erases particles it touches, so it is rare).

### 5.6 Bonds and the spring model

Bonds are **real constraints**, not drawn lines.  `bond_add`
(`src/matter.c:477`) stores an edge plus its slot in each endpoint's 4-slot list;
`bond_remove` (`src/matter.c:493`) is O(1) with slot swapping.  A bond's rest length
is created just above contact (`min(d, rsum+0.9)`, floor `rsum+0.28`, cap 2.6), so
welded matter relaxes into an open soft solid instead of a jammed pile.

`bond_forces` (`src/matter.c:1815`) is a damped central spring:

```
K    = 60 + 3.4 · bond_stiffness
f    = K · m_reduced · clamp(d - rest, -1, 2)
f   += 6 · m_reduced · v_rel_n            // BOND_DAMP: central viscosity
v_a += n · f·dt / m_a
v_b -= n · f·dt / m_b
snap when d > 4·rest + 3 or d < 0.18·rest
```

Because the spring and its dashpot are central, total momentum **and angular
momentum** are conserved: a bonded cluster keeps its drift and spin and does not fall
asleep, while internal stretch/compression jiggle settles.  The selftest gives a
16×16 bonded lattice a rigid drift + spin and checks speed, momentum, angular
momentum, rotation and bond survival after 600 steps.

Bond chemistry (`dynamic_bonds`, `src/matter.c:923`) runs every step when BONDS is on,
sampling `count/6` attempts.  A pair can weld if it is within 2.6 units, the bodies
are not already at degree 4, and the local kinetic energy is low;
`bond_p = (1-t)·(0.25+pressure/200)·0.10`.  Above `t = heat/200 > 0.35`, bonds break
with probability `(t-0.35)·0.008` per sampled bond.  That is the real phase
transition: cold → lattice, warm → gel, hot → gas.

### 5.7 Thermal dynamics and the phase order parameters

`thermal` (`src/matter.c:1955`) never damps toward zero:

* every particle's heading is random-walked by `jitter = 0.010 + 0.045·heat/200`
  radians per step, with a small-angle rotation (speed unchanged);
* the ensemble mean speed is compared to the set point `vt = 0.2·heat`;
* if `mean < vt`, all velocities are scaled by `1 + (vt/mean - 1)·0.12`, capped at
  1.35 per step.  If the world is frozen (`mean < 0.05`), thermal motion is seeded
  instead of scaling zero.

So a fast cluster keeps its speed (persistence), a dissipating cloud is gently
re-energised, and `TEMPERATURE = 0` switches the thermostat off completely.

`matter_stats_tick` (`src/matter.c:2104`) runs 4×/second and produces the order
parameters:

```
crystallinity = fraction of bodies with bdeg >= 3
mean_coord    = mean bdeg
phase:  3 SOLID  if crystallinity > 0.55
        2 GEL    if crystallinity > 0.22
        1 LIQUID if mean_coord > 0.35
        0 GAS    otherwise
mean bond strain = mean(|d - rest| / rest)
```

These are shown live in the DATA panel and proved by `--phasetest` (cold heat 6 →
crystallinity 0.833 / SOLID; hot heat 200 → 0.021 / LIQUID).

### 5.8 The brush and the emitters

One `M.brush` value (1–64, default 8) is shared by every tool; the bracket keys step
it and the ring under the pointer shows the real reach of the active tool
(`brush_reach_world`, `matter_brush_step`): wall paint 2×brush (min 2 u), erase
2×brush (min 4 u), pour a fixed 2.8 u scatter ring while its particle count is
`1 + brush²/8`, blast radius `60 + 2×brush`.

* **Pour** (`spawn_at`, `src/matter.c:982`): spawns particles in a small ±2.4 u box with
  speed `emit_speed` × [0.85,1.15].  Four patterns rotate the direction: CLOUD
  (random), RADIAL (outward from the pour point), VORTEX (tangential to it) and DRAG
  (follow the pointer delta).  Charge is MIX (random ±1), (+) or (−).  (Round 55:
  RADIAL/VORTEX used a second independent random vector before this fix.)
* **Wall paint** (`matter_paint_wall`, `src/matter.c:1072`): writes the 2-unit wall
  cells in the brush disc, marks the wall texture dirty, and *erases* particles the
  same stroke touches, so painting a bowl does not leave matter inside the wall.
* **Erase** (`matter_erase_at`, `src/matter.c:1063`): removes particles in the disc and
  fixes up bonds.
* **Blast** (`matter_blast`, `src/matter.c:1048`): radial velocity impulse falling
  linearly to zero at the radius the caller passes - X and right click use
  `60 + 2×brush` with power 180.

Poured particles weld automatically when BONDS is on (`bond_particle_to_neighbours`,
`src/matter.c:883`), limited to 2 bonds per pour so a new drop does not instantly
jam into a solid.

### 5.9 Time scaling and the frame-budget scheduler

`TIME SCALE` (1–400 %) is **steps per rendered frame**, not a change to `DT`.
`advance_sim` (`src/main.c:550`) is the whole policy:

```
acc += dt · 60 · rate
if acc > 4: acc = 4                  // never chase more than 4 steps
if acc < 1: return                   // render only
budget = 14 ms - draw_EMA - UI_EMA, min 2.5
first step always runs
after each step:
    if acc < 1: stop
    if ran >= requested: stop
    next_est = max(step_EMA, last_step)
    if spent + next_est > budget: limited = true; stop
```

The display always renders exactly once per frame.  A rate the machine cannot sustain
is reported in the top bar as `(limited)` and the achieved steps/s is shown; the frame
rate does not collapse.  The EMAs (`g_step_ema_ms`, `g_draw_ema_ms`,
`g_ui_ema_ms`) are also what the TAB overlay prints.

### 5.10 EXACT vs FAST

**EXACT** (default) is the single-threaded pair pass above.  It is bit-identical to
the archived build and is the reference implementation.

**FAST** (`SIM ACCURACY = FAST`) uses the block-parallel worker pool compiled with
`-DMAT_ENABLE_THREADS=1`:

* `block_parallel_step` (`src/matter.c:1404`) gives each thread an equal contiguous
  slice of `i`, a private copy of the body array, and replays the serial inner loop;
* `block_merge` (`src/matter.c:1377`) sums the per-body deltas in thread order and
  applies **block-Jacobi under-relaxation `alpha = 0.5`** (`MATTER_BLOCK_ALPHA`
  overrides it).  Without the 0.5 the stale-velocity contacts heat the packing by
  ~40 %;
* it is run-to-run deterministic for a fixed thread count, but **not bit-identical**
  to EXACT: the impulse order differs.

Below `MAT_PAIR_MIN = 4000` particles FAST falls back to serial, so a 3 k FAST run is
effectively EXACT (this is why 3 k FAST is slightly *slower* than 3 k EXACT in the
tables: the pool start/teardown is real).  Above **16 000** particles in FAST the
renderer also switches to the direct batched-quad LOD (section 6.4).

There is a third, archived path: `MATTER_EXACT_THREADS=8` schedules pairs in exact
dependency rounds (`round = max(last[i],last[j])+1`) to reproduce the serial
arithmetic bit-for-bit.  It is correct but slower on dense worlds (~3 500 barriers per
step) and is kept only as reproducible evidence; it is not a production mode.

---

## 6. How the rendering works

### 6.1 The ink canvas

The world is not drawn as particles into the frame.  It is drawn into a **persistent
ink canvas** at world resolution (512×288 … 1536×864, 4 bytes/pixel) and that canvas
is uploaded as a texture and drawn additively every frame.  This is what gives trails:
every frame fades the previous ink slightly and adds new ink at the current positions.

`matter_paint_canvas` (`src/matter.c:2310`):

1. **Fade** (`canvas_fade`, `src/matter.c:2217`): `v' = v - (v>>4) - (v>0)`, exactly
   the old per-pixel formula, precomputed into a 256-entry LUT.  The inner loop is
   three loads and three stores, unrolled four pixels at a time.  With FREEZE on the
   canvas is cleared instead (a frozen world should not smear).
2. **Splat** (`canvas_splat`, `src/matter.c:2239`): the default DOTS style is one
   bounds check and five direct `canvas_put` stores (centre + 4-neighbour cross), no
   `canvas_add` call per tap.  The other styles (SQUARES, RINGS, SOFT) use the
   generic bounded writer.  Colour is the charge tint from the active palette.
3. **Upload**: the texture is allocated at the live world size, so a 1024×576 world
   uploads 2.4 MB instead of the old fixed 5.3 MB.  Filtering is POINT when `GLOW = 0`
   (crisp mode) and BILINEAR otherwise.

### 6.2 The wall layer

Painted walls are a separate 768×432 RGBA texture rebuilt only when
`wall_dirty` (`wall_rebuild`, `src/matter.c:2156`) and drawn under the ink.  Each
wall cell becomes a 2×2 world-unit block, so the paint is chunky and readable.

### 6.3 Bloom

`GLOW` is a two-level additive halo over the ink canvas (`common.c:1235`,
`common.c:1295`):

```
half-res  = ¼ box average of the canvas
quarter-res = ¼ box average of the half
alpha = 235 · (GLOW/100)^1.85          // exactly 0 at GLOW 0
quarter drawn at 1.02× size, alpha × ⅔
```

The downsample is refreshed every second frame after the first two (visually
identical at 60 fps, halves the cost).  The curve starts at zero, so `GLOW = 0` is
perfectly crisp and low values do not jump.

### 6.4 FAST LOD above 16 000

In FAST above 16 000 particles `matter_draw` replaces the canvas + bloom with
`draw_particles_batch` (`src/matter.c:2358`): one raylib immediate-mode additive quad
batch, one logical draw call (split internally only when the vertex buffer fills).
Trails are traded for headroom.  EXACT and every world ≤ 16 k keep the full ink/bloom
look.  The switch clears the canvas on transition so old trails do not pop.

### 6.5 Bonds and the brush cursor

Bond lines are a single `rlBegin(RL_LINES)` batch, capped at 32 000 visible bonds
(`draw_bonds`, `src/matter.c:2384`).  Alpha rises with bond strain, so a stretched
network glows.  The brush circle is drawn in screen space under the pointer unless
the pointer is over UI.

### 6.6 Camera, letterbox and capture

`Cam` (`common.h:49`) maps world units to screen pixels with `zoom` and a centre;
`cam_fit_zoom` fits a world into a viewport with a margin.  The app fits the world
between the top and bottom bars (`app_cam_fit`, `src/main.c:105`), centred and
letterboxed when the window aspect differs, and re-fits on world-size changes,
startup and window-resizes.

Everything is rendered into an offscreen `RenderTexture2D` at canvas size and then
blitted letterboxed to the window (`render_frame`, `src/main.c:471`).  Screenshots
(`ui_capture`, `common.c:1198`) therefore read the framebuffer, not the swap chain, so
they are byte-exact and independent of the window manager.  The same framebuffer is
why `--shots` and `--probe` can run with a hidden window.

---

## 7. The music engine

`sim_music.c` (572 lines, not touched in this pass) composes six written themes at
boot and renders them to 16-bit stereo WAVs in memory; there are no audio assets.
Three moods:

* **wondrous** — GLASS ORBIT, CRYSTAL BED (lydian / mixolydian, wide voicings);
* **relaxing** — FIELD LINES, SLOW CURRENT;
* **inspiring** — RISING PHASE, BRIGHT FIELD (rising fourths, anthemic).

Each is a short diatonic piece with one melody stated twice and answered.  The
playback is a memory WAV loop (sample-exact: the bar grid closes and the effect tail
is folded back into the head).  `M` mutes, `BACKSPACE` skips, `,` goes back, and
SETTINGS > AUTO-CYCLE MUSIC moves on by itself: OFF / 60 s / 120 s / after each track
ends.  A manual skip restarts the auto-cycle timer so the two never fight, and the
timer keeps running while muted.  `sm_update()` is called every frame, including while
a menu is open, so the soundtrack never stops for a menu.

---

## 8. The interface

### 8.1 The play frame

```
┌────────────────────────────────────────────────────────────────────────────┐
│ MATTER  particle physics laboratory   [DATA][PHYSICS][WORLD][THEME][HELP]   │ top bar
│                                              [MENU]     live telemetry →     │ 64 px
├──────────────┐                                                ┌─────────────┤
│ DATA         │                                                │ PHYSICS     │
│ particles    │                                                │ 12 sliders  │
│ mean speed   │                  world canvas                   │             │
│ steps/s      │                                                ├─────────────┤
│ bonds/strain │                                                │ WORLD       │
│ PHASE + bar  │                                                │ style/world │
│ crystallinity│                                                │ size        │
└──────────────┘                                                └─────────────┘
│ GRAVITY BONDS FREEZE WRAP BOUNCE  EMIT  CHARGE  RESET   BRUSH   RATE     │ bottom bar
└────────────────────────────────────────────────────────────────────────────┘
```

The top bar holds the branding, the three panel toggles, THEME, HELP, MENU and three
live lines (fps/particles/steps, seed/bonds/world/accuracy/cap, key hints).  The
bottom bar holds the five physics toggles, EMIT pattern, CHARGE mix, RESET, the RATE
slider and the brush hint.

### 8.2 Panels: measured, movable, resizable, snapping

Panels are content-measured every frame (`matter_measure_window`,
`src/matter.c:2621`); there are no fixed rectangles.  The default layout anchors DATA
left and PHYSICS/WORLD right, with WORLD falling back under DATA if the right column
overflows.  Version 2.1 makes them the owner's:

* drag the title bar to move (dotted grip);
* drag the bottom-right grip to scale the panel and its content 0.85–1.50×;
* snap to canvas edges, HUD bars and the other panels' edges/midlines (11 px magnet),
  with a guide line while dragging;
* `-`/`+` still collapses/expands;
* `CTRL+TAB` / `CTRL+arrows` / `CTRL+SHIFT+←→` or `CTRL+PAGEUP/DOWN` / `CTRL+ENTER`
  for the same operations from the keyboard;
* position, scale and collapse persist in `matter.cfg`; SETTINGS > RESET LAYOUT
  restores the default columns.

The in-game `UI SCALE` multiplies the per-panel scale, and all pointer input goes
through `ui_mouse()` (the canvas mapping), so controls stay under the cursor at any
window size.

### 8.3 Menus

| screen | contents |
|---|---|
| **TITLE** | drawn wordmark + animated orbit mark, two-line tagline, PLAY / SETTINGS / GUIDE / CREDITS / QUIT, one-line descriptor per row, current track and version in the footer |
| **PAUSE** | RESUME / SETTINGS / GUIDE / RESTART / QUIT TO TITLE + live particle/bond/phase counts |
| **SETTINGS** | AUDIO (volume, mute, auto-cycle), INTERFACE (UI scale, theme), DISPLAY (fullscreen, frame limit), PERFORMANCE (editable MAX PARTICLES, CAP PRESETS, USE RECOMMENDED, SIM ACCURACY), SYSTEM (RESET DEFAULTS, RESET LAYOUT, BACK) |
| **GUIDE** | two-column scrollable field guide; the 12 slider entries are generated by `matter_param_info()` from the same `PARAMS` table the PHYSICS panel draws, so the wording cannot drift |
| **CREDITS** | the co-designers and programmers — **DeepSeek V4.1 Flash 1017** (17 Oct – 14 Dec 2026) and **DeepSeek V4.1 Flash 1214** (14 Dec 2026 – present); each usage date is shown as a smaller second line under its name (built with DeepSeek Harness — co-wrote the simulation, UI, music engine and tests with the owner), then ArcNovaOfficial — concept, direction, playtesting and design — plus engine, interface, generative music, toolchain, words and thanks (turn-50: dated credit lines, SETTINGS became a two-column card page; turn-51: extra visual-polish pass over the title, panels, controls, DATA speed graph, bars and dialogs, and a 5-theme + 4-particle-style QA sweep — see docs\verify_turn51\REPORT.md; turn-52: un-suffixed first DeepSeek row removed — only the dated 1017 and 1214 builds remain, desktop row pitch 46 px / Android 72 dp, UI-scale overlap fixes and wide two-column PHYSICS auto layout — see docs\verify_turn52\REPORT.md) |

Every list supports mouse hover/click, UP/DOWN, ENTER and ESC; the settings sliders
support drag, wheel and LEFT/RIGHT.  MAX PARTICLES is a real numeric text field
(`UiNumField`, raylib-free so `--numtest` drives the same state machine): digits only,
6 characters, caret, BACKSPACE/DELETE, ENTER commits and clamps to 3 000–64 000, ESC
cancels.  Values above 1.25× the boot-measured recommendation turn amber; above 1.5×
they turn red and a one-time banner explains the fps risk.

### 8.4 Configuration

`matter.cfg` lives next to `Matter.exe` and is written on BACK/quit and read at boot:

```
music_volume=9
music_muted=0
music_autocycle=120
ui_scale=100
theme=3
fullscreen=0
fps_limit=60
max_particles=40000
sim_accuracy=0
panel_data=204.00,238.00,1.2500,0,1      # x,y,scale,collapsed,placed
panel_phys=1318.25,64.00,1.1500,1,1
panel_world=1359.00,101.60,1.0000,0,0
```

The parser is backward compatible: scalar keys are integers, `panel_*` records are
comma lists tested before the integer path, unknown keys are ignored, and an old file
without panel lines boots into the default columns.

---

## 9. Measured numbers

Machine: **Intel Core Ultra 7 255U**, 12 physical / 14 logical cores, 32 GB RAM,
Windows 11, gcc 16.2.0 `-O2`, raylib 6.2 static.  The machine turbos and thermally
throttles by roughly 5–20 % between runs, so treat the absolute times as this
session's answer, not a constant.  Raw reports are in `docs\verify_layout\`.

### 9.1 Step throughput (headless, 300 timed steps after warm-up, CLOT)

| particles | world | EXACT ms/step | EXACT steps/s | FAST ms/step | FAST steps/s |
|---:|---|---:|---:|---:|---:|
| 3 000 | 512×288 | 1.96 | 512 | 1.96 | 510 (serial fallback) |
| 12 000 | 1024×576 | 6.92 | 145 | 3.51 | 285 |
| 20 000 | 1536×864 | 11.18 | 89 | 5.89 | 170 |
| 40 000 | 1536×864 | 22.97 | 44 | 11.92 | 84 |

Bonded 12 000 (23 221 springs): EXACT 5.89 ms / 170 steps/s, FAST 3.43 ms / 292 steps/s.
The pair pass is **90–96 %** of a step in every case; grid build is 2–8 %, integration
2–4 %, thermostat 0.4–1 %.

### 9.2 Frame time (hidden 1600×900 window, 90 frames, mean / p95)

| particles | accuracy | fresh frame | fps | sustained 100 % | fps | render-only |
|---:|---|---:|---:|---:|---:|---:|
| 20 000 | EXACT | 12.30 / 13.73 ms | 81.3 | 16.56 / 17.69 ms | 60.4 | 2.15 ms |
| 20 000 | FAST | 6.88 / 8.13 ms | 145.3 | 8.34 / 9.65 ms | 120.0 | 1.54 ms |
| 40 000 | EXACT | 24.84 / 29.10 ms | 40.3 | 36.95 / 41.38 ms | 27.1 | 2.71 ms |
| 40 000 | FAST | 15.99 / 19.98 ms | 62.5 | 19.20 / 21.49 ms | 52.1 | 2.83 ms |

"Sustained 100 %" is the `--ratesweep` block at 100 % after the scheduler has settled.
The max sustainable rate under a p95 ≤ 16.67 ms rule was **~107 % (64 steps/s)** for
20 k FAST and **below 100 %** for the other three: at 20 k EXACT one settled step plus
draw is just over the frame (p95 17.69 ms); at 40 k both modes are over (FAST is
~52 fps).  The display never freezes at 400 %; it renders once per frame and reports
`(limited)`.

Frame split at 20 000 EXACT: physics 13.97 ms, draw 2.13 ms, UI 0.19 ms, present
0.07 ms.  Draw split: fade 0.96 / splat 0.24 / upload 0.42 / bloom 0.48 ms.  FAST
20 k: physics 6.48, draw 1.50, UI 0.20, present 0.06 ms (LOD batch; canvas and bloom
are zero).  40 k FAST: physics 15.63, draw 3.15 ms.

### 9.3 Memory at the 64 k ceiling

| block | bytes |
|---|---:|
| particles (64 000 × 32 B) | 2 048 000 |
| previous positions (2 × 64 000 × 4 B) | 512 000 |
| grid offsets + cursors (768×432+1 ints ×2) | 2 654 212 |
| grid items (64 000 ints) | 256 000 |
| bond pool (256 000 × 16 B) | 4 096 000 |
| bond lists + degrees | 1 088 000 |
| wall paint + wall RGBA | 1 658 880 |
| ink canvas (1536×864×4, max) | 5 308 416 |
| **core + canvas** | **≈ 17.6 MB** |
| FAST pair table (4 × 1 000 000 ints) | 16 000 000 |
| FAST round arrays + last-round | ≈ 1.8 MB |
| FAST per-thread body copies (9 × 2 048 000) | 18 432 000 |
| **with FAST (9 threads)** | **≈ 54 MB** |

GPU textures add ≈ 8 MB (ink + wall + two bloom levels).  The arrays are sized for
64 000 up front; the live cap only changes how many are used.

### 9.4 Build

`build.bat` as in section 4 → `build\Matter.exe`, **1 943 488 bytes**, zero warnings.
A full `--selftest` takes ~65–90 s on this machine (it includes the 40 k and 64 k
ladder cases); `--layouttest` takes ~0.02 s; `--shots` ~35 s; `--perf 300` ~1 min.

---

## 10. Verification

| command | what it proves | result |
|---|---|---|
| `--selftest` | 174 assertions: worlds/presets, camera fit/letterbox, collisions (momentum, restitution, walls, no tunnelling), charge, bonds/springs, bonded-cluster persistence, no hidden damping, pressure, stability, save/load, glow curve, particle cap, cap ladder, 40 k + 77 k bonds, numeric field, **panel layout** | PASS, exit 0 |
| `--layouttest` | 21 assertions: drag to all four edges, resize content scale/clamps, snap to another panel's edge + midline + HUD bar with guide, persistence round-trip, RESET LAYOUT, mouse mapping, UI-scale composition | PASS, exit 0 |
| `--numtest` | 19 assertions on the shipped `UiNumField` state machine | PASS, exit 0 |
| `--phasetest` | cold → crystallinity 0.833 / SOLID; hot → 0.021 / LIQUID | PASS, exit 0 |
| `--shots` | 30 hidden-window screenshots incl. the panel-layout and tool shots | exit 0 |
| `--bench`, `--perf`, `--probe` | throughput, per-phase breakdown, frame-time split | exit 0 |
| interactive `drive_layout.ps1` | real mouse drag/resize/snap guide, keyboard layout, RESET LAYOUT, config persistence across restart | exit 0, 11 captures |

Determinism is unchanged by this pass: the physics, constants and save format were
not touched.  The historical state hash (`047ba00a747de58c` / `382785b367d71bb8`)
still applies to the EXACT pass.

---

## 11. Honest limits

* **40 k is not a 60 fps world.**  EXACT needs ~23 ms per step and FAST ~12 ms; the
  frame probe sees 27–40 fps EXACT and 52–62 fps FAST.  The cap exists so the owner
  can choose that, and the top bar says `(limited)` instead of hiding it.
* **FAST is a throughput mode, not a determinism claim.**  It is reproducible for a
  fixed thread count but its trajectory hash differs from EXACT by design.
* **The pair pass is the ceiling.**  90–96 % of a step is the branchy, order-dependent
  neighbour loop.  The archived experiments (exact round scheduler, block pool, SIMD
  packing, PGO) either did not speed it up or changed the result; GPU compute remains
  out of scope for raylib 6.2's GL path.
* **Temperature is a set point, not thermodynamics.**  It random-walks headings and
  re-energises a slow ensemble; it deliberately has no downward drag, because
  persistence was a requirement.
* **Panel positions are saved in canvas pixels**, then clamped into a smaller window;
  they are not proportionally rescaled.  A layout saved at 1600×900 restores exactly
  at 1600×900 and stays on-screen at other sizes.
* **The guide is long and scrollable.**  It is generated from the same `PARAMS` table
  as the panel, which is the point, but it is a page of prose, not a tutorial flow.
* **Synthetic input is machine-dependent.**  The interactive scripts use
  `PostMessage`; mouse messages worked in this run, and keyboard hooks are the
  fallback.

---

## 12. Appendix

### 12.1 File/line map

| topic | location |
|---|---|
| particle / bond / engine structs | `src/matter.h:66`, `:74`, `:81` |
| caps and world constants | `src/matter.h:17-37`, `src/matter.c:61-81` |
| hardware detection + recommendation | `src/matter.c:170`, `:232` |
| cap model / density capacity | `src/matter.c:153`, `:346`, `:363` |
| neighbour grid | `src/matter.c:555` |
| lifecycle / presets | `src/matter.c:571`, `:775`, `:853`, `:875` |
| relax / settle | `src/matter.c:695`, `:741` |
| spawn + brush emitters | `src/matter.c:663`, `:982` |
| bond add/remove/weld/chemistry | `src/matter.c:477`, `:493`, `:923`, `:973` |
| contact impulse / swept test | `src/matter.c:1096`, `:1126` |
| pair forces | `src/matter.c:1642` |
| bond spring forces | `src/matter.c:1815` |
| walls / bounds / integration | `src/matter.c:1847`, `:1890`, `:1923` |
| thermostat | `src/matter.c:1955` |
| step + phase profiler | `src/matter.c:2007`, `:2050` |
| statistics / order parameters | `src/matter.c:2104` |
| ink fade / splat / upload | `src/matter.c:2217`, `:2239`, `:2310` |
| LOD / bonds / full draw | `src/matter.c:2358`, `:2384`, `:2430` |
| PARAMS slider table | `src/matter.c:2509` |
| panel measure/draw/input, bar | `src/matter.c:2621`, `:2737`, `:2785` |
| save / load | `src/matter.c:2986`, `:3017` |
| camera / UI scale / mouse mapping | `src/common.c:55-104`, `:219-231`, `:32` |
| panel geometry + drag/resize/snap | `src/common.c:616`, `:680`, `:861`, `:872`, `:908` |
| panel persistence / reset | `src/common.c:756`, `:774`, `:791`, `:811` |
| bloom | `src/common.c:1235`, `:1295` |
| layout / panel draws | `src/main.c:167`, `:344` |
| render frame | `src/main.c:471` |
| frame scheduler | `src/main.c:550` |
| layout keyboard | `src/main.c:625` |
| tour / probe / bench / perf | `src/main.c:841`, `:1122`, `:1316`, `:1422` |
| layout suite / selftest | `src/main.c:1792`, `:1972` |
| CLI / main | `src/main.c:2790` |
| config load / save | `src/menu.c:475`, `:550` |
| menu builders | `src/menu.c:688` (title), `:719` (settings), `:796` (guide), `:779` (credits) |
| settings input / guide / credits draw | `src/menu.c:1777`, `:1497`, `:1593` |
| music | `src/sim_music.c:463`, `:524`, `:554` |

### 12.2 Config keys

```
music_volume      0..12
music_muted       0/1
music_autocycle   0 | 60 | 120 | -1 (track end)
ui_scale          85..145 (%)
theme             0..4 (ABYSS EMBER MATRIX NEON CANDY)
fullscreen        0/1
fps_limit         60 | 120 | 144 | 0 (vsync)
max_particles     3000..64000 (configured; live cap also bounded by the world)
sim_accuracy      0 EXACT | 1 FAST
panel_data        x,y,scale,collapsed,placed
panel_phys        x,y,scale,collapsed,placed
panel_world       x,y,scale,collapsed,placed
```

### 12.3 World presets

```
CLOT    12 000 × area factor, a squashed droplet in the middle
RAIN     9 000 × area factor, a cloud in the top third
RING     8 000 × area factor, an annulus with tangential velocity
EMPTY        0, a clean canvas
SMALL  512×288   MEDIUM 1024×576   LARGE 1536×864
```

Particle styles: DOTS, SQUARES, RINGS, SOFT (pixel size 1–4).  Emit patterns: CLOUD,
RADIAL, VORTEX, DRAG.  Themes: ABYSS, EMBER, MATRIX, NEON, CANDY.

### 12.4 Turn-56: in-game software cursor and desktop resolution audit

**Software cursor (desktop native only).**  The F11 pointer is now drawn by the game
itself.  `draw_soft_cursor()` (`src/main.c:2298`) paints a white arrow with a dark
ink keyline and a small cyan atom accent (ring + nucleus + two electrons) at
`GetMousePosition()`; `swcursor_scale()` (`:2277`) follows `ui_s()` in
[0.90, 1.60] (22 px tall at 1600×900, 29 px at 1920×1200 @ 100 %, capped at
1.60×).  The call is the last thing rendered into the UI target
(`render_frame()`, `:2477`) — above menus, scrims, panels, F1 help, toasts and the
TAB overlay — so it is part of the presented frame in windowed and F11 borderless
fullscreen and appears in F12 captures.  `soft_cursor_sync()` (`:2345`) hides the
OS arrow with `HideCursor()` while the window has focus (no `DisableCursor`, no
mouse lock, input mapping untouched), `soft_cursor_enable()` (`:2366`) restores
`ShowCursor()` on exit / focus loss, and `soft_cursor_reassert()` re-applies the
hidden mode after F11 / SETTINGS > FULLSCREEN switches.  Web and Android compile
the block out.

**Resolution adaptability fixes.**  `tests/turn56_audit.c` renders every screen at
20 desktop sizes × 5 UI SCALEs (800×480 … 3840×2160, 3440×1440, 900×1200 portrait;
auto + owner saved-placed lab; F1 help; settings + numeric editor) and runs 4800
geometry checks.  At 900×1200 with UI SCALE 115–145 % it exposed narrow-portrait
overflows which are fixed: `settings_s()` (`src/menu.c:147`) width-fits the
two-column page and label/value rows + footnote/hint/banner + MAX PARTICLES
warnings shrink-to-fit via `fit_px()` (`:454`); `music_s()` (`:2754`) width-fits
the transport row and the blurb/footer lines shrink-to-fit; `credits_s()`
(`:2593`) measures the wrapped CREDITS content and fits the page scale like the F1
card; `guide_s()` (`:425`) now uses the same width-guarded base scale as the rest
of the UI (it was 1.333× vs 1.0× on 900×1200) and the guide intro wraps;
`title_geom()` (`:1217`) includes the footer strip in its fit cap (the focus
description touched the footer rule at 800×480 / 1024×576@145 %); the title
reticle is skipped when its caption would not fit inside the right edge.
Evidence: `docs\verify_turn56\REPORT.md`.

---

*Written for the owner: if something in here does not match what the program does,
the code references are there to settle it.*
