/* =====================================================================
   sim_music.h : generated background music for the lab programs
   ---------------------------------------------------------------------
   Everything is synthesised at boot (no assets).  Each program gets a
   small set of tracks, rendered as in-memory 16-bit stereo WAVs that
   loop sample-exactly (the bar grid closes, and the effect tail is
   folded back into the head).
   ===================================================================== */
#ifndef SIM_MUSIC_H
#define SIM_MUSIC_H

#include "common.h"

typedef enum {
    SM_STYLE_CALM = 0,    /* PRIMORDIA: slow, warm, organic           */
    SM_STYLE_MATTER       /* MATTER: pulsing, granular, resonant      */
} SimMusicStyle;

void  sm_init(SimMusicStyle style, uint32_t seed);   /* renders, starts playback */
/* Progressive bake.  sm_init() is still the one-call native API; the web
   build calls sm_bake_start(), pumps sm_bake_step(budget_ms) from the
   loading frames and calls sm_bake_finish() when sm_bake_done() is true.
   The audio device is opened by the first step, never in start().      */
void  sm_bake_start(SimMusicStyle style, uint32_t seed);
bool  sm_bake_step(float budget_ms);
bool  sm_bake_done(void);
bool  sm_bake_active(void);
float sm_bake_progress(void);                        /* 0..1               */
void  sm_bake_status(char *buf, int n);              /* overlay status text */
void  sm_bake_finish(void);                          /* starts playback    */
void  sm_update(void);                               /* call once per frame      */
void  sm_shutdown(void);
/* Foreground lifecycle (Android calls these when IsWindowFocused() changes):
   pause every currently playing Sound, then resume exactly those tracks.
   Keeps the auto-cycle/track clock continuous across the away interval.
   Both return the number of sounds paused/resumed (0 if none). */
int   sm_suspend(void);
int   sm_resume(void);
void  sm_toggle_mute(void);
void  sm_next(void);                                 /* skip to the next track   */
void  sm_prev(void);                                 /* back to the previous one */
int   sm_volume(void);                               /* 0..12                    */
/* auto-cycle: 0 = off, > 0 = seconds per track, < 0 = after the track ends.
   applied live; a manual skip resets the timer so the two never fight.     */
void  sm_set_autocycle(float seconds);
float sm_autocycle(void);
bool  sm_last_change_auto(void);                     /* last change was automatic */
double sm_track_elapsed(void);                       /* seconds on this track     */
void  sm_set_volume(int v);
bool  sm_muted(void);
const char *sm_track_name(void);
const char *sm_track_mood(void);
int   sm_track_bpm(void);
float sm_boot_ms(void);
int   sm_track_count(void);

/* ---- track-table accessors (MUSIC screen, docs, --musictest) ------
   The jukebox lists every rendered track, not just the current one, so
   the table is readable by index.  Length is the rendered loop in
   seconds (the WAV length: bars * 4 beats, capped at 75 s).          */
int   sm_track_index(void);                  /* current track, -1 if none  */
const char *sm_track_name_at(int i);         /* "GLASS ORBIT"              */
const char *sm_track_mood_at(int i);         /* "wondrous lydian"          */
int   sm_track_bpm_at(int i);
float sm_track_length_at(int i);             /* loop length in seconds     */
float sm_track_length(void);                 /* current track              */
void  sm_play_track(int i);                  /* select + restart the loop  */

/* rendered level facts, for --selftest and docs/verify_music:
   peak/rms are linear full-scale (0..1), seam is the wrap-around step
   |last - first| in the normalised render.                            */
void  sm_track_stats(int i, float *peak, float *rms, float *seam);

#endif /* SIM_MUSIC_H */
