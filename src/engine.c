#include "engine.h"

#include <dirent.h>
#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "aclock.h"
#include "safefile.h"

#define SONG_MAGIC_V1 0x48493501u
#define SONG_MAGIC_V2 0x48493502u /* clk_ppqn indexed {1, 2, 4, 24} */
#define SONG_MAGIC_V3 0x48493503u /* no pan / drive fields */
#define SONG_MAGIC_V4 0x48493504u /* no hat extras / slots / chain */
#define SONG_MAGIC_V5 0x48493505u /* no sync_mode */
#define SONG_MAGIC_V6 0x48493506u /* no kits */
#define SONG_MAGIC_V7 0x48493507u /* no reverb */
#define SONG_MAGIC_V8 0x48493508u /* no verb_tone */
#define SONG_MAGIC_V9 0x48493509u /* no MIDI settings */
#define SONG_MAGIC_V10 0x4849350au /* no audio input settings */
#define SONG_MAGIC_V11 0x4849350bu /* no per-voice modulators */
#define SONG_MAGIC_V12 0x4849350cu /* no FM extras, no step sequencer */
#define SONG_MAGIC_V13 0x4849350du /* test builds only: six FM extras, the last an ATTACK */
#define SONG_MAGIC_V14 0x4849350eu /* no modulators, no kit morph */
#define SONG_MAGIC_V15 0x4849350fu /* seven FM extras a voice */
#define SONG_MAGIC_V16 0x48493510u /* no kit names */
#define SONG_MAGIC_V17 0x48493511u /* no lane rates, eight kits, no sounds of one's own */
#define SONG_MAGIC_V18 0x48493512u /* test builds only: eight pattern slots, the kit chain with a switch of its own */
#define SONG_MAGIC_V19 0x48493513u /* test builds only: 16 pattern slots, and 32 kits as V18 had */
#define SONG_MAGIC_V20 0x48493514u /* no timbres kept with the sounds */
#define SONG_MAGIC 0x48493515u
_Static_assert(SONG_V17_SIZE % 4 == 0, "an older save ends where the rates begin");
#define TWO_PI 6.28318531f

static int clampi(int x, int lo, int hi) { return x < lo ? lo : x > hi ? hi : x; }

Song song;
Live live;
Sample samples[MAX_SAMPLES];
int nsamples;

const char *const voice_names[NV] = {"SUB", "KICK", "SNARE", "PERC", "HAT"};

static const float ratio_table[] = {0.5f, 1.f, 1.41f, 1.5f, 2.f, 2.76f, 3.f,
                                    3.5f, 4.2f, 5.19f, 7.f, 8.33f, 11.1f};
#define NRATIO (int)(sizeof ratio_table / sizeof ratio_table[0])

static const float base_freq[4] = {41.2f, 48.f, 180.f, 420.f};
static const float voice_level[NV] = {0.95f, 1.0f, 0.7f, 0.45f, 0.6f};
static const int def_pan[NV] = {0, 0, -20, 30, -35};
static const int sweep_steps[NSWEEP] = {4, 8, 16, 32};
static const char *const sweep_names[NSWEEP] = {"1/4", "1/2", "1BAR", "2BAR"};

static const ParamDef fm_params[NPARAM] = {
    {"TUNE", -24, 24}, {"RATIO", 0, NRATIO - 1}, {"INDEX", 0, 100},
    {"DECAY", 0, 100}, {"SWEEP", 0, 100},        {"FEEDBK", 0, 100},
    {"NOISE", 0, 100}, {"STUTTR", 2, 8},         {"GLITCH", 0, 100}};
static const ParamDef sub_params[NPARAM] = {
    {"TUNE", -24, 24}, {"RATIO", 0, NRATIO - 1}, {"INDEX", 0, 100},
    {"DECAY", 0, 100}, {"SWEEP", 0, 100},        {"FEEDBK", 0, 100},
    {"DRIVE", 0, 100}, {"STUTTR", 2, 8},         {"GLITCH", 0, 100}};
static const ParamDef hat_params[NPARAM + NHATX] = {
    {"SAMPLE", 0, MAX_SAMPLES - 1}, {"START", 0, 100}, {"LOOP", 0, 100},
    {"DECAY", 0, 100},              {"PITCH", -24, 24}, {"TONE", 0, 100},
    {"DRIFT", 0, 100},              {"STUTTR", 2, 8},  {"GLITCH", 0, 100},
    {"RESO", 0, 100},               {"SHINE", 0, 100}};
/* TrimUI: the FM extras (engine.h's FX_*) */
static const float ratio2_table[] = {0.25f, 0.5f, 0.75f, 1.f,  1.01f, 1.19f, 1.34f, 1.41f, 1.5f, 1.73f, 2.f,
                                     2.41f, 2.76f, 3.f,  3.5f, 4.f,   5.4f,  6.28f, 7.1f,  8.9f, 11.3f, 14.2f};
#define NRATIO2 (int)(sizeof ratio2_table / sizeof ratio2_table[0])
static const ParamDef fmx_params[NFMX] = {{"ALGO", 0, NALGO - 1},   {"RATIO2", 0, NRATIO2 - 1}, {"C.WAVE", 0, NWAVE - 1},
                                          {"M.WAVE", 0, NWAVE - 1}, {"M.DEC", -50, 50},         {"MICRO", 0, NMICRO - 1},
                                          {"CLICK", 0, 100},        {"SNAP", 0, 100},           {"FM.BY", 0, BY_INPUT},
                                          {"FM.AMT", 0, 100},       {"SCAN", 0, 100}};
static const char *const algo_names[NALGO] = {"2-OP", "STACK", "TWIN", "PAIR", "RING", "LOOP", "METAL", "S+H", "METAL", "RESO"};
static const char *const wave_names[NWAVE] = {"SINE", "HALF", "RECT", "PULSE", "DOUBL", "TRI", "SAW", "SQUAR"};
static const int micro_div[NMICRO] = {0, 2, 3, 4, 5, 7, 9, 11, 16, 23, 32, 48, 64}; /* grains a 16th */
/* inharmonic partials for the SHINE layer: a glassy, bell-like cluster */
#define NSHINE 5
static const float shine_ratio[NSHINE] = {1.f, 1.414f, 1.932f, 2.414f, 3.17f};
static const float shine_amp[NSHINE] = {1.f, 0.7f, 0.5f, 0.35f, 0.25f};

static const int def_params[NV][NPARAM] = {
    /* SUB   */ {0, 1, 4, 80, 12, 0, 35, 3, 35},
    /* KICK  */ {0, 1, 38, 50, 72, 12, 6, 4, 45},
    /* SNARE */ {0, 2, 45, 44, 28, 35, 62, 3, 55},
    /* PERC  */ {0, 7, 62, 26, 22, 45, 0, 6, 70},
    /* HAT   */ {0, 0, 40, 30, 0, 55, 20, 4, 50},
};
/* {on, steps, hits, rotation} for rows HIT / STUT / GLITCH */
static const Cell def_cells[NV][NROW] = {
    /* SUB   */ {{1, 8, 3, 0}, {0, 16, 2, 6}, {0, 13, 2, 0}},
    /* KICK  */ {{1, 16, 4, 0}, {1, 16, 1, 14}, {0, 7, 2, 1}},
    /* SNARE */ {{1, 16, 2, 4}, {1, 13, 1, 5}, {1, 11, 2, 3}},
    /* PERC  */ {{1, 13, 5, 0}, {1, 9, 2, 3}, {1, 7, 1, 2}},
    /* HAT   */ {{1, 16, 11, 0}, {1, 12, 3, 1}, {1, 9, 2, 4}},
};

/* {type, p1, p2, mix} for R2 + up / down / left / right */
static const FxSlot def_fx[NFXSLOT] = {
    {FXT_REPEAT, 2, 2, 100}, {FXT_TAPESTOP, 3, 0, 100},
    {FXT_REVERSE, 3, 1, 100}, {FXT_CRUSH, 7, 4, 100}};

typedef struct {
    const char *name;
    int min, max, def;
} FxParam;
static const struct {
    const char *name;
    FxParam p[2];
} fx_types[NFXT] = {
    [FXT_REPEAT] = {"REPEAT", {{"LENGTH", 0, 4, 2}, {"ROLL", 0, 3, 2}}},
    [FXT_TAPESTOP] = {"TAPESTOP", {{"TIME", 1, 5, 3}, {"MODE", 0, 1, 0}}},
    [FXT_REVERSE] = {"REVERSE", {{"LENGTH", 1, 5, 3}, {"SPEED", 0, 2, 1}}},
    [FXT_CRUSH] = {"CRUSH", {{"RATE", 1, 32, 7}, {"BITS", 1, 12, 4}}},
    [FXT_GATE] = {"GATE", {{"RATE", 0, 3, 1}, {"DUTY", 1, 9, 5}}},
    [FXT_DELAY] = {"DELAY", {{"TIME", 0, 7, 4}, {"FEEDBK", 0, 9, 5}}},
    [FXT_GRAIN] = {"GRAIN", {{"SIZE", 0, 5, 3}, {"PITCH", 0, 7, 6}}},
};
static const float delay_steps[] = {0.5f, 0.6667f, 1.f, 1.3333f, 2.f, 3.f, 4.f, 8.f};
static const char *const delay_names[] = {"1/32", "1/16T", "1/16", "1/8T", "1/8", "3/16", "1/4", "1/2"};
static const int grain_ms[] = {10, 20, 40, 80, 160, 320};
static const int grain_semis[] = {-12, -7, -5, 0, 5, 7, 12};
static const char *const grain_pitch_names[] = {"-12", "-7", "-5", "0", "+5", "+7", "+12", "RND"};
static const float len_steps[] = {0.5f, 1.f, 2.f, 4.f, 8.f, 16.f};
static const char *const len_names[] = {"1/32", "1/16", "1/8", "1/4", "1/2", "1BAR"};
static const char *const roll_names[] = {"OFF", "SLOW", "MED", "FAST"};
static const int roll_loops[] = {0, 8, 4, 2};
static const float gate_steps[] = {2.f, 1.f, 0.5f, 0.25f};
static const char *const gate_names[] = {"1/8", "1/16", "1/32", "1/64"};
static const float rev_speeds[] = {0.5f, 1.f, 2.f};
static const char *const rev_speed_names[] = {"0.5x", "1x", "2x"};
static const int ppqn_values[NPPQN] = {1, 2, 4, 8, 16, 24, 32};

/* ready-made sounds (TrimUI): TUNE RATIO INDEX DECAY SWEEP FEEDBK NOISE (SUB: DRIVE), then ALGO RATIO2 C.WAVE M.WAVE
 * M.DEC MICRO CLICK SNAP FM.BY FM.AMT SCAN; the first is the voice as HI5 starts. One more in each bank (all 0 after its own
 * params) is the original engine's plain two-operator FM */
typedef struct {
    const char *name;
    int8_t p[P_STUT], x[NFMX];
} FmSound;
static const FmSound fm_sounds[NFM][NSOUND] = {
    /* sub bass: deep and whole, its digital edge struck again by the grains */
    [V_SUB] = {{"HI5 SUB", {0, 1, 4, 80, 12, 0, 35}, {0}},
               {"TANTALOW", {0, 1, 40, 76, 14, 0, 12}, {ALG_RESO, 15, 0, 0, -30, 2, 30}},
               {"PULSTONE", {-2, 1, 34, 68, 38, 0, 30}, {ALG_RESO, 10, WAVE_TRI, 0, -34, 1, 45}},
               {"VOLTMASS", {0, 1, 46, 72, 20, 25, 45}, {ALG_RESO, 13, WAVE_SQUARE, WAVE_SAW, -20, 3, 15}},
               {"UNDERTIK", {3, 4, 30, 80, 6, 0, 10}, {ALG_2OP, 0, 0, WAVE_PULSE, -45, 4, 75}},
               {"BITDEEP", {0, 0, 36, 70, 24, 0, 25}, {ALG_STACK, 10, 0, WAVE_SQUARE, -32, 3, 35}},
               {"GRAVION", {-4, 5, 24, 84, 30, 0, 10}, {ALG_GLASS, 13, 0, 0, -20, 1, 25}},
               {"OHMDRIFT", {5, 2, 26, 84, 8, 10, 0}, {0}},
               {"DUKTIDE", {0, 1, 32, 82, 10, 0, 20}, {ALG_2OP, 0, 0, WAVE_HALF, 10, 0, 0, 25}},
               {"KNELLOW", {0, 1, 22, 80, 18, 0, 10}, {ALG_PAIR, 4, 0, 0, -15, 0, 0, 20, V_KICK + 1, 60}},
               {"WARPLODE", {-3, 2, 34, 74, 30, 15, 30}, {ALG_STACK, 5, 0, 0, 0, 0, 0, 55}},
               {"SCANDEEP", {0, 5, 40, 78, 26, 0, 15}, {ALG_2OP, 0, 0, 0, -10, 5, 0, 40, 0, 0, 30}}},
    /* punchy, then skipping */
    [V_KICK] = {{"HI5 KICK", {0, 1, 38, 50, 72, 12, 6}, {0}},
                {"KNOCKGLASS", {0, 5, 26, 64, 50, 0, 0}, {ALG_GLASS, 16, 0, 0, -25, 1, 40}},
                {"PRESSURN", {-3, 1, 30, 70, 62, 0, 0}, {0}},
                {"DENTIK", {2, 12, 46, 58, 78, 0, 4}, {ALG_TWIN, 19, 0, WAVE_DOUBLE, -42, 4, 70}},
                {"CORELET", {5, 1, 52, 62, 34, 20, 0}, {ALG_RESO, 17, WAVE_TRI, WAVE_SAW, -5, 3, 30}},
                {"SKIPMASS", {-4, 4, 30, 72, 88, 0, 0}, {ALG_PAIR, 4, 0, WAVE_TRI, -20, 2, 50}},
                {"PLINTHIC", {7, 9, 34, 64, 26, 0, 6}, {ALG_GLASS, 9, WAVE_TRI, WAVE_HALF, -12, 4, 50}},
                {"FRACTHUD", {0, 2, 44, 62, 64, 15, 0}, {ALG_LOOP, 14, 0, WAVE_DOUBLE, -20, 5, 25}},
                {"SNAPCORE", {0, 1, 24, 52, 66, 0, 0}, {ALG_2OP, 0, 0, 0, -30, 0, 0, 85}},
                {"CLASHMASS", {-2, 2, 34, 56, 58, 10, 0}, {ALG_TWIN, 11, 0, 0, -25, 0, 0, 55, V_SNARE + 1, 70}},
                {"STEPFORGE", {0, 4, 40, 54, 48, 15, 0}, {ALG_RING, 6, 0, 0, -20, 0, 0, 45}},
                {"GRANITHUD", {-3, 3, 44, 66, 80, 0, 4}, {ALG_2OP, 0, 0, WAVE_TRI, -10, 6, 0, 60, 0, 0, 12}}},
    /* a typewriter's keys, over metal, glass and grit */
    [V_SNARE] = {{"HI5 SNARE", {0, 2, 45, 44, 28, 35, 62}, {0}},
                 {"TYPOLITE", {12, 9, 40, 52, 6, 0, 6}, {ALG_GLASS, 12, 0, 0, -30, 2, 100}},
                 {"KLAKTAL", {7, 11, 54, 60, 0, 10, 10}, {ALG_GLASS, 7, WAVE_DOUBLE, WAVE_PULSE, -20, 4, 90}},
                 {"PRISMASH", {12, 11, 52, 56, 10, 0, 0}, {0}},
                 {"CRINKLITE", {14, 8, 44, 66, 0, 0, 6}, {ALG_SH, 20, 0, 0, -6, 5, 95}},
                 {"VITRASP", {0, 2, 58, 64, 22, 35, 12}, {ALG_RESO, 19, 0, WAVE_SAW, 12, 9, 40}},
                 {"ERRATIK", {17, 12, 62, 68, 50, 0, 0}, {ALG_STACK, 17, WAVE_HALF, 0, -34, 6, 100}},
                 {"ANODUST", {9, 7, 36, 72, 0, 0, 4}, {ALG_METAL, 14, 0, 0, -14, 8, 60}},
                 {"ROLLMETAL", {5, 6, 46, 56, 8, 20, 18}, {ALG_METAL, 11, 0, 0, -5, 0, 0, 60}},
                 {"RIVETIX", {3, 8, 40, 48, 20, 10, 24}, {ALG_RING, 12, 0, 0, -20, 0, 0, 70, V_KICK + 1, 65}},
                 {"TINSTRIKE", {10, 5, 50, 46, 12, 30, 12}, {ALG_TWIN, 16, 0, WAVE_TRI, -18, 0, 0, 90}},
                 {"SHARDEN", {7, 10, 52, 62, 24, 25, 20}, {ALG_STACK, 13, 0, 0, 0, 8, 0, 75, 0, 0, 35}}},
    /* melodic bells, on the root, the fifth and the octaves: they play together */
    [V_PERC] = {{"HI5 PERC", {0, 7, 62, 26, 22, 45, 0}, {0}},
                {"METALEL", {12, 9, 26, 82, 0, 0, 0}, {0}},
                {"TANTALINE", {0, 11, 30, 82, 0, 0, 0}, {ALG_PAIR, 4, 0, 0, -10, 2, 35}},
                {"TIKKLASS", {19, 10, 28, 70, 0, 0, 0}, {ALG_GLASS, 9, 0, WAVE_PULSE, -40, 3, 80}},
                {"DROPLINK", {7, 4, 34, 72, 0, 0, 0}, {ALG_RESO, 13, WAVE_HALF, 0, -34, 4, 30}},
                {"CHIMERAL", {12, 9, 30, 78, 0, 0, 0}, {ALG_TWIN, 18, 0, 0, -16, 1, 50}},
                {"ORBITINE", {0, 2, 40, 80, 0, 15, 0}, {ALG_GLASS, 9, 0, WAVE_DOUBLE, 10, 6, 15}},
                {"QUASIMET", {7, 1, 36, 78, 0, 0, 0}, {ALG_RESO, 16, 0, 0, 10, 5, 45}},
                {"SHIFTBELL", {0, 8, 36, 70, 0, 0, 0}, {ALG_GLASS, 12, 0, 0, -10, 0, 0, 25}},
                {"CROSSTINE", {7, 6, 28, 72, 0, 0, 0}, {ALG_PAIR, 7, 0, 0, -20, 0, 0, 35, V_SNARE + 1, 75}},
                {"TILTGONG", {-12, 7, 44, 80, 4, 10, 0}, {ALG_METAL, 9, 0, 0, 5, 0, 0, 40}},
                {"FROZINE", {12, 9, 46, 74, 10, 0, 0}, {ALG_TWIN, 17, 0, 0, 0, 7, 0, 50, 0, 0, 20}}},
};
/* the modulators of the ones after NSOUND_STILL: shape, rate, target, seed, depth */
#define OF(p) (TG_PARAM + (p))
#define OFX(x) (TG_PARAM + NPARAM + (x))
static const Mover fm_moves[NFM][NSOUND - NSOUND_STILL][NMOVE] = {
    [V_SUB] = {{{SH_FOLLOW + V_KICK, 7, TG_LEVEL, 0, -80, 0, {0}}, {SH_SINE, 7, OF(P_INDEX), 0, 25, 0, {0}}},
               {{SH_DRIFT, 4, OF(P_INDEX), 3, 20, 0, {0}}},
               {{SH_FALL, 8, OF(P_INDEX), 0, 40, 0, {0}}, {SH_PATTERN, 2, OFX(FX_RATIO2), 5, 35, 0, {0}}},
               {{SH_TRIANGLE, 1, OFX(FX_SCAN), 0, 30, 0, {0}}}},
    [V_KICK] = {{{SH_RANDOM, 7, OFX(FX_SNAP), 2, 15, 0, {0}}},
                {{SH_PATTERN, 2, OFX(FX_AMT), 1, 30, 0, {0}}},
                {{SH_PATTERN, 2, OF(P_RATIO), 6, 30, 0, {0}}, {SH_RISE, 2, OF(P_DECAY), 0, 12, 0, {0}}},
                {{SH_PATTERN, 2, OFX(FX_SCAN), 2, 20, 0, {0}}}},
    [V_SNARE] = {{{SH_TRIANGLE, 3, OFX(FX_RATIO2), 0, 45, 0, {0}}, {SH_DRIFT, 5, OF(P_DECAY), 4, 20, 0, {0}}},
                 {{SH_RANDOM, 11, OF(P_INDEX), 1, 20, 0, {0}}},
                 {{SH_PATTERN, 4, OF(P_RATIO), 3, 35, 0, {0}}, {SH_RANDOM, 11, OFX(FX_SNAP), 5, 30, 0, {0}}},
                 {{SH_RISE, 2, OFX(FX_SCAN), 0, 40, 0, {0}}, {SH_RANDOM, 7, OFX(FX_MICRO), 7, 20, 0, {0}}}},
    [V_PERC] = {{{SH_PATTERN, 2, OFX(FX_RATIO2), 2, 40, 0, {0}}, {SH_SINE, 1, TG_PAN, 0, 40, 0, {0}}},
                {{SH_RANDOM, 9, OF(P_RATIO), 4, 20, 0, {0}}},
                {{SH_DRIFT, 5, OF(P_INDEX), 6, 35, 0, {0}}, {SH_TRIANGLE, 1, OFX(FX_RATIO2), 0, 25, 0, {0}}},
                {{SH_PATTERN, 4, OFX(FX_SCAN), 9, 40, 0, {0}}, {SH_RANDOM, 9, OF(P_RATIO), 8, 15, 0, {0}}}},
};
#undef OF
#undef OFX
const char *fm_sound_name(int v, int i) { return fm_sounds[v][i].name; }
int fm_sound_now(int v)
{
    for (int i = 0; i < NSOUND; i++) {
        int same = 1;
        for (int k = 0; k < P_STUT; k++)
            same &= song.param[v][k] == fm_sounds[v][i].p[k];
        for (int k = 0; k < NFMX; k++)
            same &= song.fm_x[v][k] == fm_sounds[v][i].x[k];
        if (same)
            return i;
    }
    return -1;
}

void fm_sound_load(int v, int i)
{
    for (int p = 0; p < P_STUT; p++)
        song.param[v][p] = fm_sounds[v][i].p[p];
    for (int k = 0; k < NFMX; k++)
        song.fm_x[v][k] = fm_sounds[v][i].x[k];
    /* its modulators with it, unless the voice has some set by hand: those stay */
    static const Mover none[NMOVE];
    uint8_t off = song.mv[v][0].off; /* (the voice's switch stays as it is) */
    song.mv[v][0].off = 0;
    int own = memcmp(song.mv[v], none, sizeof none) != 0;
    for (int k = 0; k < NSOUND - NSOUND_STILL; k++)
        own &= memcmp(song.mv[v], fm_moves[v][k], sizeof none) != 0;
    if (!own)
        memcpy(song.mv[v], i < NSOUND_STILL ? none : fm_moves[v][i - NSOUND_STILL], sizeof none);
    song.mv[v][0].off = off;
    song.wear[v] = song.deep[v] = 0;
    live.cur_kit = -1; /* the sound is no longer the kit's */
}

/* ---- the voices' own sounds */

int my_count(int v)
{
    int n = 0;
    while (n < NMY && song.my[v][n].name[0])
        n++;
    return n;
}
int my_find(int v, const char *name)
{
    for (int i = 0; i < my_count(v); i++)
        if (!strcmp(song.my[v][i].name, name))
            return i;
    return -1;
}
static void my_now(int v, MySound *m)
{
    memset(m, 0, sizeof *m);
    memcpy(m->param, song.param[v], sizeof m->param);
    if (v == V_HAT)
        memcpy(m->x, song.hat_x, sizeof song.hat_x);
    else
        memcpy(m->x, song.fm_x[v], sizeof m->x);
    memcpy(m->mv, song.mv[v], sizeof m->mv);
}
int my_is(int v, int i)
{
    MySound m;
    my_now(v, &m);
    const MySound *a = &song.my[v][i];
    return i < my_count(v) && !memcmp(a->param, m.param, sizeof m.param) && !memcmp(a->x, m.x, sizeof m.x) && !memcmp(a->mv, m.mv, sizeof m.mv);
}
int my_save(int v, const char *name)
{
    int i = my_find(v, name);
    if (i < 0)
        i = my_count(v);
    if (i >= NMY || !name[0])
        return -1;
    my_now(v, &song.my[v][i]);
    snprintf(song.my[v][i].name, KIT_NAME, "%s", name);
    return i;
}
void my_load(int v, int i)
{
    if (i < 0 || i >= my_count(v))
        return;
    const MySound *m = &song.my[v][i];
    song.wear[v] = song.deep[v] = 0;
    memcpy(song.param[v], m->param, sizeof m->param);
    if (v == V_HAT)
        memcpy(song.hat_x, m->x, sizeof song.hat_x);
    else
        memcpy(song.fm_x[v], m->x, sizeof m->x);
    memcpy(song.mv[v], m->mv, sizeof m->mv);
    live.cur_kit = -1; /* the sound is no longer the kit's */
}
void my_clear(int v, int i)
{
    if (i < 0 || i >= my_count(v))
        return;
    memmove(&song.my[v][i], &song.my[v][i + 1], sizeof(MySound) * (size_t)(NMY - 1 - i));
    memset(&song.my[v][NMY - 1], 0, sizeof(MySound));
}

/* ---------------------------------------------------------------- params */

/* the SUB stretches to 4 s for 808-style tails, the rest stop at 2 s */
static float decay_seconds(int v, int d)
{
    return 0.008f * powf(v == V_SUB ? 500.f : 250.f, d / 100.f);
}
static float loop_ms(int x) { return 0.7f * powf(150.f / 0.7f, x / 99.f); }
static float tone_hz(int x) { return 100.f * powf(120.f, x / 100.f); }

const ParamDef *param_def(int v, int p)
{
    if (v != V_HAT && p >= NPARAM)
        return &fmx_params[p - NPARAM];
    return v == V_HAT ? &hat_params[p] : v == V_SUB ? &sub_params[p] : &fm_params[p];
}

int param_max(int v, int p)
{
    if (v == V_HAT && p == H_SAMPLE)
        return nsamples > 0 ? nsamples - 1 : 0;
    return param_def(v, p)->max;
}

/* as far as dice, random sounds and the modulators go: never to FM.BY's INPUT, which is silent with nothing plugged in */
int param_dice_max(int v, int p) { return v != V_HAT && p == NPARAM + FX_BY ? NV : param_max(v, p); }

int nparam(int v) { return v == V_HAT ? NPARAM + NHATX : NPARAM + NFMX; }

int *param_ptr(int v, int p)
{
    if (p < NPARAM)
        return &song.param[v][p];
    return v == V_HAT ? &song.hat_x[p - NPARAM] : &song.fm_x[v][p - NPARAM];
}

void param_format(int v, int p, char *b, int n)
{
    int x = *param_ptr(v, p);
    if (p >= NPARAM && v != V_HAT) {
        switch (p - NPARAM) {
        case FX_ALGO: snprintf(b, n, "%s", algo_names[x]); return;
        case FX_RATIO2: /* 2-OP has no second one */
            if (song.fm_x[v][FX_ALGO] == ALG_2OP)
                snprintf(b, n, "-");
            else
                snprintf(b, n, "%.2f", ratio2_table[x]);
            return;
        case FX_CWAVE:
        case FX_MWAVE: snprintf(b, n, "%s", wave_names[x]); return;
        case FX_MDEC: snprintf(b, n, x ? "%+d" : "0", x); return;
        case FX_MICRO: snprintf(b, n, x ? "x%d" : "OFF", micro_div[x]); return;
        case FX_BY: snprintf(b, n, "%s", x == BY_INPUT ? "INPUT" : x ? voice_names[x - 1] : "OFF"); return;
        default: snprintf(b, n, x ? "%d" : "OFF", x); return;
        }
    }
    if (p >= NPARAM) {
        if (x == 0)
            snprintf(b, n, p - NPARAM == HX_RESO ? "HP" : "OFF");
        else
            snprintf(b, n, "%d%%", x);
        return;
    }
    if (p == P_DECAY) {
        float s = decay_seconds(v, x);
        if (s < 1.f)
            snprintf(b, n, "%dms", (int)(s * 1000.f + .5f));
        else
            snprintf(b, n, "%.2fs", s);
        return;
    }
    if (p == P_STUT) {
        snprintf(b, n, "x%d", x);
        return;
    }
    if (v == V_HAT) {
        switch (p) {
        case H_SAMPLE:
            snprintf(b, n, "%s", nsamples ? samples[x < nsamples ? x : 0].name : "-");
            return;
        case H_START:
            snprintf(b, n, "%d%%", x);
            return;
        case H_LOOP: {
            float ms = loop_ms(x);
            if (x >= 100)
                snprintf(b, n, "OFF");
            else if (ms < 10.f)
                snprintf(b, n, "%.1fms", ms);
            else
                snprintf(b, n, "%dms", (int)ms);
            return;
        }
        case H_PITCH:
            snprintf(b, n, "%+d", x);
            return;
        case H_TONE: {
            float hz = tone_hz(x);
            if (hz >= 1000.f)
                snprintf(b, n, "%.1fk", hz / 1000.f);
            else
                snprintf(b, n, "%d", (int)hz);
            return;
        }
        }
    }
    else if (p == P_TUNE) {
        snprintf(b, n, "%+d", x);
        return;
    }
    else if (p == P_RATIO) {
        snprintf(b, n, "%.2f", ratio_table[x]);
        return;
    }
    snprintf(b, n, "%d", x);
}

const char *sweep_rate_name(int i) { return sweep_names[i]; }

static const char *const in_route_names[NINROUTE] = {"OFF", "ALL FM", "SUB", "KICK", "SNARE", "PERC"};
static const char *const in_target_names[NINTARGET] = {"CARRIER", "MODULATOR", "INDEX", "PITCH", "RATIO", "FEEDBACK"};
const char *in_route_name(int r) { return in_route_names[clampi(r, 0, NINROUTE - 1)]; }
const char *in_target_name(int t) { return in_target_names[clampi(t, 0, NINTARGET - 1)]; }

const char *fx_type_name(int t) { return fx_types[t].name; }
int fx_is_source(int t) { return t <= FXT_REVERSE; }
int clk_ppqn_value(int i) { return ppqn_values[i]; }

void fx_param_range(int t, int which, const char **name, int *min, int *max)
{
    const FxParam *p = &fx_types[t].p[which];
    *name = p->name;
    *min = p->min;
    *max = p->max;
}

void fx_slot_set_type(FxSlot *s, int t)
{
    s->type = t;
    s->p1 = fx_types[t].p[0].def;
    s->p2 = fx_types[t].p[1].def;
}

static float sr = 48000.f;

