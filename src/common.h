/* =====================================================================
   MATTER - standalone particle physics laboratory
   common.h : shared core (rng, camera, palette, fonts, ui widgets,
              framebuffer capture, bloom)
   ---------------------------------------------------------------------
   Split out of PRIMORDIA ("artificial life laboratory").  The LIFE
   engine is gone: MATTER is the only mode.  Plain C11 + raylib, no
   external assets, no external state.
   ===================================================================== */
#ifndef MATTER_COMMON_H
#define MATTER_COMMON_H

#include "raylib.h"
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <math.h>
#include <stdlib.h>
#include <time.h>

#define APP_TITLE  "MATTER"
#define APP_SUB    "particle physics laboratory"
#define APP_VER    "2.13.0"

/* ------------------------------------------------------------------ */
/* MATTER UI type scale and spacing (turn-50 readability revamp)       */
/* ------------------------------------------------------------------ */
/* Every screen draws its text as  UI_T_* * ui_s()  so one scale rules
   the title, the menus and the lab chrome.  The base UI scale never
   drops below UI_READ_FLOOR (see ui_set_view / ui_fit_scale), so the
   smallest running text (UI_T_SMALL) lands at >= 12 px at the floor.
   UI_T_MICRO is reserved for tracked, non-essential captions.         */
#define UI_T_MICRO    11.0f
#define UI_T_CAPTION  12.5f
#define UI_T_SMALL    13.5f
#define UI_T_BODY     15.0f
#define UI_T_LEAD     17.0f
#define UI_T_TITLE    20.0f
#define UI_T_H1       34.0f

/* readability floor for the base (h/900) UI scale - shared by the native
   window and the web canvas (ui_set_view and main.c ui_fit_scale) */
#define UI_READ_FLOOR 0.90f

/* slider row metrics (design px, multiplied by ui_s()) - one place for
   the draw pass, the input pass and the panel measurement */
#define UI_SLIDER_ROW    36.0f
#define UI_SLIDER_BAR_Y  21.0f
#define UI_SLIDER_BAR_H   5.0f

/* panel chrome (design px): a taller title strip with a legible title */
#define UI_TITLE_H    34.0f
#define UI_PANEL_PAD  10.0f

/* ------------------------------------------------------------------ */
/* deterministic RNG (splitmix64) - the whole sim is seed-reproducible */
/* ------------------------------------------------------------------ */
typedef struct { uint64_t s; } Rng;

static inline uint64_t rng_u64(Rng *r) {
    uint64_t z = (r->s += 0x9E3779B97F4A7C15ULL);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
}
static inline uint32_t rng_u32(Rng *r) { return (uint32_t)(rng_u64(r) >> 32); }
static inline int  rng_int(Rng *r, int lo, int hi) {              /* inclusive */
    return lo + (int)(rng_u32(r) % (uint32_t)(hi - lo + 1));
}
static inline float rng_f(Rng *r) { return (float)(rng_u32(r) >> 8) * (1.0f / 16777216.0f); }
static inline float rng_range(Rng *r, float lo, float hi) { return lo + rng_f(r) * (hi - lo); }
static inline bool  rng_pct(Rng *r, int pct) { return (int)(rng_u32(r) % 100u) < pct; }
static inline void  rng_seed(Rng *r, uint64_t s) { r->s = s ? s : 0x853c49e6748fea9bULL; rng_u64(r); }

/* ------------------------------------------------------------------ */
/* 2D camera: world units -> screen pixels                            */
/* ------------------------------------------------------------------ */
typedef struct {
    float zoom;       /* pixels per world unit            */
    float cx, cy;     /* world point shown at view centre */
    float vw, vh;     /* viewport size in pixels          */
} Cam;

Vector2 cam_to_screen(const Cam *c, float wx, float wy);
Vector2 cam_from_screen(const Cam *c, Vector2 s);
void    cam_zoom_at(Cam *c, Vector2 screen_anchor, float factor, float minz, float maxz);
void    cam_clamp(Cam *c, float world_w, float world_h);
void    cam_center(Cam *c, float world_w, float world_h);
void    cam_view_rect(const Cam *c, Rectangle *out);   /* world-space visible rect */

