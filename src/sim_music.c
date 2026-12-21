/* =====================================================================
   sim_music.c : composed background music for the lab programs
   ---------------------------------------------------------------------
   Every track here is written out by hand as a short theme, then
   synthesised at boot into an in-memory 16-bit stereo WAV that loops
   sample-exactly (the bar grid closes and the effect tail is folded back
   into the head).  Nothing is loaded from disk.

   Rules the composer follows, because they are what makes a loop sound
   calm instead of noisy:
     * every track is diatonic - one scale, no accidentals;
     * every melody note is a chord tone, or a stepwise passing note;
     * one idea per track, stated twice and answered, never randomised;
     * four voices at most (pad, bass, lead, bell), no detuned layers;
     * shape comes from register and density, not from volume.
   ===================================================================== */
#include "sim_music.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SM_RATE      22050
#define SM_CHANNELS  2
#define SM_MAX_SEC   75.0f
#define SM_TAIL_MS   520.0f
#define SM_TAIL_N    ((int)((float)SM_RATE * SM_TAIL_MS / 1000.0f))
#define SM_PI        3.14159265358979f

/* ------------------------------------------------------------------ */
/* small utilities                                                     */
/* ------------------------------------------------------------------ */
static float clampf2(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }
static float sm_lerp(float a, float b, float t) { return a + (b - a) * t; }
static float midi_hz(int n) { return 440.0f * powf(2.0f, (float)(n - 69) / 12.0f); }

/* ------------------------------------------------------------------ */
/* voices                                                              */
/* ------------------------------------------------------------------ */
typedef enum { OSC_SINE = 0, OSC_TRI, OSC_BELL, OSC_PAD } Osc;

static float osc_sample(Osc o, float phase) {
    switch (o) {
    case OSC_SINE:
        return sinf(phase);
    case OSC_TRI: {
        float t = phase / (2.0f * SM_PI);
        t -= floorf(t);
        return 1.0f - 4.0f * fabsf(t - 0.5f);
    }
    case OSC_BELL: {
        /* fundamental plus a quiet octave: sparkle without the clang.
           The octave was 0.22 before the 2.1 high-tone softening pass;
           0.10 keeps the bell bell-like without the glass edge. */
        return sinf(phase) * 0.88f + sinf(phase * 2.0f) * 0.10f;
    }
    case OSC_PAD:
        /* rounded tone: fundamental and a touch of third harmonic
           (0.10 -> 0.055 in the softening pass: the ninth pads were the
           other place where 2-4 kHz energy came from). */
        return sinf(phase) + sinf(phase * 3.0f) * 0.055f;
    }
    return 0.0f;
}

/* ------------------------------------------------------------------ */
/* the composed material                                               */
/* ------------------------------------------------------------------ */
typedef enum { SC_MAJOR = 0, SC_LYDIAN, SC_MIXO, SC_DORIAN, SC_COUNT } ScaleKind;

static const int SCALES[SC_COUNT][7] = {
    { 0, 2, 4, 5, 7, 9, 11 },   /* Ionian     */
    { 0, 2, 4, 6, 7, 9, 11 },   /* Lydian     */
    { 0, 2, 4, 5, 7, 9, 10 },   /* Mixolydian */
    { 0, 2, 3, 5, 7, 9, 10 }    /* Dorian     */
};

/* a melody note: bar (0-3), sixteenth (0-15), scale degree (can exceed 7
   to go up an octave), length in sixteenths                            */
typedef struct { unsigned char bar, step, deg, len; } Mel;

/* one four-bar progression: the scale degree of each chord root */
typedef struct { unsigned char a, b, c, d; } Prog;

typedef struct {
    const char *name;
    const char *mood;
    int   bpm;
    int   root;        /* midi note of the tonic */
    int   scale;
    int   bars;
    Prog  prog;
    const Mel *mel;
    int   nmel;
    const Mel *melB;
    int   nmelB;
    const Mel *tag;
    int   ntag;
    int   bell;        /* bells at the end of phrase bars */
    float rms_db;      /* pre-softening loudness this track is matched to */
} Song;

/* ---- themes -------------------------------------------------------- */
/* wonder: wide intervals, floating, unresolved */
static const Mel WONDER_A[] = {
    { 0, 0, 2, 6 }, { 0, 8, 4, 4 },
    { 1, 0, 6, 6 }, { 1, 8, 4, 4 },
    { 2, 0, 7, 6 }, { 2, 8, 6, 4 },
    { 3, 0, 4, 10 }
};
static const Mel WONDER_B[] = {
    { 0, 0, 4, 6 }, { 0, 8, 6, 4 },
    { 1, 0, 7, 6 }, { 1, 8, 9, 4 },
    { 2, 0, 6, 6 }, { 2, 8, 4, 4 },
    { 3, 0, 2, 10 }
};
static const Mel WONDER_TAG[] = {
    { 0, 0, 4, 8 }, { 0, 8, 2, 8 },
    { 1, 0, 0, 14 }
};

/* relax: stepwise, low, breathing */
static const Mel RELAX_A[] = {
    { 0, 0, 2, 8 }, { 0, 8, 3, 4 },
    { 1, 0, 4, 8 }, { 1, 8, 2, 4 },
    { 2, 0, 1, 8 }, { 2, 8, 2, 4 },
    { 3, 0, 0, 12 }
};
static const Mel RELAX_B[] = {
    { 0, 0, 4, 8 }, { 0, 8, 3, 4 },
    { 1, 0, 2, 8 }, { 1, 8, 1, 4 },
    { 2, 0, 2, 8 }, { 2, 8, 4, 4 },
    { 3, 0, 3, 12 }
};
static const Mel RELAX_TAG[] = {
    { 0, 0, 2, 8 }, { 0, 8, 0, 8 },
    { 1, 0, 1, 14 }
};