void fx_param_format(int t, int which, int x, char *b, int n)
{
    switch (t * 2 + which) {
    case FXT_REPEAT * 2:
    case FXT_TAPESTOP * 2:
    case FXT_REVERSE * 2: snprintf(b, n, "%s", len_names[x]); return;
    case FXT_REPEAT * 2 + 1: snprintf(b, n, "%s", roll_names[x]); return;
    case FXT_TAPESTOP * 2 + 1: snprintf(b, n, "%s", x ? "DRAG" : "STOP"); return;
    case FXT_REVERSE * 2 + 1: snprintf(b, n, "%s", rev_speed_names[x]); return;
    case FXT_CRUSH * 2: snprintf(b, n, "%.1fk", sr / x / 1000.f); return;
    case FXT_GATE * 2: snprintf(b, n, "%s", gate_names[x]); return;
    case FXT_GATE * 2 + 1: snprintf(b, n, "%d%%", x * 10); return;
    case FXT_DELAY * 2: snprintf(b, n, "%s", delay_names[x]); return;
    case FXT_DELAY * 2 + 1: snprintf(b, n, "%d%%", x * 10); return;
    case FXT_GRAIN * 2: snprintf(b, n, "%dms", grain_ms[x]); return;
    case FXT_GRAIN * 2 + 1: snprintf(b, n, "%s", grain_pitch_names[x]); return;
    default: snprintf(b, n, "%d", x); return;
    }
}

int euclid_hit(const Cell *c, int step)
{
    int n = c->steps;
    if (n < 1 || c->hits < 1)
        return 0;
    int i = ((step - c->rot) % n + n) % n;
    return (i * c->hits) % n < c->hits;
}

/* the step sequencer (TrimUI): Columbia Street's, on HI5's cells */
const char *const cond_names[NCOND] = {"ALWAYS", "1:2", "2:2", "1:3", "2:3", "3:3",
                                       "1:4", "2:4", "3:4", "4:4", "FIRST TIME", "NOT THE FIRST"};
const int lock_rolls[NROLL_LOCK] = {2, 3, 4, 6, 8};

int cell_step_bit(int v, int r, int step)
{
    const Cell *c = &song.cell[v][r];
    int n = c->steps < 1 ? 1 : c->steps;
    return ((step - c->rot) % n + n) % n;
}

int cell_hit(int v, int r, int step)
{
    if (!song.st.seq[v])
        return euclid_hit(&song.cell[v][r], step);
    return (int)(song.st.mask[v][r] >> cell_step_bit(v, r, step) & 1u);
}

static uint32_t low_bits(int n) { return n >= 32 ? 0xffffffffu : (1u << n) - 1u; }

static void step_sync(Cell *c, uint32_t mask)
{
    int n = 0;
    for (uint32_t m = mask & low_bits(c->steps); m; m &= m - 1)
        n++;
    c->hits = (uint8_t)n;
    c->on = n > 0;
}
void cell_step_sync(int v, int r) { step_sync(&song.cell[v][r], song.st.mask[v][r]); }

void cell_spread(int v, int r, int hits)
{
    Cell *c = &song.cell[v][r];
    c->hits = (uint8_t)clampi(hits, 0, c->steps);
    uint32_t m = 0;
    for (int i = 0; i < c->steps; i++)
        if (euclid_hit(c, i))
            m |= 1u << i;
    song.st.mask[v][r] = m;
    c->rot = 0;
    cell_step_sync(v, r);
}

void cell_step_turn(int v, int r, int dir)
{
    int n = song.cell[v][r].steps;
    uint32_t m = song.st.mask[v][r], t = 0;
    StepLock lk[MAX_STEPS];
    for (int i = 0; i < n; i++) {
        int j = ((i + dir) % n + n) % n;
        if (m >> i & 1u)
            t |= 1u << j;
        lk[j] = song.st.lock[v][i];
    }
    song.st.mask[v][r] = (m & ~low_bits(n)) | t;
    if (r == ROW_HIT) /* its locks go round with the steps */
        memcpy(song.st.lock[v], lk, sizeof lk[0] * (size_t)n);
}

int cell_step_set(int v, int r, int step)
{
    int i = cell_step_bit(v, r, step);
    song.st.mask[v][r] |= 1u << i;
    cell_step_sync(v, r);
    return i;
}

int cell_step_flip(int v, int r, int step)
{
    int i = cell_step_bit(v, r, step);
    song.st.mask[v][r] ^= 1u << i;
    cell_step_sync(v, r);
    int on = (int)(song.st.mask[v][r] >> i & 1u);
    if (!on && r == ROW_HIT)
        memset(&song.st.lock[v][i], 0, sizeof song.st.lock[v][i]);
    return on;
}

void lane_set_steps(int v, int on)
{
    if (!song.st.seq[v] == !on)
        return;
    if (on)
        memset(song.st.lock[v], 0, sizeof song.st.lock[v]);
    for (int r = 0; r < NROW; r++) {
        Cell *c = &song.cell[v][r];
        if (on) /* what it plays now (a cell off: none) */
            cell_spread(v, r, c->on ? c->hits : 0);
        else if (c->hits < 1) /* an empty row: a cell off, ready to be switched on */
            c->hits = 1, c->on = 0;
    }
    song.st.seq[v] = (uint8_t)(on != 0);
}

/* the lanes' rates: steps to eight 16ths. Everything falls on twelfths of a 16th (sub_at) */
const char *const lane_rate_names[NLRATE] = {"1/2", "1/4", "1/4T", "1/8", "1/8T", "1/16", "1/16T", "1/32", "1/64"};
static int rate_num(int v)
{
    static const uint8_t num[NLRATE] = {1, 2, 3, 4, 6, 8, 12, 16, 32};
    return num[clampi(song.rate[v], RATE_SLOW, RATE_FAST) - RATE_SLOW];
}
double lane_pos(int v, double steps) { return steps * rate_num(v) / 8.0; }
int lane_now(int v)
{
    return song.rate[v] && live.playing ? (int)floor(lane_pos(v, engine_position()) + 1e-6) : (int)lane_pos(v, live.step);
}
/* the lane's step that begins at t twelfths of a 16th, or -1 */
static int lane_at(int v, int t)
{
    long long n = (long long)t * rate_num(v);
    return t < 0 || n % 96 ? -1 : (int)(n / 96);
}

/* COMP: a drum listening to another's HIT row (engine.h) */
const char *const comp_names[NCOMP] = {"OFF", "AVOID", "GAPS"};
int comp_drum(int v, int with) { return (v + 1 + clampi(with, 0, NV - 2)) % NV; }

/* the drum voice v listens to has a hit where v's step `at` begins */
static int comp_clash(int v, int at)
{
    int w = comp_drum(v, song.comp_with[v]), t = lane_at(w, at * (96 / rate_num(v)));
    return t >= 0 && song.cell[w][ROW_HIT].on && !song.mute[w] && cell_hit(w, ROW_HIT, t);
}

uint32_t comp_row(int v, int pass, signed char from[MAX_STEPS])
{
    const Cell *c = &song.cell[v][ROW_HIT];
    int n = clampi(c->steps, 1, MAX_STEPS), base = pass * n;
    uint32_t left = 0, taken = 0;
    for (int i = 0; i < n; i++) {
        int hit = c->on && cell_hit(v, ROW_HIT, base + i), clash = song.comp[v] && comp_clash(v, base + i);
        from[i] = (signed char)(hit && !clash ? i : -1);
        left |= (uint32_t)(hit && clash) << i;
        taken |= (uint32_t)(hit || clash) << i;
    }
    for (int i = 0; i < n && song.comp[v] == COMP_GAPS; i++)
        for (int d = 1; d < n && left >> i & 1; d++)
            for (int k = 0; k < 2; k++) { /* the nearest free step, after it before before it */
                int to = k ? i - d : i + d;
                if (to < 0 || to >= n || taken >> to & 1)
                    continue;
                from[to] = (signed char)i, taken |= 1u << to, left &= ~(1u << i);
                break;
            }
    return left;
}

/* what lane v has on its step `at`, a TRIG_ bit a row, as COMP leaves it; *src: the step a hit there is from */
static int lane_flags(int v, int at, int *src)
{
    int flags = 0;
    *src = at;
    if (at < 0)
        return 0;
    for (int r = 0; r < NROW; r++)
        if (song.cell[v][r].on && cell_hit(v, r, at))
            flags |= 1 << r;
    if (!song.comp[v])
        return flags;
    if (comp_clash(v, at))
        return 0;
    if (song.comp[v] == COMP_GAPS && !(flags & TRIG_HIT)) {
        signed char from[MAX_STEPS];
        int n = clampi(song.cell[v][ROW_HIT].steps, 1, MAX_STEPS);
        comp_row(v, at / n, from);
        if (from[at % n] >= 0) {
            *src = at - at % n + from[at % n];
            for (int r = 0; r < NROW; r++)
                if (song.cell[v][r].on && cell_hit(v, r, *src))
                    flags |= 1 << r;
        }
    }
    return flags;
}
static int lane_hit(int v, int at)
{
    int src;
    return lane_flags(v, at, &src) & TRIG_HIT;
}

/* whether a step with condition c plays on step s: the row's pass, counted from START */
static int cond_ok(int v, int s, int c)
{
    static const uint8_t of[NCOND][2] = {[COND_1OF2] = {0, 2}, [COND_2OF2] = {1, 2}, [COND_1OF3] = {0, 3},
                                         [COND_2OF3] = {1, 3}, [COND_3OF3] = {2, 3}, [COND_1OF4] = {0, 4},
                                         [COND_2OF4] = {1, 4}, [COND_3OF4] = {2, 4}, [COND_4OF4] = {3, 4}};
    int n = song.cell[v][ROW_HIT].steps, pass = s / (n < 1 ? 1 : n);
    if (c == COND_FIRST || c == COND_NOTFIRST)
        return (pass == 0) == (c == COND_FIRST);
    return !of[c][1] || pass % of[c][1] == of[c][0];
}

/* ------------------------------------------------------------------- dsp */

#define SIN_BITS 12
#define SIN_N (1 << SIN_BITS)
#define SIN_FRAC (32 - SIN_BITS)
#define PM_SCALE 683565275.6f /* 2^32 / 2pi */

static float sintab[SIN_N + 1];

static inline float sin_u32(uint32_t ph)
{
    uint32_t i = ph >> SIN_FRAC;
    float f = (float)(ph & ((1u << SIN_FRAC) - 1)) * (1.f / (1u << SIN_FRAC));
    return sintab[i] + (sintab[i + 1] - sintab[i]) * f;
}

/* TrimUI: the operators' other waveforms (WAVE_SINE is sintab), a few harmonics each so they don't alias much, with
 * no DC and a peak of 1 */
static float wavetab[NWAVE][SIN_N + 1];
static void make_waves(void)
{
    for (int w = 0; w < NWAVE; w++) {
        float *t = wavetab[w], dc = 0.f, pk = 1e-9f;
        for (int i = 0; i < SIN_N; i++) {
            float a = TWO_PI * i / SIN_N, x = sinf(a), y = 0.f;
            switch (w) {
            case WAVE_HALF: y = x > 0.f ? x : 0.f; break;
            case WAVE_RECT: y = fabsf(x); break;
            case WAVE_PULSE: y = x > 0.f ? x * x * x * x : 0.f; break;
            case WAVE_DOUBLE: y = i < SIN_N / 2 ? sinf(2.f * a) : 0.f; break;
            case WAVE_TRI:
                for (int k = 1; k <= 9; k += 2)
                    y += (k & 2 ? -1.f : 1.f) * sinf(k * a) / (k * k);
                break;
            case WAVE_SAW:
                for (int k = 1; k <= 12; k++)
                    y += sinf(k * a) / k * (1.f - k / 13.f);
                break;
            case WAVE_SQUARE:
                for (int k = 1; k <= 13; k += 2)
                    y += sinf(k * a) / k * (1.f - k / 15.f);
                break;
            default: y = x; break;
            }
            t[i] = y;
            dc += y / SIN_N;
        }
        for (int i = 0; i < SIN_N; i++) {
            t[i] -= w == WAVE_SINE ? 0.f : dc;
            pk = fmaxf(pk, fabsf(t[i]));
        }
        for (int i = 0; i < SIN_N; i++)
            t[i] /= pk;
        t[SIN_N] = t[0];
    }
}
static inline float wave_u32(const float *t, uint32_t ph)
{
    uint32_t i = ph >> SIN_FRAC;
    float f = (float)(ph & ((1u << SIN_FRAC) - 1)) * (1.f / (1u << SIN_FRAC));
    return t[i] + (t[i + 1] - t[i]) * f;
}
/* a phase offset in turns * 2^32, wrapped */
static inline uint32_t pm_u32(float x) { return (uint32_t)(int64_t)x; }

static uint32_t rng = 0x9e3779b9u;
static inline uint32_t xr(void)
{
    rng ^= rng << 13;
    rng ^= rng >> 17;
    rng ^= rng << 5;
    return rng;
}
static inline float frand(void) { return (xr() >> 8) * (1.f / 16777216.f); }
static inline float fnoise(void) { return frand() * 2.f - 1.f; }

/* MONO + CLOCK with the clock on its own output (engine_render_mc's clock_lane): the mix stays stereo */
static volatile int clock_lane_now;
int engine_mono_clock(void) { return song.out_mode == OUT_MONO_CLOCK && !clock_lane_now; }

static inline float softclip(float x)
{
    if (x > 3.f)
        return 1.f;
    if (x < -3.f)
        return -1.f;
    float x2 = x * x;
    return x * (27.f + x2) / (27.f + 9.f * x2);
}

typedef struct {
    int active;
    float vel, gl, gr, last;
    float env, envk;
    float dc_y, dc_g;
    /* FM */
    uint32_t phc, phm, inc_c, inc_m;
    float basef, base_semi, ratio, index, ieff, sweep, fb, noise, prevm, nz;
    float drive, drive_norm;
    float penv, penvk, ienv, ienvk, nenv, nenvk;
    int ctl;
    float rinv; /* TrimUI: 1 / ratio, for the input's RATIO target */
    /* TrimUI: the extras: ext, any of them needing the second tick; ph2 the second modulator, ph3, ph4 METAL's */
    int ext, algo;
    const float *cw, *mw;
    uint32_t ph2, ph3, ph4, inc2, inc3, inc4;
    float ratio2, prevc, held;
    int micro, g_cd;            /* MICRO: samples a grain lasts on the grid (0 off); to the next one */
    float g_env, g_k, g_mul, g_wild; /* a grain's own decay, its pitch, how far off the grid (GLITCH) */
    float g_c, g_ix, g_rat;     /* the carrier as it was heard last; what the core made of this grain's index and ratios */
    int g_walk;
    int journey, jr_cd;         /* live.journey, as it was hit; samples to the next one held */
    float jr_held;
    int weave, g_n;             /* the PLAY page's timbre (from 1): how its core and its grains drive each other; the grains so far */
    float wd, g_fb, g_sw, g_gate, g_hold; /* its depth; what a grain adds to the feedback, to the resonance; its holes; its noise */
    int hand_w, hand_j;         /* the hit has PLAY's timbre, or was held deep there (let_go) */
    int link, g_tick, g_seen;   /* live.link, kept till ld has run out; grains begun; the other one's when it was last looked at */
    float ld, ld_pk;            /* how deep the link is now; the other one's level, lately */
    int whole;                  /* SUB: MICRO leaves the low end running */
    float ck, ck_env, ck_k, ck_body, ck_bodyk; /* CLICK: its level; the strike's decay and the key's */
    uint32_t ck_p1, ck_p2, ck_i1, ck_i2;       /* the key: one sine bent by another */
    int ck_back;                               /* samples to its fall back */
    int semi; /* the step's PITCH lock, kept through its ratchets */
    /* TrimUI, the modulators: semitones over the note, the hat's speed for them; INDEX as it was struck, 0..1, and what a
     * glitch made of it; the level's factor, gliding */
    float m_semi, m_rate, m_ix, m_ixg, lv, lv_step;
    float snap, snap_env, snap_k; /* SNAP: its depth, 0..1; the burst, gone in 6 ms */
    int by;                       /* FM.BY: the drum (from 1), or BY_INPUT, whose sound bends this one's carrier; how far, in turns */
    float by_amt;
    float scan;                   /* SCAN: how fast the grains go through the hit they are cut from, 0 off */
    int cap_n, sc_len, sc_age, sc_on; /* how much of it is kept; the grain's length and age; it is cut from there */
    float sc_p, sc_r;             /* where the grain reads, and its step */
    /* micro-loop sampler */
    const Sample *smp;
    float ph, rate, drift;
    int rs, rl, fade, loop_on, first;
    float h1, h2, ha1, ha2, ha3, hk, bp_mix, bp_gain;
    /* SHINE partials */
    uint32_t sh_ph[NSHINE], sh_inc[NSHINE];
    float sh_amp[NSHINE], sh_k[NSHINE], sh_lvl;
    /* ratchets */
    int rat_left, rat_cd, rat_int, rat_flags;
    float rat_vel;
} Voice;

static Voice vox[NV];
#define CAP_N 65536
static float cap_buf[NFM][CAP_N]; /* SCAN: each FM voice's hit, as it was struck */
static float gain_cur[NV];
#define WEAVE_N 4096
static float weave_buf[NV][WEAVE_N]; /* the timbres' short delays */
static float sps; /* samples per 16th step */
static double step_phase, clock_steps, sync_rate = 1.0;
static int next_step;
static float meter_acc[NV + 1];
static float tapbuf[NV + 1][TAP_N];
static volatile uint32_t tap_pos;

void engine_tap_read(int tap, float *out, int n)
{
    uint32_t p = tap_pos - (uint32_t)n;
    for (int i = 0; i < n; i++)
        out[i] = tapbuf[tap][(p + (uint32_t)i) & (TAP_N - 1)];
}

#define RB_BITS 18
#define RB_N (1 << RB_BITS)
#define RB_MASK (RB_N - 1)
static float rbL[RB_N], rbR[RB_N];
static uint32_t wpos;
/* buffer (source) effect: one at a time */
static int src_on, src_slot, src_type, src_ack_slot = -1, src_ack_type = -1;
static float src_mix, src_mix_target;
static int rep_armed, rep_len, rep_t, rep_min, rep_roll;
static uint32_t rep_start;
static double tape_rp, rev_rp;
static float tape_rate, tape_dec, tape_floor, rev_speed;
static int rev_count, rev_len;
/* insert effects: one state per slot */
static float ins_mix[NFXSLOT], crush_l[NFXSLOT], crush_r[NFXSLOT], gate_g[NFXSLOT];
static int crush_cnt[NFXSLOT];
/* delay line per slot (1.5 s at 44.1 kHz) shared by DELAY and GRAIN */
#define DL_BITS 16
#define DL_N (1 << DL_BITS)
#define DL_MASK (DL_N - 1)
#define NGRAIN 4
typedef struct {
    int on;
    double base; /* absolute buffer index the grain started reading from */
    float ph, len, rate, gl, gr;
} Grain;
static float dl[NFXSLOT][2][DL_N];
static uint32_t dl_pos[NFXSLOT];
static float dl_env[NFXSLOT], dl_lp[NFXSLOT][2];
static Grain grains[NFXSLOT][NGRAIN];
static float grain_next[NFXSLOT];
static float flt_mix, f_ic1[2], f_ic2[2], f_a1, f_a2, f_a3;
static int f_ctl;
static float hand_cn = 1.f; /* the cutoff set by the Brick Pro's left stick, smoothed */
static int f_hp;            /* the filter is the left stick's high-pass (Brick Pro) */
#define FLT_K 0.5f

static void set_pan(Voice *o, float pan)
{
    float a = (pan + 1.f) * 0.25f * 3.14159265f;
    o->gl = cosf(a) * 1.41421356f;
    o->gr = sinf(a) * 1.41421356f;
}

/* CLICK: a typewriter's key, no two quite the same; the type bar falls back, softer and lower, 24 to 36 ms after */
static void key_strike(Voice *o, float level)
{
    float f = (1700.f + 900.f * frand()) * (level < 1.f ? 0.7f : 1.f), hz = o->basef * exp2f(o->base_semi * (1.f / 12.f));
    f = hz * fmaxf(1.f, floorf(f / hz + 0.5f)); /* a harmonic of the note under it, bent at the voice's own ratio */
    o->ck_env = o->ck_body = level;
    o->ck_p1 = o->ck_p2 = 0;
    o->ck_i1 = (uint32_t)(f / sr * 4294967296.f);
    o->ck_i2 = (uint32_t)(fminf(f * (o->ratio < 1.2f ? 1.83f : o->ratio > 4.f ? 4.f : o->ratio), 0.45f * sr) / sr * 4294967296.f);
    o->ck_back = level < 1.f ? 0 : (int)((0.024f + 0.012f * frand()) * sr);
}

static void fm_start(Voice *o, int v, const int *P, const int *X, int glitch, float g, float dec)
{
    static const float jumps[] = {12, 7, -12, 19, 24, -5, 5};
    float semi = (float)(P[P_TUNE] + o->semi);
    o->ratio = ratio_table[P[P_RATIO]];
    float ix = P[P_INDEX] / 100.f;
    o->index = ix * ix * 10.f;
    o->m_ix = ix, o->m_ixg = 1.f;
    if (glitch) {
        if (frand() < 0.4f + 0.6f * g)
            semi += jumps[xr() % 7];
        if (frand() < g)
            o->ratio = ratio_table[xr() % NRATIO];
        o->m_ixg = 1.f + 2.f * g * frand();
        o->index *= o->m_ixg;
    }
    o->algo = X[FX_ALGO];
    o->ratio2 = ratio2_table[X[FX_RATIO2]];
    if (glitch && o->algo != ALG_2OP && frand() < g)
        o->ratio2 = ratio2_table[xr() % NRATIO2];
    o->cw = wavetab[X[FX_CWAVE]];
    o->mw = wavetab[X[FX_MWAVE]];
    o->ext = o->algo != ALG_2OP || X[FX_CWAVE] || X[FX_MWAVE];
    o->ph2 = o->ph3 = o->ph4 = 0;
    o->prevc = o->held = 0.f;
    o->micro = X[FX_MICRO] ? (int)fmaxf(32.f, sps / micro_div[X[FX_MICRO]]) : 0;
    o->g_cd = 0;
    o->g_env = o->g_mul = o->g_ix = o->g_rat = 1.f;
    o->g_c = 0.f, o->g_walk = 0;
    o->g_n = 0, o->g_fb = 0.f, o->g_sw = o->g_gate = 1.f, o->g_hold = 0.f;
    o->g_wild = P[P_GLITCH] / 100.f;
    o->ck = X[FX_CLICK] / 100.f;
    o->snap = X[FX_SNAP] / 100.f, o->snap_env = 1.f, o->snap_k = expf(-4.6f / (0.006f * sr));
    o->by = X[FX_AMT] ? X[FX_BY] : 0;
    o->by_amt = X[FX_AMT] * X[FX_AMT] * (0.9f / 10000.f);
    o->scan = o->micro ? X[FX_SCAN] / 100.f : 0.f;
    o->cap_n = o->sc_on = 0;
    o->whole = v == V_SUB;
    o->ck_env = o->ck_body = 0.f;
    o->ck_back = 0;
    o->basef = base_freq[v];
    o->base_semi = semi;
    if (o->ck > 0.f) {
        o->ck_k = expf(-4.6f / (0.0015f * sr));
        o->ck_bodyk = expf(-4.6f / (0.011f * sr));
        key_strike(o, 1.f);
    }
    o->sweep = P[P_SWEEP] / 100.f * 48.f;
    o->penv = 1.f;
    o->penvk = expf(-4.6f / (0.045f * sr));
    o->ienv = 1.f;
    float mdec = dec * 0.5f;
    if (X[FX_MDEC]) /* a sixteenth to sixteen times as long */
        mdec *= exp2f(X[FX_MDEC] * (4.f / 50.f));
    o->ienvk = expf(-4.6f / (fmaxf(X[FX_MDEC] < 0 ? 0.002f : 0.01f, mdec) * sr));
    o->fb = P[P_FEEDBK] / 100.f * 1.6f;
    o->noise = v == V_SUB ? 0.f : P[P_NOISE] / 100.f * 0.9f;
    o->drive = v == V_SUB ? P[P_DRIVE] / 100.f * 6.f : 0.f;
    o->drive_norm = 1.f / softclip(1.f + o->drive);
    o->nenv = 1.f;
    o->nenvk = expf(-4.6f / (dec * 0.6f * sr));
    o->phc = o->phm = 0;
    o->prevm = 0.f;
    o->ctl = 0;
}

static void hat_start(Voice *o, const int *P, const int *HX, int glitch, float g)
{
    if (nsamples < 1) {
        o->active = 0;
        return;
    }
    int si = P[H_SAMPLE] < nsamples ? P[H_SAMPLE] : 0;
    const Sample *s = &samples[si];
    float start = P[H_START] / 100.f;
    float lms = P[H_LOOP] >= 100 ? 0.f : loop_ms(P[H_LOOP]);
    float pitch = (float)(P[H_PITCH] + o->semi);
    if (glitch) {
        if (frand() < 0.5f + 0.5f * g)
            start = frand() * 0.8f;
        if (lms > 0.f) /* (LOOP at OFF: no loop here either) */
            lms *= 0.1f + 0.9f * frand();
        if (frand() < g)
            pitch += frand() < 0.5f ? 12.f : -7.f;
    }
    o->smp = s;
    o->rs = (int)(start * (s->len - 1));
    if (lms > 0.f) {
        o->rl = (int)(lms * 0.001f * sr);
        if (o->rl < 8)
            o->rl = 8;
        if (o->rl > s->len)
            o->rl = s->len;
        if (o->rs + o->rl > s->len)
            o->rs = s->len - o->rl;
        o->loop_on = 1;
    }
    else {
        o->rl = s->len - o->rs;
        o->loop_on = 0;
    }
    o->ph = 0.f;
    o->first = 1;
    o->rate = exp2f(fmaxf(-36.f, fminf(36.f, pitch)) / 12.f);
    o->drift = P[H_DRIFT] / 100.f;
    o->fade = o->rl / 4;
    if (o->fade > (int)(0.0006f * sr))
        o->fade = (int)(0.0006f * sr);
    if (o->fade < 1)
        o->fade = 1;
    /* RESO morphs the TONE high-pass into a ringing band-pass at TONE */
    float fc = fminf(tone_hz(P[H_TONE]), 0.45f * sr);
    float gg = tanf(3.14159265f * fc / sr);
    float r = HX[HX_RESO] / 100.f;
    o->hk = 1.2f - 1.15f * r;
    o->bp_mix = r;
    o->bp_gain = 0.5f * powf(o->hk, -0.6f); /* keeps the loudness roughly even as Q rises */
    o->ha1 = 1.f / (1.f + gg * (gg + o->hk));
    o->ha2 = gg * o->ha1;
    o->ha3 = gg * o->ha2;
    o->h1 = o->h2 = 0.f;

    /* SHINE: a short cluster of inharmonic sines on top of the sample */
    float sh = HX[HX_SHINE] / 100.f;
    o->sh_lvl = sh * 0.6f;
    if (sh > 0.f) {
        float base = 3200.f * exp2f(fmaxf(-36.f, fminf(36.f, pitch)) / 12.f);
        float dec = decay_seconds(V_HAT, P[P_DECAY]);
        for (int i = 0; i < NSHINE; i++) {
            float f = base * shine_ratio[i];
            if (glitch)
                f *= 1.f + fnoise() * 0.08f * g;
            f = fminf(f, 0.45f * sr);
            o->sh_inc[i] = (uint32_t)(f / sr * 4294967296.f);
            o->sh_ph[i] = (uint32_t)(frand() * 4294967296.f);
            o->sh_amp[i] = shine_amp[i];
            o->sh_k[i] = expf(-4.6f / (dec * (1.2f / (1.f + 0.5f * i)) * sr));
        }
    }
}

static float move_hit(int v, int *P, int *E);
static void move_sound(int v);
static float move_level(int v);
static float mixed(int v, const int *here, int (*kit)[NV]);

/* lk: a step lane's HIT step's locks, or NULL */
static int pf_age[NPERF + NTEX]; /* steps each has been on */

/* the PLAY page's timbres, on a hit's copy of its settings: k its rank, n the hits it has had */
/* what each sets up; the rest is weave_grain, weave_ctl and weave_fx. The note is never moved */
static void timb_sound(int v, int id, int k, int *P, int *X)
{
    /*                                GLI FER NAC TIK THR VOL SIL OXB PRI LAC STA AUR */
    static const unsigned char loop[NTIMB] = {14, 9, 5, 12, 26, 7, 3, 22, 16, 11, 4, 30}; /* on a sample: the grain is its loop */
    static const struct { signed char algo, r2, micro, cw, mw, mdec, index, fb, dec; } t[NTIMB] = {
        {ALG_GLASS, 12, 5, 0, 0, 15, 6, 0, 16}, {ALG_METAL, 12, 6, 0, 0, 10, 8, 0, 8}, {0, 0, 8, 0, WAVE_TRI, 30, 4, 0, 14},
        {ALG_PAIR, 6, 4, 0, 0, -30, 10, 0, 4}, {ALG_STACK, 2, 3, 0, WAVE_TRI, 40, 20, 10, 16}, {ALG_LOOP, 6, 3, 0, 0, 25, 16, 15, 6},
        {0, 0, 10, WAVE_TRI, 0, 30, 20, 0, 12}, {0, 0, 3, WAVE_HALF, WAVE_TRI, 40, 20, 5, 14}, {ALG_PAIR, 9, 5, 0, 0, 20, 14, 0, 12},
        {ALG_RING, 9, 4, WAVE_TRI, 0, 30, 6, 0, 12}, {ALG_SH, 12, 7, 0, 0, 10, 20, 5, 4}, {ALG_RESO, 10, 2, 0, 0, 40, 4, 0, 20}};
    if (v == V_HAT) {
        P[H_LOOP] = loop[id], P[P_DECAY] += 3 + t[id].dec * (k + 1) / 4;
        return;
    }
    /* on top of the song's sound, not in its place: what the voice has set stays, the timbre fills in what is off */
    if (X[FX_ALGO] == ALG_2OP)
        X[FX_ALGO] = t[id].algo, X[FX_RATIO2] = t[id].r2;
    X[FX_MICRO] = X[FX_MICRO] ? X[FX_MICRO] : t[id].micro + k - 1;
    X[FX_CWAVE] = X[FX_CWAVE] ? X[FX_CWAVE] : t[id].cw, X[FX_MWAVE] = X[FX_MWAVE] ? X[FX_MWAVE] : t[id].mw;
    X[FX_MDEC] += t[id].mdec;
    X[FX_CLICK] = id == 3 && X[FX_CLICK] < 40 + 20 * k ? 40 + 20 * k : X[FX_CLICK];
    P[P_INDEX] += t[id].index, P[P_FEEDBK] += t[id].fb, P[P_DECAY] += t[id].dec * (k + 1) / 4;
}

/* the PLAY page's textures, on a hit's copy of its settings */
int tex_need(int tex)
{
    static const unsigned char need[1 << NTEX] = {0, 0, 0, 1, 0, 3, 4, 9, 0, 2, 1, 6, 5, 7, 8, 10};
    return need[tex & ((1 << NTEX) - 1)];
}

