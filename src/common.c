/* =====================================================================
   common.c : shared core for MATTER
   ---------------------------------------------------------------------
   Split out of PRIMORDIA.  Camera, palettes, fonts, immediate-mode UI
   widgets (auto-sized anchored panels), trace graph, offscreen
   framebuffer capture and the 2-level bloom used by the ink canvas.
   ===================================================================== */
#include "common.h"
#include <stdarg.h>
#if defined(__ANDROID__)
#include <android/log.h>
#endif
#ifdef __EMSCRIPTEN__
#include <emscripten.h>       /* emscripten_get_now(): monotonic wall clock */
#endif
#ifdef _WIN32
/* only the kernel timer is needed: excluding GDI/USER avoids the classic
   Rectangle / CloseWindow / DrawTextEx collisions with raylib's names */
#define WIN32_LEAN_AND_MEAN
#define NOGDI
#define NOUSER
#include <windows.h>
#endif

/* ------------------------------------------------------------------ */
/* globals                                                            */
/* ------------------------------------------------------------------ */
bool g_ui_capture = false;

Vector2 g_mouse_canvas = { 0, 0 };
float   g_canvas_scale = 1.0f;
Vector2 g_canvas_off = { 0, 0 };

/* The window and the ui canvas can differ (the ui is letterboxed into the
   window), so every pointer coordinate has to be mapped back.  The pure
   function is exported so --layouttest can check the mapping without a
   window. */
Vector2 ui_map_point(Vector2 win, float win_w, float win_h,
                     float canvas_w, float canvas_h) {
    if (win_w < 8.0f) win_w = canvas_w;
    if (win_h < 8.0f) win_h = canvas_h;
    float sc = fminf(win_w / canvas_w, win_h / canvas_h);
    if (sc < 0.01f) sc = 0.01f;
    float ox = (win_w - canvas_w * sc) * 0.5f;
    float oy = (win_h - canvas_h * sc) * 0.5f;
    Vector2 c;
    c.x = (win.x - ox) / sc;
    c.y = (win.y - oy) / sc;
    return c;
}

void ui_mouse_update(float win_w, float win_h, float canvas_w, float canvas_h) {
    if (win_w < 8.0f) win_w = canvas_w;
    if (win_h < 8.0f) win_h = canvas_h;
    g_canvas_scale = fminf(win_w / canvas_w, win_h / canvas_h);
    if (g_canvas_scale < 0.01f) g_canvas_scale = 0.01f;
    g_canvas_off.x = (win_w - canvas_w * g_canvas_scale) * 0.5f;
    g_canvas_off.y = (win_h - canvas_h * g_canvas_scale) * 0.5f;
    g_mouse_canvas = ui_map_point(GetMousePosition(), win_w, win_h, canvas_w, canvas_h);
}

Vector2 ui_mouse(void) { return g_mouse_canvas; }

/* Android safe area: the part of the native window covered by the system
   navigation bar (see common.h).  main.c fills this in after InitWindow;
   every other platform keeps 0. */
static float g_safe_right = 0.0f;
static float g_safe_bottom = 0.0f;
void  ui_set_safe_right(float px) { g_safe_right = clampf(px, 0.0f, 512.0f); }
float ui_safe_right(void) { return g_safe_right; }
void  ui_set_safe_bottom(float px) { g_safe_bottom = clampf(px, 0.0f, 512.0f); }
float ui_safe_bottom(void) { return g_safe_bottom; }

Vector2 ui_mouse_delta(void) {
    Vector2 d = GetMouseDelta();
    d.x /= g_canvas_scale;
    d.y /= g_canvas_scale;
    return d;
}

static float g_vw = 1600.0f, g_vh = 900.0f;

/* ------------------------------------------------------------------ */
/* touch -> mouse adapter (Android)                                   */
/* ------------------------------------------------------------------ */
#if defined(__ANDROID__)
/* State sampled once per frame from raylib's touch points.  raylib gives
   us the positions and the finger count, but no button edges, so the
   edges are derived here:
     * 1 finger            -> LEFT down  (pour / drag / click)
     * 2+ fingers          -> RIGHT down (pan) - LEFT is released so a
                              two-finger gesture never pours
     * pinch between 0..1   -> mouse wheel (camera zoom)
   ui_ptr_delta() is the movement since the previous frame, which is zero
   while the finger rests - raylib's own GetMouseDelta() is event driven
   on Android and would keep the last jump forever.                     */
typedef struct {
    Vector2 pos;              /* current pointer position (screen px)     */
    Vector2 prev;             /* position at the previous frame           */
    Vector2 delta;            /* prev -> pos                              */
    Vector2 start;            /* where this one-finger gesture began      */
    double  start_time;       /* GetTime() at that press                  */
    bool    dragged;          /* the 12 dp slop has been crossed          */
    int     axis;             /* UI_AXIS_*, locked once dragged           */
    bool    tap_released;     /* this frame is a valid tap release        */
    bool    down[3];          /* 0 left, 1 right, 2 middle                */
    bool    pressed[3];
    bool    released[3];
    bool    was_down[3];
    float   wheel;
    float   pinch;            /* previous two-finger distance             */
    bool    pinch_valid;
    int     count;
} AndroidPointer;

static AndroidPointer g_ptr;

/* 12 dp in canvas pixels.  The mobile UI scale is ~2.4-3.0 on the reference
   phones (1 design px is ~1.1 dp), so 12*ui_s is the policy distance and
   scales with the display just like every control does. */
void ui_ptr_update(void) {
    g_ptr.tap_released = false;
    g_ptr.count = GetTouchPointCount();
    if (g_ptr.count > 0) {
        Vector2 p = GetTouchPosition(0);
        g_ptr.pos = p;
    }
    g_ptr.wheel = 0.0f;
    /* two (or more) fingers: pan instead of pour.  The second finger may
       be the one that moved most, but point 0 is the one the UI follows. */
    bool left  = (g_ptr.count == 1);
    bool right = (g_ptr.count >= 2);

    g_ptr.delta.x = g_ptr.pos.x - g_ptr.prev.x;
    g_ptr.delta.y = g_ptr.pos.y - g_ptr.prev.y;
    if (g_ptr.count == 0) { g_ptr.delta.x = 0.0f; g_ptr.delta.y = 0.0f; }

    bool now[3] = { left, right, false };
    for (int b = 0; b < 3; b++) {
        g_ptr.down[b]     = now[b];
        g_ptr.pressed[b]  = now[b] && !g_ptr.was_down[b];
        g_ptr.released[b] = !now[b] && g_ptr.was_down[b];
        g_ptr.was_down[b] = now[b];
    }

    /* --- tap vs drag state machine ---------------------------------- */
    if (g_ptr.pressed[0]) {
        g_ptr.start = g_ptr.pos;
        g_ptr.start_time = GetTime();
        g_ptr.dragged = false;
        g_ptr.axis = UI_AXIS_NONE;
    }
    if (g_ptr.count >= 2) {
        /* a second finger turns the gesture into a camera pan: never let
           it activate the control it started on, and let no container
           scroll while the pan is live */
        if (!g_ptr.dragged) g_ptr.dragged = true;
        g_ptr.axis = UI_AXIS_NONE;
        g_ptr.tap_released = false;
    } else if (g_ptr.down[0]) {
        float dx = g_ptr.pos.x - g_ptr.start.x;
        float dy = g_ptr.pos.y - g_ptr.start.y;
        if (!g_ptr.dragged && sqrtf(dx * dx + dy * dy) > ui_tap_slop()) {
            g_ptr.dragged = true;
            /* axis lock: |dx| > 1.5|dy| is a slider/pan gesture, anything
               else is a vertical scroll.  It never changes mid-gesture. */
            g_ptr.axis = (fabsf(dx) > 1.5f * fabsf(dy)) ? UI_AXIS_HORIZONTAL
                                                        : UI_AXIS_VERTICAL;
        }
    }
    if (g_ptr.released[0] && !g_ptr.dragged &&
        GetTime() - g_ptr.start_time <= 0.600) {
        g_ptr.tap_released = true;
    }

    /* pinch -> wheel: one "notch" per 14 % distance change, the same
       factor camera_input() applies (powf(1.14, wheel)) */
    if (g_ptr.count >= 2) {
        Vector2 a = GetTouchPosition(0), b = GetTouchPosition(1);
        float dx = b.x - a.x, dy = b.y - a.y;
        float d = sqrtf(dx * dx + dy * dy);
        if (g_ptr.pinch_valid && g_ptr.pinch > 1.0f && d > 1.0f)
            g_ptr.wheel += logf(d / g_ptr.pinch) / logf(1.14f);
        g_ptr.pinch = d;
        g_ptr.pinch_valid = true;
    } else {
        g_ptr.pinch_valid = false;
        g_ptr.pinch = 0.0f;
    }
    if (g_ptr.wheel >  2.0f) g_ptr.wheel =  2.0f;
    if (g_ptr.wheel < -2.0f) g_ptr.wheel = -2.0f;

    g_ptr.prev = g_ptr.pos;
}

Vector2 ui_ptr_pos(void)   { return g_ptr.pos; }
Vector2 ui_ptr_delta(void) { return g_ptr.delta; }
bool    ui_ptr_down(int b)     { return (b >= 0 && b < 3) ? g_ptr.down[b] : false; }
bool    ui_ptr_pressed(int b)  { return (b >= 0 && b < 3) ? g_ptr.pressed[b] : false; }
bool    ui_ptr_released(int b) { return (b >= 0 && b < 3) ? g_ptr.released[b] : false; }
float   ui_ptr_wheel(void) { return g_ptr.wheel; }
int     ui_ptr_touch_count(void) { return g_ptr.count; }
#endif /* __ANDROID__ */

/* ------------------------------------------------------------------ */
/* tap vs drag policy (see common.h and TOUCH_GESTURES.md)           */
/* ------------------------------------------------------------------ */
float ui_tap_slop(void) {
#if defined(__ANDROID__)
    float s = ui_s();
    if (s < 1.0f) s = 1.0f;
    return 12.0f * s;
#else
    return 0.0f;
#endif
}

bool ui_tap_released(void) {
#if defined(__ANDROID__)
    return g_ptr.tap_released;
#else
    return false;
#endif
}

bool ui_tap_hit(Rectangle r) {
    if (r.width <= 0.0f || r.height <= 0.0f) return false;
#if defined(__ANDROID__)
    /* the candidate is the control under the DOWN point; the finger may
       have drifted inside the slop, but a drag has already cancelled it */
    bool inside = CheckCollisionPointRec(g_ptr.start, r);
    if (inside && g_ptr.down[0]) g_ui_capture = true;
    if (!inside || !g_ptr.tap_released) return false;
    g_ui_capture = true;
    return true;
#else
    Vector2 m = ui_mouse();
    bool over = CheckCollisionPointRec(m, r);
    if (over) g_ui_capture = true;
    return over && IsMouseButtonPressed(MOUSE_BUTTON_LEFT);
#endif
}

bool ui_press_hit(Rectangle r) {
    if (r.width <= 0.0f || r.height <= 0.0f) return false;
    Vector2 m = ui_mouse();
    bool over = CheckCollisionPointRec(m, r);
    if (over) g_ui_capture = true;
    return over && IsMouseButtonPressed(MOUSE_BUTTON_LEFT);
}

bool ui_gesture_dragged(void) {
#if defined(__ANDROID__)
    return g_ptr.dragged;
#else
    return false;
#endif
}

int ui_gesture_axis(void) {
#if defined(__ANDROID__)
    return g_ptr.axis;
#else
    return UI_AXIS_NONE;
#endif
}

Vector2 ui_gesture_start(void) {
#if defined(__ANDROID__)
    return g_ptr.start;
#else
    return ui_mouse();
#endif
}

/* ------------------------------------------------------------------ */
/* camera                                                             */
/* ------------------------------------------------------------------ */
Vector2 cam_to_screen(const Cam *c, float wx, float wy) {
    Vector2 s;
    s.x = (wx - c->cx) * c->zoom + c->vw * 0.5f;
    s.y = (wy - c->cy) * c->zoom + c->vh * 0.5f;
    return s;
}

Vector2 cam_from_screen(const Cam *c, Vector2 s) {
    Vector2 w;
    w.x = (s.x - c->vw * 0.5f) / c->zoom + c->cx;
    w.y = (s.y - c->vh * 0.5f) / c->zoom + c->cy;
    return w;
}

void cam_zoom_at(Cam *c, Vector2 anchor, float factor, float minz, float maxz) {
    Vector2 before = cam_from_screen(c, anchor);
    c->zoom = clampf(c->zoom * factor, minz, maxz);
    Vector2 after = cam_from_screen(c, anchor);
    c->cx += before.x - after.x;
    c->cy += before.y - after.y;
}

void cam_clamp(Cam *c, float w, float h) {
    float halfw = c->vw * 0.5f / c->zoom;
    float halfh = c->vh * 0.5f / c->zoom;
    if (halfw * 2.0f >= w) c->cx = w * 0.5f;
    else c->cx = clampf(c->cx, halfw, w - halfw);
    if (halfh * 2.0f >= h) c->cy = h * 0.5f;
    else c->cy = clampf(c->cy, halfh, h - halfh);
}

void cam_center(Cam *c, float w, float h) { c->cx = w * 0.5f; c->cy = h * 0.5f; }

void cam_view_rect(const Cam *c, Rectangle *out) {
    float halfw = c->vw * 0.5f / c->zoom;
    float halfh = c->vh * 0.5f / c->zoom;
    out->x = c->cx - halfw; out->y = c->cy - halfh;
    out->width = halfw * 2.0f; out->height = halfh * 2.0f;
}

