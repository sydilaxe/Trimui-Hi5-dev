/* HI5 audio engine: 5 voices (4 FM percussion + micro-loop hats), Euclidean
 * sequencer, punch-in FX, a tempo-synced master filter and an optional
 * mono + clock-pulse output. */
#pragma once
#include <stddef.h>
#include <stdint.h>
#include "motion.h"
#include "sync.h" /* brickio's Wi-Fi sync: SYNC_OFF, SYNC_AUTO, SYNC_LEAD, SYNC_FOLLOW */

/* the app offers any release newer than this. Release builds set it from the tag
 * (make VERSION=x.y.z, which CI does); this is the version of a plain build. */
#ifndef HI5_VERSION
#define HI5_VERSION "1.1.1"
#endif

#define NV 5
#define NROW 3
#define NPARAM 9
#define MAX_STEPS 32    /* a step lane's longest row */
#define EUCLID_STEPS 16 /* the longest a Euclidean cell is made (the dice, the MIDI CCs) */
#define MAX_SAMPLES 24
#define NSWEEP 4
#define NFXSLOT 4 /* R2 + up / down / left / right */
#define NPPQN 7
#define NSLOT 24  /* pattern memory slots A..X */
#define NCHAIN 16 /* song chain entries */
#define SONG_NAME 28 /* a song's name and its end: brickio's name pop-up gives 24 characters at most */
#define CHAIN_REP 16 /* an entry's most repeats */
#define KIT_NAME 28 /* a kit's name with its end: a multiple of 4 */
#define NKIT 24   /* kit memory slots: synth params + mix balance */
#define SLOT_ROW 6 /* on the SONG page, six across and four down each */
#define KIT_ROW 6
#define NMY 16    /* sounds of one's own a voice */
#define NHATX 2   /* extra hat params after the shared NPARAM */
#define NFM 4     /* the FM voices: SUB, KICK, SNARE, PERC */
#define NFMX 11   /* TrimUI: extra FM params after the shared NPARAM */

enum { V_SUB, V_KICK, V_SNARE, V_PERC, V_HAT };
enum { ROW_HIT, ROW_STUT, ROW_GLITCH };
enum { TRIG_HIT = 1, TRIG_STUT = 2, TRIG_GLITCH = 4, TRIG_HAND = 8 /* struck, not the beat's */ };
/* punch-in effect types; the first three replay the output buffer and are
 * exclusive (latest press wins), the others are inserts that stack */
enum { FXT_REPEAT, FXT_TAPESTOP, FXT_REVERSE, FXT_CRUSH, FXT_GATE, FXT_DELAY, FXT_GRAIN, NFXT };
enum { OUT_STEREO, OUT_MONO_CLOCK };
#define NSYNCMODE (SYNC_FOLLOW + 1) /* song.sync_mode */
enum { VERB_DIGITAL, VERB_SPRING, NVERB };

/* FM voice params (the SUB voice has DRIVE in the NOISE slot) */
enum { P_TUNE, P_RATIO, P_INDEX, P_DECAY, P_SWEEP, P_FEEDBK, P_NOISE, P_STUT, P_GLITCH };
#define P_DRIVE P_NOISE
/* hat voice params (P_DECAY, P_STUT, P_GLITCH shared with FM) */
enum { H_SAMPLE = 0, H_START = 1, H_LOOP = 2, H_PITCH = 4, H_TONE = 5, H_DRIFT = 6 };
/* hat extras live in Song.hat_x and are addressed as params NPARAM.. */
enum { HX_RESO, HX_SHINE };
/* FM extras (TrimUI) live in Song.fm_x and are addressed the same way. All 0 is the Miyoo's two-operator voice, sample
 * for sample:
 *   ALGO    how the operators are wired (ALG_*)
 *   RATIO2  the second modulator's (or carrier's) ratio, in every ALGO but 2-OP
 *   C.WAVE  the carriers' waveform (WAVE_*), M.WAVE the modulators'
 *   M.DEC   the index envelope's length against the voice's: below 0 a click of brightness, above 0 bright to the end
 *   MICRO   the hit is a string of grains, so many to a 16th (micro_div), each one struck afresh; the voice's GLITCH
 *           pulls their spacing off the grid by simple ratios, leaves some out and moves others to notes in tune with it. SUB's
 *           low end carries on whole under the grains: only its brightness and the keys are struck again
 *   CLICK   a typewriter's key at the front of the hit and of every grain, and its fall back after */