static void tex_sound(int v, int tex, int *P, int *X)
{
    enum { D = 1 << TX_DUST, S = 1 << TX_SPARK, B = 1 << TX_BEND, H = 1 << TX_HOLLOW };
    static const int scale[] = {0, 7, 12, 4, 9, 14, 7, 16}; /* the struck bells' tune (SPARK + HOLLOW) */
    int age = 1 << 20, low = v <= V_KICK;
    for (int i = 0; i < NTEX; i++)
        if (tex >> i & 1 && pf_age[NPERF + i] < age)
            age = pf_age[NPERF + i]; /* the steps they have been together */
    int swing = age % 16 < 8 ? age % 16 : 15 - age % 16; /* 0 to 7 and back. BEND moves the tone by it, never the note */
    if (tex_need(tex) > live.play_level) { /* not open yet: one after another */
        for (int i = 0; i < NTEX; i++)
            if (tex >> i & 1)
                tex_sound(v, 1 << i, P, X);
        return;
    }
    if (v == V_HAT) {
        P[H_LOOP] = tex & D ? 3 + age % 16 : P[H_LOOP];
        P[H_PITCH] += (tex & S ? 7 : 0) - (tex & B ? 5 : 0) + (tex & H ? 12 : 0);
        P[H_DRIFT] += tex & B ? 20 + 5 * swing : 0;
        P[H_TONE] += tex & H ? 25 : 0;
        P[P_DECAY] += tex & (B | H) ? 25 : 0;
        return;
    }
    switch (tex) {
    case D: X[FX_MICRO] = low ? 5 : 8; break;
    case S: X[FX_CLICK] = 100, X[FX_MDEC] = -45, P[P_INDEX] += 30; break;
    case B: P[P_FEEDBK] += 20 + 8 * swing, P[P_INDEX] += 10 + 5 * swing, X[FX_MDEC] = 45 - 10 * swing, P[P_SWEEP] += 18; break;
    case H: X[FX_ALGO] = ALG_RING, X[FX_RATIO2] = 9, X[FX_CWAVE] = WAVE_TRI; break;
    case D | S: /* held noise in finer and finer grains */
        X[FX_ALGO] = ALG_SH, X[FX_RATIO2] = 12 + age % 8, X[FX_CLICK] = 100, P[P_INDEX] += 35;
        X[FX_MICRO] = 4 + (age < 16 ? age / 2 : 8), P[P_GLITCH] = 70, P[P_DECAY] += 8;
        break;
    case D | B: /* one resonance, wet and dry, in grains that gather and part */
        X[FX_ALGO] = ALG_RESO, X[FX_RATIO2] = 12, X[FX_MICRO] = 4 + swing / 2;
        X[FX_MDEC] = 40 - 10 * swing, P[P_DECAY] += 20, P[P_INDEX] = 24 + 6 * swing, P[P_FEEDBK] += 6 * swing;
        break;
    case D | H: /* glass drops, higher and further apart */
        X[FX_ALGO] = ALG_GLASS, X[FX_RATIO2] = 12, X[FX_MICRO] = 7 - (age < 16 ? age / 4 : 4), P[P_GLITCH] = 90;
        P[P_TUNE] += low ? 0 : 12, P[P_DECAY] += 18, P[P_NOISE] = 0;
        break;
    case S | B: /* the operators in a loop, opened up */
        X[FX_ALGO] = ALG_LOOP, X[FX_RATIO2] = 9, X[FX_CWAVE] = WAVE_SQUARE, X[FX_CLICK] = 60;
        P[P_FEEDBK] = 40 + (age < 24 ? age * 2 : 48), P[P_INDEX] += 25, P[P_DECAY] += 6;
        break;
    case S | H: /* struck bells that find a tune */
        X[FX_ALGO] = ALG_PAIR, X[FX_RATIO2] = 4, X[FX_CWAVE] = X[FX_MWAVE] = 0, X[FX_CLICK] = 50, X[FX_MDEC] = -10;
        P[P_TUNE] = (low ? 0 : 5) + scale[(age + v * 3) % 8] / (low ? 2 : 1), P[P_DECAY] += 24, P[P_NOISE] = 0, P[P_INDEX] = 28;
        break;
    case B | H: /* dense metal, low, opening and closing */
        X[FX_ALGO] = ALG_METAL, X[FX_RATIO2] = 14, X[FX_MDEC] = 50, P[P_DECAY] += 26;
        P[P_TUNE] -= low ? 5 : 12, P[P_INDEX] += 6 * swing, P[P_FEEDBK] += 8 * swing;
        break;
    case D | S | H: /* voices of resonance over ringing grains, in tune */
        X[FX_ALGO] = ALG_RESO, X[FX_RATIO2] = 11 + age / 2 % 6, X[FX_CWAVE] = WAVE_HALF, X[FX_MICRO] = 3, X[FX_CLICK] = 20;
        P[P_TUNE] = scale[(age / 2 + v) % 8] / (low ? 2 : 1), P[P_DECAY] += 30, P[P_NOISE] = 0, P[P_INDEX] = 34, X[FX_MDEC] = 40;
        break;
    case D | B | H: /* grains that slow, each one falling */
        X[FX_ALGO] = ALG_GLASS, X[FX_RATIO2] = 9, X[FX_MICRO] = age < 24 ? 10 - age / 3 : 2, X[FX_MDEC] = 20;
        P[P_TUNE] -= low ? 5 : 12, P[P_DECAY] += 28, P[P_INDEX] += 5 * swing, P[P_SWEEP] += 30;
        break;
    case S | B | H: /* ring modulated metal at full current */
        X[FX_ALGO] = age & 4 ? ALG_RING : ALG_METAL, X[FX_RATIO2] = 13 + age % 9, X[FX_MWAVE] = WAVE_SAW, X[FX_CLICK] = 70;
        P[P_FEEDBK] = 75, P[P_INDEX] += 30, X[FX_MDEC] = 25;
        break;
    case D | S | B: /* a sound folded into itself, four grains a turn */
        X[FX_ALGO] = ALG_STACK, X[FX_RATIO2] = 5 + age * 3 % 14, X[FX_CWAVE] = age / 4 % NWAVE, X[FX_MWAVE] = WAVE_TRI;
        X[FX_MICRO] = 3 + age % 4 * 2, X[FX_CLICK] = 40, P[P_INDEX] += 28, P[P_GLITCH] = 60;
        break;
    default: /* every hit wired up another way */
        X[FX_ALGO] = 1 + (int)(xr() % (NALGO - 1)), X[FX_RATIO2] = (int)(xr() % NRATIO2);
        X[FX_CWAVE] = (int)(xr() % NWAVE), X[FX_MWAVE] = (int)(xr() % NWAVE), X[FX_MICRO] = (int)(xr() % NMICRO);
        X[FX_CLICK] = 80, P[P_INDEX] += 30, P[P_GLITCH] = 80, P[P_DECAY] += 10;
    }
}

/* and its sound mutators, before them */
static void perf_sound(int v, int worn, int *P, int *X)
{
    if (worn && (worn & 255) != (wear_now(v) & 255)) /* (else its settings are the drum's already) */
        timb_sound(v, ((worn & 255) - 1) % NTIMB, clampi(worn >> 8, 1, 3), P, X);
    int on = live.perf;
    if (v == V_HAT) {
        if (on & 1 << PF_SWAP && nsamples > 0)
            P[H_SAMPLE] = (int)(xr() % (uint32_t)nsamples), P[H_PITCH] += (int)(xr() % 13) - 6;
        if (on & 1 << PF_KEYS)
            P[H_LOOP] = 12, P[P_DECAY] = P[P_DECAY] * 2 / 3;
        if (on & 1 << PF_MELT)
            P[H_PITCH] -= pf_age[PF_MELT] < 4 ? 4 : pf_age[PF_MELT], P[P_DECAY] += 20;
        if (on & 1 << PF_SHATTER)
            P[H_LOOP] = 4 + (int)(xr() % 20), P[H_PITCH] += 7;
        if (on & 1 << PF_FALL)
            P[H_DRIFT] += 40;
        if (on & 1 << PF_GAPS)
            P[H_TONE] = 100 - P[H_TONE], P[H_START] = 100 - P[H_START];
    }
    else {
        if (on & 1 << PF_SWAP) {
            const FmSound *f = &fm_sounds[v][xr() % NSOUND_STILL];
            for (int i = 0; i < P_STUT; i++)
                P[i] = f->p[i];
            for (int i = 0; i < NFMX; i++)
                X[i] = f->x[i];
        }
        if (on & 1 << PF_KEYS) {
            X[FX_CLICK] = 100;
            X[FX_MICRO] = X[FX_MICRO] > 4 ? X[FX_MICRO] : 4;
            if (v != V_SUB)
                P[P_DECAY] = P[P_DECAY] * 4 / 5;
        }
        if (on & 1 << PF_MELT) {
            int down = pf_age[PF_MELT] < 4 ? 4 : pf_age[PF_MELT], most = v <= V_KICK ? 12 : 24;
            P[P_TUNE] -= down < most ? down : most;
            P[P_DECAY] += 14, P[P_FEEDBK] += 30, X[FX_MDEC] = 50;
        }
        if (on & 1 << PF_SHATTER) {
            X[FX_ALGO] = ALG_GLASS, X[FX_RATIO2] = 12, X[FX_MICRO] = v == V_SUB ? 6 : 9;
            P[P_GLITCH] = 85;
            if (v != V_SUB)
                P[P_TUNE] += 12, P[P_DECAY] += 12;
        }
    }
    if (v != V_HAT) {
        if (on & 1 << PF_FALL) /* brighter each drum it falls to */
            P[P_INDEX] += 9 * v, P[P_SWEEP] += 12;
        if (on & 1 << PF_GAPS) /* inside out: what was bright is dull, what faded opens */
            P[P_INDEX] = 90 - P[P_INDEX], X[FX_MDEC] = -X[FX_MDEC];
        if (on & 1 << PF_HALF)
            X[FX_MDEC] += 35, P[P_FEEDBK] += 10;
        if (on & 1 << PF_PAIRS)
            X[FX_CLICK] += 50;
        if (on & 1 << PF_APART) /* each on its own way: another ratio in the core each bar */
            P[P_RATIO] += (pf_age[PF_APART] / 16 + v) % 4;
        if (on & 1 << PF_ANSWER)
            X[FX_CLICK] += 35, P[P_INDEX] += v > V_KICK ? 18 : 0;
        if (on & 1 << PF_RUSH) /* tighter and brighter as it hurries */
            P[P_INDEX] += 2 * (live.step & 15);
    }
    int thin = pf_age[PF_THIN] < 48 ? pf_age[PF_THIN] : 48;
    if (on & 1 << PF_THIN) /* the fewer they are, the longer they ring */
        P[P_DECAY] += thin / 2;
    if (on & 1 << PF_PAIRS)
        P[P_DECAY] = P[P_DECAY] * 3 / 4;
    if (on & 1 << PF_HALF)
        P[P_DECAY] += 18;
    if (on & 1 << PF_RUSH)
        P[P_DECAY] -= live.step & 15;
    if (on & 1 << PF_GATHER) { /* tighter as it closes */
        int tight = 16 / gather_len(pf_age[PF_GATHER] > 0 ? pf_age[PF_GATHER] - 1 : 0); /* 1, 2, 4, 8 */
        P[P_DECAY] -= 3 * tight;
        if (v != V_HAT)
            P[P_FEEDBK] += 6 * tight;
    }
    if (on >> NPERF && (!live.tex_drums || live.tex_drums >> v & 1))
        tex_sound(v, on >> NPERF, P, X);
    if (on & 1 << PF_TOLL) /* rung, and left to ring */
        P[P_DECAY] += 45, P[v == V_HAT ? H_DRIFT : P_NOISE] = 0;
    for (int i = 0; X && i < NFMX; i++)
        X[i] = clampi(X[i], fmx_params[i].min, fmx_params[i].max);
    for (int i = 0; i < NPARAM; i++)
        P[i] = clampi(P[i], param_def(v, i)->min, param_max(v, i));
}

/* ---------------------------------------------------------------- the modulators (TrimUI) */

#define MOVE_CTL 32 /* samples between looks: what moves as it sounds glides between them */
static float mv_env[NV][NMOVE], mv_out[NV][NMOVE]; /* FOLLOW's envelope; the value, with a step's edge rounded off */
static float mv_morph[NV];                         /* how far each voice is into the kit, 0..1 */
static double mv_sec;                              /* for the rates in Hz */
static int mv_ctl;

int move_targets(int v) { return TG_PARAM + nparam(v); }
const char *move_target_name(int v, int t)
{
    static const char *const names[TG_PARAM] = {"-", "LEVEL", "PAN", "SEND", "MORPH"};
    return t < TG_PARAM ? names[t] : param_def(v, t - TG_PARAM)->name;
}
static int kit_there(void) { return song.morph_to > 0 && song.morph_to <= NKIT && song.kit_used[song.morph_to - 1]; }
/* a voice's modulator as it is heard: with the voice's switch off, none */
static const Mover *mover(int v, int k)
{
    static const Mover none;
    return song.mv[v][0].off ? &none : &song.mv[v][k];
}
static int moves(int v, int t) { return mover(v, 0)->target == t || mover(v, 1)->target == t; }
int move_on(int v) { return !song.mv[v][0].off && (song.mv[v][0].target || song.mv[v][1].target || (song.morph && kit_there())); }
static int tune_of(int v) { return TG_PARAM + (v == V_HAT ? (int)H_PITCH : (int)P_TUNE); }
static int move_live(int v, int t) { return t == tune_of(v) || (v != V_HAT && t == TG_PARAM + P_INDEX); }

/* a modulator now, where the song stands */
static float move_now(int v, int k)
{
    const Mover *m = mover(v, k);
    return m->shape >= SH_FOLLOW ? mv_env[v][k] : move_shape(m, move_cycles(m, clock_steps, mv_sec));
}

static float morph_at(int v, const float *out)
{
    if (song.mv[v][0].off || !kit_there())
        return 0.f;
    float t = song.morph / 100.f;
    for (int k = 0; k < NMOVE; k++)
        if (mover(v, k)->target == TG_MORPH)
            t += out[k] * mover(v, k)->depth / 100.f;
    return fmaxf(0.f, fminf(1.f, t));
}

/* a setting of the mix, as far into the kit as the voice is */
static float mixed(int v, const int *here, int (*kit)[NV])
{
    float a = (float)here[v];
    return mv_morph[v] > 0.f && kit_there() ? a + ((float)kit[song.morph_to - 1][v] - a) * mv_morph[v] : a;
}

/* a param between the song's and the kit's: what is a choice changes half way */
static int morph_param(int v, int p, int a, int b, float t)
{
    int f = p - NPARAM;
    int choice = v == V_HAT ? p == H_SAMPLE : f == FX_ALGO || f == FX_CWAVE || f == FX_MWAVE || f == FX_BY;
    return choice ? (t < 0.5f ? a : b) : (int)lrintf((float)a + (float)(b - a) * t);
}

static float move_tune(const Mover *m, float x) /* in semitones, two octaves at 100: whole ones where it steps */
{
    float s = x * m->depth * 0.24f;
    return move_stepped(m) ? roundf(s) : s;
}

/* a hit's settings: P the NPARAM, E the extras after them. Returns the pan's move. What moves as it sounds starts where
 * it stands now, not where it was gliding to */
static float move_hit(int v, int *P, int *E)
{
    float pan = 0.f;
    int np = nparam(v);
    for (int k = 0; k < NMOVE; k++)
        if (mover(v, k)->target)
            mv_out[v][k] = move_now(v, k);
    float t = mv_morph[v] = morph_at(v, mv_out[v]);
    if (t > 0.f) {
        int kit = song.morph_to - 1;
        for (int p = 0; p < np; p++) {
            int *x = p < NPARAM ? &P[p] : &E[p - NPARAM];
            int b = p < NPARAM ? song.kit_param[kit][v][p] : v == V_HAT ? song.kit_hat_x[kit][p - NPARAM] : song.kit_fm_x[kit][v][p - NPARAM];
            *x = morph_param(v, p, *x, b, t);
        }
    }
    for (int k = 0; k < NMOVE; k++) {
        const Mover *m = mover(v, k);
        int p = m->target - TG_PARAM;
        float x = mv_out[v][k] * m->depth / 100.f;
        if (m->target == TG_PAN)
            pan += 100.f * x;
        if (p < 0 || p >= np || move_live(v, m->target))
            continue;
        int lo = param_def(v, p)->min, hi = param_dice_max(v, p), *q = p < NPARAM ? &P[p] : &E[p - NPARAM];
        if (*q > hi) /* FM.BY on the INPUT stays there */
            continue;
        if (v != V_HAT && !*q && (p == NPARAM + FX_MICRO || p == NPARAM + FX_BY))
            continue; /* OFF is off: only the MORPH's kit brings them in */
        if (v == V_HAT && p == H_LOOP && *q >= 100)
            continue; /* (the hat's grains are its loop) */
        *q = clampi(*q + (int)lrintf(x * (float)(lo < 0 ? hi : hi - lo)), lo, hi);
    }
    return pan;
}

/* what moves as the voice sounds, from mv_out */
static void move_sound(int v)
{
    Voice *o = &vox[v];
    float semi = 0.f, ix = 0.f;
    for (int k = 0; k < NMOVE; k++) {
        const Mover *m = mover(v, k);
        if (m->target == tune_of(v))
            semi += move_tune(m, mv_out[v][k]);
        else if (m->target == TG_PARAM + P_INDEX && v != V_HAT)
            ix += mv_out[v][k] * m->depth / 100.f;
    }
    o->m_semi = semi;
    o->m_rate = semi == 0.f ? 1.f : exp2f(semi * (1.f / 12.f));
    if (v != V_HAT) {
        ix = fmaxf(0.f, fminf(1.f, o->m_ix + ix));
        o->index = ix * ix * 10.f * o->m_ixg;
    }
}

/* the sum of what the voice's modulators add to a setting of the mix */
static float move_add(int v, int target)
{
    float a = 0.f;
    for (int k = 0; k < NMOVE; k++)
        if (mover(v, k)->target == target)
            a += mv_out[v][k] * mover(v, k)->depth;
    return a;
}

/* LEVEL's factor on the fader */
static float move_level(int v)
{
    float at = mixed(v, song.vol, song.kit_vol), add = move_add(v, TG_LEVEL);
    if (at <= 0.f || add == 0.f)
        return 1.f;
    float r = fmaxf(0.f, fminf(100.f, at + add)) / at;
    return r * r;
}

/* every MOVE_CTL samples: the modulators on, and what moves as it sounds */
static void move_tick(void)
{
    static uint8_t was[NV];
    mv_sec += MOVE_CTL / (double)sr;
    for (int v = 0; v < NV; v++) {
        Voice *o = &vox[v];
        int on = move_on(v);
        if (!on && !was[v])
            continue;
        for (int k = 0; k < NMOVE; k++) {
            const Mover *m = mover(v, k);
            if (!m->target) {
                live.move_out[v][k] = mv_out[v][k] = mv_env[v][k] = 0.f;
                continue;
            }
            if (m->shape >= SH_FOLLOW) {
                int u = m->shape - SH_FOLLOW;
                float x = fminf(1.f, fabsf(vox[u].last) / voice_level[u]);
                mv_env[v][k] = fmaxf(x, mv_env[v][k] * expf(-MOVE_CTL / (sr * move_release(m))));
            }
            float x = move_now(v, k);
            mv_out[v][k] += (x - mv_out[v][k]) * (move_stepped(m) || m->shape >= SH_FOLLOW ? 0.35f : 1.f);
            live.move_out[v][k] = mv_out[v][k];
        }
        mv_morph[v] = morph_at(v, mv_out[v]);
        move_sound(v);
        o->lv_step = (move_level(v) - o->lv) * (1.f / MOVE_CTL);
        if (!on && fabsf(o->lv - 1.f) < 1e-3f)
            o->lv = 1.f, o->lv_step = 0.f, was[v] = 0;
        else
            was[v] = 1;
    }
}

/* a timbre kept, as live.worn has it: heard while the grains it works with are on */
static int wear_of(int v, int w, const int *P, const int *X)
{
    return (w & 15) && (v == V_HAT ? P[H_LOOP] < 100 : X[FX_MICRO] > 0) ? (w & 15) | w >> 4 << 8 : 0;
}
int wear_now(int v) { return wear_of(v, song.wear[v], song.param[v], v == V_HAT ? NULL : song.fm_x[v]); }
void wear_off(int v) { song.wear[v] = song.deep[v] = 0; }
int grains_off(int v, int p)
{
    if (v == V_HAT ? p != H_LOOP || song.param[v][p] < 100 : p != NPARAM + FX_MICRO || song.fm_x[v][FX_MICRO])
        return 0;
    if (tail_now(v) != TAIL_CLOUD)
        return 0;
    song.deep[v] &= 15;
    return 1;
}

/* a drum held on PLAY and let go, or any there as the page is left: its last hit dies away no slower than the drum's own */
static void let_go(int v)
{
    Voice *o = &vox[v];
    if ((!o->hand_j || live.tex_drums >> v & 1) && (!o->hand_w || live.worn[v]))
        return;
    o->hand_w = o->hand_j = 0;
    o->envk = fminf(o->envk, expf(-4.6f / (decay_seconds(v, song.param[v][P_DECAY]) * sr)));
}

static void voice_trigger(int v, int flags, float vel, int from_ratchet, const StepLock *lk)
{
    Voice *o = &vox[v];
    const int *P = song.param[v], *X = v == V_HAT ? NULL : song.fm_x[v];
    int pp[NPARAM], px[NFMX];
    o->journey = live.journey[v];
    o->g_tick++;
    /* a timbre is the hand's: what the beat plays by itself is the song's own sound, as SYNTH has it */
    int worn = flags & TRIG_HAND || live.tex_drums >> v & 1 ? live.worn[v] : 0;
    const int *HX = song.hat_x;
    int moved = move_on(v), perf = live.perf >> PF_KEYS || worn, hx[NHATX];
    float mpan = 0.f;
    if (moved || perf) {
        memcpy(pp, P, sizeof pp);
        if (X)
            memcpy(px, X, sizeof px);
        if (moved)
            memcpy(hx, HX, sizeof hx), HX = hx, mpan = move_hit(v, pp, v == V_HAT ? hx : px);
        if (perf)
            perf_sound(v, worn, pp, px);
        P = pp, X = px;
    }
    o->hand_w = worn != 0, o->hand_j = o->journey != 0;
    int there = mv_morph[v] >= 0.5f && kit_there(); /* past half way to the morph's kit, that one's */
    if (!worn)
        worn = wear_of(v, there ? song.kit_wear[song.morph_to - 1][v] : song.wear[v], P, X);
    if (!o->journey && (worn || !((there ? song.kit_wear[song.morph_to - 1][v] : song.wear[v]) & 15))) /* (a timbre's depth goes with it) */
        o->journey = (there ? song.kit_deep[song.morph_to - 1][v] : song.deep[v]) & 15;
    int weave = worn & 255;
    if (weave != o->weave)
        memset(weave_buf[v], 0, sizeof weave_buf[v]), o->weave = weave;
    o->wd = 0.25f * (1 + clampi(worn >> 8, 1, 3)); /* 0.5, 0.75, 1 by its rank */
    float g = P[P_GLITCH] / 100.f;
    int glitch = g > 0.f ? flags & TRIG_GLITCH : 0; /* (GLITCH at 0: the row's hits are plain ones) */
    live.hit_grains[v] = X && v != V_HAT && X[FX_MICRO] > 0;
    if (!from_ratchet)
        o->semi = lk && lk->pitch ? lk->pitch - LOCK_PITCH0 : 0;

    o->dc_y = o->active ? o->last : 0.f;
    o->dc_g = 1.f;
    o->active = 1;
    o->vel = live.hit_vel[v] = vel;
    /* mono + clock output sums the channels, so pan is centred there */
    float pan = engine_mono_clock() ? 0.f : (moved ? mixed(v, song.pan, song.kit_pan) + mpan : song.pan[v]) / 100.f;
    if (glitch && !engine_mono_clock())
        pan += fnoise() * (0.3f + 0.6f * g);
    set_pan(o, fmaxf(-1.f, fminf(1.f, pan)));

    float dec = decay_seconds(v, P[P_DECAY]);
    if (glitch)
        dec *= 1.f - 0.6f * g * frand();
    o->env = 1.f;
    o->envk = expf(-4.6f / (dec * sr));

    if (v == V_HAT)
        hat_start(o, P, HX, glitch, g);
    else
        fm_start(o, v, P, X, glitch, g, dec);
    if (moved) {
        move_sound(v);
        float lv = move_level(v); /* at the hit's own level at once; what still rang goes on from where it was */
        if (lv > 1e-3f)
            o->dc_y *= fminf(4.f, o->lv / lv);
        o->lv = lv, o->lv_step = 0.f;
    }

    if (!from_ratchet) {
        o->rat_left = 0;
        if (flags & TRIG_STUT) {
            int r = lk && lk->roll > LOCK_OFF ? lock_rolls[lk->roll - LOCK_OFF - 1] : P[P_STUT];
            o->rat_left = r - 1;
            o->rat_int = (int)(song.rate[v] > 0 ? sps * 8.f / rate_num(v) / r : sps / r); /* (within its step) */
            o->rat_vel = vel;
            o->rat_flags = flags & TRIG_GLITCH;
        }
        else if (glitch && frand() < g * 0.5f) {
            o->rat_left = 1;
            o->rat_int = (int)(sps * 0.25f);
            o->rat_vel = vel * 0.85f;
            o->rat_flags = 0;
        }
        if (o->rat_int < 16)
            o->rat_int = 16;
        o->rat_cd = o->rat_int;
    }
    live.trig_count[v]++;
    if (flags & TRIG_HIT)
        live.row_count[v][ROW_HIT]++;
    if (flags & TRIG_STUT || from_ratchet)
        live.row_count[v][ROW_STUT]++;
    if (flags & TRIG_GLITCH)
        live.row_count[v][ROW_GLITCH]++;
}

/* The audio input, as a signal into the FM voices (Song.in_*): set for each
 * frame by engine_render_io for the voices it reaches, 0 for the others. pm is
 * the phase it adds (a fraction of a turn, as uint32 phase), ix the INDEX
 * target's factor (1 = none), pitch the PITCH target's factor on the carrier's
 * step (1 = none). All three leave the sound as it was when the input is off. */
typedef struct {
    uint32_t pm_c, pm_m;
    float ix, pitch;
    float radd, fb; /* TrimUI: RATIO, harmonics added to the modulator's ratio; FEEDBACK, added to its own */
} InMod;
static const InMod in_none = {0, 0, 1.f, 1.f, 0.f, 0.f};

/* TrimUI: the oscillators of a voice with an ALGO or a waveform of its own: its sample before the envelope. The
 * feedback is the top operator's; the input's CARRIER, MODULATOR, INDEX ... targets act as in 2-OP */
static float fm_ext(Voice *o, const InMod *im)
{
    float ix = o->ieff * im->ix, c, m, m2 = 0.f;
    uint32_t fb = pm_u32((o->fb + im->fb + o->g_fb) * o->prevm * PM_SCALE);
    uint32_t pc = o->phc + im->pm_c, pm = o->phm + im->pm_m;
    const float *cw = o->cw, *mw = o->mw;
    switch (o->algo) {
    case ALG_STACK:
        o->prevm = m2 = wave_u32(mw, o->ph2 + fb);
        m = wave_u32(mw, pm + pm_u32(ix * 0.6f * m2));
        c = wave_u32(cw, pc + pm_u32(ix * m));
        break;
    case ALG_TWIN:
        o->prevm = m = wave_u32(mw, pm + fb);
        m2 = wave_u32(mw, o->ph2);
        c = wave_u32(cw, pc + pm_u32(ix * 0.7f * (m + m2)));
        break;
    case ALG_PAIR:
        o->prevm = m = wave_u32(mw, pm + fb);
        c = 0.6f * (wave_u32(cw, pc + pm_u32(ix * m)) + wave_u32(cw, o->ph2 + im->pm_c + pm_u32(ix * m)));
        break;
    case ALG_RING:
        o->prevm = m = wave_u32(mw, pm + fb);
        c = 1.2f * wave_u32(cw, pc + pm_u32(ix * m)) * sin_u32(o->ph2 + (1u << 30)); /* (a cosine: the attack stays) */
        break;
    case ALG_LOOP:
        m2 = wave_u32(mw, o->ph2 + pm_u32((0.5f * ix + o->fb * PM_SCALE) * o->prevc));
        o->prevm = m = wave_u32(mw, pm + fb + pm_u32(0.5f * ix * m2));
        o->prevc = c = wave_u32(cw, pc + pm_u32(ix * m));
        break;
    case ALG_METAL: {
        o->prevm = m = wave_u32(mw, pm + fb);
        uint32_t p = pm_u32(ix * m) + im->pm_c;
        c = 0.4f * (wave_u32(cw, o->phc + p) + wave_u32(cw, o->ph2 + p) + wave_u32(cw, o->ph3 + p) +
                    wave_u32(cw, o->ph4 + p));
        break;
    }
    case ALG_SH:
        o->prevm = m = wave_u32(mw, pm + fb);
        if (o->ph2 < o->inc2) /* a new value each turn of the second one */
            o->held = fnoise();
        c = wave_u32(cw, pc + pm_u32(ix * 0.7f * (m + 1.5f * o->held)));
        break;
    case ALG_GLASS: { /* the envelope is squared and more for the higher partials, so they ring out first */
        o->prevm = m = wave_u32(mw, pm + fb);
        uint32_t p = pm_u32(ix * 0.6f * m) + im->pm_c;
        float e = o->weave == 1 ? fmaxf(o->g_env, 0.7f * o->env * o->env) : o->env, e2 = e * e; /* (each grain strikes the bar again) */
        c = 0.5f * wave_u32(cw, o->phc + p) + 0.42f * e * wave_u32(cw, o->ph2 + p) +
            0.3f * e2 * wave_u32(cw, o->ph3 + p) + 0.22f * e2 * e * wave_u32(cw, o->ph4 + p);
        break;
    }
    case ALG_RESO: { /* a sine at the resonance, started again each cycle and faded out by its end: no filter, and the
                      * fundamental under it stays whole */
        o->prevm = m = wave_u32(mw, pm + fb);
        float ph = pc * (1.f / 4294967296.f), top = 0.45f * 4294967296.f / ((float)o->inc_c + 1.f);
        float rr = fminf(o->ratio2 * o->g_sw * (1.f + 0.6f * ix * (1.f / PM_SCALE)), top);
        float win = 1.f - ph;
        c = 0.6f * wave_u32(cw, pc) + 0.6f * win * sin_u32(pm_u32(ph * rr * 4294967296.f) + pm_u32(ix * 0.25f * m * win * ph * 4.f));
        break;
    }
    default:
        o->prevm = m = wave_u32(mw, pm + fb);
        c = wave_u32(cw, pc + pm_u32(ix * m));
        break;
    }
    o->ph2 += o->inc2;
    o->ph3 += o->inc3;
    o->ph4 += o->inc4;
    return c;
}