float cam_fit_zoom(float vw, float vh, float world_w, float world_h, float margin) {
    if (vw < 1.0f || vh < 1.0f || world_w < 1.0f || world_h < 1.0f) return 1.0f;
    float z = fminf(vw / world_w, vh / world_h);
    z *= (1.0f - clampf(margin, 0.0f, 0.5f));
    return fmaxf(z, 1e-4f);
}

void cam_fit_world(Cam *c, float world_w, float world_h, float margin) {
    c->zoom = cam_fit_zoom(c->vw, c->vh, world_w, world_h, margin);
    cam_center(c, world_w, world_h);
}

/* ------------------------------------------------------------------ */
/* palettes                                                           */
/* ------------------------------------------------------------------ */
static const Palette PALETTES[THEME_COUNT] = {
    /* THEME_ABYSS - deep ocean
       turn-50 readability: `dim` is the colour of most running UI text
       (slider labels, notes, hints).  The old muted grey-blue sat at
       ~3.7:1 on the panel; this value is ~9.9:1 and still reads as
       secondary next to the near-white `text`. */
    { "ABYSS",
      {  6, 10, 18, 255 }, { 10, 20, 32, 255 },
      {  8, 14, 24, 235 }, { 52, 82, 108, 200 },
      { 222, 240, 248, 255 }, { 158, 190, 212, 255 },
      { 40, 206, 226, 255 }, { 96, 242, 198, 255 },
      { 30, 90, 78, 255 },
      160.0f, 130.0f, 0.72f, 0.95f },

    /* THEME_EMBER */
    { "EMBER",
      { 14,  8,  8, 255 }, { 26, 12, 10, 255 },
      { 20, 10, 10, 235 }, { 96, 58, 44, 200 },
      { 252, 236, 222, 255 }, { 216, 180, 160, 255 },
      { 255, 140, 40, 255 }, { 255, 214, 92, 255 },
      { 60, 46, 24, 255 },
      -18.0f, 62.0f, 0.80f, 0.98f },

    /* THEME_MATRIX */
    { "MATRIX",
      {  2,  8,  4, 255 }, {  4, 16,  8, 255 },
      {  4, 12,  7, 235 }, { 40, 86, 58, 200 },
      { 210, 255, 222, 255 }, { 152, 206, 172, 255 },
      {  0, 255, 120, 255 }, { 150, 255, 180, 255 },
      { 16, 52, 32, 255 },
      86.0f, 54.0f, 0.75f, 0.98f },

    /* THEME_NEON */
    { "NEON",
      { 10,  6, 20, 255 }, { 18, 10, 34, 255 },
      { 14,  8, 26, 235 }, { 86, 62, 124, 200 },
      { 248, 236, 255, 255 }, { 198, 182, 224, 255 },
      { 255,  60, 190, 255 }, {  80, 220, 255, 255 },
      { 44, 22, 60, 255 },
      250.0f, 110.0f, 0.78f, 0.99f },

    /* THEME_CANDY */
    { "CANDY",
      { 20, 18, 26, 255 }, { 34, 30, 44, 255 },
      { 24, 22, 32, 235 }, { 118, 104, 142, 200 },
      { 252, 250, 255, 255 }, { 216, 210, 230, 255 },
      { 255, 168, 208, 255 }, { 150, 236, 255, 255 },
      { 60, 52, 72, 255 },
      300.0f, 140.0f, 0.45f, 0.99f },
};

static Palette g_pal;
static Theme   g_pal_theme = THEME_ABYSS;

static void palette_load(Theme t) {
    g_pal = PALETTES[t];
    g_pal_theme = t;
}
const Palette *pal(void) { return &g_pal; }
void pal_set(Theme t) { palette_load(t); }
Theme pal_theme(void) { return g_pal_theme; }

Color pal_species(uint8_t id) {
    float h = g_pal.hue_base + (id / 255.0f) * g_pal.hue_span;
    h = fmodf(h, 360.0f); if (h < 0.0f) h += 360.0f;
    return ColorFromHSV(h, g_pal.sat, g_pal.val);
}

Color pal_charge(float q) {
    /* warm = positive, cool = negative, both taken from the active theme */
    return pal_species(q >= 0.0f ? 255 : 0);
}

/* ------------------------------------------------------------------ */
/* fonts                                                              */
/* ------------------------------------------------------------------ */
#define FONT_COUNT 5
static const int FONT_SIZES[FONT_COUNT] = { 20, 28, 42, 70, 110 };
static Font g_fonts[FONT_COUNT];          /* display face (wordmark/headlines) */
static bool g_fonts_ok = false;
#if defined(__ANDROID__)
/* Phone legibility pass: the pixel/technical face keeps the brand character
   at display sizes, but at 12-20 dp it is genuinely hard to read on a 420 dpi
   panel.  A second, normal UI face (DejaVu Sans Bold, OFL) carries every body
   label, button and paragraph; both families are loaded at the same five
   atlas sizes so ui_font()/ui_w() stay in sync.  Desktop and web never load
   it and their single-family rendering is untouched. */
static Font g_fonts_body[FONT_COUNT];
static bool g_fonts_body_ok = false;
#endif

static float g_ui = 1.0f;
static float g_ui_user = 1.0f;
static float g_ui_panel = 1.0f;   /* per-panel content scale, pushed by main */
#if defined(__EMSCRIPTEN__) || defined(__ANDROID__)
/* The adaptive render scale (web) / the phone legibility rule (Android)
   supplies the UI scale for the full viewport.  main.c passes the UI
   scale computed for the FULL viewport (floor included) multiplied by the
   render scale, so the UI keeps exactly the same physical size at every
   level instead of growing (the 0.72 floor is for small native windows,
   not for a CSS-upscaled canvas).  On web the layout ratio is the canvas
   width / full viewport width, used to store panel positions in
   full-viewport coordinates so a config saved at a low quality level
   still loads correctly next session.  Android draws one canvas pixel per
   screen pixel, so the ratio is always 1. */
static bool  g_ui_web_scale_on = false;
static float g_ui_web_scale = 1.0f;
#if defined(__EMSCRIPTEN__)
static float g_ui_web_layout_ratio = 1.0f;
#endif
#endif

/* active snap guides (drawn by ui_layout_draw_guides while dragging) */
static bool  g_guide_x_on = false, g_guide_y_on = false;
static float g_guide_x = 0.0f, g_guide_y = 0.0f;

void ui_set_view(float w, float h) {
    g_vw = w; g_vh = h;
#if defined(__EMSCRIPTEN__) || defined(__ANDROID__)
    if (g_ui_web_scale_on) {
        g_ui = g_ui_web_scale * g_ui_user;
        return;
    }
#endif
    /* turn-50 readability floor: the old 0.72 floor meant a 1024x576
       window (or a 1280x720 browser with chrome) rendered 9-12 px labels
       at 7-9 px.  The floor is shared with the web rule (main.c
       ui_fit_scale) and the lab panels adapt via the auto layout / fit.
       turn-52: the native window now uses exactly the web base-scale rule
       (clamp(h/900, 0.90, 1.60) with the narrow-width guard) so --uibench
       exercises the real browser canvas scale and the two builds cannot
       drift apart again (only windows taller than 1440 px see a difference:
       1.60 instead of up to 2.0). */
    {
        float vw_eff = w - ui_safe_right();
        float vh_eff = h - ui_safe_bottom();
        if (vw_eff < 64.0f) vw_eff = w;
        if (vh_eff < 64.0f) vh_eff = h;
        float fit = vh_eff / 900.0f;
        if (fit < UI_READ_FLOOR) fit = UI_READ_FLOOR;
        if (fit > 1.60f) fit = 1.60f;
        float wfit = vw_eff / 900.0f;
        if (wfit < fit) fit = fmaxf(wfit, 0.62f);
        g_ui = fit * g_ui_user;
    }
}

#if defined(__EMSCRIPTEN__) || defined(__ANDROID__)
/* 0 disables the override and restores the native h/900 rule */
void ui_set_web_ui_scale(float scale) {
    if (scale > 0.05f) {
        g_ui_web_scale_on = true;
        g_ui_web_scale = scale;
    } else {
        g_ui_web_scale_on = false;
        g_ui_web_scale = 1.0f;
    }
}
#if defined(__EMSCRIPTEN__)
void ui_set_web_layout_ratio(float ratio) {
    g_ui_web_layout_ratio = (ratio > 0.05f && ratio <= 1.5f) ? ratio : 1.0f;
}
float ui_web_layout_ratio(void) { return g_ui_web_layout_ratio; }
#endif
#endif

/* the panel pass draws and hit-tests its content at the per-panel scale:
   ui_s() includes it, ui_s_base() is the in-game UI scale alone.  The
   content is measured at ui_s_base(), so a resized panel grows its box
   by the same factor as its text. */
void  ui_scale_push(float panel_scale) { g_ui_panel = clampf(panel_scale, 0.2f, 2.5f); }
void  ui_scale_pop(void) { g_ui_panel = 1.0f; }
float ui_s_base(void) { return g_ui; }

void ui_scale_cycle(void) {
    g_ui_user += 0.15f;
    if (g_ui_user > 1.46f) g_ui_user = 0.85f;
}
void ui_scale_set_user(float scale) {
    g_ui_user = clampf(scale, 0.85f, 1.45f);
}
float ui_scale_user(void) { return g_ui_user; }
float ui_s(void) { return g_ui * g_ui_panel; }
float ui_vw(void) { return g_vw; }
float ui_vh(void) { return g_vh; }

void ui_init(void) {
#if defined(__ANDROID__)
    /* Android has no C:/Windows/Fonts and no MEMFS.  The OFL ui font the
       web build embeds (Anonymous Pro Bold, SIL OFL 1.1) is packed into
       the APK as assets/fonts/ui.ttf; raylib's -Wl,--wrap=fopen opens APK
       assets for reading with the asset-relative name ("fonts/ui.ttf").
       FileExists() cannot see assets (it stats the real filesystem), so
       load the asset path directly and check the result; a missing/broken
       asset falls back to raylib's 10 px default font. */
    /* The asset packer on this Windows toolchain stores the asset directory
       separator as a literal backslash in the zip entry name
       ("assets/fonts\ui.ttf"), and AAssetManager_open matches the entry name
       exactly.  Both spellings are tried so the load works with either
       packing behaviour; until this round the forward-slash-only name never
       matched, which is why the Android build silently rendered with raylib's
       10 px bitmap fallback (the blocky, hard-to-read face the owner saw). */
    const char *cands[] = { "fonts/ui.ttf", "assets/fonts/ui.ttf",
                            "fonts\\ui.ttf", "assets\\fonts\\ui.ttf" };
#elif defined(__EMSCRIPTEN__)
    /* No C:/Windows/Fonts in a browser.  The web build embeds an OFL font
       (Anonymous Pro Bold, SIL OFL 1.1) at /assets/ui.ttf with
       --embed-file; falling back to raylib's 10 px bitmap font is possible
       but would scale the whole 1600x900 ui out of a 10 px atlas. */
    const char *cands[] = { "assets/ui.ttf", "/assets/ui.ttf" };
#else
    const char *cands[] = {
        "C:/Windows/Fonts/consola.ttf",
        "C:/Windows/Fonts/segoeui.ttf",
        "C:/Windows/Fonts/tahoma.ttf",
        "C:/Windows/Fonts/arial.ttf",
    };
#endif
#if defined(__ANDROID__)
    /* the asset name is the only candidate, and FileExists() is blind to
       the APK: try each candidate through the wrapped fopen and keep the
       first font that actually produced glyphs */
    const char *path = NULL;
    for (int i = 0; i < (int)(sizeof(cands)/sizeof(cands[0])) && !path; i++) {
        Font f = LoadFontEx(cands[i], FONT_SIZES[0], NULL, 0);
        if (IsFontValid(f) && f.texture.id != 0) {
            g_fonts[0] = f;
            SetTextureFilter(f.texture, TEXTURE_FILTER_BILINEAR);
            path = cands[i];
        }
    }
    for (int i = 1; i < FONT_COUNT; i++) {
        if (path) {
            g_fonts[i] = LoadFontEx(path, FONT_SIZES[i], NULL, 0);
            if (IsFontValid(g_fonts[i]) && g_fonts[i].texture.id != 0)
                SetTextureFilter(g_fonts[i].texture, TEXTURE_FILTER_BILINEAR);
            else
                g_fonts[i] = GetFontDefault();
        } else {
            g_fonts[i] = GetFontDefault();
        }
    }
    if (!path) g_fonts[0] = GetFontDefault();
    g_fonts_ok = (path != NULL);
    /* the legible body family: one asset, both path spellings.  If it is
       missing the display face is used for body text too (old behaviour,
       never a blank UI). */
    g_fonts_body_ok = false;
    {
        static const char *body_cands[] = {
            "fonts/ui_body.ttf", "assets/fonts/ui_body.ttf",
            "fonts\\ui_body.ttf", "assets\\fonts\\ui_body.ttf"
        };
        const char *bpath = NULL;
        Font b0 = { 0 };
        for (int i = 0; i < (int)(sizeof(body_cands)/sizeof(body_cands[0])) && !bpath; i++) {
            Font f = LoadFontEx(body_cands[i], FONT_SIZES[0], NULL, 0);
            if (IsFontValid(f) && f.texture.id != 0) {
                b0 = f;
                bpath = body_cands[i];
            }
        }
        if (bpath) {
            g_fonts_body[0] = b0;
            SetTextureFilter(b0.texture, TEXTURE_FILTER_BILINEAR);
            g_fonts_body_ok = true;
            for (int i = 1; i < FONT_COUNT; i++) {
                Font b = LoadFontEx(bpath, FONT_SIZES[i], NULL, 0);
                if (IsFontValid(b) && b.texture.id != 0) {
                    g_fonts_body[i] = b;
                    SetTextureFilter(b.texture, TEXTURE_FILTER_BILINEAR);
                } else {
                    g_fonts_body[i] = g_fonts[i];
                }
            }
        } else {
            for (int i = 0; i < FONT_COUNT; i++) g_fonts_body[i] = g_fonts[i];
        }
        __android_log_print(ANDROID_LOG_INFO, "MATTER",
                            "android font: display %s (%d glyphs) body %s (%d glyphs)",
                            path ? path : "default",
                            g_fonts_ok ? g_fonts[0].glyphCount : 0,
                            bpath ? bpath : "fallback",
                            g_fonts_body_ok ? g_fonts_body[0].glyphCount : 0);
    }
#else
    const char *path = NULL;
    for (int i = 0; i < (int)(sizeof(cands)/sizeof(cands[0])); i++) {
        if (FileExists(cands[i])) { path = cands[i]; break; }
    }
    for (int i = 0; i < FONT_COUNT; i++) {
        if (path) {
            g_fonts[i] = LoadFontEx(path, FONT_SIZES[i], NULL, 0);
            SetTextureFilter(g_fonts[i].texture, TEXTURE_FILTER_BILINEAR);
        } else {
            g_fonts[i] = GetFontDefault();
        }
    }
    g_fonts_ok = (path != NULL);
#endif
    palette_load(THEME_ABYSS);
}