enum { FX_ALGO, FX_RATIO2, FX_CWAVE, FX_MWAVE, FX_MDEC, FX_MICRO, FX_CLICK, FX_SNAP, FX_BY, FX_AMT, FX_SCAN };
#define NMICRO 13 /* OFF, then 2 to 64 grains a 16th */
/*   2-OP   M > C                        STACK  M2 > M > C
 *   TWIN   M and M2 > C                 PAIR   M > two carriers, the second at RATIO2
 *   RING   M > C, times an operator at RATIO2
 *   LOOP   C > M2 > M > C, round and round (growls, breaks up)
 *   METAL  M > four carriers spread by RATIO2
 *   S+H    M and a random value held at RATIO2 > C (grit, air)
 *   GLASS  M > four partials spaced as a struck bar's from RATIO2 up, the higher the sooner gone
 *   RESO   a fundamental and a resonance RATIO2 times above it, restarted every cycle, that INDEX sweeps down */
enum { ALG_2OP, ALG_STACK, ALG_TWIN, ALG_PAIR, ALG_RING, ALG_LOOP, ALG_METAL, ALG_SH, ALG_GLASS, ALG_RESO, NALGO };
enum { WAVE_SINE, WAVE_HALF, WAVE_RECT, WAVE_PULSE, WAVE_DOUBLE, WAVE_TRI, WAVE_SAW, WAVE_SQUARE, NWAVE };

typedef struct {
    uint8_t on, steps, hits, rot;
} Cell;

typedef struct {
    const char *name;
    int min, max;
} ParamDef;

typedef struct {
    int type, p1, p2, mix;
} FxSlot;

/* the step sequencer (TrimUI, as Columbia Street's): each voice (lane) is Euclidean or, with seq set, plays the steps
 * set one by one in mask (bit i = step i of the row, before its rotation); its cells' hits and on then follow the
 * steps (cell_step_sync). A step lane's HIT steps each have locks, all 0 (none) to start with:
 *   pitch  LOCK_PITCH0 + semitones, added to TUNE (the hat's PITCH)
 *   drop   how much softer, in %: LEVEL shows 100 - drop
 *   skip   the chance, in %, that the step is left out (its STUT and GLCH too): CHANCE shows 100 - skip
 *   roll   LOCK_OFF no stutter there; LOCK_OFF + 1 + i: x2, x3, x4, x6, x8 (i 0-4), whatever the STUT cell
 *   cond   when it plays (COND_*): on some passes of the row, on the first since START or on all the others */
typedef struct {
    uint8_t pitch, drop, skip, roll, cond;
} StepLock;
#define LOCK_PITCH0 64
#define LOCK_PITCH_MAX 24
#define LOCK_OFF 1
#define NROLL_LOCK 5
enum { COND_NONE, COND_1OF2, COND_2OF2, COND_1OF3, COND_2OF3, COND_3OF3, COND_1OF4, COND_2OF4, COND_3OF4, COND_4OF4,
       COND_FIRST, COND_NOTFIRST, NCOND };
extern const char *const cond_names[NCOND];
extern const int lock_rolls[NROLL_LOCK];
typedef struct {
    uint32_t mask[NV][NROW];
    uint8_t seq[NV];
    StepLock lock[NV][MAX_STEPS]; /* by the step's bit in mask[v][ROW_HIT] */
} StepLanes;

/* a voice's sound kept under a name: all its SYNTH page has for it. x its FM extras, or the hat's */
typedef struct {
    char name[KIT_NAME];
    int param[NPARAM], x[NFMX];
    Mover mv[NMOVE];
} MySound;

/* Everything the user edits; saved to disk as-is. Fields from sweep_rate
 * back form the v0.0.1 save layout, so new fields go at the end. */