/* The PLAY page's timbres: the FM core and its grains, wired to each other. Here the core makes the next grain: how long it
 * is, and what it starts from */
static void weave_grain(Voice *o)
{
    float m = o->prevm, c = o->g_c, d = o->wd, len = 1.f;
    int n = ++o->g_n;
    o->g_mul = o->g_rat = 1.f; /* the note stays, and so does the modulator's */
    switch (o->weave) {
    case 1: len = 1.4f - 0.8f * d * m; break;                /* the modulator's swing says when the bar is struck again */
    case 3: {                                                /* a grain a cycle: the note is the grains, the core a vowel in them */
        float cycle = sr / fmaxf(20.f, o->basef * exp2f(o->base_semi / 12.f));
        len = cycle * (cycle < 48.f ? 2.f : 1.f) / o->micro;
        if (!o->whole)
            o->g_mul = 1.f + d * (0.6f + 2.4f * o->env);
        break;
    }
    case 4: len = m > 0.f ? 0.5f : 1.f, o->phm += pm_u32(0.3f * d * c * PM_SCALE); break; /* a key on the modulator's
                                                              * upper half comes early, and each knocks the modulator on */
    case 6:                                                  /* each grain shorter and hotter, till the carrier arcs over */
        if (n > 9 || (n > 3 && c > 0.8f))
            o->g_n = n = 0;
        len = 1.f / (1.f + 0.35f * d * n);
        break;
    case 7: len = 0.6f + 0.8f * fabsf(c), o->g_ix = 0.2f + 2.f * d * fabsf(m); break; /* the core weighs every speck */
    case 9: o->g_rat = n % 3 == 1 ? 1.f + 0.5f * d : n % 3 ? 1.f - 0.5f * d : 1.f; break; /* three grains, three angles */
    case 11: o->g_hold = fnoise(), len = 0.4f + 1.3f * fabsf(m + o->g_hold) * 0.5f; break; /* noise and core share it out */
    }
    len *= o->g_cd;
    o->g_cd = len < 24.f ? 24 : (int)len;
    o->g_k = expf(-1.8f / o->g_cd);
}
/* and here the grain works on the core, all through its length (e 1 to 0.17 along it) */
static void weave_ctl(Voice *o)
{
    float e = o->g_env, d = o->wd;
    switch (o->weave) {
    case 1: o->ieff *= 0.5f + 0.9f * d * e; break;
    case 2: o->g_fb = 1.1f * d * e, o->ieff *= 1.2f - 0.5f * e; break;     /* a grain begins as a rasp, ends as a tone */
    case 3: o->ieff *= 0.4f + d * o->env; break;
    case 5: o->ieff *= 0.3f + 2.2f * d * (1.f - e); break;                 /* the growl opens as a grain dies */
    case 6: o->g_fb = 0.10f * d * o->g_n; break;
    case 8:                                                               /* every other grain is played backwards */
        if (o->g_n & 1)
            o->inc_c = 0u - o->inc_c;
        break;
    case 10: o->ieff *= 1.f + d * e; break;
    case 11: o->ieff *= 0.3f + 1.8f * d * fabsf(o->g_hold); break;
    case 12: o->g_sw = 1.f + d * (0.9f * (1.f - e) - 0.35f); break;        /* each grain draws the resonance open */
    }
}
/* how loud the grain is there */
static inline float weave_env(Voice *o)
{
    float e = o->g_env, d = o->wd;
    if (o->weave == 3)
        return 2.6f * e * (1.f - e) * 1.6f; /* a round one */
    if (o->weave == 8 && o->g_n & 1)
        return 1.165f - e;
    if (o->weave == 10) { /* the modulator cuts holes in it */
        o->g_gate += ((o->prevm > 0.2f - 0.6f * e ? 1.f : 1.f - d) - o->g_gate) * 0.03f;
        return e * o->g_gate;
    }
    return e;
}

/* what goes with each: one small effect, moved by the same grain */
static inline float weave_fx(Voice *o, int v, float y)
{
    static uint32_t at[NV], lfo[NV];
    static float s[NV][6];
    float *b = weave_buf[v], *z = s[v], e = o->g_env, d = o->wd, w = 0.f;
    uint32_t p = at[v]++ & (WEAVE_N - 1);
#define TAP(n) b[(p - (uint32_t)(n)) & (WEAVE_N - 1)]
    b[p] = y;
    switch (o->weave) {
    case 1: /* two short resonances, as of a thin glass */
        b[p] = y + 0.62f * TAP(97);
        w = 0.72f * y + d * (0.30f * TAP(97) - 0.24f * TAP(61));
        break;
    case 2: /* folded over, harder at the grain's start */
        w = sin_u32(pm_u32(0.25f * 4294967296.f * y * (1.f + 1.6f * d * e)));
        w = 0.85f * w;
        break;
    case 3: { /* a slow phaser */
        float g = 0.55f + 0.35f * sin_u32(lfo[v] += (uint32_t)(0.21f / sr * 4294967296.f)), x = y;
        for (int i = 0; i < 4; i++) {
            float q = x - g * z[i];
            x = z[i] + g * q, z[i] = q;
        }
        w = 0.75f * y + 0.6f * d * x;
        break;
    }
    case 4: /* the keys answered twice, close by */
        w = y + d * (0.5f * TAP(0.031f * sr) - 0.34f * TAP(0.047f * sr));
        break;
    case 5: { /* a low-pass the grains push shut and let open */
        float k = 0.03f + 0.45f * (1.f - e) * (1.f - 0.5f * d);
        z[0] += (y - z[0]) * k, z[1] += (z[0] - z[1]) * k;
        w = 0.35f * y + 0.95f * z[1];
        break;
    }
    case 6: /* a loose contact, though never at a hit's start */
        if (!(p % (uint32_t)(0.005f * sr)))
            z[0] = frand() < 0.28f * d ? 0.15f : 1.f;
        if (o->env > 0.7f)
            z[0] = 1.f;
        z[1] += (z[0] - z[1]) * 0.04f;
        w = softclip(1.5f * y) * z[1];
        break;
    case 7: /* smeared: the specks run together */
        w = 0.6f * y + d * (0.34f * TAP(149) - 0.30f * TAP(353) + 0.26f * TAP(811) - 0.22f * TAP(1427) + 0.18f * TAP(2203));
        break;
    case 8: { /* a tape that is not quite steady */
        float t = 420.f + 260.f * d * sin_u32(lfo[v] += (uint32_t)(3.7f / sr * 4294967296.f)), f = t - floorf(t);
        w = 0.7f * y + 0.55f * (TAP((int)t) * (1.f - f) + TAP((int)t + 1) * f);
        break;
    }
    case 9: { /* a comb that opens with the grain: light split in bands */
        float t = 12.f + 150.f * (1.f - e), f = t - floorf(t);
        w = 0.75f * y - 0.7f * d * (TAP((int)t) * (1.f - f) + TAP((int)t + 1) * f);
        break;
    }
    case 10: /* rung by a wave half as high again, more as the grain goes hollow */
        lfo[v] += v == V_HAT ? (uint32_t)(1900.f / sr * 4294967296.f) : o->inc_c + o->inc_c / 2;
        w = y * (1.f - 0.6f * d * (1.f - e)) + 0.9f * d * (1.f - e) * y * sin_u32(lfo[v]);
        break;
    case 11: /* a memory losing bits as the grain ends */
        if ((z[0] -= 1.f) <= 0.f) {
            float q = exp2f(5.f + 3.f * e);
            z[0] = 1.f + 9.f * d * (1.f - e), z[1] = floorf(y * q + 0.5f) / q;
        }
        w = z[1];
        break;
    default: /* a glow behind it: it goes round, darker each time */
        z[0] += (TAP(0.071f * sr) - z[0]) * 0.2f;
        b[p] = y + 0.58f * d * z[0];
        w = 0.75f * y + 0.6f * d * z[0];
        break;
    }
#undef TAP
    if (o->whole) /* SUB keeps its bottom */
        return 0.5f * (y + w);
    /* as loud as the plain drum, about */
    static const float up[2][NTIMB] = {{1.9f, 1.05f, 0.95f, 1.3f, 1.65f, 1.2f, 2.1f, 1.45f, 1.55f, 2.4f, 1.9f, 1.4f},
        {1.2f, 0.7f, 1.2f, 1.1f, 2.7f, 1.6f, 1.25f, 1.4f, 1.2f, 1.2f, 1.25f, 0.9f}};
    if (v == V_KICK) /* long grains cut most from a low note */
        w *= 1.f + 1.1f * (1.f - d);
    return softclip(w * up[v == V_HAT][(o->weave - 1) % NTIMB]);
}

/* the hat has no FM core: a pair of operators over its sample, the index from where its loop, the grain, is */
static inline float weave_hat(Voice *o, float y)
{
    static const float f[NTIMB] = {5200.f, 730.f, 410.f, 1900.f, 160.f, 990.f, 3100.f, 620.f, 2300.f, 1300.f, 3700.f, 860.f};
    int i = (o->weave - 1) % NTIMB;
    float place = o->loop_on && o->rl > 0 ? fminf(1.f, fabsf(o->ph) / o->rl) : 1.f - o->env, d = o->wd;
    o->g_env = 1.f - 0.83f * place;
    o->phc += (uint32_t)(f[i] / sr * 4294967296.f);
    o->phm += (uint32_t)(f[i] * (1.5f + 0.37f * i) / sr * 4294967296.f);
    o->prevm = sin_u32(o->phm + pm_u32(0.35f * y * PM_SCALE)); /* the sample bends the modulator back */
    float c = sin_u32(o->phc + pm_u32((0.3f + 1.6f * d * o->g_env) * o->prevm * PM_SCALE));
    return y * (1.f - 0.55f * d) + 1.1f * d * y * c * (o->weave == 8 ? 1.f - 0.8f * o->g_env : 0.4f + 0.6f * o->g_env);
}

/* SCAN: MICRO's grains cut from the voice's own FM hit, kept as it rings, in place of made anew. Slower than the hit
 * itself they stretch it, at 1 they hold its attack, at 100 they keep up. GLITCH's pitches read faster or slower, and
 * turn some round. (The PLAY page's timbres work on the core's grains: they come first) */
static inline int scanning(const Voice *o) { return o->scan > 0.f && !o->weave; }
static void scan_grain(Voice *o, int rest)
{
    float r = o->g_mul, need = r * (float)o->g_cd, far = fmaxf(0.f, (float)o->cap_n - 1.f - need);
    o->sc_p = far * (o->scan - 0.01f) * (1.f / 0.99f);
    o->sc_r = r;
    if (o->g_wild > 0.f && frand() < 0.3f * o->g_wild)
        o->sc_p += need, o->sc_r = -r;
    o->sc_len = o->g_cd, o->sc_age = 0, o->sc_on = 1;
    if (!rest && o->ck > 0.f)
        key_strike(o, 1.f);
}
/* the core's sample c kept, and the grain's */
static inline float scan_tick(Voice *o, float c)
{
    float *b = cap_buf[o - vox];
    if (o->cap_n < CAP_N)
        b[o->cap_n++] = c;
    if (!o->sc_on)
        return c;
    float p = fmaxf(0.f, fminf(o->sc_p, (float)(o->cap_n - 1)));
    int i = (int)p, j = i + 1 < o->cap_n ? i + 1 : i;
    float y = b[i] + (b[j] - b[i]) * (p - (float)i);
    int left = o->sc_len - o->sc_age; /* (its ends rounded off: it starts anywhere in the wave) */
    y *= fminf(1.f, (float)(o->sc_age < left ? o->sc_age : left) * (1.f / 12.f));
    o->sc_age++;
    o->sc_p += o->sc_r;
    return o->whole ? 0.65f * c + 0.55f * o->g_env * y : y;
}

/* MICRO: each grain is made by the FM core as it stood when the last one ended: the modulator's swing there opens or
 * closes its index, the carrier's walks the operators' ratios up and down the harmonics, and the modulators run on, so no
 * two start alike; inside a grain the index falls with it. The next grain. The operators start again, the index and the pitch sweep partly so, and it ticks if the voice
 * does. Off the grid, a grain lasts a simple ratio of its time, so the string keeps a feel of the metre */
static void grain_next_fm(Voice *o, int first)
{
    static const float times[] = {0.5f, 0.75f, 2.f / 3.f, 1.5f, 1.25f, 0.25f, 4.f / 3.f, 2.f};
    static const float pitches[] = {1.5f, 2.f, 1.25f, 0.75f, 5.f / 3.f, 9.f / 8.f, 3.f, 0.5f}; /* a major pentatonic */
    float len = (float)o->micro, w = o->g_wild;
    int rest = 0;
    o->g_tick++;
    o->g_mul = 1.f;
    if (w > 0.f && frand() < w)
        len *= times[xr() % 8];
    if (!first && w > 0.f) {
        rest = frand() < 0.35f * w;
        if (frand() < 0.4f * w)
            o->g_mul = pitches[xr() % 8];
    }
    o->g_cd = len < 24.f ? 24 : (int)len;
    o->g_env = rest ? 0.f : 1.f;
    o->g_k = first && !o->weave ? 1.f : expf(-1.8f / o->g_cd); /* the hit itself lands whole: the drum first, then its grains */
    if (first)
        return;
    if (scanning(o)) {
        scan_grain(o, rest);
        return;
    }
    static const float walk[] = {1.f, 1.5f, 2.f, 2.5f, 3.f, 4.f, 5.f};
    o->g_walk += o->g_c > 0.f ? 1 : o->g_walk ? -1 : 2;
    o->g_walk = o->g_walk > 6 ? 3 : o->g_walk;
    o->g_rat = walk[o->g_walk];
    o->g_ix = exp2f(1.7f * o->prevm);
    float open = 0.25f + 0.75f * fabsf(o->g_c);
    if (o->whole) {
        o->g_mul = 1.f;
        if (!rest)
            o->ienv = open;
    }
    else {
        /* a grain shorter than a cycle runs on from the last: from 0 each time it would be a push one way, not a sound */
        if ((float)o->g_cd * (float)o->inc_c > 4294967296.f)
            o->phc = o->ph2 = o->ph3 = o->ph4 = 0;
        o->penv = fmaxf(o->penv, 0.3f);
        o->ienv = open;
        o->ctl = 0;
    }
    if (o->weave)
        weave_grain(o);
    if (!rest && o->ck > 0.f)
        key_strike(o, 1.f);
}

static inline float fm_tick(Voice *o, const InMod *im)
{
    if (o->micro && --o->g_cd <= 0)
        grain_next_fm(o, o->env >= 1.f);
    if (--o->ctl <= 0) {
        o->ctl = 16;
        int cut = scanning(o); /* the core plays the hit whole: the grains are cut from it */
        float burst = o->snap * o->snap_env;
        if (burst > 0.02f)
            o->ctl = 4;
        float f = o->basef * exp2f((o->base_semi + o->m_semi + o->sweep * o->penv + 30.f * burst) * (1.f / 12.f));
        if (o->micro && !cut)
            f *= o->g_mul;
        float fc = fminf(f / sr, 0.49f);
        float fm = fminf(f * o->ratio / sr, 0.49f);
        o->inc_c = (uint32_t)(fc * 4294967296.f);
        o->inc_m = (uint32_t)(fm * 4294967296.f);
        o->ieff = o->index * (0.25f + 0.75f * o->ienv) * PM_SCALE;
        if (o->micro && !cut) {
            o->ieff *= o->g_ix * (0.3f + 0.7f * o->g_env);
            o->inc_m = (uint32_t)(fminf(fm * o->g_rat, 0.49f) * 4294967296.f);
            if (o->weave)
                weave_ctl(o);
        }
        if (burst > 0.f)
            o->ieff += 8.f * burst * PM_SCALE;
        o->rinv = 1.f / fmaxf(o->ratio, 0.25f);
        if (o->ext) {
            float f2 = f * o->ratio2 / sr;
            if (o->micro && !cut && o->algo != ALG_GLASS && o->algo != ALG_PAIR) /* (a bell keeps its partials) */
                f2 *= o->g_rat;
            o->inc2 = (uint32_t)(fminf(f2, 0.49f) * 4294967296.f);
            int bar = o->algo == ALG_GLASS; /* a free bar's partials: 2.76, 5.40, 8.93 when RATIO2 is 2.76 */
            o->inc3 = (uint32_t)(fminf(f2 * (bar ? 1.957f : 1.342f), 0.49f) * 4294967296.f);
            o->inc4 = (uint32_t)(fminf(f2 * (bar ? 3.236f : 1.871f), 0.49f) * 4294967296.f);
        }
    }
    o->penv *= o->penvk;
    o->ienv *= o->ienvk;
    o->env *= o->envk;
    float c;
    if (o->ext)
        c = fm_ext(o, im);
    else {
        float m = sin_u32(o->phm + (uint32_t)(int32_t)((o->fb + im->fb + o->g_fb) * o->prevm * PM_SCALE) + (uint32_t)im->pm_m);
        o->prevm = m;
        c = sin_u32(o->phc + (uint32_t)(int64_t)(o->ieff * im->ix * m) + (uint32_t)im->pm_c);
    }
    /* RATIO (TrimUI): towards the next harmonic step with the input's level */
    o->phm += im->radd == 0.f ? o->inc_m : (uint32_t)(int64_t)((float)o->inc_m * (1.f + im->radd * o->rinv));
    /* PITCH: through zero (the carrier runs backwards) once the input is deep enough */
    o->phc += im->pitch == 1.f ? o->inc_c : (uint32_t)(int64_t)((float)o->inc_c * im->pitch);
    if (o->scan > 0.f && !o->weave)
        c = scan_tick(o, c);
    float y = c * o->env;
    if (o->snap > 0.f) {
        y *= 1.f + 0.5f * o->snap * o->snap_env;
        o->snap_env *= o->snap_k;
    }
    if (o->micro) {
        o->g_c = c;
        if (!o->whole)
        {
            float g = o->g_env;
            if (o->weave) { /* a hit begins whole, then breaks up */
                float b = o->env * o->env;
                g = weave_env(o), g += (1.f - g) * 0.7f * b * b;
            }
            y *= g;
        }
    }
    if (o->drive > 0.f)
        y = softclip(y * (1.f + o->drive)) * o->drive_norm;
    if (o->noise > 0.f) {
        float w = fnoise();
        y += (w - o->nz) * 0.5f * o->nenv * o->noise * (o->micro ? o->g_env : 1.f);
        o->nz = w;
        o->nenv *= o->nenvk;
    }
    if (o->micro)
        o->g_env *= o->g_k;
    if (o->ck_body > 1e-3f || o->ck_back) {
        if (o->ck_back && --o->ck_back == 0)
            key_strike(o, 0.4f);
        o->ck_p1 += o->ck_i1;
        o->ck_p2 += o->ck_i2;
        float key = sin_u32(o->ck_p1 + pm_u32(0.7f * o->ck_body * sin_u32(o->ck_p2) + 0.35f * o->prevm));
        y += (0.55f * key * o->ck_body + 0.4f * (frand() * 2.f - 1.f) * o->ck_env) * o->ck * (0.3f + 0.7f * o->env);
        o->ck_env *= o->ck_k;
        o->ck_body *= o->ck_bodyk;
    }
    if (o->env < 5e-4f && (o->noise <= 0.f || o->nenv < 5e-4f))
        o->active = 0;
    return y;
}

static inline float hat_tick(Voice *o);
/* Two drums held on the PLAY page play into each other: the other's sound bends this one's carrier, its grain opens and
 * shuts this one's index, and where it begins a grain, so does this one. Both ways at once, deeper the longer they are held.
 * The voice's sample; mod is what the audio input has for it */
static float linked_tick(Voice *o, int v, const InMod *mod)
{
    Voice *u = &vox[o->link - 1];
    float d = o->ld, x = u->last, e = u->active ? u->g_env : 0.45f;
    o->ld_pk = fmaxf(fabsf(x), o->ld_pk * 0.999f);
    x /= o->ld_pk + 0.004f; /* a quiet drum, or a tail, pushes as hard as a loud one */
    if (v == V_HAT) { /* no core: the other rings its sample, and its grains cut it */
        float y = hat_tick(o);
        return y * (1.f - 0.6f * d) * (1.f - 0.6f * d * (1.f - e)) + 2.f * d * y * x;
    }
    InMod im = *mod;
    im.pm_c += pm_u32((v != V_SUB ? 0.40f : o->link - 1 == V_HAT ? 0.55f : 0.22f) * d * x * 4294967296.f);
    im.pm_m += pm_u32(0.12f * d * x * 4294967296.f);
    im.ix *= 1.f + d * (2.2f * e - 1.f);
    if (o->g_seen != u->g_tick) {
        o->g_seen = u->g_tick;
        if (o->micro && d > 0.2f && o->g_env < 0.6f) /* (not one only just begun: they would chase each other) */
            o->g_cd = 1;
    }
    float y = fm_tick(o, &im);
    return o->whole ? y : y * (1.f - 0.45f * d * (1.f - e));
}

/* The secret pairs. Two timbres that belong together, held on two drums, lock: a third sound, one body between the two
 * drums that neither has alone. Its note is the lower drum's as it locks, and stays; both drums bend it, their grains open
 * and shut it, and it only sounds while they both do */
const signed char bond_of[NBOND][2] = {{0, 6}, {1, 4}, {2, 11}, {3, 10}, {5, 9}, {7, 8},
                                         {0, 11}, {1, 3}, {2, 9}, {4, 5}, {6, 8}, {7, 10}};
static struct {
    int id, a, b, seen, cd, n, chop;
    float turn, lp, hz, depth, env, pa, pb, sa, sb, gate, kick, prev, form, amp[4];
    uint32_t ph[4];
} body;
#define BODY_N 2048
static float body_buf[2 * BODY_N];
static float body_tick(void)
{
    static const struct { float r[4], ia, ib, up, down, fold, level; } t[NBOND] = {
        {{2.f, 5.52f, 10.8f, 17.9f}, 0.15f, 0.10f, 3e-3f, 5e-5f, 0.f, 0.95f},   /* glass, frozen, glinting */
        {{0.5f, 1.f, 1.41f, 2.73f}, 1.2f, 0.8f, 4e-3f, 1.5e-4f, 1.4f, 0.62f},   /* iron from below, folded */
        {{1.f, 2.f, 3.01f, 4.98f}, 0.3f, 0.3f, 4e-4f, 8e-5f, 0.f, 1.1f},        /* a voice, nearly */
        {{4.2f, 6.7f, 9.4f, 13.1f}, 0.8f, 1.6f, 6e-3f, 2e-4f, 0.f, 2.4f},       /* keys of wire */
        {{0.75f, 1.5f, 3.1f, 6.3f}, 2.2f, 0.4f, 6e-3f, 2e-4f, 0.9f, 0.85f},     /* a spark with holes in it */
        {{1.f, 2.1f, 3.3f, 5.2f}, 0.9f, 0.5f, 3e-3f, 1e-4f, 0.f, 0.95f},        /* everything drawn backwards */
        {{1.f, 1.006f, 3.01f, 3.03f}, 0.2f, 0.15f, 1e-3f, 5e-5f, 0.f, 1.f},     /* a glow that beats, slowly */
        {{1.41f, 3.17f, 5.43f, 7.9f}, 0.6f, 0.4f, 6e-3f, 1.2e-4f, 0.6f, 1.1f},  /* plates, struck by every grain */
        {{1.f, 2.f, 3.f, 5.02f}, 0.4f, 0.2f, 1e-3f, 1e-4f, 0.f, 0.9f},          /* half a word, forgotten as it is said */
        {{0.5f, 0.503f, 1.f, 2.01f}, 1.8f, 0.6f, 4e-3f, 1.5e-4f, 1.8f, 0.6f},   /* a motor under load */
        {{3.3f, 5.9f, 8.7f, 12.1f}, 0.25f, 0.5f, 2e-3f, 8e-5f, 0.f, 0.8f},      /* light sifted through dust */
        {{1.f, 1.52f, 2.7f, 4.4f}, 0.7f, 0.9f, 3e-3f, 1e-4f, 0.4f, 0.95f}};     /* heard again before it ends, backwards */
    Voice *a = &vox[body.a], *b = &vox[body.b];
    int id = body.id - 1, on = live.bond == body.id;
    float xa = a->last, xb = b->last;
    body.depth += ((float)on - body.depth) * 3e-4f;
    body.pa = fmaxf(fabsf(xa), body.pa * 0.999f), body.pb = fmaxf(fabsf(xb), body.pb * 0.999f);
    body.sa = fmaxf(body.pa, body.sa * 0.99992f), body.sb = fmaxf(body.pb, body.sb * 0.99992f);
    xa /= body.pa + 0.004f, xb /= body.pb + 0.004f;
    /* kept locked, it turns over: the two change places in it, and what was shut is open */
    int tex = on ? live.perf >> NPERF : 0;
    body.turn += ((float)(on && live.bond_turn) - body.turn) * 5e-5f;
    float ia = t[id].ia + (t[id].ib - t[id].ia) * body.turn, ib = t[id].ib + (t[id].ia - t[id].ib) * body.turn;
    body.n++;
    if (tex >> TX_BEND & 1) { /* BEND: driven round, harder and softer; the note stays */
        float w = 1.8f + 1.5f * sin_u32((uint32_t)(int64_t)(body.n * (0.7f / sr) * 4294967296.f));
        ia *= w, ib *= w;
    }
    float both = 0.7f * (body.sa + body.sb); /* as loud as the two are */
    float to = fminf(1.f, 5.f * sqrtf(body.sa * body.sb)) * fminf(1.f, both * both) * fminf(1.f, 1.5f * both) * body.depth;
    body.env += (to - body.env) * (to > body.env ? t[id].up : t[id].down);
    if (!on) /* let go: gone within a second and a half, however long it would ring */
        body.env *= 0.9999f;
    if (live.bond && !on) /* another pair has locked: make way */
        body.env *= 0.998f;
    if (!on && body.env < 2e-4f) {
        memset(&body, 0, sizeof body), memset(body_buf, 0, sizeof body_buf);
        return 0.f;
    }
    if (body.seen != a->g_tick + b->g_tick)
        body.seen = a->g_tick + b->g_tick, body.kick = 1.f;
    body.kick *= id == 5 ? 0.9994f : 0.9985f;
    float open = 1.f;
    if (id == 3)
        open = 0.15f + 0.85f * body.kick;
    else if (id == 4)
        open = xa * xb > 0.f ? 1.f : 0.12f;
    else if (id == 5)
        open = 1.f - 0.9f * body.kick;
    else if (id == 6)
        open = 0.75f + 0.25f * sin_u32((uint32_t)(int64_t)(body.n * (1.3f / sr) * 4294967296.f));
    else if (id == 7)
        open = 0.25f + 0.75f * body.kick;
    else if (id == 8)
        open = b->g_env > 0.4f ? 1.f : 0.05f;
    else if (id == 9) {
        float z = fmodf(body.n * (27.f / sr), 1.f);
        open = 1.f - 0.8f * z;
    }
    open += (1.05f - 0.8f * open - (id < 3 ? 0.6f * fabsf(xb) : 0.f) - open) * body.turn;
    if (tex >> TX_DUST & 1) { /* DUST: in grains */
        if (body.n % (int)(0.011f * sr) == 0)
            body.chop = frand() < 0.5f;
        open *= body.chop ? 0.04f : 1.3f;
    }
    body.gate += (open - body.gate) * 0.02f;
    if (--body.cd <= 0) { /* how loud each partial is */
        body.cd = 32;
        body.form += (0.5f * (a->g_env + b->g_env) - body.form) * 0.02f;
        for (int i = 0; i < 4; i++) {
            float w = 1.f / (1.f + 0.6f * i), near_ = (float)i - 3.2f * body.form;
            if (id == 0)
                w *= frand() < 0.02f ? 2.2f : 0.7f;
            else if (id == 10)
                w *= frand() < 0.06f ? 2.4f : 0.5f;
            else if (id == 2 || id == 8)
                w = 0.15f + 0.9f * expf(-near_ * near_);
            body.amp[i] += (w - body.amp[i]) * ((id == 0 || id == 10) && w > body.amp[i] ? 0.5f : 0.05f);
        }
    }
    float y = 0.f, bend = ia * xa + ib * xb;
    for (int i = 0; i < 4; i++) {
        uint32_t inc = (uint32_t)(body.hz * t[id].r[i] / sr * 4294967296.f);
        body.ph[i] += id == 5 && i & 1 ? 0u - inc : inc;
        y += body.amp[i] * sin_u32(body.ph[i] + pm_u32((bend + 0.25f * body.prev) * PM_SCALE));
    }
    body.prev = y *= 0.45f;
    if (tex >> TX_HOLLOW & 1) { /* HOLLOW: its shell, rung */
        body.lp += (y - body.lp) * 0.06f;
        y = 1.8f * (y - body.lp) * sin_u32((uint32_t)(int64_t)(body.n * (body.hz * 2.76f / sr) * 4294967296.f));
    }
    if (id == 11) { /* the piece before, backwards */
        int k = body.n % BODY_N, half = body.n / BODY_N & 1;
        float e = sinf(3.14159265f * k / BODY_N), was = body_buf[(1 - half) * BODY_N + BODY_N - 1 - k];
        body_buf[half * BODY_N + k] = y;
        y = 0.45f * y + 0.9f * e * was;
    }
    if (t[id].fold > 0.f)
        y = sinf(y * (1.f + t[id].fold * body.env) * 1.6f);
    return softclip(y) * body.env * body.gate * t[id].level;
}