/* inspire: rising fourths, anthemic */
static const Mel INSPIRE_A[] = {
    { 0, 0, 0, 4 }, { 0, 4, 2, 4 }, { 0, 8, 4, 8 },
    { 1, 0, 4, 4 }, { 1, 4, 5, 4 }, { 1, 8, 6, 8 },
    { 2, 0, 4, 4 }, { 2, 4, 2, 4 }, { 2, 8, 1, 8 },
    { 3, 0, 2, 12 }
};
static const Mel INSPIRE_B[] = {
    { 0, 0, 7, 4 }, { 0, 4, 6, 4 }, { 0, 8, 4, 8 },
    { 1, 0, 5, 4 }, { 1, 4, 4, 4 }, { 1, 8, 2, 8 },
    { 2, 0, 4, 4 }, { 2, 4, 5, 4 }, { 2, 8, 6, 8 },
    { 3, 0, 7, 12 }
};
static const Mel INSPIRE_TAG[] = {
    { 0, 0, 4, 8 }, { 0, 8, 2, 8 },
    { 1, 0, 0, 14 }
};

#define P(a, b, c, d) { (unsigned char)(a), (unsigned char)(b), (unsigned char)(c), (unsigned char)(d) }
#define NM(x) ((int)(sizeof(x) / sizeof((x)[0])))

static const Song CALM_SONGS[] = {
    { "AURORA FIELD",  "wondrous lydian",      66, 62, SC_LYDIAN, 12, P(0, 1, 4, 5),
      WONDER_A, NM(WONDER_A), WONDER_B, NM(WONDER_B), WONDER_TAG, NM(WONDER_TAG), 1, -14.83f },
    { "SLOW BLOOM",    "relaxing major",       60, 57, SC_MAJOR, 12, P(0, 5, 3, 4),
      RELAX_A, NM(RELAX_A), RELAX_B, NM(RELAX_B), RELAX_TAG, NM(RELAX_TAG), 1, -14.01f },
    { "GOLDEN HOUR",   "inspiring major",      80, 60, SC_MAJOR, 16, P(0, 4, 5, 3),
      INSPIRE_A, NM(INSPIRE_A), INSPIRE_B, NM(INSPIRE_B), INSPIRE_TAG, NM(INSPIRE_TAG), 0, -14.61f },
    { "CANOPY LIGHT",  "wondrous mixolydian",  72, 64, SC_MIXO, 12, P(0, 3, 4, 1),
      WONDER_A, NM(WONDER_A), WONDER_B, NM(WONDER_B), WONDER_TAG, NM(WONDER_TAG), 1, -15.38f },
    { "DEEP MYCELIUM", "relaxing dorian",      58, 55, SC_DORIAN, 12, P(0, 5, 3, 0),
      RELAX_A, NM(RELAX_A), RELAX_B, NM(RELAX_B), RELAX_TAG, NM(RELAX_TAG), 0, -15.42f },
    { "FIRST LIGHT",   "inspiring major",      76, 59, SC_MAJOR, 16, P(5, 3, 0, 4),
      INSPIRE_A, NM(INSPIRE_A), INSPIRE_B, NM(INSPIRE_B), INSPIRE_TAG, NM(INSPIRE_TAG), 0, -14.13f }
};

static const Song MATTER_SONGS[] = {
    { "GLASS ORBIT",  "wondrous lydian",       84, 63, SC_LYDIAN, 12, P(0, 1, 4, 5),
      WONDER_A, NM(WONDER_A), WONDER_B, NM(WONDER_B), WONDER_TAG, NM(WONDER_TAG), 1, -14.24f },
    { "FIELD LINES",  "relaxing dorian",       72, 57, SC_DORIAN, 12, P(0, 3, 5, 4),
      RELAX_A, NM(RELAX_A), RELAX_B, NM(RELAX_B), RELAX_TAG, NM(RELAX_TAG), 0, -14.42f },
    { "RISING PHASE", "inspiring major",       92, 60, SC_MAJOR, 16, P(0, 4, 5, 3),
      INSPIRE_A, NM(INSPIRE_A), INSPIRE_B, NM(INSPIRE_B), INSPIRE_TAG, NM(INSPIRE_TAG), 0, -14.26f },
    { "CRYSTAL BED",  "wondrous mixolydian",   80, 65, SC_MIXO, 12, P(0, 3, 1, 4),
      WONDER_A, NM(WONDER_A), WONDER_B, NM(WONDER_B), WONDER_TAG, NM(WONDER_TAG), 1, -15.20f },
    { "SLOW CURRENT", "relaxing major",        64, 55, SC_MAJOR, 12, P(0, 5, 3, 4),
      RELAX_A, NM(RELAX_A), RELAX_B, NM(RELAX_B), RELAX_TAG, NM(RELAX_TAG), 1, -14.72f },
    { "BRIGHT FIELD", "inspiring lydian",      88, 62, SC_LYDIAN, 16, P(0, 4, 5, 3),
      INSPIRE_A, NM(INSPIRE_A), INSPIRE_B, NM(INSPIRE_B), INSPIRE_TAG, NM(INSPIRE_TAG), 1, -15.53f }
};

#define CALM_COUNT   NM(CALM_SONGS)
#define MATTER_COUNT NM(MATTER_SONGS)

/* ------------------------------------------------------------------ */
/* rendering                                                           */
/* ------------------------------------------------------------------ */
static int deg_semi(int scale, int deg) {
    int oct = deg / 7;
    int d = deg % 7;
    if (d < 0) { d += 7; oct--; }
    return SCALES[scale][d] + 12 * oct;
}

/* pull a melody degree onto a chord tone of the current bar, so a written
   note can never clash with the harmony underneath it                  */
static int chord_tone_deg(int root_deg, int deg) {
    int rel = ((deg - root_deg) % 7 + 7) % 7;
    if (rel == 0 || rel == 2 || rel == 4) return deg;   /* 1st, 3rd, 5th */
    if (rel == 1) return deg - 1;                       /* 2nd -> 1st    */
    if (rel == 3) return deg - 1;                       /* 4th -> 3rd    */
    if (rel == 5) return deg - 1;                       /* 6th -> 5th    */
    return deg + 1;                                     /* 7th -> 1st    */
}