typedef struct {
    uint32_t magic;
    Cell cell[NV][NROW];
    int param[NV][NPARAM];
    int vol[NV];
    uint8_t mute[NV], solo[NV];
    int master;
    float bpm;
    int sweep_rate;
    /* v0.0.2 */
    FxSlot fx[NFXSLOT];
    int out_mode, clk_side, clk_ppqn, clk_width;
    /* v0.0.5 */
    int pan[NV], drive[NV], master_drive;
    /* v0.0.6 */
    int hat_x[NHATX];
    Cell slot_cell[NSLOT][NV][NROW];
    uint8_t slot_mute[NSLOT][NV];
    uint8_t slot_used[NSLOT];
    uint8_t chain_slot[NCHAIN]; /* 0 = end of chain, 1..NSLOT = slot */
    uint8_t chain_bars[NCHAIN]; /* how many times it plays: bars, 1..CHAIN_REP */
    int song_mode;
    /* v0.0.7 */
    int sync_mode;
    /* v0.0.8 */
    int kit_param[NKIT][NV][NPARAM];
    int kit_hat_x[NKIT][NHATX];
    int kit_vol[NKIT][NV], kit_pan[NKIT][NV], kit_drive[NKIT][NV], kit_master_drive[NKIT];
    uint8_t kit_used[NKIT];
    /* v0.0.9 */
    int send[NV];            /* reverb send per voice, 0..100 */
    int verb_type, verb_time; /* VERB_DIGITAL / VERB_SPRING, decay 0..100 */
    int kit_send[NKIT][NV];
    /* v0.0.10 */
    int verb_tone; /* loop lowpass, 0 dark .. 100 bright */
    /* v0.0.11 (TrimUI): MIDI clock over USB (MIDI_*), the device's like the
     * Wi-Fi sync mode; midi_clock_only: follow the clock's tempo (and over the
     * Brick link, its bar) but not START, STOP, CONTINUE or song position */
    int midi_mode, midi_clock_only;
    /* v0.0.12 (TrimUI): the audio input (through brickio) as a signal into the FM voices:
     * in_route IN_OFF, IN_ALL (SUB, KICK, SNARE and PERC) or one of them; in_target
     * what it modulates; in_depth 0..100; in_gain the input's trim in dB */
    int in_route, in_target, in_depth, in_gain;
    /* v0.0.13 (TrimUI, brickio 0.7.2): with MULTICHANNEL on (routing.txt, mcroute.h), in place of
     * in_route / in_target / in_depth: each FM voice's own modulator, in_src (0 off, 1-8 an input's
     * mono channel, 9-12 an input's pair, 13-16 another voice: SUB, KICK, SNARE, PERC; the hat's
     * unused), what it modulates (in_vtarget) and how much (in_vdepth 0..100) */
    int in_src[NV], in_vtarget[NV], in_vdepth[NV];
    /* v0.0.14 (TrimUI): the FM extras (FX_*), and in the kits; the step sequencer, and in the pattern slots.
     * All 0 in older songs: the two-operator voice and the Euclidean sequencer */
    int fm_x[NFM][NFMX];
    int kit_fm_x[NKIT][NFM][NFMX];
    StepLanes st, slot_st[NSLOT];
    /* TrimUI, MOTION: each voice's modulators, and in the kits; the kit the sounds and the mix are blended into (1 to
     * NKIT, 0 none; an empty one is none) and how far, 0..100. All 0 in older songs */
    Mover mv[NV][NMOVE], kit_mv[NKIT][NV][NMOVE];
    int morph_to, morph;
    /* TrimUI: the kits' names, "" for none (A-Z, 0-9 and '-', as brickio's name pop-up gives them) */
    char kit_name[NKIT][KIT_NAME];
    /* TrimUI: how fast each voice's lanes go, HIT, STUT and GLCH together, Euclidean or steps, and in the pattern slots:
     * lane_rate_names from a 16th a step (0, all of older songs), slower below 0 and faster above */
    int8_t rate[NV], slot_rate[NSLOT][NV];
    /* TrimUI: each voice's COMP (COMP_*), and the drum it listens to: comp_drum of its number here, so 0 is one too. In the
     * pattern slots as well */
    uint8_t comp[NV], comp_with[NV], slot_comp[NSLOT][NV], slot_comp_with[NSLOT][NV];
    /* TrimUI: each voice's own sounds, saved by name: the first ones with a name are used */
    MySound my[NV][NMY];
    /* TrimUI, the kit chain: a ring of kits (0 the end, 1 to NKIT) and how many times each plays, going round by itself
     * beside the pattern chain, whatever its length. Both play while song_mode is on */
    uint8_t kchain_kit[NCHAIN], kchain_bars[NCHAIN], kchain_pad[4];
    /* TrimUI: the song's own name, that of its file in songs/ (ui_songs.c), or "" */
    char name[SONG_NAME];
    /* TrimUI: PLAY's sounds kept with a drum's (kit_keep): the timbre (its number from 1, + 16 x its rank), heard while MICRO
     * is on (the hat: LOOP), as its settings are among the drum's own; and how deep it was held (as live.journey), + 16 x the
     * effect that was on it (TAIL_*) */
    uint8_t wear[NV], deep[NV], kit_wear[NKIT][NV], kit_deep[NKIT][NV], wear_pad[2];
} Song;
/* COMP, after Jaffedrone's: a drum listens to another's HIT row, as it is set (not its COMP, CHANCE or COND; muted or off
 * it isn't heard). What it would play together with a hit of that row it leaves out (AVOID), or a HIT moves to the nearest
 * free step of its own row, with its locks, STUT and GLCH, and is only left out when there is none (GAPS) */