/* fit the whole world into the viewport, centred, with a small margin.
   letterboxes (background shows around the world) when aspects differ. */
float cam_fit_zoom(float vw, float vh, float world_w, float world_h, float margin);
void  cam_fit_world(Cam *c, float world_w, float world_h, float margin);

/* ------------------------------------------------------------------ */
/* palette / themes                                                   */
/* ------------------------------------------------------------------ */
typedef enum {
    THEME_ABYSS = 0,   /* deep ocean          */
    THEME_EMBER,       /* fire / autumn       */
    THEME_MATRIX,      /* terminal green      */
    THEME_NEON,        /* synthwave           */
    THEME_CANDY,       /* pastel / lab        */
    THEME_COUNT
} Theme;

typedef struct {
    const char *name;
    Color bg, bg2;        /* background gradient            */
    Color panel, line;    /* ui surfaces                    */
    Color text, dim;      /* ui text                        */
    Color accent, accent2;/* highlights                     */
    Color food;           /* legacy nutrient tint (unused)  */
    float hue_base, hue_span;  /* hue range (degrees)     */
    float sat, val;
} Palette;

const Palette *pal(void);          /* current palette       */
void  pal_set(Theme t);            /* change theme          */
Theme pal_theme(void);
Color pal_species(uint8_t id);     /* palette hue 0..255    */
Color pal_charge(float q);         /* -1..+1 charge colour  */

/* ------------------------------------------------------------------ */
/* fonts                                                              */
/* ------------------------------------------------------------------ */
void  ui_init(void);
void  ui_shutdown(void);
void  ui_set_view(float w, float h);
#if defined(__EMSCRIPTEN__) || defined(__ANDROID__)
/* Explicit UI scale override (web: adaptive render scale; Android: the
   phone legibility rule in main.c).  main.c supplies the scale for the
   full viewport; 0 restores the native h/900 rule.  On web the panel
   positions are stored in full-viewport coordinates
   (ui_web_layout_ratio); Android draws one canvas pixel per screen
   pixel, so that ratio is always 1 there. */
void  ui_set_web_ui_scale(float scale);
#if defined(__EMSCRIPTEN__)
void  ui_set_web_layout_ratio(float ratio);
float ui_web_layout_ratio(void);
void  ui_panel_layout_scale_positions(float ratio);
#endif
#endif
void  ui_scale_cycle(void);                /* cycle the ui size      */
void  ui_scale_set_user(float scale);      /* slider / config setter, 0.85..1.45 */
float ui_scale_user(void);
float ui_s(void);                       /* ui scale factor   */
float ui_vw(void);                      /* current view size */
float ui_vh(void);
Font  ui_font(float px);                /* nearest atlas     */
Font  ui_font_display(float px);        /* pixel/technical face (logo, heads) */

void  ui_text(const char *s, float x, float y, float px, Color c);
void  ui_text_r(const char *s, float x_right, float y, float px, Color c);
void  ui_text_c(const char *s, float x_center, float y, float px, Color c);
float ui_w(const char *s, float px);
void  ui_text_shadow(const char *s, float x, float y, float px, Color c);
/* display-face text: identical to ui_text on desktop/web, the pixel face on
   Android.  Use only for the wordmark and screen headlines. */
void  ui_text_display(const char *s, float x, float y, float px, Color c);
void  ui_text_display_r(const char *s, float x_right, float y, float px, Color c);
void  ui_text_display_c(const char *s, float x_center, float y, float px, Color c);
float ui_w_display(const char *s, float px);

void  ui_panel(Rectangle r, Color fill, Color border);
Color ui_mix_color(Color a, Color b, float t);   /* linear blend, alpha from a */
void  ui_hline(float x0, float x1, float y, Color c);
void  ui_bar(Rectangle r, float pct, Color fill, Color back);
void  ui_chip(float x, float y, const char *s, float px, Color fg, Color bg);
void  ui_keycap(float x, float y, const char *s, float px, Color fg, Color bg, float *out_w);

