/* HI5 audio engine: 5 voices (4 FM percussion + micro-loop hats), Euclidean
 * sequencer, punch-in FX, a tempo-synced master filter and an optional
 * mono + clock-pulse output. */
#pragma once
#include <stddef.h>
#include <stdint.h>

/* the app offers any release newer than this. Release builds set it from the tag
 * (make VERSION=x.y.z, which CI does); this is the version of a plain build. */
#ifndef HI5_VERSION
#define HI5_VERSION "0.5.0"
#endif

#define NV 5
#define NROW 3
#define NPARAM 9
#define MAX_STEPS 16
#define MAX_SAMPLES 24
#define NSWEEP 4
#define NFXSLOT 4 /* R2 + up / down / left / right */
#define NPPQN 7
#define NSLOT 8   /* pattern memory slots A..H */
#define NCHAIN 16 /* song chain entries */
#define NKIT 8    /* kit memory slots 1..8: synth params + mix balance */
#define NHATX 2   /* extra hat params after the shared NPARAM */

enum { V_SUB, V_KICK, V_SNARE, V_PERC, V_HAT };
enum { ROW_HIT, ROW_STUT, ROW_GLITCH };
enum { TRIG_HIT = 1, TRIG_STUT = 2, TRIG_GLITCH = 4 };
/* punch-in effect types; the first three replay the output buffer and are
 * exclusive (latest press wins), the others are inserts that stack */
enum { FXT_REPEAT, FXT_TAPESTOP, FXT_REVERSE, FXT_CRUSH, FXT_GATE, FXT_DELAY, FXT_GRAIN, NFXT };
enum { OUT_STEREO, OUT_MONO_CLOCK };
enum { SYNC_OFF, SYNC_AUTO, SYNC_LEAD, SYNC_FOLLOW, NSYNCMODE };
enum { VERB_DIGITAL, VERB_SPRING, NVERB };

/* FM voice params (the SUB voice has DRIVE in the NOISE slot) */
enum { P_TUNE, P_RATIO, P_INDEX, P_DECAY, P_SWEEP, P_FEEDBK, P_NOISE, P_STUT, P_GLITCH };
#define P_DRIVE P_NOISE
/* hat voice params (P_DECAY, P_STUT, P_GLITCH shared with FM) */
enum { H_SAMPLE = 0, H_START = 1, H_LOOP = 2, H_PITCH = 4, H_TONE = 5, H_DRIFT = 6 };
/* hat extras live in Song.hat_x and are addressed as params NPARAM.. */
enum { HX_RESO, HX_SHINE };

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
    uint8_t chain_bars[NCHAIN];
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
} Song;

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

typedef struct {
    float *data;
    int len;
    char name[12];
} Sample;

/* Shared between UI and audio thread. The UI writes these only while holding
 * the audio lock; the audio thread publishes playhead and meters. */
typedef struct {
    int playing;
    int filter_held;
    float sweep_hand;     /* the Brick Pro's left stick: 0 at rest; down to 1 the low-pass closed by hand,
                           * up to -1 the high-pass opened by hand */
    int fx_held[NFXSLOT]; /* R2 + direction held, per slot */
    int fx_src;           /* slot driving the buffer effect, or -1 */
    volatile int step;
    volatile uint32_t trig_count[NV];
    volatile float meter[NV + 1];
    volatile float cutoff_norm; /* 0..1, for the filter indicator */
    volatile int cur_slot;      /* slot the pattern was last loaded from / saved to, or -1 */
    volatile int cur_kit;       /* same for kits */
    volatile int chain_pos, chain_bar;
    volatile float in_meter; /* the audio input's peak, after IN GAIN (0..1+), for the audio pop-up's GAIN row */
} Live;

extern Song song;
extern Live live;
extern Sample samples[MAX_SAMPLES];
extern int nsamples;

extern const char *const voice_names[NV];

const ParamDef *param_def(int v, int p);
int param_max(int v, int p);
int nparam(int v);           /* NPARAM, or NPARAM + NHATX for the hat */
int *param_ptr(int v, int p);
void param_format(int v, int p, char *buf, int n);

/* pattern slots and the song chain (UI calls these under the audio lock) */
void slot_save(int i);
void slot_load(int i);
void slot_clear(int i);
void kit_save(int i);
void kit_load(int i);
void kit_clear(int i);
int chain_len(void);
void chain_play_from(int pos);
void song_mode_set(int on);

void engine_init(int sample_rate);
void engine_render(int16_t *out, int frames);
/* the same in float (full scale as engine_render's 16 bits), with the audio input:
 * in is stereo interleaved, or NULL for none. With no input, or IN ROUTE off, the
 * sound is engine_render's, sample for sample */
void engine_render_io(const float *in, float *out, int frames);
/* MULTICHANNEL (TrimUI): each FM voice's own modulator (Song.in_src: an input, mono in vin[v] where vin_on[v],
 * or another voice), with its own in_vtarget and in_vdepth; out the stereo mix, as engine_render_io's.
 * lanes (NLANE a frame, interleaved, or NULL): each voice alone (post-fader, pre-pan, through MASTER and a
 * soft saturation, not the master drive), then the reverb's return, or with clock_lane the clock pulse
 * (MONO + CLOCK: the mix then stays stereo). leave: the lanes (bit) taken out of the mix (their own
 * outputs only); a voice's reverb send stays */
#define NLANE (NV + 1)
/* MONO + CLOCK sums the mix to one side (not while engine_render_mc puts the clock on its own output) */
int engine_mono_clock(void);
void engine_render_mc(const float *const vin[NV], const int vin_on[NV], float *out, float *lanes, unsigned leave,
                      int clock_lane, int frames);
const char *in_route_name(int r);
const char *in_target_name(int t);
void engine_audition(int v);
void engine_trigger(int v, float vel); /* a hit at a velocity (0..1): MIDI notes; under the lock */
void engine_set_playing(int on);
/* transport position in 16th steps with fraction, and the sync hooks:
 * a hard jump, and a playback speed trim (1.0 = none); all under the lock */
double engine_position(void);
void engine_set_position(double steps);
void engine_set_rate(double r);
double engine_steps_per_frame(void); /* how far the position moves each frame */

int euclid_hit(const Cell *c, int step);
void song_default(void);
int song_save(const char *path);
int song_load(const char *path);
int samples_load_dir(const char *dir);
const char *sweep_rate_name(int i);

const char *fx_type_name(int t);
int fx_is_source(int t);
/* which: 0 = P1, 1 = P2 */
void fx_param_range(int t, int which, const char **name, int *min, int *max);
void fx_param_format(int t, int which, int val, char *buf, int n);
void fx_slot_set_type(FxSlot *s, int t);
int clk_ppqn_value(int i);