void ui_shutdown(void) {
    if (!g_fonts_ok) return;
#if defined(__ANDROID__)
    if (g_fonts_body_ok)
        for (int i = 0; i < FONT_COUNT; i++) UnloadFont(g_fonts_body[i]);
    g_fonts_body_ok = false;
#endif
    for (int i = 0; i < FONT_COUNT; i++) UnloadFont(g_fonts[i]);
    g_fonts_ok = false;
}

/* Body font: the second Android family when it loaded, otherwise the
   original single family (desktop, web and the missing-asset fallback). */
Font ui_font(float px) {
#if defined(__ANDROID__)
    if (g_fonts_body_ok) {
        for (int i = 0; i < FONT_COUNT; i++)
            if (FONT_SIZES[i] >= px) return g_fonts_body[i];
        return g_fonts_body[FONT_COUNT - 1];
    }
#endif
    for (int i = 0; i < FONT_COUNT; i++) if (FONT_SIZES[i] >= px) return g_fonts[i];
    return g_fonts[FONT_COUNT - 1];
}

/* Display font: always the pixel/technical face.  Used for the wordmark and
   screen headlines on Android; on desktop/web it is the only face, so shared
   draw code can call this harmlessly. */
Font ui_font_display(float px) {
    for (int i = 0; i < FONT_COUNT; i++) if (FONT_SIZES[i] >= px) return g_fonts[i];
    return g_fonts[FONT_COUNT - 1];
}

/* Android legibility: lift the muted grey-blue labels and any half-alpha
   copy enough to keep >= 4.5:1 against the dark panels without touching the
   bright accents or the intentional fades (alpha < 100).  Desktop and web
   colours are untouched. */
#if defined(__ANDROID__)
static Color ui_legible_color(Color c) {
    if (c.a >= 100 && c.a < 235) c.a = (unsigned char)fminf(255.0f, c.a + 22.0f);
    int mx = c.r > c.g ? (c.r > c.b ? c.r : c.b) : (c.g > c.b ? c.g : c.b);
    int mn = c.r < c.g ? (c.r < c.b ? c.r : c.b) : (c.g < c.b ? c.g : c.b);
    if (mx - mn < 64 && mx > 48 && mx < 208) {
        c.r = (unsigned char)(c.r * 1.16f + 9.0f);
        c.g = (unsigned char)(c.g * 1.16f + 9.0f);
        c.b = (unsigned char)(c.b * 1.16f + 9.0f);
    }
    return c;
}
#endif

/* ---- measured-text width cache ------------------------------------- */
/* PERF: ui_w() is called dozens of times per frame (right-aligned labels,
   centred button captions, auto-layout).  raylib's MeasureTextEx() walks
   every codepoint of the string on each call; the width only depends on
   (px, text).  Memoise it in a small open-addressed table.  Strings are
   copied (<= UI_WCACHE_SLEN-1 bytes) so rotating F() buffers are safe. */
#define UI_WCACHE_SIZE 1024
#define UI_WCACHE_SLEN 48
typedef struct { float px; float w; char s[UI_WCACHE_SLEN]; } UiWCacheEntry;
static UiWCacheEntry g_wcache[UI_WCACHE_SIZE];

static uint32_t wcache_hash(const char *s, float px) {
    uint32_t h = 2166136261u;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        h ^= *p; h *= 16777619u;
    }
    uint32_t bits = 0;
    memcpy(&bits, &px, sizeof(bits));
    h ^= bits; h *= 16777619u;
    return h;
}

float ui_w(const char *s, float px) {
    if (!s || !*s) return 0.0f;
    size_t len = strlen(s);
    if (len >= UI_WCACHE_SLEN) return MeasureTextEx(ui_font(px), s, px, 0.0f).x;
    uint32_t idx = wcache_hash(s, px) & (UI_WCACHE_SIZE - 1);
    for (int probe = 0; probe < 8; probe++) {
        const UiWCacheEntry *e = &g_wcache[(idx + (uint32_t)probe) & (UI_WCACHE_SIZE - 1)];
        if (e->s[0] == '\0') break;
        if (e->px == px && strcmp(e->s, s) == 0) return e->w;
    }
    float w = MeasureTextEx(ui_font(px), s, px, 0.0f).x;
    for (int probe = 0; probe < 8; probe++) {
        UiWCacheEntry *e = &g_wcache[(idx + (uint32_t)probe) & (UI_WCACHE_SIZE - 1)];
        if (e->s[0] == '\0' || probe == 7) {
            e->px = px;
            e->w = w;
            memcpy(e->s, s, len + 1);
            break;
        }
    }
    return w;
}

void ui_text(const char *s, float x, float y, float px, Color c) {
    if (!s || !*s) return;
#if defined(__ANDROID__)
    c = ui_legible_color(c);
#endif
    DrawTextEx(ui_font(px), s, (Vector2){ x, y }, px, 0.0f, c);
}
void ui_text_r(const char *s, float xr, float y, float px, Color c) {
    ui_text(s, xr - ui_w(s, px), y, px, c);
}
void ui_text_c(const char *s, float xc, float y, float px, Color c) {
    ui_text(s, xc - ui_w(s, px) * 0.5f, y, px, c);
}

/* ---- display-face variants (logo / headlines; identical on desktop/web) */
float ui_w_display(const char *s, float px) {
    if (!s || !*s) return 0.0f;
    return MeasureTextEx(ui_font_display(px), s, px, 0.0f).x;
}
void ui_text_display(const char *s, float x, float y, float px, Color c) {
    if (!s || !*s) return;
    DrawTextEx(ui_font_display(px), s, (Vector2){ x, y }, px, 0.0f, c);
}
void ui_text_display_r(const char *s, float xr, float y, float px, Color c) {
    ui_text_display(s, xr - ui_w_display(s, px), y, px, c);
}
void ui_text_display_c(const char *s, float xc, float y, float px, Color c) {
    ui_text_display(s, xc - ui_w_display(s, px) * 0.5f, y, px, c);
}
void ui_text_shadow(const char *s, float x, float y, float px, Color c) {
    Color sh = (Color){ 0, 0, 0, 170 };
    ui_text(s, x + px * 0.055f, y + px * 0.055f, px, sh);
    ui_text(s, x, y, px, c);
}

/* ------------------------------------------------------------------ */
/* primitives                                                         */
/* ------------------------------------------------------------------ */
/* turn-51: small colour helper for the polish pass (sheen, hover tints) */
Color ui_mix_color(Color a, Color b, float t) {
    t = clampf(t, 0.0f, 1.0f);
    return (Color){
        (unsigned char)((float)a.r + ((float)b.r - (float)a.r) * t),
        (unsigned char)((float)a.g + ((float)b.g - (float)a.g) * t),
        (unsigned char)((float)a.b + ((float)b.b - (float)a.b) * t),
        a.a
    };
}

void ui_panel(Rectangle r, Color fill, Color border) {
    /* soft drop shadow, rounded body, hairline border */
    float rad = 0.06f;
    DrawRectangleRounded((Rectangle){ r.x + 3, r.y + 4, r.width, r.height }, rad, 6,
                         (Color){ 0, 0, 0, 70 });
    DrawRectangleRounded(r, rad, 6, fill);
    DrawRectangleRoundedLines((Rectangle){ r.x, r.y, r.width, r.height }, rad, 6, border);
}

void ui_hline(float x0, float x1, float y, Color c) {
    DrawRectangle((int)x0, (int)y, (int)(x1 - x0), 1, c);
}

void ui_bar(Rectangle r, float pct, Color fill, Color back) {
    DrawRectangleRec(r, back);
    pct = clampf(pct, 0.0f, 1.0f);
    if (pct <= 0.0f) return;
    Rectangle f = r;
    f.width = r.width * pct;
    DrawRectangleRec(f, fill);
}

void ui_chip(float x, float y, const char *s, float px, Color fg, Color bg) {
    float w = ui_w(s, px) + px * 0.7f;
    Rectangle r = { x, y, w, px * 1.45f };
    DrawRectangleRec(r, bg);
    ui_text(s, r.x + px * 0.35f, r.y + px * 0.2f, px, fg);
}

void ui_keycap(float x, float y, const char *s, float px, Color fg, Color bg, float *out_w) {
    float w = ui_w(s, px) + px * 0.9f;
    float h = px * 1.5f;
    DrawRectangleRounded((Rectangle){ x, y, w, h }, 0.28f, 4, bg);
    ui_text(s, x + px * 0.45f, y + px * 0.26f, px, fg);
    if (out_w) *out_w = w;
}

/* ------------------------------------------------------------------ */
/* numeric text field (UI-independent; see common.h)                  */
/* ------------------------------------------------------------------ */
void ui_num_begin(UiNumField *f, int value, int maxlen) {
    if (!f) return;
    memset(f, 0, sizeof(*f));
    if (maxlen < 1) maxlen = 1;
    if (maxlen > UI_NUM_MAXLEN) maxlen = UI_NUM_MAXLEN;
    f->maxlen = maxlen;
    if (value < 0) value = 0;
    if (value > 999999) value = 999999;
    snprintf(f->text, sizeof(f->text), "%d", value);
    f->len = (int)strlen(f->text);
    if (f->len > maxlen) f->len = maxlen;
    f->text[f->len] = '\0';
    f->caret = f->len;
    f->fresh = true;
    f->active = true;
}

void ui_num_cancel(UiNumField *f) {
    if (!f) return;
    f->active = false;
    f->fresh = false;
    f->caret = 0;
    f->len = 0;
    f->text[0] = '\0';
}

bool ui_num_active(const UiNumField *f) { return f && f->active; }

bool ui_num_insert(UiNumField *f, char ch) {
    if (!f || !f->active) return false;
    if (ch < '0' || ch > '9') return false;     /* digit-only filter   */
    if (f->fresh) {                             /* first key overwrites */
        f->len = 0;
        f->caret = 0;
        f->text[0] = '\0';
        f->fresh = false;
    }
    if (f->len >= f->maxlen) return false;
    if (f->caret < 0) f->caret = 0;
    if (f->caret > f->len) f->caret = f->len;
    memmove(&f->text[f->caret + 1], &f->text[f->caret],
            (size_t)(f->len - f->caret + 1));
    f->text[f->caret] = ch;
    f->len++;
    f->caret++;
    return true;
}

bool ui_num_backspace(UiNumField *f) {
    if (!f || !f->active) return false;
    if (f->fresh) {                 /* backspace edits the seeded value */
        f->fresh = false;
        f->caret = f->len;
    }
    if (f->caret <= 0) return false;
    memmove(&f->text[f->caret - 1], &f->text[f->caret],
            (size_t)(f->len - f->caret + 1));
    f->caret--;
    f->len--;
    return true;
}

bool ui_num_delete(UiNumField *f) {
    if (!f || !f->active) return false;
    if (f->fresh) { f->fresh = false; f->caret = f->len; }
    if (f->caret >= f->len) return false;
    memmove(&f->text[f->caret], &f->text[f->caret + 1],
            (size_t)(f->len - f->caret));
    f->len--;
    return true;
}

void ui_num_move(UiNumField *f, int delta) {
    if (!f || !f->active) return;
    f->fresh = false;
    f->caret = clampi(f->caret + delta, 0, f->len);
}

void ui_num_home(UiNumField *f) {
    if (!f || !f->active) return;
    f->fresh = false;
    f->caret = 0;
}

void ui_num_end(UiNumField *f) {
    if (!f || !f->active) return;
    f->fresh = false;
    f->caret = f->len;
}

void ui_num_set_caret(UiNumField *f, int caret) {
    if (!f || !f->active) return;
    f->fresh = false;
    f->caret = clampi(caret, 0, f->len);
}

int ui_num_int(const UiNumField *f, int fallback) {
    if (!f || f->len <= 0) return fallback;
    long v = 0;
    for (int i = 0; i < f->len; i++) {
        v = v * 10 + (f->text[i] - '0');
        if (v > 9999999L) return 9999999;
    }
    return (int)v;
}