/* ---- interactive sliders ------------------------------------------
   Layout is shared between the input pass and the draw pass, so the
   caller builds the same rectangles twice: interact() during input,
   draw() during rendering.  Click-drag on the track, wheel for fine
   steps, keyboard works as a fallback.                              */
void ui_begin_frame(void);                  /* clears hover state   */
Rectangle ui_slider_bar(Rectangle cell);    /* track rectangle      */
Rectangle ui_slider_hit_rect(Rectangle cell); /* clickable track area */
int  ui_slider_interact(Rectangle cell, int id, int *value,
                        int vmin, int vmax, int step, bool logscale);
void ui_slider_draw(Rectangle cell, int id, const char *label, int value,
                    int vmin, int vmax, const char *valtext, const char *keys,
                    Color c, bool logscale, bool selected);
bool ui_slider_busy(void);                  /* mouse is on a slider */
void ui_slider_nudge(int *value, int vmin, int vmax, int step, int dir);

/* ---- numeric text field -------------------------------------------
   A tiny, UI-independent state machine used by SETTINGS > MAX
   PARTICLES.  It is deliberately raylib-free so --numtest can drive it
   headlessly: begin() seeds the buffer with the current value and the
   first typed digit overwrites it, digits are the only accepted input,
   BACKSPACE/DELETE/caret keys edit, commit clamps to [vmin, vmax] and
   cancel restores nothing (the caller never applied the edit).        */
#define UI_NUM_MAXLEN 6
typedef struct {
    bool active;
    bool fresh;                 /* next digit seizes the whole field    */
    char text[UI_NUM_MAXLEN + 1];
    int  len;
    int  caret;                 /* 0..len                               */
    int  maxlen;
} UiNumField;

void ui_num_begin(UiNumField *f, int value, int maxlen);
void ui_num_cancel(UiNumField *f);
bool ui_num_active(const UiNumField *f);
bool ui_num_insert(UiNumField *f, char ch);         /* digits only       */
bool ui_num_backspace(UiNumField *f);
bool ui_num_delete(UiNumField *f);
void ui_num_move(UiNumField *f, int delta);
void ui_num_home(UiNumField *f);
void ui_num_end(UiNumField *f);
void ui_num_set_caret(UiNumField *f, int caret);
int  ui_num_int(const UiNumField *f, int fallback);
bool ui_num_commit(UiNumField *f, int *out, int vmin, int vmax);

/* ---- buttons ------------------------------------------------------ */
bool ui_button_hit(Rectangle r);            /* input pass: click + hover capture */
void ui_button_draw(Rectangle r, const char *label, bool on, Color accent, float px);
float ui_button_w(const char *label, float px);   /* auto-size helper */

/* ---- anchored, auto-sized, movable panels ------------------------
   A panel is a titled rectangle sized from the measured content
   rectangle.  The content size is produced by the content module's
   measure function every frame, so panels hug their contents instead of
   a fixed box.  Panels can be:
     * dragged by the title bar (the [ - ] button still collapses),
     * resized from the bottom-right grip: a per-panel content scale in
       [0.85, 1.50] that scales the panel AND its text/sliders,
     * snapped while dragged or resized to the canvas edges, the HUD
       bars and the other panels' edges and midlines (a visible guide
       line marks an active snap),
     * persisted in matter.cfg and restored at boot.
   The interactive UI scale multiplies the per-panel scale (ui_scale_push
   is used around the panel's measure-free draw/input passes).  The
   geometry functions are raylib-free, so --layouttest drives exactly the
   shipped drag/resize/snap code headlessly.                          */
#define UI_PANEL_SCALE_MIN 0.85f
#define UI_PANEL_SCALE_MAX 1.50f
#define UI_SNAP_MAGNET     11.0f
#define UI_MAX_PANELS      3