/* ------------------------------------------------------------------ */
/* note jobs                                                           */
/* ------------------------------------------------------------------ */
/* The old renderer synthesised a whole track inside one call: on a     */
/* slow browser CPU that is a multi-second frozen frame.  The song is   */
/* now compiled into a list of notes first, and each note is rendered   */
/* a chunk of samples at a time.  The accumulation order and every      */
/* float operation are unchanged, so the WAV bytes are identical (the   */
/* native --selftest + SM_DUMP comparison proves it).                   */
typedef struct {
    int   start, len, i;
    float amp, phase, inc, lp, c, aN, dN, rN, l, r;
    Osc   osc;
} NoteJob;

static void note_job_init(NoteJob *j, int start, int len, float hz, float amp,
                          Osc osc, float attack, float decay, float release,
                          float pan, float lp_hz) {
    memset(j, 0, sizeof(*j));
    j->start = start;
    j->len = len;
    j->osc = osc;
    if (len <= 1 || amp <= 0.0f) { j->len = 0; return; }
    j->amp = amp;
    j->inc = 2.0f * SM_PI * hz / (float)SM_RATE;
    j->c = 1.0f - expf(-2.0f * SM_PI * clampf2(lp_hz, 200.0f, 12000.0f) / (float)SM_RATE);
    j->aN = (float)SM_RATE * clampf2(attack, 0.001f, 2.0f);
    j->dN = (float)SM_RATE * clampf2(decay, 0.001f, 8.0f);
    j->rN = (float)SM_RATE * clampf2(release, 0.001f, 8.0f);
    j->l = cosf((pan + 1.0f) * 0.25f * SM_PI);
    j->r = sinf((pan + 1.0f) * 0.25f * SM_PI);
}

static void note_job_render(NoteJob *j, float *bufL, float *bufR, int bufLen,
                            int maxSamples) {
    if (!j || j->len <= 0) return;
    int end = j->i + maxSamples;
    if (end > j->len) end = j->len;
    for (; j->i < end; j->i++) {
        int i = j->i;
        float env;
        if ((float)i < j->aN) env = (float)i / j->aN;
        else if ((float)i < j->aN + j->dN) {
            float t = ((float)i - j->aN) / j->dN;
            env = sm_lerp(1.0f, 0.62f, t);
        } else env = 0.62f;
        float rem = (float)(j->len - i);
        if (rem < j->rN) env *= rem / j->rN;
        float v = osc_sample(j->osc, j->phase);
        j->lp += (v - j->lp) * j->c;
        float out = j->lp * env * j->amp;
        int k = j->start + i;
        if (k >= 0 && k < bufLen) {
            bufL[k] += out * j->l;
            bufR[k] += out * j->r;
        }
        j->phase += j->inc;
        if (j->phase > 6.2831853f) j->phase -= 6.2831853f;
        if (j->phase < 0.0f) j->phase += 6.2831853f;
    }
}

/* Compile one song into its note list.  The body of the bar loop is the
   old render_song() with note() calls turned into note_job_init(); the
   order of the calls - and therefore of the sample accumulation - is
   exactly the old order (pad, bass, lead, bell, intro per bar). */