bool ui_num_commit(UiNumField *f, int *out, int vmin, int vmax) {
    if (!f || !f->active) return false;
    int v = ui_num_int(f, -1);
    if (v < 0) {                    /* empty: nothing to apply */
        ui_num_cancel(f);
        return false;
    }
    v = clampi(v, vmin, vmax);
    if (out) *out = v;
    ui_num_cancel(f);
    return true;
}

/* ------------------------------------------------------------------ */
/* buttons                                                            */
/* ------------------------------------------------------------------ */
float ui_button_w(const char *label, float px) { return ui_w(label, px) + px * 1.3f; }

bool ui_button_hit(Rectangle r) {
    /* Android: a tap (release inside the down control, <= 12 dp, <= 600 ms),
       so a drag that starts on the button scrolls instead of firing it.
       Desktop/web: unchanged press edge. */
    return ui_tap_hit(r);
}

void ui_button_draw(Rectangle r, const char *label, bool on, Color accent, float px) {
    /* turn-51 polish: every button is a small glass keycap - a vertical
       sheen across the top half, a shadowed bottom lip, a lit outline on
       the active state and a quiet accent-tinted outline on hover.  Hover
       is read from the shared canvas mouse so the lab bar chips (which do
       not pass a hover flag) get the same feedback as the menu buttons. */
    Color line = pal()->line;
    bool hover = false;
    if (!on && r.width > 4.0f && r.height > 2.0f) {
        hover = CheckCollisionPointRec(ui_mouse(), r);
    }
    Color bg;
    if (on) {
        bg = accent;
    } else {
        bg = (Color){ line.r, line.g, line.b, hover ? 225 : 185 };
        if (hover) bg = ui_mix_color(bg, accent, 0.22f);
    }
    if (r.width > 6.0f && r.height > 3.0f) {
        /* soft shadow under the key (kept tiny so it never collides with
           the next chip in a dense bar) */
        DrawRectangleRounded((Rectangle){ r.x + 1.0f, r.y + 2.0f, r.width, r.height },
                             0.35f, 4, (Color){ 0, 0, 0, 46 });
    }
    DrawRectangleRounded(r, 0.35f, 4, bg);
    if (r.width > 6.0f && r.height > 3.0f) {
        float inset = fminf(3.0f, r.width * 0.15f);
        int iw = (int)fmaxf(1.0f, r.width - 2.0f * inset);
        int sh = (int)fmaxf(2.0f, r.height * 0.44f);
        /* top sheen: lit keys catch white light, idle keys a smaller blue
           sheen that lifts them off the bar */
        Color top = on ? (Color){ 255, 255, 255, 62 }
                       : (Color){ 210, 232, 255, hover ? 30 : 13 };
        DrawRectangleGradientV((int)(r.x + inset), (int)(r.y + 1.0f), iw, sh,
                               top, (Color){ top.r, top.g, top.b, 0 });
        DrawRectangle((int)(r.x + inset), (int)(r.y + r.height - 2.0f), iw, 1,
                      on ? (Color){ 0, 0, 0, 60 } : (Color){ 0, 0, 0, 64 });
        if (hover)
            DrawRectangleRoundedLines(r, 0.35f, 4,
                                      (Color){ accent.r, accent.g, accent.b, 210 });
        else if (on)
            DrawRectangleRoundedLines(r, 0.35f, 4, (Color){ 255, 255, 255, 46 });
        else
            DrawRectangle((int)(r.x + inset), (int)(r.y + 1.0f), iw, 1,
                          (Color){ line.r, line.g, line.b, 120 });
    }
    float tw = ui_w(label, px);
    Color fg = on ? pal()->bg : (hover ? ui_mix_color(pal()->text, accent, 0.22f) : pal()->text);
    ui_text(label, r.x + (r.width - tw) * 0.5f,
            r.y + (r.height - px) * 0.5f - px * 0.10f, px, fg);
}

/* ------------------------------------------------------------------ */
/* sliders                                                            */
/* ------------------------------------------------------------------ */
static int g_drag_id = -1;
static int g_hover_id = -1;
static int g_focus_id = -1;
#if defined(__ANDROID__)
/* touch slider candidate: the row the finger started on, pending the
   axis test.  No value changes until the gesture is a horizontal drag
   (or a clean tap on release), so a vertical scroll cannot nudge it. */
static int g_slider_candidate = -1;
#endif

void ui_begin_frame(void) {
    g_hover_id = -1;
    g_focus_id = -1;
    g_ui_capture = false;
    /* a guide is a one-frame signal set by input; drop last frame's */
    g_guide_x_on = g_guide_y_on = false;
}
bool ui_slider_busy(void) { return g_drag_id != -1 || g_hover_id != -1; }

Rectangle ui_slider_bar(Rectangle cell) {
    float s = ui_s();
    return (Rectangle){ cell.x, cell.y + UI_SLIDER_BAR_Y * s, cell.width,
                        UI_SLIDER_BAR_H * s };
}

Rectangle ui_slider_hit_rect(Rectangle cell) {
    float s = ui_s();
#if defined(__ANDROID__)
    /* Touch: a 22 px track is 13 dp on a 420 dpi phone - a fingertip misses
       it.  The whole row (rows are 30 design px apart) becomes the target,
       which is still the largest area that cannot overlap the next slider. */
    return (Rectangle){ cell.x - 6.0f * s, cell.y, cell.width + 12.0f * s, 30.0f * s };
#else
    return (Rectangle){ cell.x - 6.0f * s, cell.y + 6.0f * s,
                        cell.width + 12.0f * s, (UI_SLIDER_ROW - 6.0f) * s };
#endif
}

static float slider_pos(int value, int vmin, int vmax, bool logscale) {
    if (vmax <= vmin) return 0.0f;
    if (logscale && vmin > 0) {
        float t = logf((float)value / (float)vmin) / logf((float)vmax / (float)vmin);
        return clampf(t, 0.0f, 1.0f);
    }
    return clampf((float)(value - vmin) / (float)(vmax - vmin), 0.0f, 1.0f);
}

static int slider_value(float t, int vmin, int vmax, bool logscale) {
    t = clampf(t, 0.0f, 1.0f);
    if (logscale && vmin > 0)
        return clampi((int)lroundf((float)vmin * powf((float)vmax / (float)vmin, t)), vmin, vmax);
    return clampi((int)lroundf((float)vmin + t * (float)(vmax - vmin)), vmin, vmax);
}

int ui_slider_interact(Rectangle cell, int id, int *value, int vmin, int vmax,
                       int step, bool logscale) {
    Vector2 m = ui_mouse();
    Rectangle hit = ui_slider_hit_rect(cell);
    bool over = CheckCollisionPointRec(m, hit);
    int changed = 0;

    if (over) g_ui_capture = true;
    if (over) { g_hover_id = id; g_focus_id = id; }
    if (over) {
        float wheel = GetMouseWheelMove();
        if (wheel != 0.0f && g_drag_id == -1) {
            int nv = *value + (int)(wheel * (float)step);
            nv = clampi(nv, vmin, vmax);
            if (nv != *value) { *value = nv; changed = 1; }
        }
    }
#if defined(__ANDROID__)
    Rectangle bar = ui_slider_bar(cell);
    if (ui_press_hit(hit) && g_slider_candidate < 0 && g_drag_id < 0) {
        g_slider_candidate = id;
        g_focus_id = id;
        g_ui_capture = true;
    }
    if (g_slider_candidate == id) {
        g_ui_capture = true;
        if (ui_gesture_dragged()) {
            if (ui_gesture_axis() == UI_AXIS_HORIZONTAL) {
                g_drag_id = id;
                g_hover_id = id;
                float t = (m.x - bar.x) / (bar.width > 1.0f ? bar.width : 1.0f);
                int nv = slider_value(t, vmin, vmax, logscale);
                if (nv != *value) { *value = nv; changed = 1; }
            } else {
                /* mostly vertical: this is the sheet scrolling, not us */
                g_slider_candidate = -1;
                g_drag_id = -1;
            }
        }
        if (!IsMouseButtonDown(MOUSE_BUTTON_LEFT)) {
            if (ui_tap_hit(hit)) {
                /* a clean tap on the row jumps the value once */
                float t = (m.x - bar.x) / (bar.width > 1.0f ? bar.width : 1.0f);
                int nv = slider_value(t, vmin, vmax, logscale);
                if (nv != *value) { *value = nv; changed = 1; }
            }
            g_slider_candidate = -1;
            g_drag_id = -1;
        }
    }
#else
    if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT) && over) { g_drag_id = id; g_focus_id = id; }
    if (g_drag_id == id) {
        Rectangle bar = ui_slider_bar(cell);
        float t = (m.x - bar.x) / (bar.width > 1.0f ? bar.width : 1.0f);
        int nv = slider_value(t, vmin, vmax, logscale);
        if (nv != *value) { *value = nv; changed = 1; }
        g_hover_id = id; g_focus_id = id;
        g_ui_capture = true;
        if (IsMouseButtonReleased(MOUSE_BUTTON_LEFT)) g_drag_id = -1;
    }
#endif
    return changed;
}

void ui_slider_nudge(int *value, int vmin, int vmax, int step, int dir) {
    *value = clampi(*value + dir * step, vmin, vmax);
}

void ui_slider_draw(Rectangle cell, int id, const char *label, int value,
                    int vmin, int vmax, const char *valtext, const char *keys,
                    Color c, bool logscale, bool selected) {
    float s = ui_s();
    bool act = selected || (g_focus_id == id) || (g_drag_id == id);
    /* turn-50: a legible row - 15 px label and value, a 5 px track set
       24 px down a 40 px row, and a lifted tint of the parameter hue for
       the value even when the row is idle (the old code painted idle
       values in the muted grey-blue, so the number you were reading was
       the least legible thing in the row). */
    Color vc = { (unsigned char)(c.r + (255 - c.r) / 4),
                 (unsigned char)(c.g + (255 - c.g) / 4),
                 (unsigned char)(c.b + (255 - c.b) / 4), 255 };
    if (act) {
        Rectangle hl = { cell.x - 6.0f * s, cell.y + 1.0f * s,
                         cell.width + 12.0f * s, cell.height - 2.0f * s };
        DrawRectangleRounded(hl, 0.18f, 4, (Color){ c.r, c.g, c.b, 28 });
        /* a 2 px accent rail on the active row: a second, non-colour cue
           that this is the selected parameter */
        DrawRectangleRounded((Rectangle){ hl.x + 1.5f * s, hl.y + 6.0f * s,
                                          fmaxf(2.0f, 2.0f * s), hl.height - 12.0f * s },
                             0.5f, 3, (Color){ c.r, c.g, c.b, 235 });
    }
    ui_text(label, cell.x, cell.y + 1.0f * s, UI_T_BODY * s,
            act ? pal()->text : pal()->dim);
    if (valtext)
        ui_text_r(valtext, cell.x + cell.width, cell.y + 1.0f * s,
                  UI_T_BODY * s, act ? pal()->text : vc);

    float t = slider_pos(value, vmin, vmax, logscale);
    Rectangle bar = ui_slider_bar(cell);
    DrawRectangleRounded(bar, 0.5f, 4, (Color){ (unsigned char)(c.r / 5 + 10),
                                               (unsigned char)(c.g / 5 + 12),
                                               (unsigned char)(c.b / 5 + 16), 245 });
    if (t > 0.0f) {
        Rectangle fill = { bar.x, bar.y, bar.width * t, bar.height };
        DrawRectangleRounded(fill, 0.5f, 4, act ? c : (Color){ c.r, c.g, c.b, 235 });
        /* glass sheen along the top of the filled part of the track */
        if (fill.width > 6.0f * s) {
            DrawRectangleRounded((Rectangle){ fill.x + 2.0f * s, fill.y + 0.7f * s,
                                              fmaxf(1.0f, fill.width - 4.0f * s),
                                              fmaxf(1.0f, bar.height * 0.38f) },
                                 0.5f, 3, (Color){ 255, 255, 255, 52 });
        }
    }
    float kx = bar.x + bar.width * t;
    float kh = 18.0f * s, kw = 6.0f * s;
    float ky = bar.y + bar.height * 0.5f;
    /* turn-51 polish: a soft halo around the knob while the row is active
       (or hovered), a rounded pill knob with a dark outline and a vertical
       glint, so the value reads as a real handle on the track. */
    if (act) {
        DrawCircleV((Vector2){ kx, ky }, 11.0f * s, (Color){ c.r, c.g, c.b, 38 });
        DrawCircleV((Vector2){ kx, ky }, 7.8f * s, (Color){ c.r, c.g, c.b, 64 });
    }
    Rectangle kn = { kx - kw * 0.5f, ky - kh * 0.5f, kw, kh };
    DrawRectangleRounded(kn, 0.45f, 4, act ? pal()->text : vc);
    DrawRectangleRoundedLines(kn, 0.45f, 4, (Color){ 0, 0, 0, act ? 80 : 55 });
    DrawRectangle((int)(kx - 0.5f * s), (int)(ky - kh * 0.5f + 3.2f * s),
                  (int)fmaxf(1.0f, 1.0f * s), (int)fmaxf(2.0f, kh - 6.4f * s),
                  (Color){ 0, 0, 0, 58 });
    if (act) {
        DrawRectangleRoundedLines(kn, 0.45f, 4,
                                  (Color){ c.r, c.g, c.b, 220 });
    }
    if (act) {
        DrawRectangleLinesEx((Rectangle){ bar.x - 1, bar.y - 1, bar.width + 2, bar.height + 2 },
                             1.0f, (Color){ pal()->text.r, pal()->text.g, pal()->text.b, 140 });
    }
    if (keys) ui_text(keys, cell.x, cell.y + cell.height - 13.0f * s, UI_T_MICRO * s,
                      (Color){ pal()->dim.r, pal()->dim.g, pal()->dim.b, 235 });
}