/* PLAY's effects (TAIL_*), each drum's own: nothing at all while it is off, and gone within a second and a half once let go */
const char *const tail_names[NTAIL] = {"OFF", "ECHO", "CLOUD", "BACK"};
int tail_need(int tail)
{
    static const unsigned char need[NTAIL] = {0, 1, 3, 6};
    return need[tail];
}
int tail_now(int v) { return song.deep[v] >> 4; }
#define TAIL_N (1 << 17)
#define NCLOUD 6
static float tail_buf[NV][TAIL_N];
static uint32_t beat_n, tail_rnd = 0x1b56c4e9u; /* (numbers of its own, so the drums' stay as they were) */
static struct {
    int id, want, seen, cd;
    uint32_t w, n, from, k; /* written up to; how many since it came on; BACK: the beat's start, and how far in */
    float wet, lp;
    struct { float at, step, z, dz; } g[NCLOUD];
} tails[NV];
static float tail_rand(void)
{
    tail_rnd ^= tail_rnd << 13, tail_rnd ^= tail_rnd >> 17, tail_rnd ^= tail_rnd << 5;
    return (tail_rnd >> 8) * (1.f / 16777216.f);
}
static inline float tail_read(int v, uint32_t back) /* nothing from before it came on */
{
    return back > tails[v].n || back >= TAIL_N ? 0.f : tail_buf[v][(tails[v].w - back) & (TAIL_N - 1)];
}
static float tail_tick(int v, float y)
{
    static const float much[NV] = {0.45f, 0.6f, 1.f, 1.f, 1.f}; /* the low end keeps its room */
    if (!tails[v].id) {
        if (!tails[v].want)
            return y;
        tails[v].id = tails[v].want, tails[v].seen = (int)beat_n - 1, tails[v].cd = 0, tails[v].n = tails[v].k = 0, tails[v].wet = tails[v].lp = 0.f;
        memset(tails[v].g, 0, sizeof tails[v].g);
    }
    int id = tails[v].id, on = tails[v].want == id;
    float *b = tail_buf[v], out = y;
    tails[v].wet += ((float)on - tails[v].wet) * ((on || tails[v].want) ? 0.002f : id == TAIL_ECHO ? 0.0001f : 0.0004f);
    if (!on && tails[v].wet < 1e-3f) {
        tails[v].id = 0;
        return y;
    }
    float wet = tails[v].wet * much[v], in = on ? y : 0.f;
    tails[v].w++, tails[v].n += tails[v].n < TAIL_N;
    if (id == TAIL_ECHO) {
        float r = tail_read(v, (uint32_t)fminf(3.f * sps, TAIL_N - 2.f));
        tails[v].lp += (r - tails[v].lp) * 0.4f;
        r = sinf(3.6f * tails[v].lp) * (0.66f / 3.6f);
        b[tails[v].w & (TAIL_N - 1)] = in + r;
        out = y + wet * r;
    }
    else if (id == TAIL_CLOUD) {
        b[tails[v].w & (TAIL_N - 1)] = in;
        if (--tails[v].cd <= 0) {
            tails[v].cd = (int)(sps * (0.12f + 0.3f * tail_rand()));
            for (int i = 0; i < NCLOUD; i++)
                if (tails[v].g[i].dz <= 0.f) {
                    static const float speed[4] = {1.f, 0.5f, 1.f, 2.f};
                    float len = sr * (0.025f + 0.065f * tail_rand());
                    tails[v].g[i].step = speed[(int)(tail_rand() * 3.999f)];
                    tails[v].g[i].at = 2.f * len + 8.f + fminf(3.5f * sps, 0.8f * TAIL_N) * tail_rand();
                    tails[v].g[i].z = 0.f, tails[v].g[i].dz = 1.f / len;
                    break;
                }
        }
        float sum = 0.f;
        for (int i = 0; i < NCLOUD; i++) {
            if (tails[v].g[i].dz <= 0.f)
                continue;
            float z = tails[v].g[i].z, e = 4.f * z * (1.f - z);
            sum += e * e * tail_read(v, (uint32_t)tails[v].g[i].at);
            tails[v].g[i].at += 1.f - tails[v].g[i].step;
            if ((tails[v].g[i].z += tails[v].g[i].dz) >= 1.f)
                tails[v].g[i].dz = 0.f;
        }
        out = y * (1.f - 0.3f * wet) + 1.1f * wet * sum;
    }
    else {
        uint32_t beat = (uint32_t)fminf(4.f * sps, TAIL_N / 2 - 2.f), ramp = (uint32_t)(0.004f * sr);
        b[tails[v].w & (TAIL_N - 1)] = in;
        if (tails[v].seen != (int)beat_n || tails[v].k >= beat + beat / 8)
            tails[v].seen = (int)beat_n, tails[v].k = 0;
        uint32_t k = tails[v].k++;
        float e = k >= beat ? 0.f : fminf(1.f, (float)(k < beat - k ? k : beat - k) / ramp);
        out = y * (1.f - 0.65f * wet) + 1.1f * wet * e * tail_read(v, 2 * k + 1);
    }
    return out;
}
/* which each drum is to have: the hands', or the one kept with its sound (past half way of MORPH, the kit's) */
static void tail_look(void)
{
    for (int v = 0; v < NV; v++) {
        int there = mv_morph[v] >= 0.5f && kit_there();
        int kept = (there ? song.kit_deep[song.morph_to - 1][v] : song.deep[v]) >> 4;
        tails[v].want = live.tail && (!live.tex_drums || live.tex_drums >> v & 1) ? live.tail : kept < NTAIL ? kept : 0;
    }
}

/* a drum on the way in: a valve driven a little off its centre, then a 12 bit memory read at 24 and at 12 kHz */
static inline float journey_tick(Voice *o, float y)
{
    if (o->journey <= 2) {
        float g = o->journey == 1 ? 2.6f : 1.8f, b = o->journey == 1 ? 0.22f : 0.12f;
        return (softclip(y * g + b) - softclip(b)) * (o->journey == 1 ? 0.62f : 0.75f);
    }
    if (--o->jr_cd <= 0) {
        o->jr_cd = (int)(sr / (o->journey == 3 ? 24000.f : 12000.f));
        o->jr_held = floorf(y * 2048.f + 0.5f) * (1.f / 2048.f);
    }
    return o->jr_held;
}

static inline float hat_tick(Voice *o)
{
    const Sample *s = o->smp;
    int i = (int)o->ph;
    float fr = o->ph - (float)i;
    int idx = o->rs + i;
    int nx = idx + 1 < s->len ? idx + 1 : idx;
    float x = s->data[idx] + (s->data[nx] - s->data[idx]) * fr;

    float w = 1.f;
    if (!o->first && o->ph < o->fade)
        w = o->ph / o->fade;
    if (o->loop_on) {
        float rem = o->rl - o->ph;
        if (rem < o->fade)
            w = fminf(w, rem / o->fade);
    }

    o->ph += o->rate * o->m_rate;
    while (o->ph >= o->rl) {
        if (!o->loop_on) {
            o->active = 0;
            o->ph = 0.f;
            break;
        }
        o->ph -= o->rl;
        o->first = 0;
        if (o->drift > 0.f) {
            o->rs += (int)(o->drift * o->rl * 0.5f) + 1;
            if (o->rs + o->rl >= s->len)
                o->rs = 0;
        }
    }

    if (o->sh_lvl > 0.f) {
        float s = 0.f;
        for (int i = 0; i < NSHINE; i++) {
            s += sin_u32(o->sh_ph[i]) * o->sh_amp[i];
            o->sh_ph[i] += o->sh_inc[i];
            o->sh_amp[i] *= o->sh_k[i];
        }
        x += s * o->sh_lvl;
    }

    float v3 = x - o->h2;
    float v1 = o->ha1 * o->h1 + o->ha2 * v3;
    float v2 = o->h2 + o->ha2 * o->h1 + o->ha3 * v3;
    o->h1 = 2.f * v1 - o->h1;
    o->h2 = 2.f * v2 - o->h2;
    float hp = x - o->hk * v1 - v2;
    float out = o->bp_mix > 0.f ? hp * (1.f - o->bp_mix) + v1 * o->bp_gain * o->bp_mix : hp;

    float y = out * w * o->env;
    o->env *= o->envk;
    if (o->env < 5e-4f)
        o->active = 0;
    return y;
}

/* ------------------------------------------------- pattern slots / chain */

static int chain_pos, chain_bar, chain_fresh;

void slot_save(int i)
{
    memcpy(song.slot_cell[i], song.cell, sizeof song.cell);
    memcpy(song.slot_mute[i], song.mute, sizeof song.mute);
    song.slot_st[i] = song.st;
    memcpy(song.slot_rate[i], song.rate, sizeof song.rate);
    memcpy(song.slot_comp[i], song.comp, sizeof song.comp);
    memcpy(song.slot_comp_with[i], song.comp_with, sizeof song.comp_with);
    song.slot_used[i] = 1;
    live.cur_slot = i;
}

void slot_load(int i)
{
    if (!song.slot_used[i])
        return;
    memcpy(song.cell, song.slot_cell[i], sizeof song.cell);
    memcpy(song.mute, song.slot_mute[i], sizeof song.mute);
    song.st = song.slot_st[i];
    memcpy(song.rate, song.slot_rate[i], sizeof song.rate);
    memcpy(song.comp, song.slot_comp[i], sizeof song.comp);
    memcpy(song.comp_with, song.slot_comp_with[i], sizeof song.comp_with);
    live.cur_slot = i;
}

void slot_clear(int i)
{
    song.slot_used[i] = 0;
    memset(song.slot_cell[i], 0, sizeof song.slot_cell[i]);
    memset(song.slot_mute[i], 0, sizeof song.slot_mute[i]);
    memset(&song.slot_st[i], 0, sizeof song.slot_st[i]);
    memset(song.slot_rate[i], 0, sizeof song.slot_rate[i]);
    memset(song.slot_comp[i], 0, sizeof song.slot_comp[i]);
    memset(song.slot_comp_with[i], 0, sizeof song.slot_comp_with[i]);
    if (live.cur_slot == i)
        live.cur_slot = -1;
}

void kit_save(int i)
{
    memcpy(song.kit_param[i], song.param, sizeof song.param);
    memcpy(song.kit_hat_x[i], song.hat_x, sizeof song.hat_x);
    memcpy(song.kit_fm_x[i], song.fm_x, sizeof song.fm_x);
    memcpy(song.kit_vol[i], song.vol, sizeof song.vol);
    memcpy(song.kit_pan[i], song.pan, sizeof song.pan);
    memcpy(song.kit_drive[i], song.drive, sizeof song.drive);
    memcpy(song.kit_send[i], song.send, sizeof song.send);
    memcpy(song.kit_mv[i], song.mv, sizeof song.mv);
    memcpy(song.kit_wear[i], song.wear, sizeof song.wear), memcpy(song.kit_deep[i], song.deep, sizeof song.deep);
    song.kit_master_drive[i] = song.master_drive;
    song.kit_used[i] = 1;
    live.cur_kit = i;
}

void sounds_copy(Song *to, const Song *from)
{
#define C(f) memcpy(&to->f, &from->f, sizeof to->f)
    C(param), C(hat_x), C(fm_x), C(vol), C(pan), C(drive), C(send), C(mv), C(wear), C(deep), C(master_drive);
#undef C
}

int kit_keep(void)
{
    static Song was; /* (under the lock) */
    int i = 0, kit = live.cur_kit;
    while (i < NKIT && song.kit_used[i])
        i++;
    if (i == NKIT)
        return -1;
    sounds_copy(&was, &song);
    for (int v = 0; v < NV; v++) {
        if (live.tex_drums && !(live.tex_drums >> v & 1))
            continue;
        int *P = song.param[v], none[NFMX] = {0}, *X = v == V_HAT ? none : song.fm_x[v], w = live.worn[v];
        if (w || live.perf >> PF_KEYS)
            perf_sound(v, w, P, X);
        if (w)
            song.wear[v] = (uint8_t)((w & 15) | clampi(w >> 8, 1, 3) << 4);
        if (live.journey[v])
            song.deep[v] = (uint8_t)((song.deep[v] & 0xf0) | live.journey[v]);
        if (live.tail)
            song.deep[v] = (uint8_t)((song.deep[v] & 15) | live.tail << 4);
    }
    memset(song.kit_name[i], 0, sizeof song.kit_name[i]);
    kit_save(i);
    int same = !memcmp(song.param, was.param, sizeof was.param) && !memcmp(song.fm_x, was.fm_x, sizeof was.fm_x)
               && !memcmp(song.wear, was.wear, sizeof was.wear) && !memcmp(song.deep, was.deep, sizeof was.deep);
    sounds_copy(&song, &was), live.cur_kit = same ? i : kit; /* (the song's own sounds: they are this kit's now) */
    return i;
}

void kit_load(int i)
{
    if (!song.kit_used[i])
        return;
    memcpy(song.param, song.kit_param[i], sizeof song.param);
    memcpy(song.hat_x, song.kit_hat_x[i], sizeof song.hat_x);
    memcpy(song.fm_x, song.kit_fm_x[i], sizeof song.fm_x);
    memcpy(song.vol, song.kit_vol[i], sizeof song.vol);
    memcpy(song.pan, song.kit_pan[i], sizeof song.pan);
    memcpy(song.drive, song.kit_drive[i], sizeof song.drive);
    memcpy(song.send, song.kit_send[i], sizeof song.send);
    memcpy(song.mv, song.kit_mv[i], sizeof song.mv);
    memcpy(song.wear, song.kit_wear[i], sizeof song.wear), memcpy(song.deep, song.kit_deep[i], sizeof song.deep);
    song.master_drive = song.kit_master_drive[i];
    live.cur_kit = i;
}

void kit_clear(int i)
{
    song.kit_used[i] = 0;
    memset(song.kit_name[i], 0, sizeof song.kit_name[i]);
    memset(song.kit_param[i], 0, sizeof song.kit_param[i]);
    memset(song.kit_fm_x[i], 0, sizeof song.kit_fm_x[i]);
    memset(song.kit_mv[i], 0, sizeof song.kit_mv[i]);
    memset(song.kit_wear[i], 0, sizeof song.kit_wear[i]), memset(song.kit_deep[i], 0, sizeof song.kit_deep[i]);
    if (live.cur_kit == i)
        live.cur_kit = -1;
}

int chain_len(void)
{
    int n = 0;
    while (n < NCHAIN && song.chain_slot[n])
        n++;
    return n;
}

static void chain_load(int pos)
{
    int s = song.chain_slot[pos];
    if (s >= 1 && s <= NSLOT)
        slot_load(s - 1);
    live.chain_pos = pos;
    live.chain_bar = chain_bar;
}

/* the kit chain: its own place and bars, the pattern chain's or not. kc_kit: the kit it put in last */
static int kc_pos, kc_bar, kc_fresh, kc_kit;

int kchain_len(void)
{
    int n = 0;
    while (n < NCHAIN && song.kchain_kit[n])
        n++;
    return n;
}

/* the kit of entry pos in; the one playing already plays on, with what a hand has changed of it since */
static void kchain_load(int pos)
{
    int k = song.kchain_kit[pos];
    if (k >= 1 && k <= NKIT && (k != kc_kit || (live.cur_kit >= 0 && live.cur_kit != k - 1)))
        kit_load(k - 1);
    kc_kit = k;
    live.kchain_pos = pos;
    live.kchain_bar = kc_bar;
}

/* each chain at entry pos: it loads now and its bar count starts at the next bar line */
static void chain_at(int pos)
{
    chain_pos = pos;
    chain_bar = 0;
    chain_fresh = 1;
    chain_load(pos);
}
static void kchain_at(int pos)
{
    kc_pos = pos;
    kc_bar = 0;
    kc_fresh = 1;
    kchain_load(pos);
}

/* song mode is both chains, each going round by itself; one with nothing in it leaves its part as it is */
void song_mode_set(int on)
{
    int n = chain_len(), k = kchain_len();
    song.song_mode = !!on;
    if (on && n)
        chain_at(chain_pos < n ? chain_pos : 0);
    if (on && k)
        kchain_at(kc_pos < k ? kc_pos : 0);
}

/* start (or restart) one chain at entry pos; the other comes on with it, or plays on */
void chain_play_from(int pos)
{
    if (!song.song_mode)
        song_mode_set(1);
    chain_at(pos);
}
void kchain_play_from(int pos)
{
    if (!song.song_mode)
        song_mode_set(1);
    kchain_at(pos);
}

/* one bar (16 steps) has elapsed while playing */
static void chain_bar_line(void)
{
    int n = chain_len();
    if (!song.song_mode || !n)
        return;
    if (chain_fresh) {
        chain_fresh = 0;
        chain_bar = 0;
    }
    else if (++chain_bar >= song.chain_bars[chain_pos] || chain_pos >= n) {
        chain_bar = 0;
        chain_pos = chain_pos + 1 < n ? chain_pos + 1 : 0;
        chain_load(chain_pos);
    }
    live.chain_bar = chain_bar;
}

static void kchain_bar_line(void)
{
    int n = kchain_len();
    if (!song.song_mode || !n)
        return;
    if (kc_fresh) {
        kc_fresh = 0;
        kc_bar = 0;
        kc_pos = kc_pos < n ? kc_pos : 0;
        kchain_load(kc_pos);
    }
    else if (++kc_bar >= song.kchain_bars[kc_pos] || kc_pos >= n) {
        kc_bar = 0;
        kc_pos = kc_pos + 1 < n ? kc_pos + 1 : 0;
        kchain_load(kc_pos);
    }
    live.kchain_bar = kc_bar;
}

/* 0-99 for the steps' CHANCE, from a generator of its own, so the sounds' stays as it was */
static int step_chance(void)
{
    static uint32_t p = 0x2545f491u;
    p ^= p << 13;
    p ^= p >> 17;
    p ^= p << 5;
    return (int)((p >> 8) % 100u);
}

/* the PLAY page's rhythm pads: which place in the song sounds in place of step s and j twelfths after it, in twelfths */
int gather_len(int k)
{
    static const int len[] = {8, 4, 2, 16};
    return len[k / 16 % 4];
}
static void perf_ages(void)
{
    for (int i = 0; i < NPERF + NTEX; i++)
        pf_age[i] = live.perf >> i & 1 ? pf_age[i] + 1 : 0;
}
const unsigned char apart_len[NV] = {16, 16, 12, 10, 7};
static int rush_at(int t) { return t * (67 + t * 125 / 192) / 192; } /* a twelfth of the bar, 0..192, to the place in it: a third as fast at first, then hurrying */
static int perf_step(int s, int j)
{
    static const int limp[] = {3, 5, 2, 7}; /* 17 steps: it never sits still against the bar */
    int at = s;
    if (pf_age[PF_LIMP]) {
        int k = pf_age[PF_LIMP] - 1, i = 0;
        at = s - k;
        for (k %= 17; k >= limp[i]; i++)
            k -= limp[i];
        at += k;
    }
    if (pf_age[PF_MIRROR]) {
        int b = at & 15;
        at += b < 8 ? 0 : 15 - 2 * b;
    }
    if (pf_age[PF_GATHER]) /* the bar's opening, over and over, shorter each time */
        at = (s & ~15) + (s & 15) % gather_len(pf_age[PF_GATHER] - 1);
    if (pf_age[PF_HALF]) { /* two bars' time for one */
        int t = (s & 31) * 12 + j;
        return t & 1 ? -1 : (s & ~31) * 12 + t / 2;
    }
    if (pf_age[PF_RUSH]) { /* the 16th it has come to since the last look (sub_at), if any */
        static const signed char before[12] = {-3, 0, 0, 0, 3, 0, 4, 0, 6, 8, 0, 0};
        int t = (s & 15) * 12 + j, was = rush_at(t ? t + (j ? before[j] - j : -3) : 0) / 12, is = rush_at(t) / 12;
        return !t || is > was ? (s & ~15) * 12 + is * 12 : -1;
    }
    return at * 12 + j;
}

/* the lane a drum plays: its own, unless TRADE or FALL is on */
static int perf_lane(int v, int s)
{
    if (pf_age[PF_TRADE])
        return (v + 1 + (s / 8) % (NV - 1)) % NV;
    for (int i = 0; pf_age[PF_FALL] && i < V_HAT; i++) { /* one rhythm for all, another each bar: HAT's is too full for it */
        int u = (s / 16 + i) % V_HAT;
        if (song.cell[u][ROW_HIT].on && song.cell[u][ROW_HIT].hits)
            return u;
    }
    return v;
}

int perf_need(int pf)
{
    static const unsigned char need[NPERF] = {[PF_THIN] = 2, [PF_FALL] = 3, [PF_PAIRS] = 4, [PF_GAPS] = 5,
                                              [PF_HALF] = 6, [PF_GATHER] = 7, [PF_TOLL] = 9, [PF_ALONE] = 11,
                                              [PF_APART] = 4, [PF_RUSH] = 8, [PF_ANSWER] = 10, [PF_SPILL] = 13};
    return need[pf];
}

int perf_rests(int pf, int s)
{
    static const unsigned char two[] = {1 << V_KICK | 1 << V_HAT, 1 << V_SUB | 1 << V_SNARE, 1 << V_KICK | 1 << V_PERC,
                                        1 << V_SNARE | 1 << V_HAT, 1 << V_SUB | 1 << V_PERC};
    int all = (1 << NV) - 1, low = 1 << V_SUB | 1 << V_KICK;
    if (pf == PF_ANSWER)
        return s & 8 ? low : all & ~low;
    return pf == PF_PAIRS ? all & ~two[s / 16 % 5] : pf == PF_ALONE && live.tex_drums ? all & ~live.tex_drums : 0;
}

/* no hit of lane u in this bar from place `from` on until t (twelfths) */
static int first_since(int u, int t, int from)
{
    for (int k = t - t % 192 + from * 12; k < t; k++) {
        int at = lane_at(u, k);
        if (lane_hit(u, at))
            return 0;
    }
    return t % 192 >= from * 12;
}

/* what strips the beat back: the drum's flags as they are left */
static int perf_strip(int v, int u, int s, int j, int t, int flags)
{
    if ((perf_rests(PF_PAIRS, s) >> v & 1 && pf_age[PF_PAIRS]) || (pf_age[PF_ALONE] && perf_rests(PF_ALONE, s) >> v & 1) ||
        (pf_age[PF_ANSWER] && perf_rests(PF_ANSWER, s) >> v & 1))
        return 0;
    if (pf_age[PF_ANSWER] && flags & TRIG_HIT && s & 16 && (s & 15) >= 12) /* every other answer stutters at its end */
        flags |= TRIG_STUT;
    if (pf_age[PF_PAIRS])
        flags &= TRIG_HIT;
    if (pf_age[PF_THIN] && flags) { /* the hits between the beats first, bar by bar, down to its bones */
        int b = s & 15, need = pf_age[PF_THIN] <= 16 ? 1 : pf_age[PF_THIN] <= 32 ? 2 : 3;
        int weight = j ? 0 : !b ? 4 : b == 8 ? 3 : !(b & 3) ? 2 : !(b & 1);
        if (weight < need && !(flags & TRIG_HIT && first_since(u, t, 0)))
            return 0;
        if (need > 1)
            flags &= TRIG_HIT;
    }
    if (pf_age[PF_TOLL]) { /* once a bar, each in its own part of it */
        static const int from[NV] = {0, 0, 4, 10, 6};
        flags = flags & TRIG_HIT && first_since(u, t, from[v]) ? TRIG_HIT : 0;
    }
    return flags;
}

/* SPILL: hits between the beat's own, from 3s and 5s across it, and stutters, more of both each step */
static int perf_spill(int v, int s, int flags)
{
    static const int most[NV] = {2, 3, 6, 7, 7}; /* eighths: the low end keeps some room */
    int full = pf_age[PF_SPILL] < 16 ? pf_age[PF_SPILL] : 16;
    int in = (s * 3 + v * 5 + s / 16) % 8 < most[v] * full / 16;
    if (flags & TRIG_HIT)
        return in ? flags | TRIG_STUT : flags;
    if (in)
        flags |= TRIG_HIT | (full > 10 && (s + v) % 3 == 0 ? TRIG_STUT : 0);
    return flags;
}

/* FILL, on any page: the song's own beat, pushed. Every step's CHANCE and COND plays (fire_step), the hits stutter, one in
 * four and then all of them in the bar's last beat, and from the bar's middle each drum answers its own rhythm three steps
 * behind, softer. SUB keeps to its hits, so the low end has room. 1: the hit is one of the answers */
static int fill_step(int v, int u, int s, int t, int *flags)
{
    int place = s & 15, own = *flags & TRIG_HIT;
    int back = lane_at(u, t - 36); /* (three 16ths) */
    if (v == V_SUB || (!own && (place < 8 || !lane_hit(u, back))))
        return 0;
    *flags |= TRIG_HIT;
    if (place >= 12 || (own && ((s + v) & 3) == 3))
        *flags |= TRIG_STUT;
    return !own;
}

/* the drums the PLAY page's ball has struck */
static int pin_half; /* this step's second 32nd has been played */
static void pin_play(void)
{
    for (int v = 0; v < NV; v++)
        if (live.pin_vel[v] > 0.f) {
            voice_trigger(v, TRIG_HIT | TRIG_HAND, live.pin_vel[v], 0, NULL);
            live.pin_vel[v] = 0.f;
        }
}

static int sub_i; /* the next of sub_at */
static const int sub_at[] = {3, 4, 6, 8, 9}; /* where the lanes' faster steps, and the triplets', fall within a 16th: twelfths */
#define NSUB 5

/* The REMIX (engine.h): each bar one of these, never the last one again */
const char *const remix_names[NREMIX] = {"CUT UP", "GHOSTS", "HALF", "ECHOES", "TRADE", "BACKWARDS"};
static const unsigned char remix_pair[NV] = {V_SUB, V_SNARE, V_KICK, V_HAT, V_PERC};
static uint32_t remix_seed = 0x6d2b79f5u; /* of its own, so the sounds' numbers stay as they were */
static void remix_new(void)
{
    remix_seed = remix_seed * 1664525u + 1013904223u;
    live.remix_style = (live.remix_style + 1 + (int)((remix_seed >> 16) % (NREMIX - 1))) % NREMIX;
}
/* 0..99, the same for a drum and a step all through a bar's remix */
static int remix_roll(int v, int s)
{
    uint32_t h = remix_seed ^ (uint32_t)(s & 15) * 0x9e3779b9u ^ (uint32_t)v * 0x85ebca6bu;
    h ^= h >> 15, h *= 0x2c1b3c6du, h ^= h >> 13;
    return (int)(h % 100u);
}
int engine_remix(int down)
{
    if (!down || !live.playing) {
        live.remix_held = 0;
        return down ? -1 : live.remix_to > 0;
    }
    if (live.remix_to > 0) {
        live.remix_to = live.remix_held = 0;
        return 0;
    }
    remix_new();
    live.remix_from = next_step;
    live.remix_to = (next_step & ~15) + ((next_step & 15) < 12 ? 16 : 32); /* (in the last beat: the next bar as well) */
    return live.remix_held = 1;
}
static void remix_bar(int s)
{
    if (live.fill)
        live.remix_to = 0; /* the one or the other */
    if (live.remix_to > 0 && s >= live.remix_to)
        live.remix_to = live.remix_held ? (s & ~15) + 16 : 0;
    if (live.remix_to > 0 && !(s & 15) && s > live.remix_from)
        remix_new();
}
/* where in the song drum v is, in place of twelfth t */
static int remix_time(int rx, int v, int t)
{
    static const unsigned char cut[6][8] = {{0, 1, 0, 1, 4, 5, 4, 3}, {0, 0, 2, 3, 4, 4, 6, 6}, {0, 1, 6, 1, 0, 5, 6, 7},
                                            {4, 1, 2, 2, 0, 5, 7, 7}, {0, 3, 2, 3, 0, 3, 6, 6}, {0, 1, 1, 0, 4, 2, 2, 7}};
    if (t < 0)
        return t;
    int in = t % 192, bar = t - in;
    if (rx == RX_CUT) /* the bar's 8ths in another order */
        return bar + cut[(remix_seed >> 20) % 6][in / 24] * 24 + in % 24;
    if (rx == RX_HALF && v != V_HAT) /* the bar's first half over all of it, the hat as it was */
        return in & 1 ? -1 : bar + in / 2;
    if (rx == RX_BACK)
        return bar + (15 - in / 12) * 12 + in % 12;
    return t;
}
/* what it adds and leaves out on step s: the drum's flags */
static int remix_step(int rx, int v, int u, int s, int t, int flags, float *vel)
{
    int p = s & 15, hit = flags & TRIG_HIT, roll = remix_roll(v, s);
    if (rx == RX_CUT && hit && roll < 25)
        flags |= TRIG_STUT;
    if (rx == RX_GHOSTS) { /* soft hits round the snare's own, and a roll into the bar line */
        if (v == V_KICK && p >= 14)
            return 0;
        if (v == V_SNARE && p >= 13)
            return *vel = 0.45f + 0.2f * (p - 13), TRIG_HIT | (p == 15 ? TRIG_STUT : 0);
        int by = v == V_SNARE && (lane_hit(u, lane_at(u, t - 12)) || lane_hit(u, lane_at(u, t + 12)));
        if (!hit && p & 1 && ((by && roll < 70) || (v == V_PERC && roll < 25)))
            return *vel = 0.3f, TRIG_HIT;
        if (v == V_SNARE && hit && roll < 35)
            flags |= TRIG_STUT;
    }
    if (rx == RX_ECHOES) { /* the snare and the perc again, three steps and six after; the hat only between the beats */
        if (v == V_HAT)
            return (p & 3) == 2 ? flags : 0;
        if ((v == V_SNARE || v == V_PERC) && !hit)
            for (int k = 1; k <= 2; k++)
                if (lane_hit(u, lane_at(u, t - 36 * k)))
                    return *vel = k == 1 ? 0.55f : 0.3f, TRIG_HIT;
    }
    return flags;
}

/* what the drums play at step s, j twelfths into it. Between the 16ths only a lane at a rate of its own has steps */
/* one drum's: its flags, how hard and the step's locks. all is perf_step's place, rx the remix or -1. print: to be kept as a
 * pattern (pattern_keep), so without what comes and goes: FILL, a call, and the steps' CHANCE, which stays with them */
static int lane_plays(int v, int s, int j, int all, int rx, int print, float *hard, const StepLock **locks)
{
    int flags, src, u = perf_lane(v, s), t = all, fill = live.fill && !print;
    const StepLock *lk = NULL;
    float vel = 1.f;
    {
        if (rx >= 0)
            t = remix_time(rx, v, t), u = rx == RX_TRADE ? remix_pair[u] : u;
        if (pf_age[PF_APART] && t >= 0)
            t = (s & ~15) * 12 + s % apart_len[v] * 12 + j;
        if (pf_age[PF_ANSWER] && s & 8 && (v == V_SNARE || v == V_PERC)) { /* what was asked, half a bar ago */
            int w = v == V_SNARE ? V_KICK : V_SUB;
            if (song.cell[w][ROW_HIT].on && song.cell[w][ROW_HIT].hits)
                u = w, t -= 96;
        }
        if (pf_age[PF_FALL] && t >= 0) /* from one drum to the next, two steps later each */
            t -= 24 * v;
        int at = lane_at(u, t);
        if (pf_age[PF_GAPS]) { /* inside out: where the drum was still, two steps after its hits */
            at = lane_hit(u, at) ? -1 : lane_at(u, t - 24);
        }
        if (j && at < 0)
            return 0;
        flags = lane_flags(u, at, &src);
        if (song.st.seq[u] && flags & TRIG_HIT) { /* TrimUI: the step's locks */
            lk = &song.st.lock[u][cell_step_bit(u, ROW_HIT, src)];
            if (!fill && ((lk->cond && !cond_ok(u, src, lk->cond)) || (!print && lk->skip && step_chance() < lk->skip))) {
                int k = s - live.call_at;
                if (print || j || !live.call_on || k < 0 || k > 15 || !(live.call_mask[k] >> v & 1))
                    return 0;
            }
            if (lk->roll)
                flags = lk->roll == LOCK_OFF ? flags & ~TRIG_STUT : flags | TRIG_STUT;
            vel = 1.f - lk->drop / 100.f;
        }
        if (pf_age[PF_SPILL] && !j) {
            int own = flags & TRIG_HIT;
            flags = perf_spill(v, s, flags);
            if (!own && flags & TRIG_HIT)
                vel = 0.5f + 0.025f * (pf_age[PF_SPILL] < 16 ? pf_age[PF_SPILL] : 16);
        }
        flags = perf_strip(v, u, s, j, t, flags);
        if (fill && !j && fill_step(v, u, s, t, &flags))
            vel = 0.55f;
        if (rx >= 0 && !j)
            flags = remix_step(rx, v, u, s, t, flags, &vel);
        if (live.call_on && !print) { /* call and answer: the beat goes on, further back */
            vel *= 0.3f;
            int k = s - live.call_at;
            if (!j && k >= 0 && k < 16 && live.call_mask[k] >> v & 1)
                flags = TRIG_HIT | (live.call_stut[k] >> v & 1 ? TRIG_STUT : 0), vel = 1.f, lk = NULL;
        }
    }
    *hard = vel, *locks = lk;
    return flags;
}