static int song_collect(const Song *sg, NoteJob **outJobs, int *outN, int *outTotal) {
    float spb = 60.0f / (float)sg->bpm;
    float step16 = spb / 4.0f;
    int total_bars = sg->bars < 12 ? 12 : sg->bars;
    float dur = (float)total_bars * 4.0f * spb;
    int n = (int)(dur * (float)SM_RATE);
    if (n < SM_RATE) n = SM_RATE;
    if (dur > SM_MAX_SEC) n = (int)(SM_MAX_SEC * (float)SM_RATE);
    int ntot = n + SM_TAIL_N;

    int cap = total_bars * 16 + 8;
    NoteJob *jobs = (NoteJob *)calloc((size_t)cap, sizeof(NoteJob));
    if (!jobs) { *outJobs = NULL; *outN = 0; *outTotal = 0; return 0; }
    int nj = 0;

    /* arrangement: 2 intro, A (4), B (4), tag (2); repeat if the song is
       long enough, so the loop has somewhere to travel and come back    */
    unsigned char layout[32];
    int nl = 0;
    layout[nl++] = 0; layout[nl++] = 1;
    for (int i = 0; i < 4 && nl < total_bars; i++) layout[nl++] = 2;
    for (int i = 0; i < 4 && nl < total_bars; i++) layout[nl++] = 3;
    if (nl + 2 <= total_bars) { layout[nl++] = 4; layout[nl++] = 5; }
    while (nl + 8 <= total_bars) {
        for (int i = 0; i < 4; i++) layout[nl++] = 2;
        for (int i = 0; i < 4; i++) layout[nl++] = 3;
    }
    while (nl < total_bars) layout[nl++] = 2;

    for (int bar = 0; bar < total_bars; bar++) {
        int chorus = bar / 4;
        int root_deg;
        switch (chorus % 4) {
        case 0: root_deg = sg->prog.a; break;
        case 1: root_deg = sg->prog.b; break;
        case 2: root_deg = sg->prog.c; break;
        default: root_deg = sg->prog.d; break;
        }
        float t0 = (float)bar * 4.0f * spb;
        int start = (int)(t0 * (float)SM_RATE);
        int sec = layout[bar];

        /* pad: an open voicing, root + fifth + ninth */
        {
            int r = sg->root - 12 + deg_semi(sg->scale, root_deg);
            int f = sg->root - 12 + deg_semi(sg->scale, root_deg + 4);
            int ni = sg->root + deg_semi(sg->scale, root_deg + 1) + 12;
            int len = (int)(4.0f * spb * (float)SM_RATE);
            float amp = (bar % 4 == 0) ? 0.105f : 0.088f;
            if (nj < cap) note_job_init(&jobs[nj++], start, len, midi_hz(r), amp,
                                        OSC_PAD, 0.35f, 1.2f, 0.7f, -0.25f, 1100.0f);
            if (nj < cap) note_job_init(&jobs[nj++], start, len, midi_hz(f), amp * 0.78f,
                                        OSC_PAD, 0.42f, 1.2f, 0.7f, 0.20f, 1250.0f);
            /* the ninth sits two octaves up: softer corner since 2.1 */
            if (nj < cap) note_job_init(&jobs[nj++], start, len, midi_hz(ni), amp * 0.50f,
                                        OSC_PAD, 0.55f, 1.2f, 0.7f, 0.45f, 1700.0f);
        }

        /* bass: root on beats 1 and 3, fifth on 2 and 4 */
        {
            int br = sg->root - 24 + deg_semi(sg->scale, root_deg);
            int bf = sg->root - 24 + deg_semi(sg->scale, root_deg + 4);
            int half = (int)(2.0f * spb * (float)SM_RATE) - 30;
            if (nj < cap) note_job_init(&jobs[nj++], start, half, midi_hz(br),
                                        0.19f, OSC_SINE, 0.02f, 0.5f, 0.35f, 0.0f, 420.0f);
            if (nj < cap) note_job_init(&jobs[nj++],
                                        start + (int)(2.0f * spb * (float)SM_RATE), half,
                                        midi_hz(bf), 0.14f, OSC_SINE, 0.02f, 0.5f, 0.35f,
                                        0.0f, 420.0f);
        }

        /* lead: the written theme */
        const Mel *mel = NULL;
        int nmel = 0;
        if (sec == 2) {
            if ((bar % 8) < 4) { mel = sg->mel; nmel = sg->nmel; }
            else { mel = sg->melB; nmel = sg->nmelB; }
        } else if (sec == 3) { mel = sg->melB; nmel = sg->nmelB; }
        else if (sec >= 4) { mel = sg->tag; nmel = sg->ntag; }
        if (mel) {
            int bi = bar % 4;
            for (int k = 0; k < nmel; k++) {
                if (mel[k].bar != bi) continue;
                int deg = chord_tone_deg(root_deg, mel[k].deg);
                int midi = sg->root + 12 + deg_semi(sg->scale, deg);
                int st = start + (int)((float)mel[k].step * step16 * (float)SM_RATE);
                int ln = (int)((float)mel[k].len * step16 * (float)SM_RATE);
                /* lead: 3000 Hz corner pre-2.1, 2100 Hz after the softening
                   pass; a triangle at 3 kHz kept a glassy edge on every
                   phrase and was the main 3-5 kHz contributor. */
                if (nj < cap) note_job_init(&jobs[nj++], st, ln, midi_hz(midi),
                                            0.082f, OSC_TRI, 0.07f, 0.9f, 0.4f, 0.15f,
                                            2100.0f);
            }
        }

        /* bell on the last beat of phrase bars (corner 6000 -> 3800 Hz:
           the top octave is what made the bells read as "bright") */
        if (sg->bell && (bar % 4) == 3) {
            int deg = chord_tone_deg(root_deg, 4);
            int midi = sg->root + 24 + deg_semi(sg->scale, deg);
            int st = start + (int)(3.0f * spb * (float)SM_RATE);
            if (nj < cap) note_job_init(&jobs[nj++], st,
                                        (int)(1.8f * spb * (float)SM_RATE),
                                        midi_hz(midi), 0.036f, OSC_BELL, 0.002f, 1.0f,
                                        0.5f, 0.55f, 3800.0f);
        }
        /* a soft high note in the intro only (7000 -> 4400 Hz) */
        if (sec <= 1 && (bar % 2) == 1) {
            int deg = chord_tone_deg(root_deg, 6);
            int midi = sg->root + 24 + deg_semi(sg->scale, deg);
            int st = start + (int)(2.0f * spb * (float)SM_RATE);
            if (nj < cap) note_job_init(&jobs[nj++], st,
                                        (int)(1.4f * spb * (float)SM_RATE),
                                        midi_hz(midi), 0.027f, OSC_BELL, 0.003f, 0.8f,
                                        0.4f, -0.5f, 4400.0f);
        }
    }

    *outJobs = jobs;
    *outN = n;
    *outTotal = ntot;
    return nj;
}

/* ------------------------------------------------------------------ */
/* WAV encoding                                                        */
/* ------------------------------------------------------------------ */
/* Header first, samples later in chunks: the encode stage is part of
   the cooperative bake, not one 4 MB memcpy inside a frame.           */
static unsigned char *wav_alloc(int n, int *outSize) {
    int data = n * SM_CHANNELS * 2;
    int size = 44 + data;
    unsigned char *b = (unsigned char *)malloc((size_t)size);
    if (!b) return NULL;
    memset(b, 0, (size_t)size);
    memcpy(b, "RIFF", 4);
    int v = size - 8; memcpy(b + 4, &v, 4);
    memcpy(b + 8, "WAVEfmt ", 8);
    v = 16; memcpy(b + 16, &v, 4);
    short sv = 1; memcpy(b + 20, &sv, 2);
    sv = (short)SM_CHANNELS; memcpy(b + 22, &sv, 2);
    int rate = SM_RATE; memcpy(b + 24, &rate, 4);
    int br = SM_RATE * SM_CHANNELS * 2; memcpy(b + 28, &br, 4);
    sv = (short)(SM_CHANNELS * 2); memcpy(b + 32, &sv, 2);
    sv = 16; memcpy(b + 34, &sv, 2);
    memcpy(b + 36, "data", 4);
    v = data; memcpy(b + 40, &v, 4);
    *outSize = size;
    return b;
}

static void wav_write(unsigned char *b, const float *L, const float *R,
                      int from, int to) {
    unsigned char *p = b + 44 + (size_t)from * 4;
    for (int i = from; i < to; i++) {
        float l = clampf2(L[i], -1.0f, 1.0f);
        float r = clampf2(R[i], -1.0f, 1.0f);
        short sl = (short)(l * 32767.0f);
        short sr = (short)(r * 32767.0f);
        memcpy(p, &sl, 2); p += 2;
        memcpy(p, &sr, 2); p += 2;
    }
}

/* ------------------------------------------------------------------ */
/* runtime                                                             */
/* ------------------------------------------------------------------ */
typedef struct { Sound snd; const Song *song; float dur; float peak, rms, seam; } Track;

static Track  g_tr[8];
static int    g_ntr = 0;
static int    g_cur = 0;
static bool   g_muted = false;
static int    g_vol = 9;
static bool   g_inited = false;
static float  g_boot_ms = 0.0f;
static float  g_autocycle = 120.0f;  /* 0 = off, >0 seconds, <0 = track end  */
static double g_track_start = 0.0;   /* GetTime() when the current track began */
static bool   g_last_auto = false;   /* the last change was an auto-cycle     */
static int    g_style __attribute__((unused)) = 0;   /* kept: clang -Wunused-but-set */