/* ------------------------------------------------------------------ */
/* anchored auto-sized panels: drag, resize scale, snap, persistence  */
/* ------------------------------------------------------------------ */
typedef struct {
    UiPanel    *p;
    const char *key;
    float       def_x, def_y;
} PanelSlot;

static PanelSlot g_slots[UI_MAX_PANELS];
static int       g_nslots = 0;
static float     g_top_bound = 0.0f, g_bot_bound = 0.0f;

static float panel_scale(const UiPanel *p) {
    float s = p->scale > 0.0f ? p->scale : 1.0f;
    /* auto-layout fit: only ever shrinks (a small window at a big UI SCALE
       must still show every panel without overlap). 0 means "not fitted". */
    if (p->fit > 0.0f && p->fit < 1.0f) s *= p->fit;
    return s;
}

float ui_panel_effective_scale(const UiPanel *p) { return panel_scale(p); }

static float panel_scale_clamp(float s) { return clampf(s, UI_PANEL_SCALE_MIN, UI_PANEL_SCALE_MAX); }

/* the un-scaled panel size: content measured at the base ui scale */
static void panel_base_size(const UiPanel *p, float *bw, float *bh) {
    float s = ui_s_base();
    float title = UI_TITLE_H * s;
    if (bw) *bw = p->content_w + 2.0f * UI_PANEL_PAD * s;
    if (bh) *bh = p->collapsed ? title : title + 8.0f * s + p->content_h + 10.0f * s;
}

static void panel_size(const UiPanel *p, float *w, float *h) {
    float bw = 0.0f, bh = 0.0f, sc = panel_scale(p);
    panel_base_size(p, &bw, &bh);
    if (w) *w = bw * sc;
    if (h) *h = bh * sc;
}

void ui_panel_reset(UiPanel *p, bool visible) {
    if (!p) return;
    memset(p, 0, sizeof(*p));
    p->visible = visible;
    p->scale = 1.0f;
    p->slot = -1;
}

void ui_panel_set_content(UiPanel *p, float w, float h) {
    p->content_w = w;
    p->content_h = h;
}

float ui_panel_width(const UiPanel *p) {
    float bw = 0.0f;
    panel_base_size(p, &bw, NULL);
    return bw * panel_scale(p);
}

float ui_panel_height(const UiPanel *p) {
    float bh = 0.0f;
    panel_base_size(p, NULL, &bh);
    return bh * panel_scale(p);
}

void ui_panel_place(UiPanel *p, float x, float y) {
    if (!p->visible) {
        p->box = (Rectangle){ 0, 0, 0, 0 };
        return;
    }
    p->box.x = x;
    p->box.y = y;
    panel_size(p, &p->box.width, &p->box.height);
}

Rectangle ui_panel_content(const UiPanel *p) {
    if (!p->visible || p->collapsed) return (Rectangle){ 0, 0, 0, 0 };
    float s = ui_s_base() * panel_scale(p);
    Rectangle r;
    r.x = p->box.x + UI_PANEL_PAD * s;
    r.y = p->box.y + UI_TITLE_H * s + 8.0f * s;
    r.width = p->content_w * panel_scale(p);
    r.height = p->content_h * panel_scale(p);
    return r;
}

/* ------------------------------------------------------------------ */
/* snapping                                                           */
/* ------------------------------------------------------------------ */
typedef struct {
    float x[UI_MAX_PANELS * 3 + 4];
    float y[UI_MAX_PANELS * 3 + 6];
    int   nx, ny;
} SnapLines;

static void snap_add_x(SnapLines *sl, float v) {
    if (sl->nx < (int)(sizeof(sl->x) / sizeof(sl->x[0]))) sl->x[sl->nx++] = v;
}
static void snap_add_y(SnapLines *sl, float v) {
    if (sl->ny < (int)(sizeof(sl->y) / sizeof(sl->y[0]))) sl->y[sl->ny++] = v;
}

/* canvas edges, both HUD bar edges and every other visible panel's
   left/centre/right and top/middle/bottom lines. */
static void snap_gather(SnapLines *sl, const UiPanel *self) {
    sl->nx = 0; sl->ny = 0;
    float vw = ui_vw(), vh = ui_vh();
    snap_add_x(sl, 0.0f); snap_add_x(sl, vw);
    snap_add_y(sl, 0.0f); snap_add_y(sl, vh);
    snap_add_y(sl, g_top_bound);
    snap_add_y(sl, vh - g_bot_bound);
    for (int i = 0; i < g_nslots; i++) {
        const UiPanel *q = g_slots[i].p;
        if (!q || q == self || !q->visible || q->box.width <= 0.0f) continue;
        snap_add_x(sl, q->box.x);
        snap_add_x(sl, q->box.x + q->box.width * 0.5f);
        snap_add_x(sl, q->box.x + q->box.width);
        snap_add_y(sl, q->box.y);
        snap_add_y(sl, q->box.y + q->box.height * 0.5f);
        snap_add_y(sl, q->box.y + q->box.height);
    }
}

/* move the box so whichever of its left/centre/right (top/middle/bottom)
   edge is nearest a target line lands exactly on it. */
static void snap_move_axis(float *pos, float size, const float *lines, int n,
                           float *guide, bool *on) {
    float best = UI_SNAP_MAGNET + 0.001f;
    float delta = 0.0f, target = 0.0f;
    bool found = false;
    float anchors[3] = { *pos, *pos + size * 0.5f, *pos + size };
    for (int i = 0; i < n; i++) {
        for (int a = 0; a < 3; a++) {
            float d = lines[i] - anchors[a];
            float ad = fabsf(d);
            if (ad < best) { best = ad; delta = d; target = lines[i]; found = true; }
        }
    }
    if (found) {
        *pos += delta;
        *guide = target;
        *on = true;
    } else {
        *on = false;
    }
}

/* nearest target to the moving bottom/right edge; returns the snapped
   size and the guide line. */
static float snap_edge_axis(float start, float size, const float *lines, int n,
                            float *guide, bool *on) {
    float edge = start + size;
    float best = UI_SNAP_MAGNET + 0.001f, target = 0.0f;
    bool found = false;
    for (int i = 0; i < n; i++) {
        float d = fabsf(lines[i] - edge);
        if (d < best) { best = d; target = lines[i]; found = true; }
    }
    if (!found) { *on = false; return size; }
    float ns = target - start;
    if (ns < 8.0f) { *on = false; return size; }
    *guide = target;
    *on = true;
    return ns;
}

static void clamp_panel_pos(float *x, float *y, float w, float h) {
    float vw = ui_vw(), vh = ui_vh();
    if (w >= vw) *x = 0.0f; else *x = clampf(*x, 0.0f, vw - w);
    if (h >= vh) *y = 0.0f; else *y = clampf(*y, 0.0f, vh - h);
}

/* ------------------------------------------------------------------ */
/* layout registry, drag / resize, persistence                        */
/* ------------------------------------------------------------------ */
void ui_layout_set_bounds(float top_h, float bottom_h) {
    g_top_bound = top_h;
    g_bot_bound = bottom_h;
}

/* ------------------------------------------------------------------ */
/* exclusive pointer ownership                                        */
/* ------------------------------------------------------------------ */
/* One press belongs to one panel for the whole gesture.  The registry
   is filled by main.c in draw order, so the last registered panel is
   the one the user sees on top.  The HUD bars are painted above every
   panel, but only their real controls are allowed to swallow a press:
   main.c installs g_ptr_chrome_hit, which marks the tab/button/slider
   rectangles the bar input itself acts on.  Every other point in a bar
   falls through to the topmost panel under it, which is what makes a
   panel tucked under a bar draggable again.  A press on bare canvas
   belongs to the world. */
static UiPanel *g_ptr_order[UI_MAX_PANELS];
static int      g_ptr_n = 0;
static UiPanel *g_ptr_owner = NULL;
static bool     g_ptr_down = false;
static bool     g_ptr_pressed = false;
static UiChromeHitFn g_ptr_chrome_hit = NULL;   /* NULL: bars opaque */

/* headless injection (--layouttest): never touches raylib's mouse */
static bool    g_ptr_test = false;
static Vector2 g_ptr_test_pos = { 0, 0 };
static bool    g_ptr_test_down = false;
static bool    g_ptr_test_edge = false;

void ui_pointer_set_chrome_hit(UiChromeHitFn fn) { g_ptr_chrome_hit = fn; }

void ui_pointer_order_reset(void) { g_ptr_n = 0; }

void ui_pointer_register(UiPanel *p) {
    if (!p || g_ptr_n >= UI_MAX_PANELS) return;
    g_ptr_order[g_ptr_n++] = p;
}

static UiPanel *pointer_topmost(Vector2 m) {
    for (int i = g_ptr_n - 1; i >= 0; i--) {
        UiPanel *p = g_ptr_order[i];
        if (!p || !p->visible || p->box.width <= 0.0f || p->box.height <= 0.0f) continue;
        if (CheckCollisionPointRec(m, p->box)) return p;
    }
    return NULL;
}

static bool pointer_in_chrome(Vector2 m) {
    return m.y < g_top_bound - 0.01f || m.y >= ui_vh() - g_bot_bound + 0.01f;
}

void ui_pointer_begin_frame(void) {
    Vector2 m = g_ptr_test ? g_ptr_test_pos : ui_mouse();
    bool down = g_ptr_test ? g_ptr_test_down : IsMouseButtonDown(MOUSE_BUTTON_LEFT);
    bool pressed = g_ptr_test ? g_ptr_test_edge : IsMouseButtonPressed(MOUSE_BUTTON_LEFT);
    g_ptr_down = down;
    g_ptr_pressed = pressed;
    if (!down) { g_ptr_owner = NULL; }
    if (pressed) {
        if (g_ptr_test) g_ptr_test_edge = false;   /* edge lives one frame */
        /* A bar control wins its press; an empty part of a bar falls
           through to the panel underneath (if any).  Without a registered
           hit test the entire bar stays opaque. */
        bool chrome_control = pointer_in_chrome(m) &&
                              (!g_ptr_chrome_hit || g_ptr_chrome_hit(m));
        g_ptr_owner = chrome_control ? NULL : pointer_topmost(m);
    }
}

UiPanel *ui_pointer_owner(void) { return g_ptr_owner; }
bool ui_pointer_down(void) { return g_ptr_down; }
bool ui_pointer_pressed(void) { return g_ptr_pressed; }

bool ui_pointer_capture(const UiPanel *p) {
    if (!g_ptr_down) return true;          /* no gesture: hover is free */
    return g_ptr_owner == p;               /* chrome / other panel: ignore */
}

void ui_pointer_test_begin(void) {
    g_ptr_test = true;
    g_ptr_test_down = false;
    g_ptr_test_edge = false;
    g_ptr_owner = NULL;
    g_ptr_down = false;
    g_ptr_pressed = false;
}
void ui_pointer_test_move(Vector2 p) {
    g_ptr_test_pos = p;
    g_mouse_canvas = p;
}
void ui_pointer_test_press(Vector2 p) {
    ui_pointer_test_move(p);
    g_ptr_test_down = true;
    g_ptr_test_edge = true;
}
void ui_pointer_test_drag(Vector2 p) {
    ui_pointer_test_move(p);
    g_ptr_test_down = true;
    g_ptr_test_edge = false;
}
void ui_pointer_test_release(Vector2 p) {
    ui_pointer_test_move(p);
    g_ptr_test_down = false;
    g_ptr_test_edge = false;
}
void ui_pointer_test_end(void) {
    g_ptr_test = false;
    g_ptr_owner = NULL;
    g_ptr_down = false;
    g_ptr_pressed = false;
}

void ui_panel_attach(UiPanel *p, const char *key, float def_x, float def_y) {
    if (!p) return;
    p->key = key;
    p->def_x = def_x;
    p->def_y = def_y;
    if (p->scale <= 0.0f) p->scale = 1.0f;
    for (int i = 0; i < g_nslots; i++)
        if (g_slots[i].p == p) { g_slots[i].key = key; g_slots[i].def_x = def_x; g_slots[i].def_y = def_y; return; }
    if (g_nslots < UI_MAX_PANELS) {
        p->slot = g_nslots;
        g_slots[g_nslots].p = p;
        g_slots[g_nslots].key = key;
        g_slots[g_nslots].def_x = def_x;
        g_slots[g_nslots].def_y = def_y;
        g_nslots++;
    }
}

void ui_panel_layout_reset(void) {
    for (int i = 0; i < g_nslots; i++) {
        UiPanel *p = g_slots[i].p;
        if (!p) continue;
        p->visible = true;
        p->collapsed = false;
        p->scale = 1.0f;
        p->fit = 1.0f;
        p->placed = false;
        p->dragging = p->resizing = false;
        p->snap_x = p->snap_y = false;
        p->x = g_slots[i].def_x;
        p->y = g_slots[i].def_y;
        p->home_x = p->x;
        p->home_y = p->y;
        ui_panel_place(p, p->x, p->y);
    }
    g_guide_x_on = g_guide_y_on = false;
}