enum { COMP_OFF, COMP_AVOID, COMP_GAPS, NCOMP };
extern const char *const comp_names[NCOMP];
int comp_drum(int v, int with); /* with 0..NV-2: the other drums, from the next one round */
/* one pass of voice v's HIT row as COMP leaves it: from[i] the step whose hit plays on step i, or -1; the bits: steps
 * whose hit is left out */
uint32_t comp_row(int v, int pass, signed char from[MAX_STEPS]);
#define RATE_SLOW (-5)
#define RATE_FAST 3
#define NLRATE (RATE_FAST - RATE_SLOW + 1)
extern const char *const lane_rate_names[NLRATE]; /* [rate - RATE_SLOW] */

/* where the audio input goes: nowhere, every FM voice, or one (the hat is a
 * sampler, not FM, so it never takes it) */
enum { IN_OFF, IN_ALL, IN_SUB, IN_KICK, IN_SNARE, IN_PERC, NINROUTE };
#define NINSRC 17     /* Song.in_src's choices: mcroute.h's MCR_NSRC */
#define INSRC_VOICE 13 /* in_src 13-16: voice 0-3's own sound, one frame behind for itself and those after it */
/* what the input modulates in each voice it reaches:
 *   CARRIER    the carrier's phase, beside the voice's own modulator
 *   MODULATOR  the modulator's phase, so it comes through the voice's INDEX
 *   INDEX      the FM index, opened by the input's level (an envelope follower)
 *   PITCH      the carrier's frequency, up and down with the input (audio-rate FM) */
/*   RATIO      the modulator's ratio, opened by the input's level towards the next harmonic step
 *   FEEDBACK   the modulator's self-feedback, opened by the input's level (pure tone to grit) */
enum { INT_CARRIER, INT_MODULATOR, INT_INDEX, INT_PITCH, INT_RATIO, INT_FEEDBACK, NINTARGET };
#define IN_GAIN_MIN -24
#define IN_GAIN_MAX 24

/* the MIDI clock: AUTO sends it and follows one that comes in, SEND always
 * sends it and ignores one coming in, FOLLOW only follows, OFF neither (CCs
 * still come in). AUTO is 0, what older songs have */
enum { MIDI_AUTO, MIDI_SEND, MIDI_FOLLOW, MIDI_OFF, NMIDIMODE };