static float track_gain(void) { return 0.42f * (float)g_vol / 12.0f; }

/* ------------------------------------------------------------------ */
/* progressive bake                                                    */
/* ------------------------------------------------------------------ */
/* One track at a time advances through these stages.  A stage body is
   bounded (a few thousand samples / one raylib call), and sm_bake_step()
   keeps calling it until the caller's time budget is spent.  On the web
   the boot screen drives this with ~30 ms per frame; on native sm_init()
   pumps it to completion in a tight loop, so both paths share the exact
   same synthesised bytes.                                             */
typedef enum {
    BK_INIT = 0, BK_TRACK_BEGIN, BK_NOTES, BK_DELAY, BK_REVERB_COPY,
    BK_REVERB_TAP, BK_FOLD, BK_ZERO, BK_NORM_MEASURE, BK_NORM_APPLY,
    BK_ENCODE, BK_STATS, BK_WAVE, BK_SOUND, BK_TRACK_END, BK_DONE
} BakeStage;

#define BK_NOTES_CHUNK  4096
#define BK_FX_CHUNK     8192
#define BK_SCAN_CHUNK   16384
#define BK_ENCODE_CHUNK 8192
#define BK_COPY_CHUNK   65536

static const int   BK_TAPS[4] = { 1557, 1897, 2333, 2969 };
static const float BK_TAPG[4] = { 0.50f, 0.42f, 0.34f, 0.26f };

typedef struct {
    bool active, done;
    SimMusicStyle style;
    const Song *songs;
    const Song *song;
    int count, track;
    BakeStage stage;
    double t0;

    int n, ntot;
    float spb;
    float *L, *R;
    NoteJob *jobs;
    int njobs, job;
    float *tl, *tr;
    int tap;
    int delay;
    int i;
    float peak, sumsq, gain;
    float pk, rms, seam;
    unsigned char *wav;
    int wav_size;
    Wave wave;
} Bake;

static Bake g_bake;

static void bake_free_track(void);

void sm_bake_start(SimMusicStyle style, uint32_t seed) {
    (void)seed;
    if (g_inited) sm_shutdown();
    if (g_bake.active) {
        bake_free_track();
        g_bake.active = false;
    }
    memset(&g_bake, 0, sizeof(g_bake));
    g_bake.active = true;
    g_bake.style = style;
    g_bake.stage = BK_INIT;
    g_style = (int)style;
    g_boot_ms = 0.0f;
    g_ntr = 0;
}

static void bake_free_track(void) {
    free(g_bake.L); free(g_bake.R);
    free(g_bake.jobs);
    free(g_bake.tl); free(g_bake.tr);
    free(g_bake.wav);
    g_bake.L = g_bake.R = NULL;
    g_bake.jobs = NULL;
    g_bake.tl = g_bake.tr = NULL;
    g_bake.wav = NULL;
    g_bake.njobs = 0;
}