bool ui_panel_layout_load(const char *key, const char *value) {
    if (!key || !value || strncmp(key, "panel_", 6) != 0) return false;
    UiPanel *p = NULL;
    for (int i = 0; i < g_nslots; i++)
        if (g_slots[i].key && !strcmp(g_slots[i].key, key)) { p = g_slots[i].p; break; }
    if (!p) return false;
    float x = 0.0f, y = 0.0f, sc = 1.0f;
    int collapsed = 0, placed = 1;
    int n = sscanf(value, "%f,%f,%f,%d,%d", &x, &y, &sc, &collapsed, &placed);
    if (n < 4) return false;
    p->x = x;
    p->y = y;
    p->home_x = x;
    p->home_y = y;
    p->scale = panel_scale_clamp(sc);
    p->fit = 1.0f;
    p->collapsed = collapsed != 0;
    p->placed = (n >= 5) ? (placed != 0) : true;
    p->dragging = p->resizing = false;
    ui_panel_place(p, p->x, p->y);
    return true;
}

void ui_panel_layout_save(FILE *out) {
    if (!out) return;
    for (int i = 0; i < g_nslots; i++) {
        const UiPanel *p = g_slots[i].p;
        if (!p || !g_slots[i].key) continue;
        /* turn-53: persist the user's chosen position, not the responsive
           position layout_ui derived for the current window/UI scale.
           Auto-laid panels (placed == false) still save their derived
           position, which is ignored on load until the user moves them. */
        const float sx = p->placed ? p->home_x : p->x;
        const float sy = p->placed ? p->home_y : p->y;
#if defined(__EMSCRIPTEN__)
        /* the web canvas may be render-scaled; persist full-viewport
           coordinates so the layout survives a session at low quality */
        float lr = ui_web_layout_ratio();
        fprintf(out, "%s=%.2f,%.2f,%.4f,%d,%d\n", g_slots[i].key,
                (double)(sx / lr), (double)(sy / lr),
                (double)(p->scale > 0.0f ? p->scale : 1.0f),
                p->collapsed ? 1 : 0, p->placed ? 1 : 0);
#else
        fprintf(out, "%s=%.2f,%.2f,%.4f,%d,%d\n", g_slots[i].key,
                (double)sx, (double)sy,
                (double)(p->scale > 0.0f ? p->scale : 1.0f),
                p->collapsed ? 1 : 0, p->placed ? 1 : 0);
#endif
    }
}

#if defined(__EMSCRIPTEN__)
/* Keep the visual panel layout when the render scale changes: positions are
   in canvas pixels, and the whole canvas is stretched back to the viewport,
   so multiplying by new_width/old_width preserves what the owner sees. */
void ui_panel_layout_scale_positions(float ratio) {
    if (!(ratio > 0.01f) || ratio > 4.0f) return;
    for (int i = 0; i < g_nslots; i++) {
        UiPanel *p = g_slots[i].p;
        if (!p || !p->placed) continue;
        p->home_x *= ratio;
        p->home_y *= ratio;
        p->x *= ratio;
        p->y *= ratio;
        ui_panel_place(p, p->x, p->y);
    }
}
#endif

void ui_panel_set_pos(UiPanel *p, float x, float y) {
    if (!p) return;
    float w = 0.0f, h = 0.0f;
    panel_size(p, &w, &h);
    clamp_panel_pos(&x, &y, w, h);
    p->x = x;
    p->y = y;
    p->home_x = x;
    p->home_y = y;
    p->placed = true;
    ui_panel_place(p, x, y);
}

void ui_panel_nudge(UiPanel *p, float dx, float dy) {
    if (!p) return;
    float w = 0.0f, h = 0.0f;
    panel_size(p, &w, &h);
    float x = p->box.x + dx, y = p->box.y + dy;
    SnapLines sl;
    snap_gather(&sl, p);
    snap_move_axis(&x, w, sl.x, sl.nx, &g_guide_x, &g_guide_x_on);
    snap_move_axis(&y, h, sl.y, sl.ny, &g_guide_y, &g_guide_y_on);
    clamp_panel_pos(&x, &y, w, h);
    p->x = x;
    p->y = y;
    p->home_x = x;
    p->home_y = y;
    p->placed = true;
    ui_panel_place(p, x, y);
}

void ui_panel_scale_step(UiPanel *p, float delta) {
    if (!p) return;
    /* the user's own scale, not the layout-only fit multiplier */
    p->scale = panel_scale_clamp((p->scale > 0.0f ? p->scale : 1.0f) + delta);
    float w = 0.0f, h = 0.0f;
    panel_size(p, &w, &h);
    float x = p->box.x, y = p->box.y;
    clamp_panel_pos(&x, &y, w, h);
    p->x = x;
    p->y = y;
    p->home_x = x;
    p->home_y = y;
    ui_panel_place(p, x, y);
}

void ui_panel_drag_begin(UiPanel *p, Vector2 mouse) {
    if (!p) return;
    p->dragging = true;
    p->resizing = false;
    p->drag_dist = 0.0f;
    p->drag_dx = mouse.x - p->box.x;
    p->drag_dy = mouse.y - p->box.y;
    if (p->drag_dx < 0.0f) p->drag_dx = 0.0f;
    if (p->drag_dy < 0.0f) p->drag_dy = 0.0f;
}

void ui_panel_drag_to(UiPanel *p, Vector2 mouse) {
    if (!p || !p->dragging) return;
    float w = p->box.width, h = p->box.height;
    float x = mouse.x - p->drag_dx;
    float y = mouse.y - p->drag_dy;
    /* a click on the title bar must not silently pin an auto-laid panel:
       only real movement hands the position over to the user */
    p->drag_dist += fabsf(x - p->box.x) + fabsf(y - p->box.y);
    if (p->drag_dist > 2.0f) p->placed = true;
    if (!p->placed) return;
    SnapLines sl;
    snap_gather(&sl, p);
    snap_move_axis(&x, w, sl.x, sl.nx, &g_guide_x, &g_guide_x_on);
    snap_move_axis(&y, h, sl.y, sl.ny, &g_guide_y, &g_guide_y_on);
    clamp_panel_pos(&x, &y, w, h);
    p->x = x;
    p->y = y;
    p->home_x = x;
    p->home_y = y;
    ui_panel_place(p, x, y);
}

void ui_panel_drag_end(UiPanel *p) {
    if (!p) return;
    p->dragging = false;
    g_guide_x_on = g_guide_y_on = false;
}

void ui_panel_resize_begin(UiPanel *p, Vector2 mouse) {
    if (!p) return;
    p->resizing = true;
    p->dragging = false;
    p->placed = true;
    p->resize_mx = mouse.x;
    p->resize_my = mouse.y;
    p->resize_scale = p->scale > 0.0f ? p->scale : 1.0f;
}

void ui_panel_resize_to(UiPanel *p, Vector2 mouse) {
    if (!p || !p->resizing) return;
    float bw = 1.0f, bh = 1.0f;
    panel_base_size(p, &bw, &bh);
    if (bw < 1.0f) bw = 1.0f;
    if (bh < 1.0f) bh = 1.0f;
    float dx = mouse.x - p->resize_mx;
    float dy = mouse.y - p->resize_my;
    /* diagonal drag: the larger normalised movement wins, so pulling the
       corner right or down both grow the panel */
    float add = fmaxf(dx / bw, dy / bh);
    float sc = panel_scale_clamp(p->resize_scale + add);
    float w = bw * sc, h = bh * sc;

    SnapLines sl;
    snap_gather(&sl, p);
    float gx = 0.0f, gy = 0.0f;
    bool sx = false, sy = false;
    float sw = snap_edge_axis(p->x, w, sl.x, sl.nx, &gx, &sx);
    float sh = snap_edge_axis(p->y, h, sl.y, sl.ny, &gy, &sy);
    float dxs = sx ? fabsf(sw - w) : 1e9f;
    float dys = sy ? fabsf(sh - h) : 1e9f;
    float sn = 1.0f;
    if (dxs < 1e9f || dys < 1e9f) {
        if (dxs <= dys) sn = sw / bw;
        else            sn = sh / bh;
        if (sn >= UI_PANEL_SCALE_MIN && sn <= UI_PANEL_SCALE_MAX) {
            sc = sn;
            w = bw * sc;
            h = bh * sc;
            if (dxs <= dys) { g_guide_x = gx; g_guide_x_on = true; g_guide_y_on = false; }
            else            { g_guide_y = gy; g_guide_y_on = true; g_guide_x_on = false; }
        } else {
            sx = sy = false;
        }
    }
    if (!sx && !sy) g_guide_x_on = g_guide_y_on = false;
    p->scale = sc;
    float x = p->x, y = p->y;
    clamp_panel_pos(&x, &y, w, h);
    p->x = x;
    p->y = y;
    p->home_x = x;
    p->home_y = y;
    ui_panel_place(p, x, y);
}

void ui_panel_resize_end(UiPanel *p) {
    if (!p) return;
    p->resizing = false;
    g_guide_x_on = g_guide_y_on = false;
}

void ui_layout_draw_guides(void) {
    if (!g_guide_x_on && !g_guide_y_on) return;
    float vw = ui_vw(), vh = ui_vh();
    float y0 = g_top_bound + 4.0f, y1 = vh - g_bot_bound - 4.0f;
    Color c = pal()->accent2;
    c.a = 90;
    if (g_guide_x_on) DrawRectangle((int)g_guide_x, (int)y0, 1, (int)(y1 - y0), c);
    if (g_guide_y_on) DrawRectangle(4, (int)g_guide_y, (int)(vw - 8), 1, c);
}

bool ui_layout_snap_active(float *guide_x, float *guide_y) {
    if (!g_guide_x_on && !g_guide_y_on) return false;
    if (guide_x) *guide_x = g_guide_x;
    if (guide_y) *guide_y = g_guide_y;
    return true;
}

/* collapse glyph, title bar and grip rectangles (call at the pushed scale) */
static Rectangle panel_draw_collapse_rect(const UiPanel *p) {
    float s = ui_s();
    float b = 20.0f * s;
    return (Rectangle){ p->box.x + p->box.width - b - 8.0f * s,
                        p->box.y + (UI_TITLE_H * s - b) * 0.5f, b, b };
}

static Rectangle panel_collapse_rect(const UiPanel *p) {
    float s = ui_s();
    return (Rectangle){ p->box.x + p->box.width - 32.0f * s, p->box.y + 2.0f * s,
                        30.0f * s, (UI_TITLE_H - 4.0f) * s };
}

static Rectangle panel_title_rect(const UiPanel *p) {
    float s = ui_s();
    return (Rectangle){ p->box.x, p->box.y, p->box.width, (UI_TITLE_H - 2.0f) * s };
}

static Rectangle panel_grip_rect(const UiPanel *p) {
    float s = ui_s();
    float g = 20.0f * s;
    return (Rectangle){ p->box.x + p->box.width - g, p->box.y + p->box.height - g, g, g };
}

/* The title bar is the normal drag handle, but the HUD bars are painted
   over it.  When the whole title strip sits behind a bar there is no
   visible handle left, so ui_panel_input() lets the visible body start
   the drag instead and the panel can always be recovered.  Uses the
   panel's own scale rather than the current ui_scale_push() state, so
   the answer is the same from input, draw and test code. */
bool ui_panel_title_hidden(const UiPanel *p) {
    if (!p || !p->visible || p->box.width <= 0.0f || p->box.height <= 0.0f) return false;
    float title_h = (UI_TITLE_H - 2.0f) * ui_s_base() * panel_scale(p);
    float y0 = p->box.y;
    float y1 = p->box.y + title_h;
    float work0 = g_top_bound;
    float work1 = ui_vh() - g_bot_bound;
    if (work1 <= work0 + 0.01f) return true;      /* no work area at all */
    return y1 <= work0 + 0.01f || y0 >= work1 - 0.01f;
}

Rectangle ui_panel_input(UiPanel *p) {
    if (!p->visible) return (Rectangle){ 0, 0, 0, 0 };
    float s = ui_s();
    Vector2 m = ui_mouse();
    if (CheckCollisionPointRec(m, p->box)) g_ui_capture = true;

    /* a gesture already in progress: only the owner keeps driving it */
    if (p->dragging) {
        if (ui_pointer_owner() == p && ui_pointer_down()) {
            ui_panel_drag_to(p, m);
            g_ui_capture = true;
        } else {
            ui_panel_drag_end(p);
        }
        return ui_panel_content(p);
    }
    if (p->resizing) {
        if (ui_pointer_owner() == p && ui_pointer_down()) {
            ui_panel_resize_to(p, m);
            g_ui_capture = true;
        } else {
            ui_panel_resize_end(p);
        }
        return ui_panel_content(p);
    }

    /* exclusive pointer ownership: while a press belongs to another panel
       (or to the HUD bars) this panel's widgets must not see it either,
       so its content rectangle is withheld until the gesture ends */
    if (!ui_pointer_capture(p)) return (Rectangle){ 0, 0, 0, 0 };

    bool pressed = ui_pointer_pressed();
    bool title_hidden = ui_panel_title_hidden(p);

    /* when the title strip is behind a bar its [-] glyph is invisible too:
       do not let a press aimed at the panel toggle collapse by accident,
       the drag below is the only reachable action */
    if (pressed && !title_hidden && CheckCollisionPointRec(m, panel_collapse_rect(p))) {
        p->collapsed = !p->collapsed;
        g_ui_capture = true;
        ui_panel_place(p, p->box.x, p->box.y);
        return (Rectangle){ 0, 0, 0, 0 };
    }
    if (pressed && !p->collapsed && CheckCollisionPointRec(m, panel_grip_rect(p))) {
        ui_panel_resize_begin(p, m);
        g_ui_capture = true;
        return ui_panel_content(p);
    }
    if (pressed && CheckCollisionPointRec(m, panel_title_rect(p))) {
        ui_panel_drag_begin(p, m);
        g_ui_capture = true;
        return ui_panel_content(p);
    }
    /* body-drag fallback: with the title completely behind a HUD bar there
       is no visible handle left, so a press on the remaining (visible) body
       drags the panel back into reach.  The content rectangle is withheld
       for this press so a slider/button under the pointer cannot start a
       second gesture at the same time. */
    if (pressed && title_hidden && CheckCollisionPointRec(m, p->box)) {
        ui_panel_drag_begin(p, m);
        g_ui_capture = true;
        return (Rectangle){ 0, 0, 0, 0 };
    }
    (void)s;
    return ui_panel_content(p);
}