typedef struct {
    Rectangle box;          /* computed by ui_panel_place            */
    bool  visible;
    bool  collapsed;
    float content_w;        /* measured content size (at 1.0 scale)  */
    float content_h;

    /* --- movable / resizable layout (new in 2.1) --- */
    float x, y;             /* user position in canvas pixels         */
    float home_x, home_y;   /* the user's saved position (turn-53): layout_ui
                               adapts x/y to the current window/UI scale from
                               these, so a resize never rewrites the saved
                               arrangement and growing back restores it     */
    bool  placed;           /* user has positioned it (skip auto layout) */
    float scale;            /* content scale, 0.85 .. 1.50            */
    float fit;              /* auto-layout fit multiplier, 0/1 = none;  */
                            /* layout-only, never saved to matter.cfg   */
    const char *key;        /* config key, e.g. "panel_data"          */
    int   slot;             /* layout registry slot, -1 if unattached */
    float def_x, def_y;     /* defaults (RESET LAYOUT)                */
    bool  dragging, resizing;
    float drag_dx, drag_dy; /* grab offset from box top-left          */
    float drag_dist;        /* accumulated movement (a click is not a drag) */
    float resize_mx, resize_my; /* pointer at resize start            */
    float resize_scale;     /* scale at resize start                  */
    bool  snap_x, snap_y;   /* guides active after a drag/resize      */
    float guide_x, guide_y;
} UiPanel;

void      ui_panel_reset(UiPanel *p, bool visible);
void      ui_panel_set_content(UiPanel *p, float w, float h);
float     ui_panel_height(const UiPanel *p);          /* title + content */
float     ui_panel_width(const UiPanel *p);
float     ui_panel_effective_scale(const UiPanel *p);  /* scale * fit (fit<=1) */
void      ui_panel_place(UiPanel *p, float x, float y);
Rectangle ui_panel_content(const UiPanel *p);         /* {0,0,0,0} when closed */
Rectangle ui_panel_input(UiPanel *p);                 /* input pass           */
Rectangle ui_panel_draw(UiPanel *p, const char *title, Color accent);
/* turn-51 polish: same chrome with a small vector glyph (1 DATA bars,
   2 PHYSICS sliders, 3 WORLD dots) ahead of the title */
Rectangle ui_panel_draw_ex(UiPanel *p, const char *title, Color accent, int glyph);
/* true when not one pixel of the title bar is outside the HUD bars, i.e.
   the title cannot be reached to start a drag.  ui_panel_input() then
   accepts a press on the visible body as the drag handle. */
bool      ui_panel_title_hidden(const UiPanel *p);

/* panel layout: per-panel scale stack, drag/resize/snap and persistence */
void  ui_scale_push(float panel_scale);
void  ui_scale_pop(void);
float ui_s_base(void);                                /* without panel scale */
void  ui_panel_attach(UiPanel *p, const char *key, float def_x, float def_y);
void  ui_panel_layout_reset(void);
bool  ui_panel_layout_load(const char *key, const char *value);
void  ui_panel_layout_save(FILE *out);
void  ui_layout_set_bounds(float top_h, float bottom_h);
void  ui_layout_draw_guides(void);
bool  ui_layout_snap_active(float *guide_x, float *guide_y);

void  ui_panel_set_pos(UiPanel *p, float x, float y);
void  ui_panel_nudge(UiPanel *p, float dx, float dy);     /* with snapping */
void  ui_panel_scale_step(UiPanel *p, float delta);
void  ui_panel_drag_begin(UiPanel *p, Vector2 mouse);
void  ui_panel_drag_to(UiPanel *p, Vector2 mouse);
void  ui_panel_drag_end(UiPanel *p);
void  ui_panel_resize_begin(UiPanel *p, Vector2 mouse);
void  ui_panel_resize_to(UiPanel *p, Vector2 mouse);
void  ui_panel_resize_end(UiPanel *p);

