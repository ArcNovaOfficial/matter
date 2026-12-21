/* =====================================================================
   menu.h : MATTER title screen, pause menu, settings, guide and credits
   ---------------------------------------------------------------------
   The menu is a self-contained overlay: main.c keeps the simulation and
   the play UI, and this module owns the screens shown before a session
   and while it is paused.  It draws with the same palette and ui_text
   helpers as the rest of the lab, reads the slider metadata from
   matter_param_info() (so the guide cannot drift from the PHYSICS
   panel), and keeps the music running throughout.
   ===================================================================== */
#ifndef MATTER_MENU_H
#define MATTER_MENU_H

#include "common.h"

typedef enum {
    MENU_NONE = 0,
    MENU_TITLE,
    MENU_PAUSE,
    MENU_SETTINGS,
    MENU_MUSIC,
    MENU_GUIDE,
    MENU_CREDITS
} MenuScreen;

typedef enum {
    MENU_ACT_NONE = 0,
    MENU_ACT_PLAY,          /* title -> play: start a fresh world          */
    MENU_ACT_RESUME,        /* pause -> play: restore the previous pause   */
    MENU_ACT_RESTART,       /* pause -> play: reset the same seed          */
    MENU_ACT_QUIT,          /* leave the program                           */
    MENU_ACT_QUIT_TO_TITLE, /* pause -> attract-mode title                 */
    MENU_ACT_APPLY_DISPLAY, /* fullscreen / target fps changed             */
    MENU_ACT_RESET_LAYOUT   /* SETTINGS > RESET LAYOUT: default panel grid */
} MenuAction;

/* opening / closing ------------------------------------------------- */
void menu_open_title(void);
void menu_open_pause(void);
void menu_open_settings(void);
void menu_open_music(void);
void menu_open_guide(void);
void menu_open_credits(void);
void menu_close_to_play(void);       /* clear the overlay, app owns input  */
void menu_back(void);                /* ESC: one level up                  */

bool      menu_is_open(void);
MenuScreen menu_screen(void);
bool      menu_attract_mode(void);   /* title family: sim runs behind scrim */
bool      menu_num_editing(void);    /* MAX PARTICLES field owns the keys   */

/* MUSIC screen data: the jukebox copy is written in menu.c and exposed
   so --selftest can check every listed track has character text and a
   "heard in" line, and so docs can quote the same strings.            */
int         menu_music_track_count(void);
const char *menu_music_blurb(int track);
const char *menu_music_where(int track);

/* per-frame --------------------------------------------------------- */
MenuAction menu_update(float dt);    /* input + animation                  */
void       menu_draw(void);          /* caller has already drawn the world */
void       menu_skip_animation(void);/* deterministic screenshots / tour   */

#if defined(__EMSCRIPTEN__)
/* web QUALITY setting (Tools/wasm/QUALITY_SPEC.md): 0 AUTO, 1 HIGH,
   2 MEDIUM, 3 LOW, 4 MINIMUM.  menu.c owns the SETTINGS row and the
   persisted value; main.c owns the applied level, the AUTO controller and
   the toasts.  menu_quality_set() takes effect immediately. */
int         menu_quality_setting(void);
void        menu_quality_set(int setting);
void        menu_quality_restore(int setting);   /* boot: no toast       */
const char *menu_quality_name(int setting);
const char *menu_quality_active_name(void);      /* "HIGH".."MINIMUM"    */
int         menu_quality_active_level(void);     /* 0..3                 */
bool        menu_quality_auto(void);
#endif

/* settings persistence: matter.cfg next to the executable ----------- */
void menu_load_config(void);         /* interactive boot only              */
void menu_save_config(void);         /* flush if dirty (back / quit)       */
bool menu_fullscreen_pref(void);
int  menu_fps_pref(void);
void menu_sync_fullscreen(void);     /* keep the row honest after F11      */

#endif /* MATTER_MENU_H */