/* turn-51: tiny vector glyphs that sit left of a panel title.  They are
   purely decorative (the title word is still the label) and drawn from
   primitives, so they stay crisp at every UI scale and theme. */
static void panel_glyph_draw(Rectangle g, int kind, Color c) {
    float s = ui_s();
    if (kind == 1) {
        /* DATA: three rising read-out bars */
        float bw = fmaxf(1.6f, 2.4f * s), gap = fmaxf(1.2f, 1.9f * s);
        static const float hh[3] = { 0.40f, 0.64f, 0.94f };
        float base = g.y + g.height * 0.88f;
        for (int i = 0; i < 3; i++) {
            float bh = g.height * hh[i];
            DrawRectangle((int)(g.x + (float)i * (bw + gap)), (int)(base - bh),
                          (int)bw, (int)fmaxf(1.0f, bh),
                          i == 2 ? c : (Color){ c.r, c.g, c.b, 170 });
        }
    } else if (kind == 2) {
        /* PHYSICS: two parameter tracks with knobs - reads clearly as a
           mixer glyph even at a 12 px box */
        for (int i = 0; i < 2; i++) {
            float ly = g.y + g.height * (i == 0 ? 0.28f : 0.72f);
            float th = fmaxf(1.2f, 1.8f * s);
            DrawRectangleRounded((Rectangle){ g.x, ly - th * 0.5f, g.width, th },
                                 0.5f, 3, (Color){ c.r, c.g, c.b, 165 });
            float kx = g.x + g.width * (i == 0 ? 0.66f : 0.34f);
            DrawCircleV((Vector2){ kx, ly }, fmaxf(2.2f, 2.7f * s), c);
        }
    } else if (kind == 3) {
        /* WORLD: a 2x2 lattice with one highlighted node */
        float r = fmaxf(1.4f, 1.8f * s);
        for (int j = 0; j < 2; j++) for (int i = 0; i < 2; i++) {
            Vector2 pt = { g.x + g.width * (0.26f + 0.48f * (float)i),
                           g.y + g.height * (0.26f + 0.48f * (float)j) };
            if (i == 1 && j == 0) {
                DrawCircleLinesV(pt, r * 1.75f, c);
                DrawCircleV(pt, r * 0.72f, c);
            } else {
                DrawCircleV(pt, r, (Color){ c.r, c.g, c.b, 200 });
            }
        }
    }
}

Rectangle ui_panel_draw_ex(UiPanel *p, const char *title, Color accent, int glyph) {
    if (!p->visible) return (Rectangle){ 0, 0, 0, 0 };
    float s = ui_s();
    Rectangle full = p->box;
    Rectangle tb = { full.x, full.y, full.width, UI_TITLE_H * s };

    /* body: panel tint plus a faint accent light from the header fading
       down into the content, so the card has depth without losing the
       near-black contrast every theme is tuned against */
    DrawRectangleRec(full, (Color){ pal()->panel.r, pal()->panel.g, pal()->panel.b, 244 });
    if (full.height > 12.0f * s) {
        DrawRectangleGradientV((int)(full.x + 1.0f), (int)(full.y + 1.0f),
                               (int)fmaxf(1.0f, full.width - 2.0f),
                               (int)fminf(full.height - 2.0f, 96.0f * s),
                               (Color){ accent.r, accent.g, accent.b, 12 },
                               (Color){ accent.r, accent.g, accent.b, 0 });
    }
    /* header: vertical wash from the top, then a left-to-right wash that
       makes the title strip read as lit chrome rather than a flat tint */
    DrawRectangleRec(tb, (Color){ accent.r, accent.g, accent.b, 22 });
    if (tb.width > 8.0f && tb.height > 2.0f) {
        DrawRectangleGradientV((int)tb.x, (int)tb.y, (int)tb.width, (int)tb.height,
                               (Color){ accent.r, accent.g, accent.b, 20 },
                               (Color){ accent.r, accent.g, accent.b, 2 });
        DrawRectangleGradientH((int)(tb.x + 4.0f * s), (int)tb.y,
                               (int)fmaxf(1.0f, tb.width - 5.0f * s), (int)tb.height,
                               (Color){ accent.r, accent.g, accent.b, 32 },
                               (Color){ accent.r, accent.g, accent.b, 0 });
        /* the gradient accent strip on the left edge of the header: a solid
           rail with a soft glow just inside it */
        float rail_w = fmaxf(3.0f, 3.0f * s);
        DrawRectangle((int)tb.x, (int)(tb.y + 6.0f * s),
                      (int)rail_w, (int)fmaxf(1.0f, tb.height - 12.0f * s), accent);
        DrawRectangleGradientH((int)(tb.x + rail_w), (int)(tb.y + 6.0f * s),
                               (int)fmaxf(1.0f, 12.0f * s), (int)fmaxf(1.0f, tb.height - 12.0f * s),
                               (Color){ accent.r, accent.g, accent.b, 56 },
                               (Color){ accent.r, accent.g, accent.b, 0 });
        /* a tiny bright cap at the top of the rail */
        DrawRectangle((int)tb.x, (int)(tb.y + 6.0f * s), (int)rail_w,
                      (int)fmaxf(1.0f, 2.0f * s), (Color){ 255, 255, 255, 120 });
    }
    DrawRectangleLinesEx(full, 1.0f, (Color){ accent.r, accent.g, accent.b, 170 });
    /* header divider fades from accent on the left to a quiet line right */
    DrawRectangleGradientH((int)tb.x, (int)(tb.y + tb.height), (int)tb.width, 1,
                           (Color){ accent.r, accent.g, accent.b, 165 },
                           (Color){ accent.r, accent.g, accent.b, 38 });

    float tx = full.x + UI_PANEL_PAD * s + 5.0f * s;
    if (glyph > 0) {
        float gs = 12.0f * s;
        Rectangle gb = { full.x + 12.5f * s, tb.y + (tb.height - gs) * 0.5f, gs, gs };
        panel_glyph_draw(gb, glyph, accent);
        /* hairline separator between the icon cell and the title */
        DrawRectangle((int)(full.x + 31.0f * s), (int)(tb.y + 9.0f * s), 1,
                      (int)fmaxf(1.0f, tb.height - 18.0f * s),
                      (Color){ accent.r, accent.g, accent.b, 76 });
        tx = full.x + 37.0f * s;
    }
    ui_text(title, tx,
            full.y + (UI_TITLE_H * s - UI_T_BODY * s) * 0.5f - 1.0f * s,
            UI_T_BODY * s, accent);

    /* drag affordance: a 2x3 round-dot grip in the title bar */
    Color dot = (Color){ accent.r, accent.g, accent.b, 160 };
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 2; c++)
            DrawCircleV((Vector2){ full.x + full.width - 56.5f * s + (float)c * 5.0f * s,
                                   full.y + (UI_TITLE_H * s - 12.0f * s) * 0.5f + 1.0f * s +
                                   (float)r * 5.0f * s },
                        fmaxf(0.9f, 1.15f * s), dot);

    Rectangle cb = panel_draw_collapse_rect(p);
    bool hov = CheckCollisionPointRec(ui_mouse(), cb);
    DrawRectangleRounded(cb, 0.3f, 4, (Color){ accent.r, accent.g, accent.b,
                                               hov ? (unsigned char)150 : (unsigned char)78 });
    DrawRectangleRoundedLines(cb, 0.3f, 4, (Color){ accent.r, accent.g, accent.b, 130 });
    /* the collapse glyph is drawn as two vector bars, so it sits dead
       centre in its button at every scale */
    {
        float tw = fmaxf(1.0f, fmaxf(2.0f * s, 7.0f));
        int mx = (int)(cb.x + cb.width * 0.5f - tw * 0.5f);
        int my = (int)(cb.y + cb.height * 0.5f - fmaxf(1.0f, 1.5f * s) * 0.5f);
        int bh = (int)fmaxf(1.0f, 1.5f * s);
        DrawRectangle(mx, my, (int)tw, bh, pal()->text);
        if (p->collapsed)
            DrawRectangle((int)(cb.x + cb.width * 0.5f - bh * 0.5f),
                          (int)(cb.y + cb.height * 0.5f - tw * 0.5f), bh, (int)tw, pal()->text);
    }

    /* resize grip: three diagonal strokes in the bottom-right corner */
    if (!p->collapsed) {
        float g = 14.0f * s;
        float gx = full.x + full.width - g - 5.0f * s;
        float gy = full.y + full.height - g - 5.0f * s;
        /* a faint corner wedge under the three strokes marks the grab area */
        {
            Vector2 a = { full.x + full.width - 2.0f, full.y + full.height - g - 6.0f };
            Vector2 b = { full.x + full.width - g - 6.0f, full.y + full.height - 2.0f };
            Vector2 c = { full.x + full.width - 2.0f, full.y + full.height - 2.0f };
            DrawTriangle(a, b, c, (Color){ accent.r, accent.g, accent.b, 34 });
        }
        Color gc = (Color){ accent.r, accent.g, accent.b, 160 };
        for (int i = 0; i < 3; i++) {
            float o = (float)i * 4.5f * s;
            DrawLineEx((Vector2){ gx + o, gy + g },
                       (Vector2){ gx + g, gy + o },
                       fmaxf(1.0f, 1.4f * s), gc);
        }
    }
    return ui_panel_content(p);
}

Rectangle ui_panel_draw(UiPanel *p, const char *title, Color accent) {
    return ui_panel_draw_ex(p, title, accent, 0);
}

/* ------------------------------------------------------------------ */
/* trace graph                                                        */
/* ------------------------------------------------------------------ */
void trace_clear(Trace *t) { memset(t, 0, sizeof(*t)); }

void trace_push(Trace *t, float value) {
    t->v[t->head] = value;
    t->head = (t->head + 1) % TRACE_LEN;
    if (t->count < TRACE_LEN) t->count++;
    if (value > t->peak) t->peak = value;
}

