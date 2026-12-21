# Changelog

Release notes for the current public source line. Older notes and screenshots are on the
[itch.io devlog](https://arcnovaofficial.itch.io/matter/devlog).

## 2.13.0 — fullscreen cursor and desktop display fixes

- **MATTER's own pointer, always visible in F11.** Native desktop draws a white seven-point arrow with a dark ink keyline and a cyan atom accent (orbit ring, nucleus and two electrons). It is 22 px at 1600×900 and scales with UI SCALE, is drawn on top of every panel, menu, help card and pause screen, follows the pointer at the true hotspot, and clicks work in fullscreen. The OS pointer is hidden while the window is focused and restored on focus loss or exit.
- **Desktop resolution adaptability.** Audited 20 sizes (800×480 to 3840×2160, including 1366×768, 1920×1200, 2560×1440, 3440×1440, 900×1200) × 5 UI scales = 4800 layout checks. Fixed six narrow/tall or 145%-scale defects: SETTINGS label/value collisions and overflowing footnote/banner; MUSIC transport row and footer overflow; CREDITS craft list overlapping BACK; GUIDE oversized intro/parameter rows; the title focus description touching the footer rule on short windows; and the title reticle caption running off the right edge at 900×1200. Live native resizing and F11 at 1920×1200 were verified.

## 2.12.3 — emit and guide audit (silent patch)

- **RADIAL and VORTEX emit patterns now work.** Both previously drew a second random heading and were statistically the same as CLOUD. RADIAL now aims outward along the spawn offset and VORTEX turns a quarter around it; CLOUD stays random and DRAG still follows the mouse.
- **Guide copy corrected:** the F1 card now shows `[ ]` brush size and `9 / 0` rate; the FIELD GUIDE/README brush reach and particle-count claims now match measurement (pour = 1 + brush²/8 particles in a fixed ±2.4-unit box; wall reach max(2, 2×brush), erase max(4, 2×brush), blast radius 60 + 2×brush); boot calibration is 260 steps; the neighbour window is 5×5; the screenshot tour count is 30.
- Added `tests/turn55_audit.c`: 135 checks across emit patterns, presets, themes, styles, tools, every keys/buttons path, guide/settings layout and music keys.

## 2.12.2 — saved panel layouts adapt (silent patch)

- Panels you moved or placed now reflow when the window or UI SCALE grows: the saved layout is kept exactly when it fits, slid by the minimum distance when slightly too large, and re-stacked or placed in a row with per-panel fitting when needed. Wide two-column PHYSICS is now allowed for placed layouts too.
- `RESET LAYOUT` restores the default columns. A saved-layout matrix of 22 sizes × 5 UI scales plus a painted-pixel audit covers it. This fixed PHYSICS clipping under the bars at 1600×900 @145% and DATA/WORLD overlap at 1920×1200 and 2560×1440 with a real saved layout.

## 2.12.1 — clean scaling at large text sizes

- A responsive two-row bottom bar at large UI SCALE, collision-guarded top-bar status lines, a wide two-column PHYSICS layout when it gives a substantially larger effective text scale, and wrapped/fitted F1 help, FIELD GUIDE headings and footers.
- The browser's "click to focus" hint moved into the loading overlay; the layout matrix was extended to 12 sizes × 5 UI scales (60/60 panels, bottom bar and top bar).

## 2.12.0 — the polish pass

- Calmer visual polish across the UI: richer title orbit motif, glass panel headers with vector glyphs and gradient strips, haloed slider knobs, lit buttons, a layered live speed ribbon in DATA, and the FIELD GUIDE/MUSIC/CREDITS polish. No physics or accuracy changes.