static void fire_lanes(int s, int j)
{
    int all = perf_step(s, j); /* s and j, unless a PLAY pad is on */
    int rx = live.remix_to > 0 && s >= live.remix_from && s < live.remix_to ? live.remix_style : -1;
    for (int v = 0; v < NV; v++) {
        const StepLock *lk;
        float vel;
        int flags = lane_plays(v, s, j, all, rx, 0, &vel, &lk);
        if (flags) {
            live.pin_vel[v] = 0.f; /* the roll's hit and the beat's are one */
            voice_trigger(v, flags, vel, 0, lk);
        }
    }
}

#define PRINT_T 384 /* two bars in twelfths */
int pattern_keep(const uint32_t roll[NV], int *turned)
{
    static struct { uint8_t f[NV][PRINT_T]; StepLock k[NV][PRINT_T]; } h; /* (under the lock) */
    static StepLanes st;
    const int rhythm = 1 << PF_TRADE | 1 << PF_LIMP | 1 << PF_MIRROR | 1 << PF_SPILL | (((1 << NPERF) - 1) & ~((1 << PF_THIN) - 1));
    int i = 0, slot = live.cur_slot, age[NPERF], at = live.step & 15, base = live.step & (live.perf >> PF_HALF & 1 ? ~31 : ~15);
    *turned = (live.perf & rhythm) != 0;
    for (int v = 0; v < NV; v++)
        *turned |= roll[v] != 0;
    while (i < NSLOT && song.slot_used[i])
        i++;
    if (i == NSLOT)
        return -1;
    if (!*turned) {
        slot_save(i);
        return i;
    }
    Cell cell[NV][NROW];
    int8_t rate[NV];
    uint8_t comp[NV];
    memcpy(cell, song.cell, sizeof cell), memcpy(rate, song.rate, sizeof rate), memcpy(comp, song.comp, sizeof comp), st = song.st;
    memset(&h, 0, sizeof h), memcpy(age, pf_age, sizeof age);
    for (int k = 0; k < 32; k++) { /* two bars of it, as it stands now: what goes on changing is held where it is */
        for (int p = 0; p < NPERF; p++) {
            int there = p == PF_LIMP || p == PF_GATHER ? age[p] + (k & 15) - at : age[p];
            pf_age[p] = live.perf >> p & 1 ? there < 1 ? 1 : there : 0;
        }
        for (int n = -1; n < NSUB; n++) {
            int j = n < 0 ? 0 : sub_at[n], all = perf_step(base + k, j);
            for (int v = 0; v < NV; v++) {
                const StepLock *lk;
                float vel;
                int f = lane_plays(v, base + k, j, all, -1, 1, &vel, &lk);
                if (!f)
                    continue;
                StepLock *to = &h.k[v][k * 12 + j];
                h.f[v][k * 12 + j] = (uint8_t)f;
                if (lk)
                    *to = *lk;
                to->cond = 0, to->drop = (uint8_t)clampi((int)lrintf(100.f - 100.f * vel), 0, 90);
            }
        }
    }
    memcpy(pf_age, age, sizeof age);
    for (int v = 0; v < NV; v++) {
        int mask = 0, apart = live.perf >> PF_APART & 1 && !roll[v] ? apart_len[v] : 32;
        for (int q = 0; q < 64; q++)
            if (roll[v] >> (q & 31) & 1 && !h.f[v][q * 6])
                h.f[v][q * 6] = TRIG_HIT, h.k[v][q * 6].drop = 20;
        for (int t = 0; t < PRINT_T; t++)
            if (h.f[v][t])
                mask |= t % 12 ? t % 8 ? 2 : 1 : 4;
        /* 16ths: two bars of them, or once round for a drum with a length of its own; else a bar in triplets or 32nds */
        int trip = mask == 1, fine = mask & 2 || (mask & 1 && mask & 4), n = trip ? 24 : fine ? 32 : apart, each = trip ? 8 : fine ? 6 : 12;
        for (int t = 0; fine && t < PRINT_T && !trip; t++) /* (triplets with their beats are triplets still) */
            if (h.f[v][t] && t % 8)
                break;
            else if (t == PRINT_T - 1)
                trip = 1, n = 24, each = 8;
        song.st.seq[v] = 1, song.rate[v] = (int8_t)(trip ? 1 : fine ? 2 : 0), song.comp[v] = COMP_OFF;
        memset(song.st.lock[v], 0, sizeof song.st.lock[v]), memset(song.st.mask[v], 0, sizeof song.st.mask[v]);
        for (int t = 0; t < n * each && t < PRINT_T; t++) {
            int to = (base * 12 / each + (t + each / 2 - (each == 12 ? 6 : 0)) / each) % n;
            if (!h.f[v][t])
                continue;
            for (int r = 0; r < NROW; r++)
                song.st.mask[v][r] |= (uint32_t)(h.f[v][t] >> r & 1) << to;
            song.st.lock[v][to] = h.k[v][t];
        }
        for (int r = 0; r < NROW; r++)
            song.cell[v][r].steps = (uint8_t)n, song.cell[v][r].rot = 0, song.cell[v][r].on = 1, cell_step_sync(v, r);
    }
    slot_save(i), live.cur_slot = slot;
    memcpy(song.cell, cell, sizeof cell), memcpy(song.rate, rate, sizeof rate), memcpy(song.comp, comp, sizeof comp), song.st = st;
    return i;
}

static void fire_step(void)
{
    int s = next_step++;
    beat_n += !(s & 3);
    live.step = s;
    clock_steps = s;
    if (s % 16 == 0) {
        chain_bar_line();
        kchain_bar_line();
    }
    perf_ages();
    remix_bar(s);
    fire_lanes(s, 0);
    sub_i = 0;
    pin_play();
    pin_half = 0;
    if (rep_armed) {
        rep_armed = 0;
        rep_start = wpos;
        rep_t = 0;
    }
}

static void fx_start(int slot)
{
    const FxSlot *s = &song.fx[slot];
    src_on = 1;
    src_slot = slot;
    src_type = s->type;
    switch (s->type) {
    case FXT_REPEAT:
        rep_len = (int)(sps * len_steps[s->p1]);
        rep_min = (int)(sps * 0.25f);
        if (rep_min < 64)
            rep_min = 64;
        if (rep_min > rep_len)
            rep_min = rep_len;
        rep_roll = roll_loops[s->p2];
        rep_t = 0;
        rep_start = wpos;
        rep_armed = live.playing;
        break;
    case FXT_TAPESTOP:
        tape_rp = wpos;
        tape_rate = 1.f;
        tape_floor = s->p2 ? 0.5f : 0.f;
        tape_dec = (1.f - tape_floor) / (sps * len_steps[s->p1]);
        break;
    case FXT_REVERSE:
        rev_speed = rev_speeds[s->p2];
        rev_rp = wpos;
        rev_count = 0;
        rev_len = (int)(sps * len_steps[s->p1]);
        if (rev_len * rev_speed > RB_N - 4096)
            rev_len = (int)((RB_N - 4096) / rev_speed);
        break;
    }
}

static inline float rb_read(const float *rb, double pos)
{
    uint32_t i = (uint32_t)pos;
    float fr = (float)(pos - i);
    return rb[i & RB_MASK] + (rb[(i + 1) & RB_MASK] - rb[i & RB_MASK]) * fr;
}

static inline float edge(int pos, int len)
{
    int f = len / 4 < 96 ? len / 4 : 96;
    if (f < 1)
        return 1.f;
    float a = pos < f ? (float)pos / f : 1.f;
    float b = len - pos < f ? (float)(len - pos) / f : 1.f;
    return a < b ? a : b;
}

static inline float quant(float x, float lv) { return (float)(int)(x * lv + (x >= 0.f ? .5f : -.5f)) / lv; }

/* ---------------------------------------------------------------- reverb */

/* DIGITAL: four damped combs and two allpasses per channel (the right
 * channel's lines are a little longer for width).
 * SPRING: a dub tank. The send goes through a short diffusing allpass,
 * then each side runs two feedback loops in parallel: a ~50 ms "boing"
 * loop with a cascade of first-order allpasses that smears each bounce
 * into a chirp, and a ~110 ms loop that fills in the density. Feedback
 * reaches 0.97 at full TIME, so the tail hangs for many seconds.
 * TONE sets the lowpass in every loop, from dark to bright. Both take a
 * mono sum of the sends and return stereo. */
#define NCOMB 4
#define COMB_MAX 2048
#define AP_MAX 1024
#define NSPRING 16
#define SPRING_MAX 8192
#define NSPLOOP 2
static const int comb_len44[NCOMB] = {1116, 1188, 1277, 1356};
static const int ap_len44[2] = {556, 441};
static const float spring_ms[2][NSPLOOP] = {{47.f, 109.f}, {53.f, 121.f}};
static float comb_buf[2][NCOMB][COMB_MAX], comb_lp[2][NCOMB];
static int comb_i[2][NCOMB];
static float ap_buf[2][2][AP_MAX];
static int ap_i[2][2];
static float sp_buf[2][NSPLOOP][SPRING_MAX], sp_ap[2][NSPRING][2], sp_lp[2][NSPLOOP];
static int sp_i[2][NSPLOOP];
static float sp_dif[512];
static int sp_dif_i;
static float verb_env;

static void reverb_tick(float in, float *outL, float *outR, int type, float decay, float tone)
{
    float scale = sr / 44100.f;
    /* loop lowpass: 700 Hz dark .. 9 kHz bright */
    float fc = 700.f * powf(13.f, tone);
    float lpk = 1.f - expf(-6.2831853f * fc / sr);
    if (type == VERB_SPRING) {
        /* input diffuser: 4.6 ms allpass, thickens each bounce */
        int dlen = (int)(0.0046f * sr);
        if (dlen > 511)
            dlen = 511;
        float bo = sp_dif[sp_dif_i];
        float o = -in + bo;
        sp_dif[sp_dif_i] = in + bo * 0.5f;
        sp_dif_i = sp_dif_i + 1 < dlen ? sp_dif_i + 1 : 0;
        in = o;
    }
    for (int ch = 0; ch < 2; ch++) {
        float y;
        if (type == VERB_DIGITAL) {
            float fb = 0.72f + 0.26f * decay, damp = 1.f - lpk, acc = 0.f, x = in * 0.05f;
            for (int c = 0; c < NCOMB; c++) {
                int len = (int)((comb_len44[c] + ch * 23) * scale);
                if (len > COMB_MAX)
                    len = COMB_MAX;
                float *b = comb_buf[ch][c];
                int i = comb_i[ch][c];
                float o = b[i];
                comb_lp[ch][c] = o * (1.f - damp) + comb_lp[ch][c] * damp;
                b[i] = x + comb_lp[ch][c] * fb;
                comb_i[ch][c] = i + 1 < len ? i + 1 : 0;
                acc += o;
            }
            for (int a = 0; a < 2; a++) {
                int len = (int)((ap_len44[a] + ch * 23) * scale);
                if (len > AP_MAX)
                    len = AP_MAX;
                float *b = ap_buf[ch][a];
                int i = ap_i[ch][a];
                float bo = b[i];
                float o = -acc + bo;
                b[i] = acc + bo * 0.5f;
                ap_i[ch][a] = i + 1 < len ? i + 1 : 0;
                acc = o;
            }
            y = acc;
        }
        else {
            float fb = 0.6f + 0.37f * decay;
            y = 0.f;
            for (int l = 0; l < NSPLOOP; l++) {
                int len = (int)(sr * spring_ms[ch][l] * 0.001f);
                if (len > SPRING_MAX)
                    len = SPRING_MAX;
                int i = sp_i[ch][l];
                float o = sp_buf[ch][l][i], x = o;
                if (l == 0) /* the boing loop disperses through the allpass cascade */
                    for (int k = 0; k < NSPRING; k++) {
                        float *st = sp_ap[ch][k];
                        float yk = 0.62f * x + st[0] - 0.62f * st[1];
                        st[0] = x;
                        st[1] = yk;
                        x = yk;
                    }
                sp_lp[ch][l] += (x - sp_lp[ch][l]) * lpk;
                sp_buf[ch][l][i] = softclip(in * 0.4f + sp_lp[ch][l] * fb);
                sp_i[ch][l] = i + 1 < len ? i + 1 : 0;
                y += o * 0.4f;
            }
        }
        if (ch)
            *outR = y;
        else
            *outL = y;
    }
}

static inline float dl_read(const float *b, double idx)
{
    uint32_t i = (uint32_t)(int64_t)idx;
    float fr = (float)(idx - (double)(int64_t)idx);
    return b[i & DL_MASK] + (b[(i + 1) & DL_MASK] - b[i & DL_MASK]) * fr;
}

/* DELAY: a clean tempo-synced line with a touch of darkening in the
 * feedback. GRAIN: windowed grains re-read the same line from random
 * spots in the recent past at a fixed or random pitch, panned about,
 * with a little of the cloud fed back. Input only enters while the
 * slot is held; the tail rings out afterwards. */
static void delay_tick(int sl, const FxSlot *fs, int held, float *L, float *R)
{
    float *bl = dl[sl][0], *br = dl[sl][1];
    uint32_t w = dl_pos[sl];
    float inl = held ? *L : 0.f, inr = held ? *R : 0.f, wl = 0.f, wr = 0.f;
    if (fs->type == FXT_DELAY) {
        double d = fmin((double)sps * delay_steps[fs->p1], DL_N - 3.0);
        wl = dl_read(bl, (double)w - d);
        wr = dl_read(br, (double)w - d);
        float fb = fs->p2 * 0.1f;
        dl_lp[sl][0] += (wl - dl_lp[sl][0]) * 0.55f;
        dl_lp[sl][1] += (wr - dl_lp[sl][1]) * 0.55f;
        bl[w & DL_MASK] = softclip(inl + dl_lp[sl][0] * fb);
        br[w & DL_MASK] = softclip(inr + dl_lp[sl][1] * fb);
    }
    else {
        float len = grain_ms[fs->p1] * 0.001f * sr;
        if ((held || dl_env[sl] > 1e-3f) && (grain_next[sl] -= 1.f) <= 0.f) {
            grain_next[sl] = len / NGRAIN;
            for (int g = 0; g < NGRAIN; g++) {
                Grain *q = &grains[sl][g];
                if (q->on)
                    continue;
                int semi = fs->p2 < 7 ? grain_semis[fs->p2] : grain_semis[xr() % 7];
                q->rate = exp2f(semi / 12.f);
                q->len = len;
                q->ph = 0.f;
                /* read behind the write head by at least the grain's own
                 * span, then somewhere in the last few grain lengths */
                float offset = len * q->rate + len * (0.5f + 3.f * frand()) + 2.f;
                if (offset > DL_N - 4.f)
                    offset = DL_N - 4.f;
                q->base = (double)w - offset;
                float a = (frand() * 0.8f + 0.1f) * 1.5707963f;
                q->gl = cosf(a) * 1.2f;
                q->gr = sinf(a) * 1.2f;
                q->on = 1;
                break;
            }
        }
        for (int g = 0; g < NGRAIN; g++) {
            Grain *q = &grains[sl][g];
            if (!q->on)
                continue;
            float t = q->ph / q->len, win = 4.f * t * (1.f - t);
            double idx = q->base + (double)(q->ph * q->rate);
            float sl_ = dl_read(bl, idx), sr_ = dl_read(br, idx);
            wl += sl_ * win * q->gl;
            wr += sr_ * win * q->gr;
            if ((q->ph += 1.f) >= q->len)
                q->on = 0;
        }
        float fb = 0.35f * 0.5f * (wl + wr);
        bl[w & DL_MASK] = softclip(inl + fb);
        br[w & DL_MASK] = softclip(inr + fb);
    }
    dl_pos[sl] = w + 1;
    float m = fs->mix * 0.01f;
    *L += wl * m;
    *R += wr * m;
    float a = fmaxf(fabsf(wl), fabsf(wr));
    dl_env[sl] = fmaxf(a, dl_env[sl] * 0.9995f);
}

void engine_set_playing(int on)
{
    if (on && !live.playing) {
        step_phase = 0.0;
        next_step = 0; /* start from the top of the bar */
        if (song.song_mode)
            chain_fresh = 1;
        kc_fresh = 1;
    }
    live.playing = on;
    if (!on)
        live.remix_to = live.remix_held = 0;
    if (!on && rep_armed) {
        rep_armed = 0;
        rep_start = wpos;
        rep_t = 0;
    }
}

void engine_audition(int v) { voice_trigger(v, TRIG_HIT | TRIG_HAND, 1.f, 0, NULL); }
void engine_trigger(int v, float vel)
{
    if (v >= 0 && v < NV && vel > 0.f)
        voice_trigger(v, TRIG_HIT | TRIG_HAND, vel > 1.f ? 1.f : vel, 0, NULL);
}

/* ---- MIDI's hits, each on its own frame: queued by the MIDI reader with the time they came in (one writer),
 * played by the audio thread on the frame that time falls on in the block's stretch of time (engine_hit_time),
 * so each sounds the same time after it was played, whatever the block; at the block's start if its time isn't
 * known */
#define HITQ 64
static struct {
    uint64_t t;
    float vel;
    uint8_t v, by_hand;
} hitq[HITQ];
static atomic_uint hitq_w, hitq_r;
static uint64_t hit_t0; /* the next block's stretch (0 ns a frame: not known), for that block only */
static double hit_npf;

int engine_hit_at(int v, float vel, int by_hand, uint64_t t_ns)
{
    unsigned w = atomic_load_explicit(&hitq_w, memory_order_relaxed);
    if (v < 0 || v >= NV || vel <= 0.f || w - atomic_load_explicit(&hitq_r, memory_order_acquire) >= HITQ)
        return 0;
    hitq[w % HITQ].t = t_ns, hitq[w % HITQ].vel = vel;
    hitq[w % HITQ].v = (uint8_t)v, hitq[w % HITQ].by_hand = by_hand != 0;
    atomic_store_explicit(&hitq_w, w + 1, memory_order_release);
    return 1;
}

void engine_hit_time(uint64_t t0_ns, double ns_per_frame) { hit_t0 = t0_ns, hit_npf = ns_per_frame; }

/* the hits due by frame n of the block; returns the next one's frame (frames: none in this block) */
static int hits_play(int n, int frames)
{
    for (;;) {
        unsigned r = atomic_load_explicit(&hitq_r, memory_order_relaxed);
        if (r == atomic_load_explicit(&hitq_w, memory_order_acquire))
            return frames;
        uint64_t t = hitq[r % HITQ].t;
        double f = hit_npf <= 0.0 || t <= hit_t0 ? 0.0 : (double)(t - hit_t0) / hit_npf;
        if (f > frames + 2.0 * sr) /* (a time that can't be right: at once) */
            f = 0.0;
        if (f >= frames)
            return frames;
        if ((int)f > n)
            return (int)f;
        int v = hitq[r % HITQ].v;
        if (hit_npf > 0.0 && t && t + 1000000000ull < hit_t0) { /* it waited out a silence (no output open): too late to play */
            atomic_store_explicit(&hitq_r, r + 1, memory_order_release);
            continue;
        }
        if (hitq[r % HITQ].by_hand) { /* played on the PLAY page: held from now, as the screen says it a moment later */
            live.tex_drums |= 1 << v;
            if (!live.pad)
                live.perf &= ~((1 << NPERF) - 1);
        }
        engine_trigger(v, hitq[r % HITQ].vel);
        atomic_store_explicit(&hitq_r, r + 1, memory_order_release);
    }
}

double engine_position(void)
{
    if (!live.playing)
        return (double)next_step;
    double frac = 1.0 - step_phase / sps;
    return (double)live.step + (frac < 0.0 ? 0.0 : frac > 1.0 ? 1.0 : frac);
}

void engine_set_position(double steps)
{
    double was = engine_position();
    if (steps < 0.0)
        steps = 0.0;
    int s = (int)steps;
    double frac = steps - s;
    live.step = s;
    clock_steps = steps;
    next_step = s + 1;
    if (s < live.remix_from - 1)
        live.remix_to = 0; /* back to before it: it doesn't wait there */
    step_phase = sps * (1.0 - frac);
    if (step_phase < 1.0)
        step_phase = 1.0;
    for (sub_i = 0; sub_i < NSUB && sub_at[sub_i] / 12.0 < frac;)
        sub_i++;
    aclock_shift(engine_position() - was);
}

double engine_steps_per_frame(void) { return live.playing && sps > 0.f ? sync_rate / sps : 0.0; }

void engine_set_rate(double r) { sync_rate = r < 0.9 ? 0.9 : r > 1.1 ? 1.1 : r; }

/* tiny numbers in the reverb's decaying tails are flushed to zero on 64-bit
 * ARM (the TrimUI), so they never slow the sound down; the audio thread's
 * own setting, made each call */
static void flush_denormals(void)
{
#if defined(__aarch64__)
    uint64_t fpcr;
    __asm__ volatile("mrs %0, fpcr" : "=r"(fpcr));
    if (!(fpcr & (1u << 24))) {
        fpcr |= 1u << 24; /* FZ */
        __asm__ volatile("msr fpcr, %0" : : "r"(fpcr));
    }
#endif
}

/* the audio input's state, on the audio thread: its DC blocker, its envelope
 * (INDEX) and its peak for the meter */
static float in_dc, in_env, in_peak;
static float in_now; /* this frame's sample of it after its GAIN, for FM.BY's INPUT; 0 with none */
/* MULTICHANNEL (TrimUI): the same for each FM voice's own input */
static float vin_dc[NV], vin_env[NV];

/* the input's sample x (and its envelope) on its target, at depth d (0..1) with the depth's factors */
static inline void in_mod(InMod *im, int target, float x, float env, float d, float pm, float ixd, float pitchd)
{
    switch (target) {
    case INT_CARRIER: im->pm_c = (uint32_t)(int64_t)(x * pm); break;
    case INT_MODULATOR: im->pm_m = (uint32_t)(int64_t)(x * pm); break;
    case INT_INDEX: im->ix = 1.f + ixd * fminf(1.f, env); break;
    case INT_RATIO: im->radd = d * fminf(1.f, env); break;           /* one harmonic step at 100 */
    case INT_FEEDBACK: im->fb = d * 1.6f * fminf(1.f, env); break;  /* FEEDBK's whole range at 100 */
    default: im->pitch = 1.f + pitchd * x; break;
    }
}
/* an input's sample made ready: without its DC (k), held within 2, its envelope followed */
typedef struct {
    float dck, att, rel;
} InFollow;
static inline float in_follow(const InFollow *f, float x, float *dc, float *env)
{
    if (!(x == x))
        x = 0.f;
    *dc += (x - *dc) * f->dck;
    x = fminf(2.f, fmaxf(-2.f, x - *dc));
    float a = fabsf(x);
    *env = a > *env ? a + (*env - a) * f->att : *env * f->rel;
    return x;
}
/* the depth's factors: the phase in radians (CARRIER, MODULATOR), the index's multiple (INDEX), the carrier's
 * frequency swing (PITCH, x1 = through zero) */
static inline float in_pm_of(int t, float d) { return d * d * (t == INT_CARRIER ? 10.f : 6.f) * PM_SCALE; }

/* the buffer effect held (REPEAT, TAPE STOP, REVERSE), over the mix as the ring has it, faded in and out */
static inline void source_tick(float *L, float *R, float fx_ramp)
{
    float wl = *L, wr = *R;
    switch (src_type) {
    case FXT_REPEAT:
        if (!rep_armed) {
            if (rep_t >= rep_len) {
                int pos = rep_t % rep_len;
                uint32_t ri = (rep_start + pos) & RB_MASK;
                float w = edge(pos, rep_len);
                wl = rbL[ri] * w;
                wr = rbR[ri] * w;
            }
            rep_t++;
            if (rep_roll && rep_t >= rep_len * (rep_roll + 1) && rep_len > rep_min) {
                rep_len = rep_len / 2 > rep_min ? rep_len / 2 : rep_min;
                rep_t = rep_len;
            }
        }
        break;
    case FXT_TAPESTOP: {
        float w = tape_floor > 0.f ? 1.f : fminf(1.f, tape_rate * 3.f);
        wl = rb_read(rbL, tape_rp) * w;
        wr = rb_read(rbR, tape_rp) * w;
        tape_rp += tape_rate;
        tape_rate = fmaxf(tape_floor, tape_rate - tape_dec);
        if (wpos - tape_rp > RB_N - 4096) /* DRAG fell too far behind */
            tape_rp += RB_N / 2;
        break;
    }
    case FXT_REVERSE: {
        float w = edge(rev_count, rev_len);
        wl = rb_read(rbL, rev_rp) * w;
        wr = rb_read(rbR, rev_rp) * w;
        rev_rp -= rev_speed;
        if (++rev_count >= rev_len) {
            rev_count = 0;
            rev_rp = wpos;
        }
        break;
    }
    }
    float m = src_mix * song.fx[src_slot].mix * 0.01f;
    *L += (wl - *L) * m;
    *R += (wr - *R) * m;
    if (src_mix < src_mix_target)
        src_mix = fminf(src_mix_target, src_mix + fx_ramp);
    else if (src_mix > src_mix_target)
        src_mix = fmaxf(src_mix_target, src_mix - fx_ramp);
    if (src_mix <= 0.f && src_mix_target <= 0.f)
        src_on = 0;
}

/* FX slot sl's insert effect (DELAY, GRAIN, CRUSH, GATE) on the mix; clk: the 16ths, for the GATE's time */
static inline void insert_tick(int sl, float *L, float *R, double clk, float fx_ramp, float gate_k)
{
    const FxSlot *fs = &song.fx[sl];
    if (fx_is_source(fs->type)) {
        ins_mix[sl] = 0.f;
        return;
    }
    if (fs->type == FXT_DELAY || fs->type == FXT_GRAIN) {
        int held = live.fx_held[sl];
        if (held || dl_env[sl] > 1e-4f)
            delay_tick(sl, fs, held, L, R);
        else {
            /* idle: keep the line clean so nothing stale comes back */
            dl[sl][0][dl_pos[sl] & DL_MASK] = dl[sl][1][dl_pos[sl] & DL_MASK] = 0.f;
            dl_pos[sl]++;
            dl_env[sl] = 0.f;
        }
        return;
    }
    float target = live.fx_held[sl] ? fs->mix * 0.01f : 0.f;
    if (ins_mix[sl] <= 0.f && target <= 0.f)
        return;
    float wl, wr;
    if (fs->type == FXT_CRUSH) {
        if (++crush_cnt[sl] >= fs->p1) {
            float lv = (float)(1 << (fs->p2 - 1));
            crush_cnt[sl] = 0;
            crush_l[sl] = quant(*L, lv);
            crush_r[sl] = quant(*R, lv);
        }
        wl = crush_l[sl];
        wr = crush_r[sl];
    }
    else {
        float per = gate_steps[fs->p1];
        float ph = (float)(fmod(clk, per) / per);
        gate_g[sl] += ((ph < fs->p2 * 0.1f ? 1.f : 0.f) - gate_g[sl]) * gate_k;
        wl = *L * gate_g[sl];
        wr = *R * gate_g[sl];
    }
    *L += (wl - *L) * ins_mix[sl];
    *R += (wr - *R) * ins_mix[sl];
    if (ins_mix[sl] < target)
        ins_mix[sl] = fminf(target, ins_mix[sl] + fx_ramp);
    else
        ins_mix[sl] = fmaxf(target, ins_mix[sl] - fx_ramp);
}

/* the sweep filter for a block: L2's low-pass in time with the song, or the left stick's low-pass or high-pass */
typedef struct {
    int by_hand;                      /* the stick plays it, not L2 */
    float hand, hand_k, target, ramp; /* how far it is pushed, how fast that is followed; the filter's mix and its fade */
} Sweep;
static Sweep sweep_set(void)
{
    /* the left stick (Brick Pro) plays the filter by hand while L2 isn't held:
     * pulled down a low-pass, the further the darker; pushed up a high-pass,
     * the further the thinner. It follows within about 30 ms; between the two
     * the filter fades out before it changes kind. */
    Sweep w;
    float hand = live.sweep_hand < -1.f ? -1.f : live.sweep_hand > 1.f ? 1.f : live.sweep_hand;
    int want_hp = !live.filter_held && hand < 0.f;
    if (want_hp != f_hp && flt_mix <= 0.f) {
        f_hp = want_hp;
        hand_cn = f_hp ? 0.f : 1.f;
    }
    if (hand < 0.f)
        hand = -hand;
    w.by_hand = !live.filter_held && hand > 0.f;
    w.hand_k = 16.f / (0.03f * sr);
    w.hand = hand;
    w.target = (live.filter_held || w.by_hand) && want_hp == f_hp ? 1.f : 0.f;
    w.ramp = 1.f / (0.02f * sr);
    return w;
}
/* a frame through it (one filter a side), its cutoff moved every 16 */
static inline void sweep_tick(const Sweep *w, float *L, float *R)
{
    if (--f_ctl <= 0) {
        f_ctl = 16;
        int p = sweep_steps[song.sweep_rate];
        float ph = (float)(fmod(clock_steps, (double)p) / p);
        float cn = 0.5f + 0.5f * cosf(TWO_PI * ph);
        float fc;
        if (f_hp) {
            /* 20 Hz open .. about 6 kHz */
            cn = hand_cn += ((w->by_hand ? w->hand : 0.f) - hand_cn) * w->hand_k;
            fc = 20.f * powf(300.f, cn);
        }
        else {
            if (w->by_hand)
                cn = hand_cn += (1.f - w->hand - hand_cn) * w->hand_k;
            else
                hand_cn = live.filter_held ? cn : 1.f;
            fc = 90.f * powf(160.f, cn);
        }
        live.cutoff_norm = cn;
        fc = fminf(fc, 0.45f * sr);
        float g = tanf(3.14159265f * fc / sr);
        f_a1 = 1.f / (1.f + g * (g + FLT_K));
        f_a2 = g * f_a1;
        f_a3 = g * f_a2;
    }
    float in[2] = {*L, *R};
    for (int c = 0; c < 2; c++) {
        float v3 = in[c] - f_ic2[c];
        float v1 = f_a1 * f_ic1[c] + f_a2 * v3;
        float v2 = f_ic2[c] + f_a2 * f_ic1[c] + f_a3 * v3;
        f_ic1[c] = 2.f * v1 - f_ic1[c];
        f_ic2[c] = 2.f * v2 - f_ic2[c];
        float out = f_hp ? in[c] - FLT_K * v1 - v2 : v2;
        in[c] += (out - in[c]) * flt_mix;
    }
    *L = in[0];
    *R = in[1];
    flt_mix += flt_mix < w->target ? w->ramp : -w->ramp;
    flt_mix = fminf(1.f, fmaxf(0.f, flt_mix));
    if (flt_mix <= 0.f)
        f_ic1[0] = f_ic1[1] = f_ic2[0] = f_ic2[1] = 0.f;
}