#define SONG_V1_SIZE offsetof(Song, fx)
#define SONG_V3_SIZE offsetof(Song, pan)
#define SONG_V4_SIZE offsetof(Song, hat_x)
#define SONG_V5_SIZE offsetof(Song, sync_mode)
#define SONG_V6_SIZE offsetof(Song, kit_param)
#define SONG_V7_SIZE offsetof(Song, send)
#define SONG_V8_SIZE offsetof(Song, verb_tone)
#define SONG_V9_SIZE offsetof(Song, midi_mode)
#define SONG_V10_SIZE offsetof(Song, in_route)
#define SONG_V11_SIZE offsetof(Song, in_src)
#define SONG_V12_SIZE offsetof(Song, fm_x)
/* from here on (and SONG_V7_SIZE to it) these are places in today's layout: older saves had eight kits and fewer FM extras,
 * and song_load spreads them out first */
#define SONG_V14_SIZE offsetof(Song, mv)
#define SONG_V16_SIZE offsetof(Song, kit_name)
#define SONG_V17_SIZE offsetof(Song, rate)
#define SONG_V20_SIZE offsetof(Song, wear)
#define SONG_V19A_SIZE offsetof(Song, name) /* test builds only: before the name */
#define SONG_V18A_SIZE offsetof(Song, kchain_kit) /* test builds only: before the kit chain */

#define BY_INPUT (NV + 1) /* FM.BY's last choice, after the drums: the audio input */

typedef struct {
    float *data;
    int len;
    char name[12];
} Sample;

/* What the PLAY page does to the beat as it plays (TrimUI); off again, all is as it was. The mutators:
 *   TRADE    each voice plays another's rhythm, a different one every half bar
 *   LIMP     loops the steps from where it came on in uneven lengths: 3, 5, 2, 7
 *   MIRROR   each bar's first half, then the same backwards
 *   SPILL    a fill that gets busier the longer it is on
 *   KEYS     every drum struck by a key, short and ticking
 *   MELT     pitch sinks a semitone a step, long and growling
 *   SHATTER  glass, in fast grains off the grid
 *   SWAP     every hit takes another of its voice's ready-made sounds
 *   (THIN to ALONE: README's table of them)
 *   APART    each drum goes round the bar's opening in a length of its own (apart_len)
 *   RUSH     the bar starts slowly and hurries to its end
 *   ANSWER   the low drums have the bar's first half, the high ones answer with their rhythm
 * then the textures of the buttons held (TX_*, bits from NPERF up). Two together are neither one: they fuse into a
 * sound of their own that goes on changing while they are held. Each fusion opens at a level (tex_need);
 * before that the textures only add up */
enum { PF_TRADE, PF_LIMP, PF_MIRROR, PF_SPILL, PF_KEYS, PF_MELT, PF_SHATTER, PF_SWAP,
       PF_THIN, PF_FALL, PF_PAIRS, PF_GAPS, PF_HALF, PF_GATHER, PF_TOLL, PF_ALONE,
       PF_APART, PF_RUSH, PF_ANSWER, NPERF };
extern const unsigned char apart_len[NV];
/* PLAY's effects, on the drums held or on all of them (Live.tail); in a kit, in the upper half of Song.deep:
 *   ECHO   again and again a dotted 8th apart, darker and more folded each time
 *   CLOUD  grains of what the drum has just played, scattered after it
 *   BACK   each beat of the drum backwards in the next one, swelling into it */
enum { TAIL_OFF, TAIL_ECHO, TAIL_CLOUD, TAIL_BACK, NTAIL };
extern const char *const tail_names[NTAIL];
int tail_need(int tail); /* the level it opens at */
enum { TX_DUST, TX_SPARK, TX_BEND, TX_HOLLOW, NTEX };
int tex_need(int tex); /* the level it opens at */
int perf_need(int pf);          /* a mutator's */
int perf_rests(int pf, int s);  /* the drums a mutator leaves out at step s, a bit each */
int gather_len(int k);          /* GATHER's loop in steps, k steps in */
/* the timbres to collect there: each changes the drum that wears it in its own way, more at rank 2 and 3. They, the secret
 * pairs and the fusions have no names: a symbol (form_sign), and what they do to the picture */