/* one bounded unit of work */
static void bake_micro(void) {
    Bake *b = &g_bake;
    switch (b->stage) {
    case BK_INIT: {
        /* Bigger stream buffers, set before the device is opened.  The
           soundtrack itself is Sound-based (static PCM), so this mainly
           buys headroom for any stream the program adds later; the real
           stutter fix is that frames no longer block (PERF_WEAK.md). */
#if defined(__EMSCRIPTEN__)
        SetAudioStreamBufferSizeDefault(8192);
#endif
        if (!IsAudioDeviceReady()) InitAudioDevice();
        b->songs = (b->style == SM_STYLE_CALM) ? CALM_SONGS : MATTER_SONGS;
        b->count = (b->style == SM_STYLE_CALM) ? CALM_COUNT : MATTER_COUNT;
        if (b->count > 8) b->count = 8;
        b->track = 0;
        b->t0 = (double)GetTime();
        if (b->count <= 0) {
            b->active = false;
            b->done = true;
            b->stage = BK_DONE;
        } else {
            b->stage = BK_TRACK_BEGIN;
        }
    } break;

    case BK_TRACK_BEGIN: {
        b->song = &b->songs[b->track];
        NoteJob *jobs = NULL;
        int n = 0, ntot = 0;
        int nj = song_collect(b->song, &jobs, &n, &ntot);
        if (!jobs || nj <= 0) {
            free(jobs);
            b->stage = BK_TRACK_END;
            break;
        }
        float *L = (float *)calloc((size_t)ntot, sizeof(float));
        float *R = (float *)calloc((size_t)ntot, sizeof(float));
        if (!L || !R) {
            free(L); free(R); free(jobs);
            b->stage = BK_TRACK_END;
            break;
        }
        b->L = L; b->R = R;
        b->jobs = jobs; b->njobs = nj; b->job = 0;
        b->n = n; b->ntot = ntot;
        b->spb = 60.0f / (float)b->song->bpm;
        b->peak = 0.0f; b->sumsq = 0.0f; b->gain = 1.0f;
        b->pk = 0.0f; b->rms = 0.0f; b->seam = 0.0f;
        b->tl = NULL; b->tr = NULL; b->tap = 0;
        b->wav = NULL; b->wav_size = 0;
        b->i = 0;
        b->stage = BK_NOTES;
    } break;

    case BK_NOTES: {
        while (b->job < b->njobs) {
            NoteJob *j = &b->jobs[b->job];
            if (j->len <= 0 || j->i >= j->len) { b->job++; continue; }
            note_job_render(j, b->L, b->R, b->ntot, BK_NOTES_CHUNK);
            if (j->i >= j->len) b->job++;
            return;   /* one note chunk per unit */
        }
        int d = (int)(b->spb * 750.0f);
        if (d <= 0 || d >= b->ntot) {
            b->stage = BK_REVERB_COPY;
            b->i = 0;
        } else {
            b->delay = d;
            b->i = d;
            b->stage = BK_DELAY;
        }
    } break;

    case BK_DELAY: {
        int i = b->i;
        int end = i + BK_FX_CHUNK;
        if (end > b->ntot) end = b->ntot;
        float *L = b->L, *R = b->R;
        int d = b->delay;
        for (; i < end; i++) {
            L[i] += (R[i - d] * 0.5f + L[i - d] * 0.5f) * 0.075f;
            R[i] += (L[i - d] * 0.5f + R[i - d] * 0.5f) * 0.075f;
            L[i] = clampf2(L[i], -4.0f, 4.0f);
            R[i] = clampf2(R[i], -4.0f, 4.0f);
        }
        b->i = i;
        if (i >= b->ntot) { b->stage = BK_REVERB_COPY; b->i = 0; }
    } break;

    case BK_REVERB_COPY: {
        if (!b->tl) {
            b->tl = (float *)calloc((size_t)b->ntot, sizeof(float));
            b->tr = (float *)calloc((size_t)b->ntot, sizeof(float));
            if (!b->tl || !b->tr) {
                free(b->tl); free(b->tr);
                b->tl = b->tr = NULL;
                b->stage = BK_FOLD;
                b->i = 0;
                break;
            }
        }
        int i = b->i;
        int end = i + BK_COPY_CHUNK;
        if (end > b->ntot) end = b->ntot;
        memcpy(b->tl + i, b->L + i, (size_t)(end - i) * sizeof(float));
        memcpy(b->tr + i, b->R + i, (size_t)(end - i) * sizeof(float));
        b->i = end;
        if (end >= b->ntot) {
            b->tap = 0;
            b->i = BK_TAPS[0];
            b->stage = BK_REVERB_TAP;
        }
    } break;

    case BK_REVERB_TAP: {
        if (b->tap >= 4) {
            free(b->tl); free(b->tr);
            b->tl = b->tr = NULL;
            b->stage = BK_FOLD;
            b->i = 0;
            break;
        }
        int t = b->tap;
        int i = b->i;
        int end = i + BK_FX_CHUNK;
        if (end > b->ntot) end = b->ntot;
        float *L = b->L, *R = b->R;
        for (; i < end; i++) {
            L[i] += b->tl[i - BK_TAPS[t]] * BK_TAPG[t] * 0.18f;
            R[i] += b->tr[i - BK_TAPS[t]] * BK_TAPG[t] * 0.18f * 0.97f;
        }
        b->i = i;
        if (i >= b->ntot) {
            b->tap++;
            if (b->tap < 4) b->i = BK_TAPS[b->tap];
            else b->i = b->ntot;
        }
    } break;

    case BK_FOLD: {
        int i = b->i;
        int end = i + BK_FX_CHUNK;
        if (end > SM_TAIL_N) end = SM_TAIL_N;
        for (; i < end; i++) {
            float w = 1.0f - (float)i / (float)SM_TAIL_N;
            b->L[i] += b->L[b->n + i] * w;
            b->R[i] += b->R[b->n + i] * w;
        }
        b->i = i;
        if (i >= SM_TAIL_N) { b->stage = BK_ZERO; b->i = 0; }
    } break;

    case BK_ZERO: {
        memset(b->L + b->n, 0, (size_t)(b->ntot - b->n) * sizeof(float));
        memset(b->R + b->n, 0, (size_t)(b->ntot - b->n) * sizeof(float));
        b->stage = BK_NORM_MEASURE;
        b->i = 0;
        b->peak = 0.0f;
        b->sumsq = 0.0f;
    } break;

    case BK_NORM_MEASURE: {
        int i = b->i;
        int end = i + BK_SCAN_CHUNK;
        if (end > b->n) end = b->n;
        float peak = b->peak, sumsq = b->sumsq;
        for (; i < end; i++) {
            float al = fabsf(b->L[i]), ar = fabsf(b->R[i]);
            if (al > peak) peak = al;
            if (ar > peak) peak = ar;
            sumsq += b->L[i] * b->L[i] + b->R[i] * b->R[i];
        }
        b->peak = peak; b->sumsq = sumsq; b->i = i;
        if (i >= b->n) {
            float rms = sqrtf(sumsq / (2.0f * (float)b->n));
            float target = powf(10.0f, b->song->rms_db / 20.0f);
            float g = (rms > 1e-6f) ? target / rms : 1.0f;
            const float PEAK_CEIL = 0.841395f;      /* -1.5 dBFS: never clips */
            if (peak * g > PEAK_CEIL) g = PEAK_CEIL / peak;
            b->gain = g;
            b->stage = BK_NORM_APPLY;
            b->i = 0;
        }
    } break;

    case BK_NORM_APPLY: {
        int i = b->i;
        int end = i + BK_SCAN_CHUNK;
        if (end > b->n) end = b->n;
        float g = b->gain;
        for (; i < end; i++) { b->L[i] *= g; b->R[i] *= g; }
        b->i = i;
        if (i >= b->n) { b->stage = BK_ENCODE; b->i = 0; }
    } break;

    case BK_ENCODE: {
        if (!b->wav) {
            b->wav = wav_alloc(b->n, &b->wav_size);
            if (!b->wav) { b->stage = BK_TRACK_END; break; }
        }
        int i = b->i;
        int end = i + BK_ENCODE_CHUNK;
        if (end > b->n) end = b->n;
        wav_write(b->wav, b->L, b->R, i, end);
        b->i = end;
        if (end >= b->n) {
            b->stage = BK_STATS;
            b->i = 0;
            b->pk = 0.0f;
            b->sumsq = 0.0f;
        }
    } break;

    case BK_STATS: {
        int i = b->i;
        int end = i + BK_SCAN_CHUNK;
        if (end > b->n) end = b->n;
        float pk = b->pk, sumsq = b->sumsq;
        for (; i < end; i++) {
            float al = fabsf(b->L[i]), ar = fabsf(b->R[i]);
            if (al > pk) pk = al;
            if (ar > pk) pk = ar;
            sumsq += b->L[i] * b->L[i] + b->R[i] * b->R[i];
        }
        b->pk = pk; b->sumsq = sumsq; b->i = i;
        if (i >= b->n) {
            b->seam = fmaxf(fabsf(b->L[b->n - 1] - b->L[0]),
                            fabsf(b->R[b->n - 1] - b->R[0]));
            b->rms = sqrtf(sumsq / (2.0f * (float)b->n));
            b->stage = BK_WAVE;
        }
    } break;

    case BK_WAVE: {
        const char *dd = getenv("SM_DUMP");
        if (dd) {
            char path[512];
            snprintf(path, sizeof(path), "%s/%s.wav", dd, b->song->name);
            FILE *df = fopen(path, "wb");
            if (df) { fwrite(b->wav, 1, (size_t)b->wav_size, df); fclose(df); }
        }
        b->wave = LoadWaveFromMemory(".wav", b->wav, b->wav_size);
        free(b->wav);
        b->wav = NULL;
        b->stage = BK_SOUND;
    } break;

    case BK_SOUND: {
        Wave w = b->wave;
        if (w.frameCount == 0) {
            b->stage = BK_TRACK_END;
            break;
        }
        g_tr[g_ntr].snd = LoadSoundFromWave(w);
        UnloadWave(w);
        g_tr[g_ntr].song = b->song;
        g_tr[g_ntr].dur = (float)b->n / (float)SM_RATE;
        g_tr[g_ntr].peak = b->pk;
        g_tr[g_ntr].rms = b->rms;
        g_tr[g_ntr].seam = b->seam;
        g_ntr++;
        b->stage = BK_TRACK_END;
    } break;

    case BK_TRACK_END: {
        bake_free_track();
        b->track++;
        if (b->track >= b->count) {
            b->stage = BK_DONE;
            b->active = false;
            b->done = true;
            g_boot_ms = ((float)GetTime() - (float)b->t0) * 1000.0f;
        } else {
            b->stage = BK_TRACK_BEGIN;
        }
    } break;

    case BK_DONE:
    default:
        break;
    }
}