/* what one render works with: where it reads and writes, and the settings as they are for these frames */
typedef struct {
    const float *in;           /* the input for every voice, or NULL */
    const float *const *vin;   /* MULTICHANNEL: each voice's own (vin_on: it has one), in place of in */
    const int *vin_on;
    int16_t *o16;              /* one of these two is set */
    float *of;
    float *lanes;              /* each voice alone, or NULL */
    unsigned leave;            /* the voices, and the reverb (bit NV), left out of the mix */
    int clk_lane;              /* out 8 the clock */
    float gstep[NV], vdrive[NV], vnorm[NV], vsend[NV];
    int any_send, moving[NV];
    float mdrive, mnorm, master, verb_decay, verb_tone, dc_step;
    float fx_ramp, gate_k;
    Sweep swp;
    double clk_period;
    float clk_pulse;
    int in_route, in_target;   /* the input into the FM voices */
    float in_g, in_d, in_pm, in_ix, in_pitch;
    InFollow inf;
    int vsrc[NV], vtg[NV];     /* MULTICHANNEL: each FM voice's own: an input or another voice (vsrc), its target and depth */
    float vd[NV], vpm[NV], vix[NV], vpitch[NV];
} Render;
/* a frame on its way: the mix, and what goes to the reverb */
typedef struct { float L, R, sendL, sendR; } Frame;

/* the levels, drives, sends and the bus, and the clock pulses */
static void render_mix(Render *rn, int frames)
{
    int any_solo = 0;
    for (int v = 0; v < NV; v++)
        any_solo |= song.solo[v];
    for (int v = 0; v < NV; v++) {
        float g = mixed(v, song.vol, song.kit_vol) / 100.f;
        g *= g;
        if (song.mute[v] || (any_solo && !song.solo[v]))
            g = 0.f;
        rn->gstep[v] = (g - gain_cur[v]) / frames;
        rn->vdrive[v] = mixed(v, song.drive, song.kit_drive) / 100.f * 6.f;
        rn->vnorm[v] = 1.f / softclip(1.f + rn->vdrive[v]);
    }
    rn->mdrive = song.master_drive;
    if (song.morph && kit_there())
        rn->mdrive += (song.kit_master_drive[song.morph_to - 1] - rn->mdrive) * song.morph / 100.f;
    rn->mdrive = rn->mdrive / 100.f * 6.f;
    rn->mnorm = 1.f / softclip(1.f + rn->mdrive);
    rn->any_send = 0;
    for (int v = 0; v < NV; v++) {
        rn->vsend[v] = mixed(v, song.send, song.kit_send) / 100.f;
        rn->moving[v] = move_on(v);
        rn->any_send |= song.send[v] > 0 || (rn->moving[v] && (moves(v, TG_SEND) || kit_there()));
    }
    rn->verb_decay = song.verb_time / 100.f;
    rn->verb_tone = song.verb_tone / 100.f;
    rn->fx_ramp = 1.f / (0.004f * sr);
    rn->gate_k = 1.f - expf(-1.f / (0.001f * sr));
    rn->swp = sweep_set();
    rn->clk_period = 4.0 / ppqn_values[song.clk_ppqn];
    rn->clk_pulse = fminf(song.clk_width * 0.001f * sr, (float)(rn->clk_period * sps * 0.5));
    rn->master = song.master / 100.f;
    rn->master *= rn->master * 1.4f;
    rn->dc_step = 1.f / (0.003f * sr);
}

/* the punch-in source effect asked for, started as it changes */
static void render_source(void)
{
    int want = live.fx_src;
    int want_type = want >= 0 ? song.fx[want].type : -1;
    if (want != src_ack_slot || want_type != src_ack_type) {
        src_ack_slot = want;
        src_ack_type = want_type;
        if (want >= 0 && fx_is_source(want_type)) {
            fx_start(want);
            src_mix_target = 1.f;
        }
        else
            src_mix_target = 0.f;
    }
}

/* the audio input into the FM voices */
static void render_input(Render *rn)
{
    rn->in_route = rn->in ? song.in_route : IN_OFF;
    rn->in_target = song.in_target;
    rn->in_g = powf(10.f, song.in_gain / 20.f);
    rn->in_d = song.in_depth / 100.f;
    rn->inf = (InFollow){.dck = 1.f - expf(-TWO_PI * 15.f / sr), /* below 15 Hz is taken out */
                         .att = expf(-1.f / (0.002f * sr)), .rel = expf(-1.f / (0.08f * sr))};
    /* the depths at 100: the phase in radians (CARRIER, MODULATOR), the index's
     * multiple (INDEX), the carrier's frequency swing (PITCH, x1 = through zero) */
    rn->in_pm = in_pm_of(rn->in_target, rn->in_d);
    rn->in_ix = rn->in_d * 10.f;
    rn->in_pitch = rn->in_d * rn->in_d * 3.f;
    if (rn->vin)
        for (int v = 0; v < NV; v++) {
            int src = v == V_HAT ? 0 : song.in_src[v];
            rn->vsrc[v] = src >= INSRC_VOICE && src < INSRC_VOICE + 4 ? src - INSRC_VOICE : -1;
            rn->vtg[v] = song.in_vtarget[v];
            rn->vd[v] = song.in_vdepth[v] / 100.f;
            rn->vpm[v] = in_pm_of(rn->vtg[v], rn->vd[v]);
            rn->vix[v] = rn->vd[v] * 10.f, rn->vpitch[v] = rn->vd[v] * rn->vd[v] * 3.f;
        }
}

/* the sequencer and the moves */
static inline void seq_tick(Render *rn)
{
    if (live.playing) {
        step_phase -= sync_rate;
        if (step_phase <= 0.0) {
            step_phase += sps;
            fire_step();
        }
        while (sub_i < NSUB && step_phase <= sps * (1.0 - sub_at[sub_i] / 12.0))
            fire_lanes(live.step, sub_at[sub_i++]);
        if (!pin_half && step_phase <= sps * 0.5)
            pin_half = 1, pin_play();
    }
    if (--mv_ctl <= 0) {
        mv_ctl = MOVE_CTL;
        move_tick();
        tail_look();
        for (int v = 0; v < NV; v++)
            let_go(v);
        for (int v = 0; v < NV; v++)
            if (rn->moving[v])
                rn->vsend[v] = fmaxf(0.f, fminf(100.f, mixed(v, song.send, song.kit_send) + move_add(v, TG_SEND))) / 100.f;
    }
}

/* what the input does to the voices this frame: all of them alike (im), or (MULTICHANNEL) each its own (imx) */
static inline void input_tick(Render *rn, int n, InMod *im, InMod imx[NV])
{
    *im = in_none;
    in_now = 0.f;
    if (rn->in) { /* its level shows on the audio pop-up whether it goes anywhere or not */
        float x = 0.5f * (rn->in[2 * n] + rn->in[2 * n + 1]) * rn->in_g;
        in_now = x = in_follow(&rn->inf, x, &in_dc, &in_env);
        if (fabsf(x) > in_peak)
            in_peak = fabsf(x);
        if (!rn->vin && rn->in_route != IN_OFF)
            in_mod(im, rn->in_target, x, in_env, rn->in_d, rn->in_pm, rn->in_ix, rn->in_pitch);
    }
    if (rn->vin)
        for (int v = 0; v < NV; v++) {
            imx[v] = in_none;
            int ext = rn->vin_on[v], u = rn->vsrc[v];
            if (!ext && u < 0)
                continue;
            /* an input after its GAIN, or another voice's sound as it stands (this frame's for one before
             * this voice, the last frame's for itself and those after it) */
            float x = ext ? rn->vin[v][n] * rn->in_g : vox[u].last;
            x = in_follow(&rn->inf, x, &vin_dc[v], &vin_env[v]);
            if (ext && fabsf(x) > in_peak) /* (the meter is the input's) */
                in_peak = fabsf(x);
            in_mod(&imx[v], rn->vtg[v], x, vin_env[v], rn->vd[v], rn->vpm[v], rn->vix[v], rn->vpitch[v]);
        }
}

/* two held play into each other: the link comes and goes smoothly */
static inline void link_ease(Voice *o, int v)
{
    if (live.link[v] || o->ld > 0.f) {
        float to = live.link[v] ? live.link_d : 0.f;
        if (live.link[v])
            o->link = live.link[v];
        o->ld += (to - o->ld) * 0.0008f;
        if (to == 0.f && o->ld < 1e-3f)
            o->ld = 0.f;
    }
}

/* a secret pair locked: the third sound's pitch, from the first of them */
static void bond_start(void)
{
    body.id = live.bond, body.a = live.bond_a, body.b = live.bond_b;
    body.hz = fmaxf(20.f, vox[body.a].basef);
    while (body.hz < 110.f)
        body.hz *= 2.f;
    while (body.hz >= 220.f)
        body.hz *= 0.5f;
}

/* a voice's own sound: what plays into it, FM or the sample, its timbre and its journey */
static inline float voice_sound(Voice *o, int v, const InMod *imv)
{
    if (!o->active)
        return 0.f;
    InMod clash;
    if (v != V_HAT && o->by) { /* FM.BY: the other drum's sound, at its own level (muted or not), or the audio input's, into the carrier */
        float x = o->by == BY_INPUT ? in_now : vox[o->by - 1].last / voice_level[o->by - 1];
        clash = *imv;
        clash.pm_c += pm_u32(o->by_amt * x * 4294967296.f);
        clash.ix *= 1.f + o->by_amt * fabsf(x);
        imv = &clash;
    }
    float y = o->ld > 0.f ? linked_tick(o, v, imv) : v == V_HAT ? hat_tick(o) : fm_tick(o, imv);
    if (o->weave && o->active) /* (it may just have ended) */
        y = weave_fx(o, v, v == V_HAT ? weave_hat(o, y) : y);
    if (o->journey && o->active)
        y = journey_tick(o, y);
    return y * o->vel * voice_level[v]; /* (in this order: it rounds as the Miyoo version does) */
}

/* a voice for a frame: its rolls and links, its sound, and where that goes */
static inline void voice_tick(Render *rn, int v, int n, uint32_t tp, const InMod *imv, Frame *f)
{
    Voice *o = &vox[v];
    gain_cur[v] += rn->gstep[v];
    o->lv += o->lv_step;
    if (rn->lanes)
        rn->lanes[n * NLANE + v] = 0.f;
    if (o->rat_left > 0 && --o->rat_cd <= 0) {
        o->rat_cd = o->rat_int;
        o->rat_left--;
        o->rat_vel *= 0.82f;
        voice_trigger(v, o->rat_flags, o->rat_vel, 1, NULL);
    }
    tapbuf[v][tp] = 0.f;
    link_ease(o, v);
    if (live.bond && !body.id && v == 0)
        bond_start();
    int bodied = body.id && v == body.b;
    if (!o->active && !bodied && !tails[v].id && !tails[v].want)
        return;
    float y = voice_sound(o, v, imv);
    if (o->dc_g > 0.f) {
        y += o->dc_y * o->dc_g;
        o->dc_g -= rn->dc_step;
    }
    o->last = o->active ? y : 0.f;
    if (bodied)
        y += body_tick();
    y = tail_tick(v, y);
    if (rn->vdrive[v] > 0.f)
        y = softclip(y * (1.f + rn->vdrive[v])) * rn->vnorm[v];
    y *= gain_cur[v] * o->lv;
    tapbuf[v][tp] = y;
    if (rn->lanes) /* MULTICHANNEL: the voice alone through MASTER, a soft saturation (clean below about
                    * -12 dB, rounding the peaks) in place of the master drive, at the 16 bits' level */
        rn->lanes[n * NLANE + v] = softclip(y * rn->master) * (32000.f / 32768.f);
    if (!(rn->leave >> v & 1)) {
        f->L += y * o->gl;
        f->R += y * o->gr;
    }
    f->sendL += y * o->gl * rn->vsend[v];
    f->sendR += y * o->gr * rn->vsend[v];
    float a = fabsf(y);
    if (a > meter_acc[v])
        meter_acc[v] = a;
}

/* reverb bus: post-fader sends, wet returned onto the mix */
static inline void verb_bus_tick(Render *rn, int n, Frame *f)
{
    if (!rn->any_send && verb_env <= 1e-4f)
        return;
    float wl = 0.f, wr = 0.f;
    reverb_tick(0.5f * (f->sendL + f->sendR), &wl, &wr, song.verb_type, rn->verb_decay, rn->verb_tone);
    if (rn->lanes && !rn->clk_lane) /* MULTICHANNEL: the return on its own (out 8), as the voices' lanes */
        rn->lanes[n * NLANE + NV] = softclip(0.5f * (wl + wr) * rn->master) * (32000.f / 32768.f);
    if (!(rn->leave >> NV & 1)) {
        f->L += wl;
        f->R += wr;
    }
    float a = fmaxf(fabsf(wl), fabsf(wr));
    verb_env = fmaxf(a, verb_env * 0.9995f);
}

/* the master: its level and drive */
static inline void master_tick(Render *rn, uint32_t tp, Frame *f)
{
    f->L = softclip(f->L * rn->master * (1.f + rn->mdrive)) * rn->mnorm;
    f->R = softclip(f->R * rn->master * (1.f + rn->mdrive)) * rn->mnorm;
    float a = fmaxf(fabsf(f->L), fabsf(f->R));
    if (a > meter_acc[NV])
        meter_acc[NV] = a;
    tapbuf[NV][tp] = 0.5f * (f->L + f->R);
}

/* a frame to the output (clk: the clock's place, in steps) */
static inline void out_tick(Render *rn, int n, double clk, Frame *f)
{
    /* mono audio on one side, sync pulses on the other */
    if (rn->clk_lane) /* MULTICHANNEL: the pulses on their own output (out 8), the mix left stereo */
        rn->lanes[n * NLANE + NV] = live.playing && fmod(clk, rn->clk_period) * sps < rn->clk_pulse ? 0.95f : 0.f;
    else if (song.out_mode == OUT_MONO_CLOCK) {
        float mono = 0.5f * (f->L + f->R), c = 0.f;
        if (live.playing && fmod(clk, rn->clk_period) * sps < rn->clk_pulse)
            c = 0.95f;
        f->L = song.clk_side ? c : mono;
        f->R = song.clk_side ? mono : c;
    }
    /* held to 16 bits: past full scale a sample would wrap round to the
     * other side (a loud click) where the master's make-up gain lifts the
     * soft clip's ceiling */
    f->L = fminf(1.02f, fmaxf(-1.02f, f->L));
    f->R = fminf(1.02f, fmaxf(-1.02f, f->R));
    if (rn->o16) {
        rn->o16[2 * n] = (int16_t)(f->L * 32000.f);
        rn->o16[2 * n + 1] = (int16_t)(f->R * 32000.f);
    }
    else { /* the same level as the 16 bits */
        rn->of[2 * n] = f->L * (32000.f / 32768.f);
        rn->of[2 * n + 1] = f->R * (32000.f / 32768.f);
    }
}

/* one of o16 (engine_render) or of (engine_render_io, engine_render_mc) is set; vin (engine_render_mc):
 * each voice's own input, in place of in; lanes: each voice alone */
static void render(const float *in, const float *const *vin, const int *vin_on, int16_t *o16, float *of,
                   float *lanes, unsigned leave, int frames)
{
    flush_denormals();
    sps = sr * 15.f / song.bpm;
    if (step_phase > sps)
        step_phase = sps;
    int hit_n = hits_play(0, frames); /* MIDI's hits: the next one's frame */

    Render rnd = {.in = in, .vin = vin, .vin_on = vin_on, .o16 = o16, .of = of, .lanes = lanes, .leave = leave}, *rn = &rnd;
    render_mix(rn, frames);
    render_source();
    render_input(rn);
    rn->clk_lane = rn->lanes && clock_lane_now && song.out_mode == OUT_MONO_CLOCK;
    if (rn->clk_lane) /* out 8 the clock: the reverb stays in the mix */
        rn->leave &= ~(1u << NV);

    for (int n = 0; n < frames; n++) {
        if (n >= hit_n)
            hit_n = hits_play(n, frames);
        seq_tick(rn);
        double clk = clock_steps;
        clock_steps += sync_rate / sps;

        InMod im, imx[NV];
        input_tick(rn, n, &im, imx);
        Frame f = {0};
        uint32_t tp = tap_pos & (TAP_N - 1);
        if (lanes)
            lanes[n * NLANE + NV] = 0.f;
        for (int v = 0; v < NV; v++)
            voice_tick(rn, v, n, tp, vin ? &imx[v] : rn->in_route == IN_ALL || rn->in_route - IN_SUB == v ? &im : &in_none, &f);
        verb_bus_tick(rn, n, &f);

        /* punch-in: buffer effect (latest R2 + direction wins) */
        rbL[wpos & RB_MASK] = f.L;
        rbR[wpos & RB_MASK] = f.R;
        if (src_on)
            source_tick(&f.L, &f.R, rn->fx_ramp);
        wpos++;

        /* punch-in: insert effects, stacked in slot order */
        for (int sl = 0; sl < NFXSLOT; sl++)
            insert_tick(sl, &f.L, &f.R, clk, rn->fx_ramp, rn->gate_k);

        /* L2: tempo-synced resonant lowpass sweep (or the left stick's
         * low-pass or high-pass) */
        if (flt_mix > 0.f || rn->swp.target > 0.f)
            sweep_tick(&rn->swp, &f.L, &f.R);

        master_tick(rn, tp, &f);
        tap_pos++;
        out_tick(rn, n, clk, &f);
    }

    for (int v = 0; v <= NV; v++) {
        live.meter[v] = meter_acc[v];
        meter_acc[v] = 0.f;
    }
    if (!in)
        in_dc = in_env = 0.f;
    for (int v = 0; v < NV; v++)
        if (!vin || !vin_on[v])
            vin_dc[v] = vin_env[v] = 0.f;
    live.in_meter = in_peak;
    in_peak = 0.f;
    hit_npf = 0.0; /* the next block says its own */
}

void engine_render(int16_t *out, int frames)
{
    clock_lane_now = 0;
    render(NULL, NULL, NULL, out, NULL, NULL, 0, frames);
}
void engine_render_io(const float *in, float *out, int frames)
{
    clock_lane_now = 0;
    render(in, NULL, NULL, NULL, out, NULL, 0, frames);
}
void engine_render_tracks(const float *in, int16_t *o16, float *out, float *lanes, int frames)
{
    clock_lane_now = 0;
    render(in, NULL, NULL, o16, out, lanes, 0, frames);
}
void engine_render_mc(const float *in, const float *const vin[NV], const int vin_on[NV], float *out, float *lanes, unsigned leave,
                      int clock_lane, int frames)
{
    clock_lane_now = lanes && clock_lane;
    render(in, vin, vin_on, NULL, out, lanes, lanes ? leave : 0, frames);
}

/* --------------------------------------------------------------- samples */

static Sample *add_sample(const char *name, int len)
{
    if (nsamples >= MAX_SAMPLES || len < 16)
        return NULL;
    Sample *s = &samples[nsamples];
    s->data = calloc(len, sizeof(float));
    if (!s->data)
        return NULL;
    s->len = len;
    snprintf(s->name, sizeof s->name, "%s", name);
    nsamples++;
    return s;
}

static void normalize(Sample *s)
{
    float pk = 1e-9f;
    for (int i = 0; i < s->len; i++)
        pk = fmaxf(pk, fabsf(s->data[i]));
    for (int i = 0; i < s->len; i++)
        s->data[i] *= 0.9f / pk;
}

/* Modal cymbal model: inharmonic decaying partials (higher ones die faster),
 * a breathy noise layer and a stick transient. */
static void gen_modal(const char *name, float secs, int np, float fmin, float fmax, float tmin,
                      float tmax, float noise_amt, float noise_tau, float stick, uint32_t seed)
{
    Sample *s = add_sample(name, (int)(secs * sr));
    if (!s)
        return;
    rng = seed;
    float lr = logf(fmax / fmin);
    for (int p = 0; p < np; p++) {
        float r = frand();
        float f = fmin * expf(lr * r);
        float tau = tmax * powf(tmin / tmax, 0.7f * r + 0.3f * frand());
        float amp = (0.3f + 0.7f * frand()) / sqrtf((float)np);
        float w = TWO_PI * f / sr, ph = TWO_PI * frand();
        float c = cosf(w), sn = sinf(w), x = cosf(ph), y = sinf(ph);
        float d = expf(-1.f / (tau * sr));
        for (int i = 0; i < s->len && amp > 1e-5f; i++) {
            s->data[i] += amp * y;
            float nx = x * c - y * sn;
            y = x * sn + y * c;
            x = nx;
            amp *= d;
        }
    }
    float nz = 0.f, nd = expf(-1.f / (noise_tau * sr)), ne = noise_amt;
    int stick_len = (int)(0.0015f * sr);
    for (int i = 0; i < s->len; i++) {
        float w = fnoise(), hp = w - nz;
        nz = w;
        s->data[i] += hp * ne * 0.5f;
        ne *= nd;
        if (i < stick_len)
            s->data[i] += hp * stick * (1.f - (float)i / stick_len);
    }
    normalize(s);
}

static void gen_shaker(const char *name, uint32_t seed)
{
    Sample *s = add_sample(name, (int)(0.22f * sr));
    if (!s)
        return;
    rng = seed;
    float lp = 0.f, hpz = 0.f, grain = 0.f;
    int gcount = 0, glen = (int)(0.0003f * sr) + 1;
    for (int i = 0; i < s->len; i++) {
        float t = (float)i / sr;
        float env = t < 0.03f ? t / 0.03f : expf(-(t - 0.03f) / 0.05f);
        if (gcount-- <= 0) {
            gcount = glen;
            grain = frand() < 0.35f ? frand() : 0.f;
        }
        float w = fnoise() * grain;
        lp += (w - lp) * 0.55f;
        float bp = lp - hpz;
        hpz += (lp - hpz) * 0.25f;
        s->data[i] = bp * env;
    }
    normalize(s);
}

static void gen_builtin_samples(void)
{
    gen_modal("CHAT", 0.25f, 48, 3000.f, 16000.f, 0.012f, 0.08f, 0.35f, 0.03f, 0.6f, 0x1001);
    gen_modal("OHAT", 1.2f, 56, 2800.f, 16000.f, 0.25f, 0.9f, 0.3f, 0.3f, 0.5f, 0x2002);
    gen_modal("PEDAL", 0.18f, 32, 1800.f, 9000.f, 0.008f, 0.04f, 0.5f, 0.015f, 0.9f, 0x3003);
    gen_shaker("SHAKR", 0x4004);
    gen_modal("RIDE", 2.0f, 64, 450.f, 12000.f, 0.5f, 2.2f, 0.12f, 0.5f, 0.3f, 0x5005);
}

static uint32_t rd32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static uint16_t rd16(const uint8_t *p) { return p[0] | p[1] << 8; }

static int load_wav(const char *path, const char *name)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return 0;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz < 44 || sz > 16 * 1024 * 1024) {
        fclose(f);
        return 0;
    }
    uint8_t *buf = malloc(sz);
    int ok = buf && fread(buf, 1, sz, f) == (size_t)sz;
    fclose(f);
    if (!ok || memcmp(buf, "RIFF", 4) || memcmp(buf + 8, "WAVE", 4)) {
        free(buf);
        return 0;
    }
    int fmt = 0, ch = 0, rate = 0, bits = 0;
    const uint8_t *data = NULL;
    uint32_t dlen = 0;
    for (long p = 12; p + 8 <= sz;) {
        uint32_t clen = rd32(buf + p + 4);
        if (clen > (uint32_t)(sz - p - 8))
            clen = (uint32_t)(sz - p - 8);
        if (!memcmp(buf + p, "fmt ", 4) && clen >= 16) {
            fmt = rd16(buf + p + 8);
            ch = rd16(buf + p + 10);
            rate = (int)rd32(buf + p + 12);
            bits = rd16(buf + p + 22);
            if (fmt == 0xFFFE && clen >= 26)
                fmt = rd16(buf + p + 32);
        }
        else if (!memcmp(buf + p, "data", 4)) {
            data = buf + p + 8;
            dlen = clen;
        }
        p += 8 + clen + (clen & 1);
    }
    int bps = bits / 8;
    if (!data || ch < 1 || rate < 4000 || bps < 1 || !((fmt == 1 && bps <= 4) || (fmt == 3 && bps == 4))) {
        free(buf);
        return 0;
    }
    int frames = (int)(dlen / (bps * ch));
    float ratio = (float)rate / sr;
    int out_len = (int)(frames / ratio);
    if (out_len > (int)(3.f * sr))
        out_len = (int)(3.f * sr);
    Sample *s = add_sample(name, out_len);
    if (!s) {
        free(buf);
        return 0;
    }
    for (int i = 0; i < out_len; i++) {
        float pos = i * ratio;
        int j = (int)pos;
        float fr = pos - j, acc[2] = {0, 0};
        for (int k = 0; k < 2; k++) {
            int fi = j + k < frames ? j + k : frames - 1;
            for (int c = 0; c < ch; c++) {
                const uint8_t *q = data + ((size_t)fi * ch + c) * bps;
                float x;
                if (fmt == 3) {
                    uint32_t u = rd32(q);
                    memcpy(&x, &u, 4);
                }
                else if (bps == 1)
                    x = (q[0] - 128) / 128.f;
                else if (bps == 2)
                    x = (int16_t)rd16(q) / 32768.f;
                else if (bps == 3)
                    x = (int32_t)((uint32_t)q[0] << 8 | (uint32_t)q[1] << 16 | (uint32_t)q[2] << 24) / 2147483648.f;
                else
                    x = (int32_t)rd32(q) / 2147483648.f;
                acc[k] += x / ch;
            }
        }
        s->data[i] = acc[0] + (acc[1] - acc[0]) * fr;
    }
    free(buf);
    normalize(s);
    return 1;
}