#define NTIMB 12
#define NBOND 12 /* the secret pairs: every timbre is in two */
extern const signed char bond_of[NBOND][2];

/* Shared between UI and audio thread. The UI writes these only while holding
 * the audio lock; the audio thread publishes playhead and meters. */
typedef struct {
    int playing;
    int filter_held;
    float sweep_hand;     /* the Brick Pro's left stick: 0 at rest; down to 1 the low-pass closed by hand,
                           * up to -1 the high-pass opened by hand */
    int fx_held[NFXSLOT]; /* R2 + direction held, per slot */
    int fill;             /* TrimUI: FILL held: R2 + L2, or a pedal over MIDI */
    /* TrimUI, the REMIX: the steps it plays, up to remix_to (0: none), what it does (RX_*), and whether it is held on */
    int remix_from, remix_to, remix_style, remix_held;
    int perf;             /* TrimUI: the PLAY page's mutators and textures that are on, a bit each */
    volatile float pin_vel[NV]; /* a drum held there rolls, this hard: played on the next 32nd */
    int tail;                   /* TrimUI: the effect on them (TAIL_*) */
    int pad;                    /* PLAY's pads are another set than BEND, DUST and HOLLOW: a turn goes on with drums held */
    int tex_drums;              /* the drums the textures are on, a bit each; 0 for all of them */
    int journey[NV];            /* how far a drum has been held: 0 as it is, 1 and 2 a valve's warmth, 3 and 4 a
                                 * 12 bit memory's steps */
    int link[NV];               /* two drums held: the one that plays into this one, + 1; 0 none */
    float link_d;               /* how deep, 0..1 */
    int bond, bond_a, bond_b;   /* a secret pair locked: which (from 1, 0 none), and its two drums, a < b */
    int call_on, call_at;       /* call and answer: the phrase is played in the bar from step call_at, the beat drawn back */
    uint8_t call_mask[16], call_stut[16]; /* its drums on each step, a bit each; the ones that stutter */
    volatile float hit_vel[NV]; /* how hard each drum was struck last */
    int bond_turn;              /* kept locked long enough, it has turned over */
    int hit_grains[NV];         /* the last hit came in grains (MICRO, or a timbre's); the hat's loop isn't counted */
    int worn[NV];               /* the timbre each drum wears, heard while a hand is on it (voice_trigger): 0 none, or its number from 1, + 256 x its rank (1 to 3) */
    int play_level;             /* the fusions open (tex_need) */
    int fx_src;           /* slot driving the buffer effect, or -1 */
    volatile int step;
    volatile uint32_t trig_count[NV];
    volatile uint32_t row_count[NV][NROW]; /* TrimUI: hits, stutters (each ratchet) and glitches played, for the screen */
    volatile float meter[NV + 1];
    volatile float cutoff_norm; /* 0..1, for the filter indicator */
    volatile int cur_slot;      /* slot the pattern was last loaded from / saved to, or -1 */
    volatile int cur_kit;       /* same for kits */
    volatile int chain_pos, chain_bar;
    volatile int kchain_pos, kchain_bar; /* the kit chain's */
    volatile float move_out[NV][NMOVE]; /* the modulators where they stand, -1..1 (FOLLOW 0..1), for the screen */
    volatile float in_meter; /* the audio input's peak, after IN GAIN (0..1+), for the audio pop-up's GAIN row */
} Live;

extern Song song;
extern Live live;
extern Sample samples[MAX_SAMPLES];
extern int nsamples;

extern const char *const voice_names[NV];

const ParamDef *param_def(int v, int p);
int param_max(int v, int p);
int param_dice_max(int v, int p); /* without FM.BY's INPUT: dice, random sounds and modulators leave it be */
int nparam(int v);           /* NPARAM + NFMX for an FM voice, NPARAM + NHATX for the hat */
int *param_ptr(int v, int p);
void param_format(int v, int p, char *buf, int n);