bool sm_bake_step(float budget_ms) {
    if (!g_bake.active) return g_bake.done;
    double start = perf_now_ms();
    do {
        bake_micro();
        if (g_bake.done) break;
        if (budget_ms <= 0.0f) break;
    } while ((perf_now_ms() - start) < (double)budget_ms);
    return g_bake.done;
}

bool sm_bake_done(void) { return g_bake.done; }
bool sm_bake_active(void) { return g_bake.active; }

/* 0..1 for the loading bar */
float sm_bake_progress(void) {
    Bake *b = &g_bake;
    if (b->done || !b->active) return 1.0f;
    int count = b->count > 0 ? b->count : 1;
    float frac = 0.0f;
    switch (b->stage) {
    case BK_INIT:
    case BK_TRACK_BEGIN: frac = 0.0f; break;
    case BK_NOTES: {
        float jf = 1.0f;
        if (b->njobs > 0) {
            jf = (float)b->job;
            if (b->job < b->njobs) {
                NoteJob *j = &b->jobs[b->job];
                if (j->len > 0) jf += (float)j->i / (float)j->len;
            }
            jf /= (float)b->njobs;
        }
        frac = 0.05f + 0.55f * jf;
    } break;
    case BK_DELAY:        frac = 0.62f; break;
    case BK_REVERB_COPY:  frac = 0.66f; break;
    case BK_REVERB_TAP:   frac = 0.68f + 0.08f * (float)b->tap / 4.0f; break;
    case BK_FOLD:         frac = 0.78f; break;
    case BK_ZERO:         frac = 0.80f; break;
    case BK_NORM_MEASURE: frac = 0.82f; break;
    case BK_NORM_APPLY:   frac = 0.85f; break;
    case BK_ENCODE:       frac = 0.88f; break;
    case BK_STATS:        frac = 0.92f; break;
    case BK_WAVE:         frac = 0.95f; break;
    case BK_SOUND:        frac = 0.98f; break;
    case BK_TRACK_END:    frac = 0.99f; break;
    case BK_DONE:
    default:              frac = 1.0f; break;
    }
    float p = ((float)b->track + frac) / (float)count;
    if (p < 0.0f) p = 0.0f;
    if (p > 1.0f) p = 1.0f;
    return p;
}

/* human-readable progress line for the loading overlay */
void sm_bake_status(char *buf, int n) {
    if (!buf || n <= 0) return;
    Bake *b = &g_bake;
    if (!b->active || b->done) { snprintf(buf, (size_t)n, "soundtrack ready"); return; }
    int count = b->count > 0 ? b->count : 1;
    const char *name = "starting audio";
    if (b->songs && b->track >= 0 && b->track < b->count) name = b->songs[b->track].name;
    int pct = (int)(sm_bake_progress() * 100.0f + 0.5f);
    if (b->stage <= BK_TRACK_BEGIN || b->stage == BK_NOTES)
        snprintf(buf, (size_t)n, "composing soundtrack %d/%d  %s  %d%%",
                 b->track + 1, count, name, pct);
    else
        snprintf(buf, (size_t)n, "mixing soundtrack %d/%d  %s  %d%%",
                 b->track + 1, count, name, pct);
}

/* start playback once the bake is complete */
void sm_bake_finish(void) {
    if (!g_bake.done) return;
    g_bake.active = false;
    g_inited = true;
    g_cur = 0;
    g_track_start = GetTime();
    g_last_auto = false;
    if (g_ntr > 0) {
        SetSoundVolume(g_tr[0].snd, 0.0f);
        PlaySound(g_tr[0].snd);
    }
}

void sm_init(SimMusicStyle style, uint32_t seed) {
    sm_bake_start(style, seed);
    while (!sm_bake_step(1.0e9f)) { }
    sm_bake_finish();
}



/* one place that changes the track, so the auto-cycle timer, the
   manual next/prev keys and the MUSIC screen can never fight each
   other: every change restarts the elapsed-time clock.  Starting the
   already-current track restarts it from the top instead of skipping. */
static void track_start(int idx, bool auto_cycle) {
    if (!g_inited || g_ntr == 0) return;
    idx = ((idx % g_ntr) + g_ntr) % g_ntr;
    StopSound(g_tr[g_cur].snd);
    SetSoundVolume(g_tr[g_cur].snd, 0.0f);
    g_cur = idx;
    SetSoundVolume(g_tr[g_cur].snd, g_muted ? 0.0f : track_gain());
    PlaySound(g_tr[g_cur].snd);
    g_track_start = GetTime();
    g_last_auto = auto_cycle;
}