/* ---- exclusive pointer ownership -----------------------------------
   The per-frame input loop used to call every panel's input, so a press
   over two overlapping panels started a drag in both.  Ownership fixes
   that: on a press, the topmost visible panel under the cursor (draw
   order, last registered = topmost) becomes the owner of the whole
   press-drag-release gesture, and every other panel ignores the press.

   The HUD bars are drawn above the panels, but they are not opaque to
   the pointer any more.  main.c installs a hit test with
   ui_pointer_set_chrome_hit() that answers "is this point on a real bar
   control (tab, button, RATE slider)?" - those presses belong to the
   chrome.  A press anywhere else in a bar falls through to the topmost
   visible panel under the cursor, so a panel that was pushed under a bar
   can be dragged back out.  With no hit test installed the whole bar
   stays opaque, preserving the old behaviour for a caller that has not
   opted in.  Panels may still slide under the bars; this only decides
   who receives a press.                                               */
typedef bool (*UiChromeHitFn)(Vector2 canvas_pos);
void      ui_pointer_set_chrome_hit(UiChromeHitFn fn); /* NULL = bars opaque */
void      ui_pointer_begin_frame(void);      /* once per input pass      */
void      ui_pointer_order_reset(void);      /* start a fresh draw order */
void      ui_pointer_register(UiPanel *p);   /* register in draw order   */
UiPanel  *ui_pointer_owner(void);            /* NULL = chrome or no panel */
bool      ui_pointer_down(void);             /* left button held         */
bool      ui_pointer_pressed(void);          /* press edge this frame    */
bool      ui_pointer_capture(const UiPanel *p); /* p may act this frame  */

/* headless input injection: drives the same ownership code as the real
   mouse, so --layouttest / --selftest can prove the two-panel case.    */
void ui_pointer_test_begin(void);
void ui_pointer_test_move(Vector2 canvas_pos);
void ui_pointer_test_press(Vector2 canvas_pos);
void ui_pointer_test_drag(Vector2 canvas_pos);
void ui_pointer_test_release(Vector2 canvas_pos);
void ui_pointer_test_end(void);

/* pure window -> canvas mapping (the same formula ui_mouse_update uses) */
Vector2 ui_map_point(Vector2 win, float win_w, float win_h,
                     float canvas_w, float canvas_h);

/* true while the pointer is over / interacting with ui - engines skip brush work */
extern bool g_ui_capture;

/* the ui is drawn on a fixed canvas and blitted (letterboxed) to the
   window, so pointer input has to be mapped back into canvas space      */
extern Vector2 g_mouse_canvas;
extern float   g_canvas_scale;
extern Vector2 g_canvas_off;
void    ui_mouse_update(float win_w, float win_h, float canvas_w, float canvas_h);
Vector2 ui_mouse(void);
Vector2 ui_mouse_delta(void);

/* ---- Android system inset (safe area) ------------------------------
   The navigation bar is drawn OVER the app's native window.  On the test
   device at 1080x2400 the window is 2272x1080 at x=128 of the display and
   the 128 px navigation bar sits on the RIGHT of it; when the display is
   forced to 2400x1080 the bar moves to the BOTTOM (58 px).  Right-aligned
   HUD content would be covered and unreachable, so main.c queries the
   stable insets after InitWindow and reserves that space: the layout ends
   before them.  0 on desktop/web and on gesture-navigation phones with no
   stable side inset.                                                    */
void  ui_set_safe_right(float px);
float ui_safe_right(void);
void  ui_set_safe_bottom(float px);
float ui_safe_bottom(void);

/* ---- touch -> mouse adapter (Android only) -------------------------
   raylib's Android backend maps touch point 0 onto the mouse POSITION
   (rcore_android.c: Mouse.currentPosition = Touch.position[0]) but it
   never sets a mouse BUTTON, so IsMouseButtonDown/Pressed() are always
   false and every click path in the game would be dead.  This adapter
   synthesises the button state from the touch points, once per frame:

     1 finger   -> LEFT held at the finger (a drag pours the brush)
     2 fingers  -> RIGHT held (pan; a two-finger tap is the blast) and a
                   pinch is delivered as mouse wheel (zoom)

   The macros below redirect the raylib mouse API for every translation
   unit that includes common.h (always before raylib.h is seen again), so
   panels, sliders, menus and the laboratory brush run unchanged.
   Desktop and web never see any of this.                                */