/* ready-made sounds for the FM voices (TrimUI): fm_sound_load sets everything but STUTTR and GLITCH */
#define NSOUND 12
#define NSOUND_STILL 8 /* the ones after these bring modulators of their own (MOTION) */
/* what a voice's modulator can move (TG_*): 0 to move_targets(v) - 1 */
int move_targets(int v);
int move_on(int v); /* anything of MOTION is heard on it: a modulator, or the kit morph; mv[v][0].off is its switch */
const char *move_target_name(int v, int t);

int fm_sound_now(int v); /* the ready-made sound the voice is set to, or -1: one of its own */
const char *fm_sound_name(int v, int i);
void fm_sound_load(int v, int i);

/* the last n samples (up to TAP_N) of a voice after its fader, or of the mix (tap NV), for the screen: the audio
 * thread writes them as it goes, so a read may straddle a block. Any thread, no lock */
#define TAP_N 2048
void engine_tap_read(int tap, float *out, int n);

/* the voices' own sounds, by name (UI calls these under the audio lock) */
int my_count(int v);
int my_find(int v, const char *name); /* or -1 */
int my_is(int v, int i);              /* the voice is set to it */
int my_save(int v, const char *name); /* over the one of that name, or a new one: which, or -1 when all are used */
void my_load(int v, int i);
void my_clear(int v, int i);

/* pattern slots and the song chain (UI calls these under the audio lock) */
void slot_save(int i);
void slot_load(int i);
void slot_clear(int i);
void kit_save(int i);
/* what is heard kept as a kit, the first one free (-1: none): the sounds and the mix there are, and over them what PLAY does
 * to the drums held there, or with none held to all of them. The song's own sounds stay */
int kit_keep(void);
/* the pattern kept in the first slot free (-1: none). With PLAY turning the beat it is the beat as it is heard, set out as
 * steps, the held drums' rolls in it (roll: a bit for each 32nd of the bar); the song's own pattern stays. turned: 1 if so */
int pattern_keep(const uint32_t roll[NV], int *turned);
int tail_now(int v);     /* the effect kept with the song's own sound */
void sounds_copy(Song *to, const Song *from); /* all that a kit holds */
int wear_now(int v);     /* the timbre in the song's own sound: 0 none, or its number and rank as live.worn */
void wear_off(int v);    /* it is taken off, and the depth with it */
int grains_off(int v, int p); /* param p set by hand: if that has the drum's grains (the hat's LOOP) at OFF, a CLOUD kept with it goes too: 1 */
void kit_load(int i);
void kit_clear(int i);
int chain_len(void);
void chain_play_from(int pos);
int kchain_len(void);          /* the kit chain, the same way */
void kchain_play_from(int pos);
void song_mode_set(int on);

void engine_init(int sample_rate);
void engine_render(int16_t *out, int frames);
/* the same in float (full scale as engine_render's 16 bits), with the audio input:
 * in is stereo interleaved, or NULL for none. With no input, or IN ROUTE off, the
 * sound is engine_render's, sample for sample */
void engine_render_io(const float *in, float *out, int frames);
/* for a recording with a track a drum (TrimUI): engine_render_io's sound (or engine_render's, to the bit), in out or in
 * o16 (the other NULL), and the lanes below */
void engine_render_tracks(const float *in, int16_t *o16, float *out, float *lanes, int frames);
/* MULTICHANNEL (TrimUI): each FM voice's own modulator (Song.in_src: an input, mono in vin[v] where vin_on[v],
 * or another voice), with its own in_vtarget and in_vdepth; out the stereo mix, as engine_render_io's.
 * in: the main input (stereo, or NULL), for FM.BY's INPUT alone.
 * lanes (NLANE a frame, interleaved, or NULL): each voice alone (post-fader, pre-pan, through MASTER and a
 * soft saturation, not the master drive), then the reverb's return, or with clock_lane the clock pulse
 * (MONO + CLOCK: the mix then stays stereo). leave: the lanes (bit) taken out of the mix (their own
 * outputs only); a voice's reverb send stays */
#define NLANE (NV + 1)
/* MONO + CLOCK sums the mix to one side (not while engine_render_mc puts the clock on its own output) */
int engine_mono_clock(void);
void engine_render_mc(const float *in, const float *const vin[NV], const int vin_on[NV], float *out, float *lanes, unsigned leave,
                      int clock_lane, int frames);