static void track_advance(int dir, bool auto_cycle) {
    if (!g_inited || g_ntr == 0) return;
    track_start(g_cur + dir, auto_cycle);
}

/* ------------------------------------------------------------------ */
/* Android foreground lifecycle                                      */
/* ------------------------------------------------------------------ */
/* raylib's Android backend deliberately leaves audio running on
   APP_CMD_PAUSE / APP_CMD_LOST_FOCUS (the pause/resume calls in
   rcore_android.c are commented out).  MATTER's soundtrack is made of
   Sound objects, not Music streams, so PauseSound/ResumeSound are the
   matching calls.  A fixed table keeps this dependency-free; `g_ntr` is
   6 today and can never exceed 8 on this build. */
#define SM_LIFECYCLE_MAX 16
static bool g_suspended = false;
static bool g_was_playing[SM_LIFECYCLE_MAX];
static double g_suspended_at = 0.0;

int sm_suspend(void) {
    if (g_suspended || !g_inited || g_ntr <= 0) return 0;
    int count = 0;
    for (int i = 0; i < g_ntr && i < SM_LIFECYCLE_MAX; i++) {
        g_was_playing[i] = IsSoundPlaying(g_tr[i].snd);
        if (g_was_playing[i]) {
            PauseSound(g_tr[i].snd);
            count++;
        }
    }
    g_suspended_at = GetTime();
    g_suspended = true;
    return count;
}

int sm_resume(void) {
    if (!g_suspended) return 0;
    int count = 0;
    for (int i = 0; i < g_ntr && i < SM_LIFECYCLE_MAX; i++) {
        if (g_was_playing[i]) {
            ResumeSound(g_tr[i].snd);
            count++;
            g_was_playing[i] = false;
        }
    }
    /* keep the track clock and every auto-cycle deadline continuous: the
       music was paused for this whole interval, so it must not count */
    double away = GetTime() - g_suspended_at;
    if (away > 0.0) g_track_start += away;
    g_suspended = false;
    return count;
}

void sm_update(void) {
    if (!g_inited || g_ntr == 0) return;
    if (g_suspended) return;   /* never restart a paused track from the bg */
    /* auto-cycle: a fixed period, or the current track's own rendered
       length when "after each track ends" is selected.  The timer keeps
       running while muted, so the setting behaves the same with the
       sound off and the top bar keeps naming the rotation.            */
    double period = (g_autocycle > 0.0f) ? (double)g_autocycle
                  : (g_autocycle < 0.0f ? (double)g_tr[g_cur].dur : 0.0);
    if (period > 0.5 && GetTime() - g_track_start >= period)
        track_advance(+1, true);
    for (int i = 0; i < g_ntr; i++) {
        if (i == g_cur) SetSoundVolume(g_tr[i].snd, g_muted ? 0.0f : track_gain());
        else if (IsSoundPlaying(g_tr[i].snd)) { StopSound(g_tr[i].snd); SetSoundVolume(g_tr[i].snd, 0.0f); }
    }
    if (!g_muted && !IsSoundPlaying(g_tr[g_cur].snd)) PlaySound(g_tr[g_cur].snd);
}

void sm_shutdown(void) {
    if (g_bake.active) {
        bake_free_track();
        memset(&g_bake, 0, sizeof(g_bake));
    }
    if (!g_inited) return;
    for (int i = 0; i < g_ntr; i++) { StopSound(g_tr[i].snd); UnloadSound(g_tr[i].snd); }
    g_ntr = 0;
    g_inited = false;
}

void sm_toggle_mute(void) {
    g_muted = !g_muted;
    if (g_muted && g_ntr) SetSoundVolume(g_tr[g_cur].snd, 0.0f);
}
bool sm_muted(void) { return g_muted; }

void sm_next(void) {
    track_advance(+1, false);
}

void sm_prev(void) {
    track_advance(-1, false);
}

int  sm_volume(void) { return g_vol; }
void sm_set_autocycle(float sec) { g_autocycle = sec; g_track_start = GetTime(); }
float sm_autocycle(void) { return g_autocycle; }
bool sm_last_change_auto(void) { return g_last_auto; }
double sm_track_elapsed(void) { return g_inited ? GetTime() - g_track_start : 0.0; }
void sm_set_volume(int v) { g_vol = (v < 0) ? 0 : (v > 12 ? 12 : v); }
const char *sm_track_name(void) { return (g_ntr && g_cur < g_ntr) ? g_tr[g_cur].song->name : "-"; }
const char *sm_track_mood(void) { return (g_ntr && g_cur < g_ntr) ? g_tr[g_cur].song->mood : "-"; }
int sm_track_bpm(void) { return (g_ntr && g_cur < g_ntr) ? g_tr[g_cur].song->bpm : 0; }
float sm_boot_ms(void) { return g_boot_ms; }
int sm_track_count(void) { return g_ntr; }

/* ---- track-table accessors ---------------------------------------- */
int sm_track_index(void) { return (g_ntr && g_cur < g_ntr) ? g_cur : -1; }

const char *sm_track_name_at(int i) {
    return (i >= 0 && i < g_ntr) ? g_tr[i].song->name : "-";
}
const char *sm_track_mood_at(int i) {
    return (i >= 0 && i < g_ntr) ? g_tr[i].song->mood : "-";
}
int sm_track_bpm_at(int i) {
    return (i >= 0 && i < g_ntr) ? g_tr[i].song->bpm : 0;
}
float sm_track_length_at(int i) {
    return (i >= 0 && i < g_ntr) ? g_tr[i].dur : 0.0f;
}
float sm_track_length(void) {
    return (g_ntr && g_cur < g_ntr) ? g_tr[g_cur].dur : 0.0f;
}
void sm_play_track(int i) {
    if (!g_inited || i < 0 || i >= g_ntr) return;
    track_start(i, false);
}
void sm_track_stats(int i, float *peak, float *rms, float *seam) {
    bool ok = (i >= 0 && i < g_ntr);
    if (peak) *peak = ok ? g_tr[i].peak : 0.0f;
    if (rms) *rms = ok ? g_tr[i].rms : 0.0f;
    if (seam) *seam = ok ? g_tr[i].seam : 0.0f;
}