#if defined(__ANDROID__)
void    ui_ptr_update(void);                 /* once per frame, first thing */
Vector2 ui_ptr_pos(void);
Vector2 ui_ptr_delta(void);                  /* zero while a finger rests   */
bool    ui_ptr_down(int button);
bool    ui_ptr_pressed(int button);
bool    ui_ptr_released(int button);
float   ui_ptr_wheel(void);                   /* pinch -> wheel              */
int     ui_ptr_touch_count(void);
#define IsMouseButtonDown(b)     ui_ptr_down(b)
#define IsMouseButtonPressed(b)  ui_ptr_pressed(b)
#define IsMouseButtonReleased(b) ui_ptr_released(b)
#define GetMousePosition()       ui_ptr_pos()
#define GetMouseDelta()          ui_ptr_delta()
#define GetMouseWheelMove()      ui_ptr_wheel()
#endif

/* ---- tap vs drag policy (Tools/android/TOUCH_GESTURES.md) -----------
   Every Android control is a *candidate* until the finger either lifts
   within the slop (a tap) or moves past 12 dp (a drag, which cancels the
   candidate).  Sliders only take a gesture that is mostly horizontal.
   Desktop and web keep their old press-edge behaviour, so the shared
   input code can call these helpers everywhere.  The axis is locked once
   the threshold is crossed: it never flips mid-gesture. */
enum { UI_AXIS_NONE = 0, UI_AXIS_VERTICAL = 1, UI_AXIS_HORIZONTAL = 2 };
bool    ui_tap_hit(Rectangle r);       /* activate: tap release inside r   */
bool    ui_press_hit(Rectangle r);     /* start a candidate inside r       */
bool    ui_gesture_dragged(void);      /* movement passed the 12 dp slop   */
int     ui_gesture_axis(void);         /* UI_AXIS_*, locked at the slop    */
Vector2 ui_gesture_start(void);        /* where the current touch began    */
bool    ui_tap_released(void);         /* one-frame tap-release signal     */
float   ui_tap_slop(void);             /* 12 dp in canvas pixels           */

/* ------------------------------------------------------------------ */
/* population / speed trace graph                                     */
/* ------------------------------------------------------------------ */
#define TRACE_LEN 512
typedef struct {
    float v[TRACE_LEN];
    int   head;
    int   count;
    float peak;
} Trace;

void trace_push(Trace *t, float value);
void trace_clear(Trace *t);
void trace_draw(const Trace *t, Rectangle r, Color line, Color fill, const char *label,
                const char *value_text);

/* ------------------------------------------------------------------ */
/* misc                                                               */
/* ------------------------------------------------------------------ */
const char *F(const char *fmt, ...);   /* rotating-ring sprintf (safer than TextFormat) */
double perf_now_ms(void);              /* monotonic high-resolution timer (ms) */
float clampf(float v, float lo, float hi);
int   clampi(int v, int lo, int hi);
float lerpf(float a, float b, float t);
float smoothstepf(float t);
uint32_t hash32(uint32_t x);

/* frame capture: renders offscreen so screenshots are byte-exact and
   independent of the window manager / swap chain                      */
RenderTexture2D *ui_fb(void);
void ui_fb_resize(float w, float h);
void ui_capture(const char *path);     /* save current framebuffer as png */

/* cheap 2-level downsample bloom: upload an RGBA ink field, draw it additively.
   the strength curve starts at exactly 0 and rises smoothly - GLOW 0 is crisp. */
void fx_bloom_upload(const uint8_t *rgba, int w, int h);
void fx_bloom_upload_stride(const uint8_t *rgba, int w, int h, int stride);
void fx_bloom_draw(Rectangle dst, unsigned char alpha);
unsigned char fx_bloom_alpha(int pglow);   /* 0..255 curve, alpha(0) == 0 */

#endif /* MATTER_COMMON_H */