const char *in_route_name(int r);
const char *in_target_name(int t);
void engine_audition(int v);
void engine_trigger(int v, float vel); /* a hit at a velocity (0..1): MIDI notes; under the lock */
/* the same from the MIDI reader's thread, without the lock: played on the frame t_ns (CLOCK_MONOTONIC) falls on;
 * by_hand: on the PLAY page, the drum held. 0 if it wasn't taken. The audio thread says before each render what
 * stretch of time the block stands for (not said: hits play at its start) */
int engine_hit_at(int v, float vel, int by_hand, uint64_t t_ns);
void engine_hit_time(uint64_t t0_ns, double ns_per_frame);
void engine_set_playing(int on);
/* transport position in 16th steps with fraction, and the sync hooks:
 * a hard jump, and a playback speed trim (1.0 = none); all under the lock */
double engine_position(void);
void engine_set_position(double steps);
void engine_set_rate(double r);
double engine_steps_per_frame(void); /* how far the position moves each frame */

/* the REMIX, as Columbia Street's one touch: the pattern played another way from the next 16th to the bar line, another way
 * each time and each bar it is held on; it never writes to the song. A press while it plays calls it off. down 0: let go.
 * 1 it is on, 0 off, -1 not playing */
enum { RX_CUT, RX_GHOSTS, RX_HALF, RX_ECHOES, RX_TRADE, RX_BACK, NREMIX };
extern const char *const remix_names[NREMIX];
int engine_remix(int down);

int euclid_hit(const Cell *c, int step);
/* the playing pattern's cells, Euclidean or steps (under the lock). A step is counted as heard, after the rotation */
double lane_pos(int v, double steps); /* the place in a voice's lanes, in its own steps, at a place in the song in 16ths */
int lane_now(int v);                  /* the lanes' step that plays */
int cell_hit(int v, int r, int step);
void lane_set_steps(int v, int on);              /* switch voice v: to steps the beat stays the same; back, the hits spread */
void cell_step_sync(int v, int r);               /* a step cell's hits and on from its steps */
void cell_spread(int v, int r, int hits);        /* a step cell's steps set evenly */
void cell_step_turn(int v, int r, int dir);      /* its steps (and HIT's locks) moved round */
int cell_step_bit(int v, int r, int step);
int cell_step_flip(int v, int r, int step);      /* on / off: its new state (off: a HIT step's locks cleared) */
int cell_step_set(int v, int r, int step);       /* set (left set if it is): its bit */
void song_default(void); /* the song older saves are filled up from, and the harness starts from: keep it as it is */
void song_first(void);   /* the one a player starts from: the default song on its chains, the default kits in 1 to NFIRST, a plain beat in E */
/* the default kits: they are in the app, so one can be put back whatever became of it */
#define NFIRST 3
enum { FIRST_OWN = -1, FIRST_ALL = -2 };
const char *first_kit_name(int k);
int first_kit_for(int i);           /* the one that goes into kit slot i: its own by name, or in an empty slot the first one the song hasn't
                                     * got; FIRST_OWN: another kit is there, FIRST_ALL: the song has them all */
void first_kit_put(int i, int k);   /* default kit k into slot i, and on */
/* 1, or 0 with errno: the file that was there stays as it was. Waits until the card has it (a power cut leaves the old
 * song or the new one), which can take a while: not on a thread that plays or draws */
int song_write(const Song *s, const char *path);
int song_save(const char *path); /* the song now */
int song_load(const char *path);
void song_fit(Song *x); /* every setting in its range, as song_take leaves it */
int song_take(const void *data, size_t got); /* the same from memory: what a file held */
int samples_load_dir(const char *dir);
const char *sweep_rate_name(int i);

const char *fx_type_name(int t);
int fx_is_source(int t);
/* which: 0 = P1, 1 = P2 */
void fx_param_range(int t, int which, const char **name, int *min, int *max);
void fx_param_format(int t, int which, int val, char *buf, int n);
void fx_slot_set_type(FxSlot *s, int t);
int clk_ppqn_value(int i);