void trace_draw(const Trace *t, Rectangle r, Color line, Color fill, const char *label,
                const char *value_text) {
    float s = ui_s();
    DrawRectangleRec(r, (Color){ 0, 0, 0, 150 });
    /* turn-51 polish: the speed graph sits in a faint theme-tinted well,
       carries a full 4x4 reference grid and crisp HUD corner ticks, and
       its trace is drawn as a glowing ribbon: soft halo strip, layered
       area fill, solid ribbon, white-hot core and a haloed live tip.  All
       strips are still static triangle strips (no per-sample draw calls),
       so the graph stays one cheap batch per layer. */
    if (r.height > 16.0f * s) {
        DrawRectangleGradientV((int)(r.x + 1.0f), (int)(r.y + 1.0f),
                               (int)fmaxf(1.0f, r.width - 2.0f),
                               (int)fmaxf(1.0f, r.height - 2.0f),
                               (Color){ fill.r, fill.g, fill.b, 20 },
                               (Color){ fill.r, fill.g, fill.b, 2 });
        for (int k = 1; k <= 3; k++) {
            int gy = (int)(r.y + r.height * (float)k / 4.0f);
            DrawRectangle((int)(r.x + 1.0f), gy, (int)fmaxf(1.0f, r.width - 2.0f), 1,
                          (Color){ line.r, line.g, line.b,
                                   (unsigned char)(k == 2 ? 34 : 20) });
            int gx = (int)(r.x + r.width * (float)k / 4.0f);
            DrawRectangle(gx, (int)(r.y + 1.0f), 1, (int)fmaxf(1.0f, r.height - 2.0f),
                          (Color){ line.r, line.g, line.b,
                                   (unsigned char)(k == 2 ? 24 : 14) });
        }
    }
    DrawRectangleLinesEx(r, 1.0f, (Color){ line.r, line.g, line.b, 78 });
    if (r.width > 24.0f * s && r.height > 14.0f * s) {
        float l = fmaxf(3.0f, 6.0f * s), th = fmaxf(1.0f, 1.5f * s);
        Color tc = (Color){ line.r, line.g, line.b, 215 };
        for (int k = 0; k < 4; k++) {
            bool right = (k & 1) != 0, bottom = (k & 2) != 0;
            DrawRectangle((int)(right ? r.x + r.width - l : r.x),
                          (int)(bottom ? r.y + r.height - th : r.y),
                          (int)l, (int)th, tc);
            DrawRectangle((int)(right ? r.x + r.width - th : r.x),
                          (int)(bottom ? r.y + r.height - l : r.y),
                          (int)th, (int)l, tc);
        }
    }
    if (t->count < 2) {
        if (label) ui_text(label, r.x + 8 * s, r.y + 5 * s, UI_T_CAPTION * s,
                           (Color){ pal()->dim.r, pal()->dim.g, pal()->dim.b, 255 });
        return;
    }
    float peak = t->peak;
    if (peak < 10.0f) peak = 10.0f;
    float scale = 1.0f;
    while (peak / scale > 8.0f) scale *= 2.0f;
    peak = ceilf(peak / scale) * scale;
    if (peak <= 0.0f) peak = 1.0f;

    /* POLISH + PERF: the area under the curve is a proper translucent
       polygon and the stroke is a ribbon, but both go out as ONE batched
       triangle strip each.  The old code issued two draw calls per sample
       (255 x DrawLineEx + DrawRectangle): an axis-aligned rectangle per
       segment, which left a stair-step block under steep moves, and ~500
       separate batches per graph per frame.  Now the whole graph costs
       four batches (grid / border / area strip / line strip + a dot). */
    int n = t->count;
    if (n > TRACE_LEN) n = TRACE_LEN;
    {
        static Vector2 strip[TRACE_LEN * 2];
        static Vector2 band[TRACE_LEN * 2];
        static Vector2 aux[TRACE_LEN * 2];
        float xstep = r.width / (float)(TRACE_LEN - 1);
        const float basey = r.y + r.height - 1.5f * s;
        const float half = fmaxf(0.8f, 0.85f * s);
        const float glow_half = half + fmaxf(1.5f, 3.2f * s);
        for (int i = 0; i < n; i++) {
            int idx = (t->head - n + i + TRACE_LEN * 2) % TRACE_LEN;
            float v = t->v[idx];
            float x = r.x + r.width - (float)(n - 1 - i) * xstep;
            float y = r.y + r.height - (v / peak) * (r.height - 20 * s) - 3 * s;
            if (y < r.y + 1.0f) y = r.y + 1.0f;
            if (y > basey) y = basey;
            strip[2 * i]     = (Vector2){ x, y };       /* curve (top)   */
            strip[2 * i + 1] = (Vector2){ x, basey };   /* baseline      */
            band[2 * i]      = (Vector2){ x, fmaxf(r.y + 1.0f, y - half) };
            band[2 * i + 1]  = (Vector2){ x, fminf(basey, y + half) };
            aux[2 * i]       = (Vector2){ x, fmaxf(r.y + 1.0f, y - glow_half) };
            aux[2 * i + 1]   = (Vector2){ x, fminf(basey, y + glow_half) };
        }
        /* 1. soft outer glow behind the stroke */
        DrawTriangleStrip(aux, n * 2, (Color){ line.r, line.g, line.b, 30 });
        /* 2. area under the curve, layered: a deeper band near the baseline
              under the full fill gives a vertical-gradient feel in 2 strips */
        for (int i = 0; i < n; i++) {
            float x = strip[2 * i].x, y = strip[2 * i].y;
            aux[2 * i]     = (Vector2){ x, y + (basey - y) * 0.58f };
            aux[2 * i + 1] = (Vector2){ x, basey };
        }
        DrawTriangleStrip(aux, n * 2, (Color){ fill.r, fill.g, fill.b, 46 });
        DrawTriangleStrip(strip, n * 2, (Color){ fill.r, fill.g, fill.b, 30 });
        /* 3. solid ribbon and its white-hot core */
        DrawTriangleStrip(band, n * 2, line);
        {
            float core_half = fmaxf(0.35f, half * 0.34f);
            for (int i = 0; i < n; i++) {
                float x = strip[2 * i].x, y = strip[2 * i].y;
                aux[2 * i]     = (Vector2){ x, fmaxf(r.y + 1.0f, y - core_half) };
                aux[2 * i + 1] = (Vector2){ x, fminf(basey, y + core_half) };
            }
            DrawTriangleStrip(aux, n * 2, (Color){ 255, 255, 255, 82 });
        }
        /* 4. the newest sample: a now-line down to the baseline and a
              glowing tip marker at the right edge of the graph */
        if (r.width > 8.0f * s) {
            Vector2 tip = strip[2 * (n - 1)];
            DrawRectangle((int)tip.x, (int)tip.y, (int)fmaxf(1.0f, 1.0f * s),
                          (int)fmaxf(1.0f, basey - tip.y),
                          (Color){ line.r, line.g, line.b, 52 });
            DrawCircleV(tip, fmaxf(3.4f, 5.6f * s), (Color){ line.r, line.g, line.b, 62 });
            DrawCircleV(tip, fmaxf(1.9f, 2.3f * s), line);
            DrawCircleV(tip, fmaxf(0.9f, 1.05f * s), (Color){ 255, 255, 255, 232 });
        }
    }
    if (label) ui_text(label, r.x + 8 * s, r.y + 5 * s, UI_T_CAPTION * s,
                       (Color){ pal()->dim.r, pal()->dim.g, pal()->dim.b, 255 });
    if (value_text) ui_text_r(value_text, r.x + r.width - 8 * s, r.y + 5 * s,
                              UI_T_CAPTION * s, pal()->text);
    ui_text_r(F("%.0f", peak), r.x + r.width - 8 * s, r.y + r.height - 16 * s,
              UI_T_MICRO * s, (Color){ pal()->dim.r, pal()->dim.g, pal()->dim.b, 220 });
}

/* ------------------------------------------------------------------ */
/* misc                                                               */
/* ------------------------------------------------------------------ */
const char *F(const char *fmt, ...) {
    static char bufs[16][512];
    static int idx = 0;
    char *b = bufs[idx];
    idx = (idx + 1) & 15;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, 512, fmt, ap);
    va_end(ap);
    return b;
}

/* monotonic wall clock: the frame probe and the phase profiler measure
   real elapsed time, not CPU time (a hidden-window frame can block on
   the GL swap, and clock() silently stops counting while it does). */
double perf_now_ms(void) {
#if defined(__EMSCRIPTEN__)
    /* browser: performance.now() via Emscripten.  clock() would measure CPU
       time and, under ASYNCIFY, stop while a frame yields to the browser. */
    return emscripten_get_now();
#elif defined(__ANDROID__)
    /* clock() counts CPU time and stops while the frame blocks in the GL
       swap or in ALooper, which is exactly where an Android frame spends
       its time: the step/draw split the report prints has to be wall
       clock, so use CLOCK_MONOTONIC. */
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1000000.0;
#elif defined(_WIN32)
    static LARGE_INTEGER freq;
    static bool init = false;
    LARGE_INTEGER c;
    if (!init) { QueryPerformanceFrequency(&freq); init = true; }
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart * 1000.0 / (double)freq.QuadPart;
#else
    return (double)clock() * 1000.0 / (double)CLOCKS_PER_SEC;
#endif
}

float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }
int   clampi(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }
float lerpf(float a, float b, float t) { return a + (b - a) * t; }
float smoothstepf(float t) { t = clampf(t, 0, 1); return t * t * (3.0f - 2.0f * t); }
uint32_t hash32(uint32_t x) {
    x ^= x >> 16; x *= 0x7feb352dU; x ^= x >> 15; x *= 0x846ca68bU; x ^= x >> 16;
    return x;
}

/* ------------------------------------------------------------------ */
/* offscreen framebuffer + capture                                    */
/* ------------------------------------------------------------------ */
static RenderTexture2D g_fb = { 0 };
static bool g_fb_ok = false;

RenderTexture2D *ui_fb(void) { return &g_fb; }

void ui_fb_resize(float w, float h) {
    int iw = (int)w, ih = (int)h;
    if (iw < 8) iw = 8;
    if (ih < 8) ih = 8;
    if (g_fb_ok && g_fb.texture.width == iw && g_fb.texture.height == ih) return;
    if (g_fb_ok) UnloadRenderTexture(g_fb);
    g_fb = LoadRenderTexture(iw, ih);
    g_fb_ok = true;
    SetTextureFilter(g_fb.texture, TEXTURE_FILTER_POINT);
}

void ui_capture(const char *path) {
    if (!g_fb_ok) return;
    Image img = LoadImageFromTexture(g_fb.texture);
    ImageFlipVertical(&img);
    if (ExportImage(img, path)) {
        TraceLog(LOG_INFO, "capture -> %s", path);
    }
    UnloadImage(img);
}

/* ------------------------------------------------------------------ */
/* bloom: half + quarter downsample, additive, smooth strength curve  */
/* ------------------------------------------------------------------ */
static uint8_t   *g_bloom_buf = NULL, *g_bloom_buf4 = NULL;
static Texture2D  g_bloom_tex = { 0 }, g_bloom_tex4 = { 0 };
static int        g_bloom_w = 0, g_bloom_h = 0;
static int        g_bloom_w4 = 0, g_bloom_h4 = 0;

static void bloom_tex_ensure(Texture2D *tex, int w, int h, bool *new_tex) {
    if (*new_tex || !tex->id) {
        if (tex->id) UnloadTexture(*tex);
        Image img = { 0 };
        img.width = w; img.height = h;
        img.format = PIXELFORMAT_UNCOMPRESSED_R8G8B8A8;
        img.mipmaps = 1;
        img.data = calloc((size_t)w * (size_t)h * 4, 1);
        *tex = LoadTextureFromImage(img);
        free(img.data);
        SetTextureFilter(*tex, TEXTURE_FILTER_BILINEAR);
        *new_tex = false;
    }
}

void fx_bloom_upload(const uint8_t *rgba, int w, int h) {
    fx_bloom_upload_stride(rgba, w, h, w);
}

void fx_bloom_upload_stride(const uint8_t *rgba, int w, int h, int stride) {
    int bw = w / 2, bh = h / 2;
    if (bw < 4 || bh < 4) return;
    if (!g_bloom_buf || bw != g_bloom_w || bh != g_bloom_h) {
        free(g_bloom_buf);
        g_bloom_buf = (uint8_t *)calloc((size_t)bw * (size_t)bh * 4, 1);
        g_bloom_w = bw; g_bloom_h = bh;
        bool nt = true;
        bloom_tex_ensure(&g_bloom_tex, bw, bh, &nt);
    }
    const uint8_t *s0 = rgba;
    const uint8_t *s1 = rgba + (size_t)stride * 4;
    uint8_t *d = g_bloom_buf;
    for (int y = 0; y < bh; y++) {
        const uint8_t *a = s0, *b = s1;
        for (int x = 0; x < bw; x++) {
            d[0] = (uint8_t)((a[0] + a[4] + b[0] + b[4]) >> 2);
            d[1] = (uint8_t)((a[1] + a[5] + b[1] + b[5]) >> 2);
            d[2] = (uint8_t)((a[2] + a[6] + b[2] + b[6]) >> 2);
            d[3] = 255;
            a += 8; b += 8; d += 4;
        }
        s0 += (size_t)stride * 8; s1 += (size_t)stride * 8;
    }
    UpdateTexture(g_bloom_tex, g_bloom_buf);

    /* quarter-res level for a wider, softer halo */
    int b4w = bw / 2, b4h = bh / 2;
    if (b4w < 2 || b4h < 2) return;
    if (!g_bloom_buf4 || b4w != g_bloom_w4 || b4h != g_bloom_h4) {
        free(g_bloom_buf4);
        g_bloom_buf4 = (uint8_t *)calloc((size_t)b4w * (size_t)b4h * 4, 1);
        g_bloom_w4 = b4w; g_bloom_h4 = b4h;
        bool nt = true;
        bloom_tex_ensure(&g_bloom_tex4, b4w, b4h, &nt);
    }
    const uint8_t *q0 = g_bloom_buf;
    const uint8_t *q1 = g_bloom_buf + (size_t)bw * 4;
    uint8_t *q = g_bloom_buf4;
    for (int y = 0; y < b4h; y++) {
        const uint8_t *a = q0, *b = q1;
        for (int x = 0; x < b4w; x++) {
            q[0] = (uint8_t)((a[0] + a[4] + b[0] + b[4]) >> 2);
            q[1] = (uint8_t)((a[1] + a[5] + b[1] + b[5]) >> 2);
            q[2] = (uint8_t)((a[2] + a[6] + b[2] + b[6]) >> 2);
            q[3] = 255;
            a += 8; b += 8; q += 4;
        }
        q0 += (size_t)bw * 8; q1 += (size_t)bw * 8;
    }
    UpdateTexture(g_bloom_tex4, g_bloom_buf4);
}

unsigned char fx_bloom_alpha(int pglow) {
    if (pglow <= 0) return 0;
    float t = clampf((float)pglow / 100.0f, 0.0f, 1.0f);
    float a = 235.0f * powf(t, 1.85f);      /* starts at 0, rises smoothly */
    return (unsigned char)clampi((int)(a + 0.5f), 0, 255);
}

void fx_bloom_draw(Rectangle dst, unsigned char alpha) {
    if (!g_bloom_tex.id || alpha == 0) return;
    Rectangle src = { 0, 0, (float)g_bloom_w, (float)g_bloom_h };
    BeginBlendMode(BLEND_ADDITIVE);
    DrawTexturePro(g_bloom_tex, src, dst, (Vector2){ 0, 0 }, 0.0f,
                   (Color){ 255, 255, 255, alpha });
    if (g_bloom_tex4.id) {
        Rectangle s4 = { 0, 0, (float)g_bloom_w4, (float)g_bloom_h4 };
        Rectangle big = { dst.x - dst.width * 0.01f, dst.y - dst.height * 0.01f,
                          dst.width * 1.02f, dst.height * 1.02f };
        DrawTexturePro(g_bloom_tex4, s4, big, (Vector2){ 0, 0 }, 0.0f,
                       (Color){ 255, 255, 255, (unsigned char)(alpha * 2 / 3) });
    }
    EndBlendMode();
}