static int cmp_str(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

int samples_load_dir(const char *dir)
{
    DIR *d = opendir(dir);
    if (!d)
        return 0;
    char *names[64];
    int n = 0;
    struct dirent *e;
    while ((e = readdir(d)) && n < 64) {
        size_t l = strlen(e->d_name);
        if (l > 4 && e->d_name[0] != '.' && !strcasecmp(e->d_name + l - 4, ".wav"))
            names[n++] = strdup(e->d_name);
    }
    closedir(d);
    qsort(names, n, sizeof *names, cmp_str);
    int loaded = 0;
    for (int i = 0; i < n; i++) {
        char path[512], label[12];
        snprintf(path, sizeof path, "%s/%s", dir, names[i]);
        int k = 0;
        for (const char *c = names[i]; *c && *c != '.' && k < 6; c++)
            label[k++] = (*c >= 'a' && *c <= 'z') ? *c - 32 : (*c >= 32 && *c < 127 ? *c : '?');
        label[k] = 0;
        if (load_wav(path, label)) {
            loaded++;
            fprintf(stderr, "hi5: loaded sample %s\n", path);
        }
        else
            fprintf(stderr, "hi5: skipped %s (unsupported wav)\n", path);
        free(names[i]);
    }
    return loaded;
}

/* ------------------------------------------------------------ song state */

void song_default(void)
{
    memset(&song, 0, sizeof song);
    song.magic = SONG_MAGIC;
    memcpy(song.cell, def_cells, sizeof song.cell);
    memcpy(song.param, def_params, sizeof song.param);
    for (int v = 0; v < NV; v++)
        song.vol[v] = 80;
    song.master = 80;
    song.bpm = 124.f;
    song.sweep_rate = 2;
    memcpy(song.fx, def_fx, sizeof song.fx);
    song.out_mode = OUT_STEREO;
    song.clk_side = 0;
    song.clk_ppqn = 1;
    song.clk_width = 5;
    for (int v = 0; v < NV; v++)
        song.pan[v] = def_pan[v];
    for (int i = 0; i < NCHAIN; i++)
        song.chain_bars[i] = song.kchain_bars[i] = 1;
    song.verb_type = VERB_DIGITAL;
    song.verb_time = 50;
    song.verb_tone = 60;
    song.in_route = IN_OFF;
    song.in_target = INT_CARRIER;
    song.in_depth = 40;
    song.in_gain = 0;
    for (int v = 0; v < NV; v++)
        song.in_vtarget[v] = INT_CARRIER, song.in_vdepth[v] = 40;
}

/* the default kits (TrimUI): plain two-operator FM. Every FM extra, GLITCH, LOOP, the drives, the sends, the modulators and
 * PLAY's timbres are off, so all that sets them apart are numbers, and a MORPH between two of them glides all the way */
typedef struct {
    const char *name;
    int param[NV][NPARAM], hat_x[NHATX], vol[NV], pan[NV];
} FirstKit;
static const FirstKit first_kits[NFIRST] = {
    /* deep and round, nearly sines */
    {"FM-SOFT",
     {/* SUB   */ {0, 1, 24, 70, 6, 0, 16, 3, 0},
      /* KICK  */ {0, 1, 26, 60, 56, 0, 0, 4, 0},
      /* SNARE */ {0, 3, 34, 54, 16, 0, 80, 3, 0},
      /* PERC  */ {-5, 1, 30, 56, 10, 0, 0, 6, 0},
      /* HAT   */ {0, 0, 100, 40, 0, 50, 0, 4, 0}},
     {0, 0}, {60, 74, 98, 100, 100}, {0, 0, -20, 30, -35}},
    /* short, dry and high: knocks */
    {"FM-WOOD",
     {/* SUB   */ {12, 4, 34, 46, 16, 0, 0, 3, 0},
      /* KICK  */ {9, 3, 46, 42, 34, 0, 0, 4, 0},
      /* SNARE */ {14, 5, 48, 34, 8, 0, 8, 3, 0},
      /* PERC  */ {14, 2, 40, 30, 6, 0, 0, 6, 0},
      /* HAT   */ {2, 0, 100, 22, 7, 70, 0, 4, 0}},
     {0, 0}, {84, 92, 100, 100, 100}, {0, 0, 15, -40, 35}},
    /* hard and ringing */
    {"FM-METAL",
     {/* SUB   */ {-2, 4, 60, 72, 0, 10, 20, 3, 0},
      /* KICK  */ {-2, 5, 58, 58, 84, 15, 0, 4, 0},
      /* SNARE */ {5, 9, 60, 60, 0, 15, 8, 3, 0},
      /* PERC  */ {7, 7, 48, 78, 0, 0, 0, 6, 0},
      /* HAT   */ {1, 0, 100, 58, 0, 60, 0, 4, 0}},
     {0, 0}, {54, 74, 56, 56, 62}, {0, 0, -35, 45, -20}},
};
/* the plain beat a new song has in pattern E: HIT rows alone */
static const Cell first_cells[NV][NROW] = {
    /* SUB   */ {{1, 16, 3, 3}, {0, 16, 2, 6}, {0, 13, 2, 0}},
    /* KICK  */ {{1, 16, 4, 0}, {0, 16, 1, 14}, {0, 7, 2, 1}},
    /* SNARE */ {{1, 16, 2, 4}, {0, 13, 1, 5}, {0, 11, 2, 3}},
    /* PERC  */ {{1, 16, 5, 2}, {0, 9, 2, 3}, {0, 7, 1, 2}},
    /* HAT   */ {{1, 16, 8, 0}, {0, 12, 3, 1}, {0, 9, 2, 4}},
};
const char *first_kit_name(int k) { return first_kits[k].name; }

void first_kit_put(int i, int k)
{
    const FirstKit *f = &first_kits[k];
    memcpy(song.param, f->param, sizeof song.param);
    memcpy(song.hat_x, f->hat_x, sizeof song.hat_x);
    memcpy(song.vol, f->vol, sizeof song.vol);
    memcpy(song.pan, f->pan, sizeof song.pan);
    memset(song.fm_x, 0, sizeof song.fm_x);
    memset(song.drive, 0, sizeof song.drive);
    memset(song.send, 0, sizeof song.send);
    memset(song.mv, 0, sizeof song.mv);
    memset(song.wear, 0, sizeof song.wear), memset(song.deep, 0, sizeof song.deep);
    song.master_drive = 0;
    kit_save(i);
    memset(song.kit_name[i], 0, sizeof song.kit_name[i]);
    snprintf(song.kit_name[i], sizeof song.kit_name[i], "%s", f->name);
}

int first_kit_for(int i)
{
    int there[NFIRST] = {0};
    for (int j = 0; j < NKIT; j++)
        for (int k = 0; k < NFIRST && song.kit_used[j]; k++)
            if (!strcmp(song.kit_name[j], first_kits[k].name)) {
                if (i == j)
                    return k;
                there[k] = 1;
            }
    if (song.kit_used[i])
        return FIRST_OWN;
    if (i < NFIRST && !there[i])
        return i;
    for (int k = 0; k < NFIRST; k++)
        if (!there[k])
            return k;
    return FIRST_ALL;
}

/* the default song (TrimUI): what HI5 opens on, and NEW SONG, until a song is saved. Four patterns of four bars, a heavy ambient dub over a sparse breakbeat, built of
 * the default kits' drums: a long SUB on E, a deep KICK, a rim, and PERC as soft bells in E Lydian (0 2 4 6 7 9 11 from the root, the raised
 * fourth, 6, in every pattern), all of it far into the spring and PERC in ECHO. What scatters goes round in 7, 9, 10, 12 and 13 against the sixteen */
typedef struct {
    int step, level, pitch, chance, roll, cond; /* level and chance in %, 0: 100; roll: how many, 0 as set */
} SongHit;
static void song_lane(int v, int steps, int rate, const SongHit *h, int n)
{
    lane_set_steps(v, 1);
    for (int r = 0; r < NROW; r++)
        song.cell[v][r] = (Cell){0, (uint8_t)steps, 0, 0}, song.st.mask[v][r] = 0;
    memset(song.st.lock[v], 0, sizeof song.st.lock[v]);
    song.rate[v] = (int8_t)rate;
    for (; n > 0; n--, h++) {
        StepLock *l = &song.st.lock[v][cell_step_set(v, ROW_HIT, h->step)];
        l->pitch = (uint8_t)(h->pitch ? LOCK_PITCH0 + h->pitch : 0);
        l->drop = (uint8_t)(h->level ? 100 - h->level : 0), l->skip = (uint8_t)(h->chance ? 100 - h->chance : 0);
        l->cond = (uint8_t)h->cond;
        for (int i = 0; i < NROLL_LOCK && h->roll; i++)
            if (lock_rolls[i] == h->roll)
                l->roll = (uint8_t)(LOCK_OFF + 1 + i);
    }
}
#define LANE(v, steps, rate, ...) \
    do { \
        static const SongHit h_[] = {__VA_ARGS__}; \
        song_lane(v, steps, rate, h_, (int)(sizeof h_ / sizeof h_[0])); \
    } while (0)
/* a kit of the song's own: the drums of default kits (the rim FM-WOOD's), rung longer and tuned to E, with the spring, the ECHO on PERC and, let in, on
 * the rim. PERC's brightness and place drift over the bars */
static void song_kit(int i, const char *name, int perc, int hat, int rim_echo)
{
    const int from[NV] = {0, 0, 1, perc, hat}, send[NV] = {0, 6, 58, 66, 26};
    memset(song.mv, 0, sizeof song.mv);
    for (int v = 0; v < NV; v++) {
        memcpy(song.param[v], song.kit_param[from[v]][v], sizeof song.param[v]);
        song.vol[v] = song.kit_vol[from[v]][v], song.pan[v] = song.kit_pan[from[v]][v], song.send[v] = send[v];
        song.deep[v] = (uint8_t)(v == V_PERC || (rim_echo && v == V_SNARE) ? TAIL_ECHO << 4 : 0);
    }
    /* the SUB: long and nearly a sine, driven a little so a small speaker has it too. KICK: deep, its knock softened */
    static const int sub[NPARAM] = {0, 1, 16, 90, 8, 0, 44, 3, 0}, kick[NPARAM] = {-3, 1, 22, 62, 54, 0, 0, 4, 0};
    /* PERC, a root E in each: a round bell, a wooden one an octave up, a metal one that rings */
    static const int bell[NFIRST][NPARAM] = {{-4, 1, 32, 70, 6, 0, 0, 6, 0}, {8, 4, 26, 64, 2, 0, 0, 6, 0}, {8, 7, 44, 83, 0, 0, 0, 6, 0}};
    memcpy(song.param[V_SUB], sub, sizeof sub), memcpy(song.param[V_KICK], kick, sizeof kick), memcpy(song.param[V_PERC], bell[perc], sizeof bell[perc]);
    song.param[V_HAT][P_DECAY] += 12;
    song.vol[V_SUB] = 58, song.vol[V_KICK] = 76, song.vol[V_SNARE] = 84, song.vol[V_PERC] = perc == 2 ? 74 : 96, song.vol[V_HAT] = hat ? 62 : 84;
    song.mv[V_PERC][0] = (Mover){.shape = SH_SINE, .rate = 1, .target = TG_PARAM + P_INDEX, .depth = 12};
    song.mv[V_PERC][1] = (Mover){.shape = SH_DRIFT, .rate = 3, .target = TG_PAN, .depth = 40, .seed = 5};
    kit_save(i);
    memset(song.kit_name[i], 0, sizeof song.kit_name[i]), snprintf(song.kit_name[i], sizeof song.kit_name[i], "%s", name);
}
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmissing-field-initializers" /* (a hit's settings left out are 0) */
void song_first(void)
{
    song_default();
    kit_save(9), slot_save(5); /* the sounds and the beat HI5 opened on up to 1.0: the kit after the song's, pattern F */
    snprintf(song.kit_name[9], sizeof song.kit_name[9], "HI5");
    memcpy(song.cell, first_cells, sizeof song.cell);
    slot_save(4); /* a plain beat to start from: pattern E */
    song.bpm = 116, song.master = 62;
    song.verb_type = VERB_SPRING, song.verb_time = 74, song.verb_tone = 46;
    song.fx[3] = (FxSlot){FXT_DELAY, 5, 6, 60}; /* R2 + right: a dotted 8th's throw of it all, by hand */
    for (int k = 0; k < NFIRST; k++)
        first_kit_put(k, k);
    song_kit(3, "DEEP", 0, 0, 0), song_kit(4, "DEEP-ECHO", 0, 0, 1);
    song_kit(5, "WOOD", 1, 0, 0), song_kit(6, "WOOD-ECHO", 1, 0, 1);
    song_kit(7, "METAL", 2, 2, 0), song_kit(8, "METAL-ECHO", 2, 2, 1);
    /* A: the bells every three steps over KICK's four: 0 4 7 6 */
    LANE(V_SUB, 32, 0, {0}, {3, 60}, {11, 85, 4}, {16}, {19, 60}, {27, 85, -1}, {30, 70, 7});
    LANE(V_KICK, 16, 0, {0}, {6, 80}, {10, 95}, {15, 50, 0, 0, 0, COND_4OF4});
    LANE(V_SNARE, 16, 0, {4}, {7, 30, 0, 65}, {9, 34, 0, 75}, {12}, {15, 40, 0, 0, 0, COND_2OF2});
    LANE(V_PERC, 12, 0, {2, 95}, {5, 60, 4}, {8, 80, 7}, {11, 65, 6, 80});
    LANE(V_HAT, 16, 0, {2, 70}, {6, 75}, {7, 28, 0, 50}, {10, 70}, {14, 75});
    slot_save(0);
    /* B: the break at its fullest, KICK in twos, the rim's ghosts between; a wooden bell in seven out of the rim's way */
    LANE(V_SUB, 32, 0, {0}, {10, 80, 7}, {16}, {23, 75, -1}, {26, 85, 2});
    LANE(V_KICK, 16, 0, {0}, {2, 65}, {10, 95}, {11, 55, 0, 0, 0, COND_2OF2});
    LANE(V_SNARE, 16, 0, {4}, {7, 38}, {9, 32, 0, 70}, {12}, {14, 55, 0, 0, 0, COND_4OF4}, {15, 34, 0, 0, 0, COND_2OF2});
    LANE(V_PERC, 7, 0, {0, 85, 7}, {3, 80, 6}, {5, 55, 2, 75});
    song.comp[V_PERC] = COMP_AVOID, song.comp_with[V_PERC] = 3; /* SNARE */
    LANE(V_HAT, 12, 0, {2, 60}, {6, 75}, {10, 65}, {11, 30, 0, 50});
    slot_save(1);
    /* C: only weight and echoes. The rim nine steps round, the bells in fives of triplets */
    song.comp[V_PERC] = song.comp_with[V_PERC] = 0;
    LANE(V_SUB, 32, 0, {0}, {16, 90, 2}, {30, 70, -1});
    LANE(V_KICK, 16, 0, {0}, {10, 80}, {13, 55, 0, 0, 0, COND_2OF2});
    LANE(V_SNARE, 9, 0, {4, 85}, {7, 34, 0, 75});
    LANE(V_PERC, 10, 1, {2, 85, 6}, {7, 60, 11, 80});
    LANE(V_HAT, 16, 0, {6, 60}, {14, 60});
    slot_save(2);
    /* D: a deep four to the bar, the SUB between, metal in thirteen keeping out of the kick's way: 0 7 6 12 */
    LANE(V_SUB, 32, 0, {2}, {6, 75}, {11, 90, 4}, {18}, {22, 75}, {27, 80, 6}, {30, 85, -1});
    LANE(V_KICK, 16, 0, {0}, {4, 85}, {8}, {12, 85}, {15, 55, 0, 0, 0, COND_2OF2});
    LANE(V_SNARE, 16, 0, {4}, {7, 30, 0, 65}, {9, 32, 0, 60}, {12}, {15, 40, 0, 0, 4, COND_4OF4});
    LANE(V_PERC, 13, 0, {2, 90}, {5, 55, 7, 80}, {7, 80, 6}, {10, 80, 12});
    song.comp[V_PERC] = COMP_AVOID, song.comp_with[V_PERC] = 2; /* KICK */
    LANE(V_HAT, 16, 0, {2, 75}, {3, 30, 0, 50}, {6, 80}, {10, 75}, {11, 36}, {14, 80});
    slot_save(3);
    /* the patterns four bars each; their kits, three bars with the rim dry and the fourth with it in echoes, C all in them */
    static const uint8_t kits[][2] = {{4, 3}, {5, 1}, {6, 3}, {7, 1}, {5, 4}, {8, 3}, {9, 1}};
    for (int i = 0; i < 4; i++)
        song.chain_slot[i] = (uint8_t)(i + 1), song.chain_bars[i] = 4;
    for (int i = 0; i < (int)(sizeof kits / sizeof kits[0]); i++)
        song.kchain_kit[i] = kits[i][0], song.kchain_bars[i] = kits[i][1];
    slot_load(0), kit_load(3);
    song.song_mode = 1;
    song.morph_to = 2; /* at 0: a morph is one press away */
}
#pragma GCC diagnostic pop

/* the step lanes of a pattern as loaded: in range, their cells following them (call after sanitize_cell) */
static void sanitize_steps(StepLanes *t, Cell cell[NV][NROW])
{
    for (int v = 0; v < NV; v++) {
        t->seq[v] = !!t->seq[v];
        for (int r = 0; r < NROW && t->seq[v]; r++)
            step_sync(&cell[v][r], t->mask[v][r]);
        for (int i = 0; i < MAX_STEPS; i++) {
            StepLock *k = &t->lock[v][i];
            if (k->pitch)
                k->pitch = (uint8_t)clampi(k->pitch, LOCK_PITCH0 - LOCK_PITCH_MAX, LOCK_PITCH0 + LOCK_PITCH_MAX);
            k->drop = (uint8_t)clampi(k->drop, 0, 95);
            k->skip = (uint8_t)clampi(k->skip, 0, 95);
            k->roll = (uint8_t)clampi(k->roll, 0, LOCK_OFF + NROLL_LOCK);
            k->cond = (uint8_t)clampi(k->cond, 0, NCOND - 1);
        }
    }
}

static void sanitize_fmx(int x[NFM][NFMX])
{
    for (int v = 0; v < NFM; v++)
        for (int i = 0; i < NFMX; i++)
            x[v][i] = clampi(x[v][i], fmx_params[i].min, fmx_params[i].max);
}

static void sanitize_mover(int v, Mover *m)
{
    m->shape = (uint8_t)clampi(m->shape, 0, NSHAPE - 1);
    m->rate = (uint8_t)clampi(m->rate, 0, NRATE - 1);
    m->target = (uint8_t)clampi(m->target, 0, move_targets(v) - 1);
    m->depth = (int8_t)clampi(m->depth, -100, 100);
    m->off = m->off == 1;
}
static void sanitize_moves(Mover mv[NV][NMOVE])
{
    for (int v = 0; v < NV; v++)
        for (int k = 0; k < NMOVE; k++)
            sanitize_mover(v, &mv[v][k]);
}

/* a name as brickio's pop-up gives them, whatever the file has */
static void clean_name(char *nm, int used)
{
    int end = 0;
    while (used && end < KIT_NAME - 1 && nm[end] > ' ' && nm[end] < 127)
        end++;
    memset(nm + end, 0, KIT_NAME - (size_t)end);
}

static void sanitize_cell(Cell *c)
{
    c->on = !!c->on;
    c->steps = clampi(c->steps, 1, MAX_STEPS);
    c->hits = clampi(c->hits, 1, c->steps);
    c->rot %= c->steps;
}

/* an older save is a prefix of the current layout: keep the defaults for
 * everything after it */
static void fill_defaults(Song *s, size_t from)
{
    Song d = song;
    song_default();
    memcpy((char *)s + from, (char *)&song + from, sizeof *s - from);
    song = d;
    s->magic = SONG_MAGIC;
}

/* an older save, spread out into today's layout: so many pattern slots and kits (those past today's left out), and row FM extras a voice (n of them
 * kept). What follows the save's end is as it was. The size it has now, or 0: not a save's */
static size_t widen(Song *s, size_t got, int row, int n, int slots, int kits)
{
    static Song old; /* (the UI thread's only) */
    old = *s;
#define KITS(f) {offsetof(Song, f), NKIT, (size_t)kits, sizeof s->f[0], sizeof s->f[0], sizeof s->f[0]}
#define SLOTS(f) {offsetof(Song, f), NSLOT, (size_t)slots, sizeof s->f[0], sizeof s->f[0], sizeof s->f[0]}
    const size_t ex = NFMX * sizeof(int), o = (size_t)row * sizeof(int), k = (size_t)n * sizeof(int);
    const struct { size_t at, now, was, each, each_was, keep; } f[] = {
        SLOTS(slot_cell), SLOTS(slot_mute), SLOTS(slot_used),
        KITS(kit_param), KITS(kit_hat_x), KITS(kit_vol), KITS(kit_pan), KITS(kit_drive), KITS(kit_master_drive), KITS(kit_used),
        KITS(kit_send), {offsetof(Song, fm_x), NFM, NFM, ex, o, k}, {offsetof(Song, kit_fm_x), NKIT * NFM, (size_t)kits * NFM, ex, o, k},
        SLOTS(slot_st), KITS(kit_mv), KITS(kit_name), SLOTS(slot_rate), SLOTS(slot_comp), SLOTS(slot_comp_with)};
#undef KITS
#undef SLOTS
    const char *from = (const char *)&old;
    char *to = (char *)s;
    size_t at = 0;
    for (size_t i = 0; i < sizeof f / sizeof *f; i++) {
        size_t gap = f[i].at - at, len = f[i].was * f[i].each_was;
        if (got <= gap) {
            memcpy(to + at, from, got);
            return at + got;
        }
        memcpy(to + at, from, gap);
        from += gap, got -= gap, at = f[i].at;
        if (got < len)
            return 0;
        memset(to + at, 0, f[i].now * f[i].each);
        for (size_t j = 0; j < f[i].was && j < f[i].now; j++)
            memcpy(to + at + j * f[i].each, from + j * f[i].each_was, f[i].keep);
        from += len, got -= len, at += f[i].now * f[i].each;
    }
    if (got > sizeof *s - at)
        return 0;
    memcpy(to + at, from, got);
    return at + got;
}

int song_load(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return 0;
    static unsigned char raw[sizeof(Song) + 1]; /* (the UI thread's only) */
    size_t got = fread(raw, 1, sizeof raw, f);
    fclose(f);
    return song_take(raw, got);
}

/* a song as it may be in a file, every setting in its range */
void song_fit(Song *x)
{
    for (int v = 0; v < NV; v++) {
        for (int r = 0; r < NROW; r++)
            sanitize_cell(&x->cell[v][r]);
        for (int p = 0; p < NPARAM; p++)
            x->param[v][p] = clampi(x->param[v][p], param_def(v, p)->min, param_def(v, p)->max);
        x->vol[v] = clampi(x->vol[v], 0, 100);
        x->mute[v] = !!x->mute[v];
        x->solo[v] = !!x->solo[v];
    }
    x->master = clampi(x->master, 0, 100);
    if (!(x->bpm >= 40.f && x->bpm <= 250.f))
        x->bpm = 124.f;
    x->sweep_rate = clampi(x->sweep_rate, 0, NSWEEP - 1);
    for (int i = 0; i < NFXSLOT; i++) {
        FxSlot *f = &x->fx[i];
        f->type = clampi(f->type, 0, NFXT - 1);
        f->p1 = clampi(f->p1, fx_types[f->type].p[0].min, fx_types[f->type].p[0].max);
        f->p2 = clampi(f->p2, fx_types[f->type].p[1].min, fx_types[f->type].p[1].max);
        f->mix = clampi(f->mix, 0, 100);
    }
    x->out_mode = clampi(x->out_mode, 0, 1);
    x->clk_side = clampi(x->clk_side, 0, 1);
    x->clk_ppqn = clampi(x->clk_ppqn, 0, NPPQN - 1);
    x->clk_width = clampi(x->clk_width, 1, 20);
    for (int v = 0; v < NV; v++) {
        x->pan[v] = clampi(x->pan[v], -100, 100);
        x->drive[v] = clampi(x->drive[v], 0, 100);
    }
    x->master_drive = clampi(x->master_drive, 0, 100);
    for (int i = 0; i < NHATX; i++)
        x->hat_x[i] = clampi(x->hat_x[i], 0, 100);
    for (int i = 0; i < NSLOT; i++) {
        x->slot_used[i] = !!x->slot_used[i];
        for (int v = 0; v < NV; v++) {
            x->slot_mute[i][v] = !!x->slot_mute[i][v];
            for (int r = 0; r < NROW; r++)
                sanitize_cell(&x->slot_cell[i][v][r]);
        }
    }
    for (int i = 0; i < NCHAIN; i++) {
        x->chain_slot[i] = clampi(x->chain_slot[i], 0, NSLOT);
        x->chain_bars[i] = clampi(x->chain_bars[i], 1, CHAIN_REP);
        x->kchain_kit[i] = clampi(x->kchain_kit[i], 0, NKIT);
        x->kchain_bars[i] = clampi(x->kchain_bars[i], 1, CHAIN_REP);
    }
    x->song_mode = !!x->song_mode;
    for (int k = -1; k < NKIT; k++)
        for (int v = 0; v < NV; v++) {
            uint8_t *w = k < 0 ? &x->wear[v] : &x->kit_wear[k][v], *d = k < 0 ? &x->deep[v] : &x->kit_deep[k][v];
            *w = (*w & 15) < 1 || (*w & 15) > NTIMB ? 0 : (uint8_t)((*w & 15) | clampi(*w >> 4, 1, 3) << 4);
            *d = (uint8_t)(clampi(*d & 15, 0, 4) | (*d >> 4 < NTAIL ? *d & 0xf0 : 0));
        }
    memset(x->wear_pad, 0, sizeof x->wear_pad);
    memset(x->kchain_pad, 0, sizeof x->kchain_pad);
    x->name[SONG_NAME - 1] = 0;
    if (strchr(x->name, '/') || x->name[0] == '.') /* (it is a file's name) */
        x->name[0] = 0;
    memset(x->name + strlen(x->name), 0, SONG_NAME - strlen(x->name));
    x->sync_mode = clampi(x->sync_mode, 0, NSYNCMODE - 1);
    for (int k = 0; k < NKIT; k++) {
        x->kit_used[k] = !!x->kit_used[k];
        clean_name(x->kit_name[k], x->kit_used[k]);
        for (int v = 0; v < NV; v++) {
            for (int p = 0; p < NPARAM; p++)
                x->kit_param[k][v][p] = clampi(x->kit_param[k][v][p], param_def(v, p)->min, param_def(v, p)->max);
            x->kit_vol[k][v] = clampi(x->kit_vol[k][v], 0, 100);
            x->kit_pan[k][v] = clampi(x->kit_pan[k][v], -100, 100);
            x->kit_drive[k][v] = clampi(x->kit_drive[k][v], 0, 100);
            x->kit_send[k][v] = clampi(x->kit_send[k][v], 0, 100);
        }
        for (int i = 0; i < NHATX; i++)
            x->kit_hat_x[k][i] = clampi(x->kit_hat_x[k][i], 0, 100);
        x->kit_master_drive[k] = clampi(x->kit_master_drive[k], 0, 100);
    }
    for (int v = 0; v < NV; v++)
        x->send[v] = clampi(x->send[v], 0, 100);
    x->verb_type = clampi(x->verb_type, 0, NVERB - 1);
    x->verb_time = clampi(x->verb_time, 0, 100);
    x->verb_tone = clampi(x->verb_tone, 0, 100);
    x->midi_mode = clampi(x->midi_mode, 0, NMIDIMODE - 1);
    x->midi_clock_only = !!x->midi_clock_only;
    x->in_route = clampi(x->in_route, 0, NINROUTE - 1);
    x->in_target = clampi(x->in_target, 0, NINTARGET - 1);
    x->in_depth = clampi(x->in_depth, 0, 100);
    x->in_gain = clampi(x->in_gain, IN_GAIN_MIN, IN_GAIN_MAX);
    for (int v = 0; v < NV; v++) {
        x->in_src[v] = v == V_HAT ? 0 : clampi(x->in_src[v], 0, NINSRC - 1);
        x->in_vtarget[v] = clampi(x->in_vtarget[v], 0, NINTARGET - 1);
        x->in_vdepth[v] = clampi(x->in_vdepth[v], 0, 100);
    }
    sanitize_fmx(x->fm_x);
    for (int k = 0; k < NKIT; k++)
        sanitize_fmx(x->kit_fm_x[k]);
    sanitize_moves(x->mv);
    for (int k = 0; k < NKIT; k++)
        sanitize_moves(x->kit_mv[k]);
    for (int v = 0; v < NV; v++)
        for (int i = 0, end = 0; i < NMY; i++) {
            MySound *m = &x->my[v][i];
            clean_name(m->name, !end);
            end |= !m->name[0];
            if (end) {
                memset(m, 0, sizeof *m);
                continue;
            }
            for (int p = 0; p < NPARAM; p++)
                m->param[p] = clampi(m->param[p], param_def(v, p)->min, param_def(v, p)->max);
            for (int k = 0; k < NFMX; k++)
                m->x[k] = v != V_HAT ? clampi(m->x[k], fmx_params[k].min, fmx_params[k].max) : k < NHATX ? clampi(m->x[k], 0, 100) : 0;
            sanitize_mover(v, &m->mv[0]), sanitize_mover(v, &m->mv[1]);
        }
    x->morph_to = clampi(x->morph_to, 0, NKIT);
    x->morph = clampi(x->morph, 0, 100);
    sanitize_steps(&x->st, x->cell);
    for (int i = 0; i < NSLOT; i++)
        sanitize_steps(&x->slot_st[i], x->slot_cell[i]);
    for (int i = -1; i < NSLOT; i++)
        for (int v = 0; v < NV; v++) {
            int8_t *r = i < 0 ? &x->rate[v] : &x->slot_rate[i][v];
            *r = (int8_t)clampi(*r, RATE_SLOW, RATE_FAST);
            uint8_t *c = i < 0 ? &x->comp[v] : &x->slot_comp[i][v], *w = i < 0 ? &x->comp_with[v] : &x->slot_comp_with[i][v];
            *c = *c < NCOMP ? *c : COMP_OFF;
            *w = *w < NV - 1 ? *w : 0;
        }
}

int song_take(const void *data, size_t got)
{
    static Song s; /* (the UI thread's only) */
    if (got < sizeof s.magic || got > sizeof s)
        return 0; /* (every older save is shorter than today's) */
    s = song;
    memcpy(&s, data, got);
    if (s.magic >= SONG_MAGIC_V1 && s.magic <= SONG_MAGIC_V19) { /* (a test build's six FM extras: its sixth, ATTACK, is gone) */
        int row = s.magic == SONG_MAGIC_V13 ? 6 : s.magic <= SONG_MAGIC_V15 ? 7 : NFMX;
        got = widen(&s, got, row, row == 6 ? FX_MICRO : row, s.magic == SONG_MAGIC_V19 ? 16 : 8, s.magic >= SONG_MAGIC_V18 ? 32 : 8);
    }
    if (got == SONG_V1_SIZE && s.magic == SONG_MAGIC_V1)
        fill_defaults(&s, SONG_V1_SIZE);
    else if (got == SONG_V3_SIZE && (s.magic == SONG_MAGIC_V2 || s.magic == SONG_MAGIC_V3)) {
        /* v0.0.2 had four PPQN choices; its index 3 (24 PPQN) moved to 5 */
        if (s.magic == SONG_MAGIC_V2 && s.clk_ppqn == 3)
            s.clk_ppqn = 5;
        fill_defaults(&s, SONG_V3_SIZE);
    }
    else if (got == SONG_V4_SIZE && s.magic == SONG_MAGIC_V4)
        fill_defaults(&s, SONG_V4_SIZE);
    else if (got == SONG_V5_SIZE && s.magic == SONG_MAGIC_V5)
        fill_defaults(&s, SONG_V5_SIZE);
    else if (got == SONG_V6_SIZE && s.magic == SONG_MAGIC_V6)
        fill_defaults(&s, SONG_V6_SIZE);
    else if (got == SONG_V7_SIZE && s.magic == SONG_MAGIC_V7)
        fill_defaults(&s, SONG_V7_SIZE);
    else if (got == SONG_V8_SIZE && s.magic == SONG_MAGIC_V8)
        fill_defaults(&s, SONG_V8_SIZE);
    else if (got == SONG_V9_SIZE && s.magic == SONG_MAGIC_V9)
        fill_defaults(&s, SONG_V9_SIZE);
    else if (got == SONG_V10_SIZE && s.magic == SONG_MAGIC_V10)
        fill_defaults(&s, SONG_V10_SIZE);
    else if (got == SONG_V11_SIZE && s.magic == SONG_MAGIC_V11)
        fill_defaults(&s, SONG_V11_SIZE);
    else if (got == SONG_V12_SIZE && s.magic == SONG_MAGIC_V12)
        fill_defaults(&s, SONG_V12_SIZE);
    else if (got == SONG_V14_SIZE && (s.magic == SONG_MAGIC_V13 || s.magic == SONG_MAGIC_V14))
        fill_defaults(&s, SONG_V14_SIZE);
    else if (got == SONG_V16_SIZE && (s.magic == SONG_MAGIC_V15 || s.magic == SONG_MAGIC_V16))
        fill_defaults(&s, SONG_V16_SIZE);
    else if (got == SONG_V17_SIZE && s.magic == SONG_MAGIC_V17)
        fill_defaults(&s, SONG_V17_SIZE);
    else if ((got == SONG_V18A_SIZE || got == SONG_V19A_SIZE) && s.magic == SONG_MAGIC_V18) {
        if (got == SONG_V19A_SIZE && s.kchain_pad[0]) /* (the kit chain's own switch) */
            s.song_mode = 1;
        fill_defaults(&s, got);
    }
    else if (got == SONG_V19A_SIZE && s.magic == SONG_MAGIC_V19)
        fill_defaults(&s, SONG_V19A_SIZE);
    else if (got == SONG_V20_SIZE && s.magic == SONG_MAGIC_V20)
        fill_defaults(&s, SONG_V20_SIZE);
    else if (got != sizeof s || s.magic != SONG_MAGIC)
        return 0;
    song_fit(&s);
    live.cur_slot = -1;
    live.cur_kit = -1;
    chain_pos = chain_bar = 0;
    chain_fresh = 1;
    kc_pos = kc_bar = kc_kit = live.kchain_pos = live.kchain_bar = 0;
    kc_fresh = 1;
    song = s;
    return 1;
}

int song_write(const Song *s, const char *path)
{
    SafeFile sf;
    FILE *f = safe_open(&sf, path);
    if (f)
        fwrite(s, sizeof *s, 1, f); /* (safe_close sees a write that failed) */
    return safe_close(&sf, 1);
}

int song_save(const char *path) { return song_write(&song, path); }

void engine_init(int sample_rate)
{
    sr = (float)sample_rate;
    live.fx_src = -1;
    live.cur_slot = -1;
    live.cur_kit = -1;
    for (int i = 0; i <= SIN_N; i++)
        sintab[i] = sinf(TWO_PI * i / SIN_N);
    make_waves();
    gen_builtin_samples();
    rng = 0x9e3779b9u;
    sps = sr * 15.f / song.bpm;
    for (int v = 0; v < NV; v++)
        set_pan(&vox[v], def_pan[v] / 100.f), vox[v].lv = vox[v].m_rate = 1.f;
}
