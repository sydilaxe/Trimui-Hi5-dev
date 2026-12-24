#include "ui.h"

#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdatomic.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "aclock.h"
#include "engine.h"
#include "padnav.h"
#include "gfx.h"
#include "hi5midi.h"
#include "link.h" /* brickio's: link_follow_state */
#include "mcroute.h"
#include "namepop.h" /* brickio's */
#include "sync.h"
#include "undo.h"
#include "update.h"
#include "visual.h"
#include "form.h"
#include "wavrec.h"

static const char *const sync_mode_names[NSYNCMODE] = {"OFF", "AUTO", "LEAD", "FOLLOW"};
static const char *const midi_mode_names[NMIDIMODE] = {"AUTO", "SEND", "FOLLOW", "OFF"};

#define C_BG 0x0d0d14
#define C_PANEL 0x161622
#define C_PANEL2 0x222234
#define C_LINE 0x34344a
#define C_TEXT 0xe8e8f2
#define C_DIM 0x8686a4
#define C_ACCENT 0x8c64ff
#define C_PLAY 0x3cdc78
#define C_MUTE 0xff3c50
#define C_SOLO 0xffd23c

#define HEADER_H 44
#define BODY_Y 56
#define FOOTER_Y 456

static void nop(void) {}
void (*ui_lock)(void) = nop;
void (*ui_unlock)(void) = nop;

static const uint32_t vcol[NV] = {0xff465a, 0xffa028, 0xfae63c, 0x3cdca0, 0x50aaff};
static const char *const row_names[NROW] = {"HIT", "STUT", "GLCH"};
static const char *const page_names[PAGE_COUNT] = {"PATTERN", "MIX", "SYNTH", "FX", "SONG", "PLAY"};

static int page;
static int pat_v, pat_r, mix_v, mix_p, syn_v, syn_p, fx_r, fx_c;
/* song page cursor: 0..NSLOT-1 are the pattern slots, then the chain nodes */
static int sg_cur;
static struct {
    int has, slot, bars; /* slot is 1-based like Song.chain_slot */
} clip;
/* mix page rows: the fader, then three rows under it. Voices: PAN, DRIVE,
 * SEND. Master: DRIVE, VERB (type), TIME (decay). */
enum { MIX_LEVEL, MIX_PAN, MIX_DRIVE, MIX_SEND, NMIXROW };
enum { MXM_DRIVE = 1, MXM_VERB, MXM_TIME, MXM_TONE, NMIXROW_MASTER };
static const char *const mix_row_names[2][NMIXROW_MASTER] = {{"LEVEL", "PAN", "DRIVE", "SEND", ""},
                                                             {"LEVEL", "DRIVE", "VERB", "TIME", "TONE"}};
static const char *const verb_names[NVERB] = {"DIGITAL", "SPRING"};
static int held[BTN_COUNT];
/* brickio's shared controls pace the repeats: the d-pad steady, X / B faster the longer they're held (L2 stays the
 * filter sweep here, so there is no fine step) */
_Static_assert((int)BTN_UP == (int)PN_UP && (int)BTN_A == (int)PN_A && (int)BTN_L2 == (int)PN_L2 &&
                   (int)BTN_START == (int)PN_START && (int)BTN_MENU == (int)PN_COUNT, "HI5's buttons are padnav's, in its order");
static PadNav pad;
static int pad_ready;
static int fx_order[NFXSLOT], fx_norder; /* d-pad presses, most recent last */
static uint32_t now_ms;
static uint32_t taps[6];
static int ntaps;
static char toast[64];
static int toast_ms;
static int quit, changed;
static float meter_disp[NV + 1], flash[NV];
static uint32_t seen_trig[NV];
/* TrimUI: a flash for each row played, and a ripple running out from its last hit (0 at the hit, 1 gone) */
static float rflash[NV][NROW], ripple[NV] = {1.f, 1.f, 1.f, 1.f, 1.f}, spin[NV];
static uint32_t seen_row[NV][NROW];
/* the SEQUENCER pop-up (TrimUI, as Columbia Street's): up, its lane, its row (0 the sequencer, 1 + a cell), the step
 * picked, and what X / Y change on the HIT row (SELECT goes round them) */
static int sp_open, sp_v, sp_row, sp_k, sp_layer;
enum { LY_LEN, LY_PITCH, LY_LEVEL, LY_CHANCE, LY_ROLL, LY_COND, NLAYER };
static const char *const layer_names[NLAYER] = {"LENGTH", "PITCH", "LEVEL", "CHANCE", "ROLL", "COND"};
static StepLock lclip; /* a HIT step's locks copied */
static int lclip_ok;
static struct { /* the lane as it was before B took a hit off it, given back when B turns out to be B + START */
    int ok, v;
    Cell cell[NROW];
    StepLanes st;
} b_was;
/* the SYNTH page as it starts: eight settings a voice, by what they do. -1 is the ready-made sound; R2 + Y shows all */
#define NMACRO 8
static const struct { const char *name; int fm, hat; } macros[NMACRO] = {
    {"SOUND", -1, H_SAMPLE},    {"PITCH", P_TUNE, H_PITCH},           {"BRIGHT", P_INDEX, H_TONE},
    {"LENGTH", P_DECAY, P_DECAY}, {"SNAP", NPARAM + FX_SNAP, H_START}, {"GRAINS", NPARAM + FX_MICRO, H_LOOP}, {"KEYS", NPARAM + FX_CLICK, NPARAM + HX_SHINE},
    {"CHAOS", P_GLITCH, P_GLITCH}};
enum { SYN_SIMPLE, SYN_ALL, SYN_MOTION, NSYN }; /* the SYNTH page's views, R2 + Y goes round them */
static int syn_view, syn_m;
/* MOTION: four settings for each of a voice's modulators, then the kit morph across the bottom */
enum { MO_MOVES, MO_SHAPE, MO_RATE, MO_DEPTH, NMOROW };
#define MO_MORPH (NMOVE * NMOROW)
static int mo_r;
/* the PLAY page. The thumbs' order: the low drums under the left one, the high ones under the right; and three buttons that
 * change the drums being held, or with none held the whole beat (with a mutator each) */
static const int drum_btn[NV] = {BTN_LEFT, BTN_DOWN, BTN_Y, BTN_B, BTN_A};
static const struct { int btn, tex, mut; const char *name; } bender[] = {
    {BTN_UP, TX_BEND, PF_MIRROR, "BEND"}, {BTN_RIGHT, TX_DUST, PF_LIMP, "DUST"}, {BTN_X, TX_HOLLOW, PF_TRADE, "HOLLOW"}};
#define NBEND 3
static double play_now;     /* the song's place in steps, smooth between them */
static int hold_ms[NV], hold_tick[NV]; /* how long a drum has been held; the last 32nd its roll was on */
static int play_note[NV];   /* the MIDI note holding it, + 1 */
static int play_was_on, stick_tex, stick_drum = -1;
static int syn_snd[NFM]; /* the ready-made sound last loaded into each voice */
static int stick_slot = -1; /* the FX slot the Brick Pro's right stick plays, or -1 */
static const UpdateStatus *upd;
static void (*upd_install)(void);
static int upd_open, upd_asked; /* the update prompt is up; it has been shown this session */

/* brickio's audio pop-up (R2 + SELECT, or hold MENU): the platform's */
static void (*aud_toggle)(void);
static int (*aud_is_open)(void);
static int aud_up(void) { return aud_is_open && aud_is_open(); }
static float in_disp; /* the input's meter, as shown */

static void say(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(toast, sizeof toast, fmt, ap);
    va_end(ap);
    toast_ms = 1400;
}

/* UNDO (brickio's): the song, and the kit and the slot it says it is, as they were before a hand changed them; hand_begin
 * and hand_end go round whatever may, under the lock. What the song does by itself (a chain, a leader's tempo) isn't in it */
#define UNDO_DEPTH 32
typedef struct {
    Song song;
    int kit, slot; /* (last: these alone are no change) */
} Hand;
static Hand hand_was, hand_now;
static void hand_get(Hand *h) { h->song = song, h->kit = live.cur_kit, h->slot = live.cur_slot; }
static void hand_begin(void) { hand_get(&hand_was); }
/* key: which control it was, 0 for a change of its own; at: the page it was made on */
static void hand_end(int key, int at, uint32_t ms)
{
    hand_get(&hand_now);
    if (!memcmp(&hand_was.song, &hand_now.song, sizeof song))
        hand_now = hand_was;
    undo_note(&hand_was, &hand_now, key, at, ms);
}
/* back (-1) or forth: the page it was made on, or -1 when there is none */
static int hand_step(int dir)
{
    hand_get(&hand_now);
    int at = undo_step(dir, &hand_now);
    if (at < 0)
        return at;
    song = hand_now.song, live.cur_kit = hand_now.kit, live.cur_slot = hand_now.slot;
    for (int v = 0; v < NV; v++) /* a pattern the chain has changed since: still one that can be played */
        for (int r = 0; r < NROW; r++) {
            Cell *k = &song.cell[v][r];
            k->hits = k->hits > k->steps ? k->steps : k->hits;
            k->rot %= k->steps;
        }
    return at;
}

void ui_init(void)
{
    undo_init(sizeof(Hand), UNDO_DEPTH);
    for (int v = 0; v < NV; v++)
        seen_trig[v] = live.trig_count[v];
    for (int v = 0; v < NV; v++)
        for (int r = 0; r < NROW; r++)
            seen_row[v][r] = live.row_count[v][r];
}

void ui_set_update(const UpdateStatus *status, void (*install)(void))
{
    upd = status;
    upd_install = install;
}

void ui_notice(const char *msg) { say("%s", msg); }
int ui_quit_requested(void) { return quit; }
void ui_set_audio_popup(void (*toggle)(void), int (*is_open)(void)) { aud_toggle = toggle, aud_is_open = is_open; }
static void update_fx(void);
int ui_page(void) { return page; }
void ui_set_page(int p) { page = p, sp_open = 0; }
void ui_synth_full(int on) { syn_view = on ? SYN_ALL : SYN_SIMPLE; }

int ui_take_changed(void)
{
    int c = changed;
    changed = 0;
    return c;
}

static int wrap(int x, int n) { return (x % n + n) % n; }

/* ---------------------------------------------------------------- input */

static int is_dpad(int b) { return b <= BTN_RIGHT; }

/* what a MIDI note plays now, for the reader's thread: 0 the map's drums, 1 the PLAY page's, 2 none (it is covered) */
static atomic_int notes_play;
static int play_on(void) { return page == PAGE_PLAY && !upd_open && !aud_up(); }

static int play_held(void) /* a bit for each drum held */
{
    int on = 0;
    if (!play_on())
        return 0;
    for (int v = 0; v < NV; v++)
        on |= ((held[drum_btn[v]] && !held[BTN_R2]) || play_note[v] || stick_drum == v) << v;
    return on;
}

static int textures(void)
{
    int on = play_on() ? stick_tex : 0;
    for (int i = 0; i < NBEND && play_on() && !held[BTN_R2]; i++)
        on |= held[bender[i].btn] << bender[i].tex;
    return on;
}

static void perf_set(void)
{
    int tex = textures(), on = tex << NPERF, drums = play_held();
    for (int i = 0; i < NBEND && !drums; i++)
        on |= (tex >> bender[i].tex & 1) << bender[i].mut;
    live.tex_drums = drums;
    live.perf = on;
}

/* d-pad directions double as FX slot indices. The Brick Pro's right stick
 * holds a slot too; of the buffer effects, R2's d-pad wins over it. */
static void update_fx(void)
{
    perf_set();
    live.fx_src = -1;
    for (int sl = 0; sl < NFXSLOT; sl++)
        live.fx_held[sl] = !upd_open && !aud_up() && !np_is_open() && ((held[BTN_R2] && held[sl]) || sl == stick_slot);
    for (int i = fx_norder - 1; i >= 0; i--) {
        int sl = fx_order[i];
        if (held[BTN_R2] && held[sl] && live.fx_held[sl] && fx_is_source(song.fx[sl].type)) {
            live.fx_src = sl;
            return;
        }
    }
    if (stick_slot >= 0 && live.fx_held[stick_slot] && fx_is_source(song.fx[stick_slot].type))
        live.fx_src = stick_slot;
}

static void note_dpad_press(int b)
{
    int n = 0;
    for (int i = 0; i < fx_norder; i++)
        if (fx_order[i] != b)
            fx_order[n++] = fx_order[i];
    fx_order[n++] = b;
    fx_norder = n;
}

static void euclid_permute(Cell *c)
{
    static const uint8_t lens[] = {5, 6, 7, 8, 9, 10, 11, 12, 13, 16, 16, 16};
    int n = lens[rand() % (int)sizeof lens];
    int kmax = n * 2 / 3 > 1 ? n * 2 / 3 : 1;
    c->steps = n;
    c->hits = 1 + rand() % kmax;
    c->rot = rand() % n;
    c->on = 1;
}

static void tap_tempo(void)
{
    if (ntaps && now_ms - taps[ntaps - 1] > 2000)
        ntaps = 0;
    if (ntaps == 6) {
        memmove(taps, taps + 1, 5 * sizeof taps[0]);
        ntaps = 5;
    }
    taps[ntaps++] = now_ms;
    if (ntaps < 2) {
        say("TAP...");
        return;
    }
    float ms = (float)(taps[ntaps - 1] - taps[0]) / (ntaps - 1);
    float bpm = 60000.f / ms;
    bpm = bpm < 40.f ? 40.f : bpm > 250.f ? 250.f : bpm;
    song.bpm = roundf(bpm * 10.f) / 10.f;
    say("TAP  %.1f BPM", song.bpm);
}

static void play_strike(int v, float vel);
static void play_strike_by(int v, float vel, int struck);
void ui_sticks_play(float lx, float ly, float rx, float ry)
{
    ui_lock();
    int d0 = stick_drum, to = -1;
    if (play_on() && lx * lx + ly * ly > 0.36f && ly < 0.35f) { /* a fan of five, SUB at the left */
        to = (int)floorf(atan2f(lx, -ly) / 0.72f + 2.5f);
        to = to < 0 ? 0 : to > NV - 1 ? NV - 1 : to;
    }
    stick_drum = to;
    if (to >= 0 && to != d0)
        play_strike(to, 1.f);
    float d = sqrtf(rx * rx + ry * ry), c = 0.38f * d; /* each reaches 67 degrees either side: 45 of them shared */
    stick_tex = d < 0.5f ? 0 : (rx < -c) << TX_HOLLOW | (rx > c) << TX_DUST | (ry < -c) << TX_BEND | (ry > c) << TX_SPARK;
    perf_set();
    ui_unlock();
}

void ui_stick_fx(int slot)
{
    ui_lock();
    stick_slot = slot >= 0 && slot < NFXSLOT ? slot : -1;
    update_fx();
    ui_unlock();
}

void ui_tap_tempo(void)
{
    if (upd_open)
        return;
    ui_lock();
    hand_begin();
    tap_tempo();
    hand_end(1 + BTN_X, page, now_ms);
    changed = 1;
    ui_unlock();
}

void ui_randomize_sounds(void)
{
    if (upd_open)
        return;
    ui_lock();
    hand_begin();
    for (int v = 0; v < NV; v++)
        for (int p = 0; p < nparam(v); p++) {
            int lo = param_def(v, p)->min, hi = param_max(v, p);
            *param_ptr(v, p) = lo + rand() % (hi - lo + 1);
        }
    live.cur_kit = -1; /* the sounds are no longer the kit's */
    hand_end(0, PAGE_SYNTH, now_ms);
    changed = 1;
    ui_unlock();
    say("SOUNDS RANDOMIZED   R2+L1:UNDO");
}

static void adjust_param(int v, int p, int dir, int repeats)
{
    const ParamDef *d = param_def(v, p);
    int hi = param_max(v, p);
    int step = (repeats > 12 && hi - d->min > 30) ? 4 : 1;
    int *pp = param_ptr(v, p);
    int x = *pp + dir * step;
    x = x < d->min ? d->min : x > hi ? hi : x;
    if (x != *pp) {
        *pp = x;
        if (!live.playing && repeats == 0)
            engine_audition(v);
    }
}

static int clampi(int x, int lo, int hi) { return x < lo ? lo : x > hi ? hi : x; }

static void adjust_fx(int dir, int repeats)
{
    if (fx_r < NFXSLOT) {
        FxSlot *sl = &song.fx[fx_r];
        if (fx_c == 0) {
            if (!repeats)
                fx_slot_set_type(sl, wrap(sl->type + dir, NFXT));
        }
        else if (fx_c == 3)
            sl->mix = clampi(sl->mix + dir * 5, 0, 100);
        else {
            const char *name;
            int lo, hi, *v = fx_c == 1 ? &sl->p1 : &sl->p2;
            fx_param_range(sl->type, fx_c - 1, &name, &lo, &hi);
            *v = clampi(*v + dir, lo, hi);
        }
        return;
    }
    switch (fx_c) {
    case 0:
        if (!repeats) {
            song.out_mode = !song.out_mode;
            say("%s", song.out_mode ? "MONO AUDIO + CLOCK OUT" : "STEREO OUT");
        }
        break;
    case 1:
        if (!repeats)
            song.clk_side = !song.clk_side;
        break;
    case 2: song.clk_ppqn = clampi(song.clk_ppqn + dir, 0, NPPQN - 1); break;
    case 3: song.clk_width = clampi(song.clk_width + dir, 1, 20); break;
    }
}

/* a kit as it is spoken of: its number, and its name if it has one */
static const char *kit_label(int i)
{
    static char s[KIT_NAME + 8];
    snprintf(s, sizeof s, song.kit_name[i][0] ? "%d %s" : "%d", i + 1, song.kit_name[i]);
    return s;
}

/* Y on a kit: brickio's name pop-up takes the buttons while it is up; the music keeps playing */
static int name_kit;
static void name_open(int i)
{
    char title[24], plain[16];
    snprintf(title, sizeof title, "NAME KIT %d", i + 1);
    snprintf(plain, sizeof plain, "KIT-%d", i + 1);
    np_open(&(NpOpen){.title = title, .name = song.kit_name[i][0] ? song.kit_name[i] : plain});
    name_kit = i;
}
static void name_button(int b)
{
    static const int8_t key[BTN_COUNT] = {
        [BTN_UP] = NP_UP + 1,   [BTN_DOWN] = NP_DOWN + 1, [BTN_LEFT] = NP_LEFT + 1, [BTN_RIGHT] = NP_RIGHT + 1,
        [BTN_A] = NP_A + 1,     [BTN_B] = NP_B + 1,       [BTN_X] = NP_X + 1,       [BTN_Y] = NP_Y + 1,
        [BTN_L1] = NP_L1 + 1,   [BTN_R1] = NP_R1 + 1,     [BTN_START] = NP_START + 1};
    if (b == BTN_MENU)
        np_close();
    if (!key[b] || np_button(key[b] - 1) != NP_SAVED || !song.kit_used[name_kit])
        return;
    char nm[KIT_NAME], plain[16];
    np_result(nm, sizeof nm, NULL, NULL, 0);
    snprintf(plain, sizeof plain, "KIT-%d", name_kit + 1);
    memset(song.kit_name[name_kit], 0, KIT_NAME); /* (its plain name is none) */
    if (strcmp(nm, plain))
        memcpy(song.kit_name[name_kit], nm, strlen(nm));
    say("KIT %s", kit_label(name_kit));
    changed = 1;
}

/* song page cursor stops: pattern slots, kit slots, chain nodes, sync panel */
#define SG_KIT0 NSLOT
#define SG_CHAIN0 (NSLOT + NKIT)
#define SG_SYNC (NSLOT + NKIT + NCHAIN)
#define SG_MIDI (SG_SYNC + 1)  /* the MIDI clock over USB: which way it goes */
#define SG_START (SG_SYNC + 2) /* follow its START / STOP, or the clock only */
static int sg_on_kit(void) { return sg_cur >= SG_KIT0 && sg_cur < SG_CHAIN0; }
static int sg_on_chain(void) { return sg_cur >= SG_CHAIN0 && sg_cur < SG_SYNC; }

static void song_action(int b)
{
    if (held[BTN_R2] && b == BTN_B) {
        /* shortcut: hop between the pattern slots and the chain */
        if (sg_on_chain())
            sg_cur = live.cur_slot >= 0 ? live.cur_slot : 0;
        else
            sg_cur = SG_CHAIN0 + (song.song_mode && live.chain_pos < chain_len() ? live.chain_pos : 0);
        return;
    }
    if (b == BTN_LEFT || b == BTN_RIGHT) {
        sg_cur = wrap(sg_cur + (b == BTN_RIGHT ? 1 : -1), SG_START + 1);
        return;
    }
    if (sg_cur == SG_MIDI) {
        if (b == BTN_UP || b == BTN_DOWN || b == BTN_A) {
            song.midi_mode = wrap(song.midi_mode + (b == BTN_DOWN ? -1 : 1), NMIDIMODE);
            static const char *const what[NMIDIMODE] = {"SENDS CLOCK, FOLLOWS ONE COMING IN", "SENDS CLOCK ALWAYS",
                                                        "FOLLOWS CLOCK ONLY", "NO CLOCK"};
            say("MIDI %s: %s", midi_mode_names[song.midi_mode], what[song.midi_mode]);
        }
        return;
    }
    if (sg_cur == SG_START) {
        if (b == BTN_UP || b == BTN_DOWN || b == BTN_A) {
            song.midi_clock_only = !song.midi_clock_only;
            say(song.midi_clock_only ? "START/STOP IGNORED: THE CLOCK ONLY" : "START/STOP FOLLOWED");
        }
        return;
    }
    if (sg_cur == SG_SYNC) {
        if (b == BTN_UP || b == BTN_DOWN || b == BTN_A) {
            song.sync_mode = wrap(song.sync_mode + (b == BTN_DOWN ? -1 : 1), NSYNCMODE);
            engine_set_rate(1.0);
            say("WIFI SYNC  %s", sync_mode_names[song.sync_mode]);
        }
        return;
    }
    if (b == BTN_B) {
        song_mode_set(!song.song_mode);
        say("%s", song.song_mode ? "SONG MODE: CHAIN PLAYS" : "LOOP MODE: PATTERN REPEATS");
        return;
    }
    if (sg_on_kit()) {
        int i = sg_cur - SG_KIT0;
        switch (b) {
        case BTN_UP: sg_cur = 4 + i / 2; break; /* back up into the second slot row */
        case BTN_A:
            if (song.kit_used[i]) {
                kit_load(i);
                say("LOADED KIT %s", kit_label(i));
            }
            else
                say("KIT %d IS EMPTY", i + 1);
            break;
        case BTN_X:
            kit_save(i);
            say("SAVED SOUNDS TO KIT %s", kit_label(i));
            break;
        case BTN_Y:
            if (held[BTN_R2]) {
                kit_clear(i);
                say("CLEARED KIT %d", i + 1);
            }
            else if (song.kit_used[i])
                name_open(i);
            else
                say("KIT %d IS EMPTY", i + 1);
            break;
        }
        return;
    }
    if (sg_cur < NSLOT) {
        int i = sg_cur;
        switch (b) {
        case BTN_UP: sg_cur = i < 4 ? i + 4 : i - 4; break;
        case BTN_DOWN: sg_cur = i < 4 ? i + 4 : SG_KIT0 + (i - 4) * 2; break; /* second row drops to the kits */
        case BTN_A:
            if (song.slot_used[i]) {
                slot_load(i);
                say("LOADED %c", 'A' + i);
            }
            else
                say("SLOT %c IS EMPTY", 'A' + i);
            break;
        case BTN_X:
            slot_save(i);
            say("SAVED PATTERN TO %c", 'A' + i);
            break;
        case BTN_Y:
            if (held[BTN_R2]) {
                slot_clear(i);
                say("CLEARED %c", 'A' + i);
            }
            else if (song.slot_used[i]) {
                clip.has = 1;
                clip.slot = i + 1;
                clip.bars = 1;
                say("COPIED %c", 'A' + i);
            }
            break;
        }
        return;
    }
    int i = sg_cur - SG_CHAIN0, s = song.chain_slot[i];
    switch (b) {
    case BTN_UP: song.chain_slot[i] = wrap(s + 1, NSLOT + 1); break;
    case BTN_DOWN: song.chain_slot[i] = wrap(s - 1, NSLOT + 1); break;
    case BTN_A:
        if (held[BTN_R2]) {
            if (i < chain_len()) {
                chain_play_from(i);
                say("SONG FROM STEP %d", i + 1);
            }
            else
                say("CHAIN ENDS AT STEP %d", chain_len());
        }
        else {
            int bars = song.chain_bars[i];
            song.chain_bars[i] = bars >= 8 ? 1 : bars * 2;
        }
        break;
    case BTN_X:
        if (clip.has) {
            song.chain_slot[i] = clip.slot;
            song.chain_bars[i] = clip.bars;
            say("PASTED %c x%d AT STEP %d", 'A' + clip.slot - 1, clip.bars, i + 1);
        }
        else
            say("NOTHING COPIED YET");
        break;
    case BTN_Y:
        if (held[BTN_R2]) {
            song.chain_slot[i] = 0;
            say("STEP %d CLEARED", i + 1);
        }
        else if (s) {
            clip.has = 1;
            clip.slot = s;
            clip.bars = song.chain_bars[i];
            say("COPIED %c x%d", 'A' + s - 1, clip.bars);
        }
        break;
    }
}

/* up / down on the mix page edits whichever row A has selected */
static void mix_adjust(int dir)
{
    if (mix_v == NV) {
        switch (mix_p) {
        case MIX_LEVEL: song.master = clampi(song.master + 2 * dir, 0, 100); break;
        case MXM_DRIVE: song.master_drive = clampi(song.master_drive + 2 * dir, 0, 100); break;
        case MXM_VERB:
            song.verb_type = wrap(song.verb_type + dir, NVERB);
            say("REVERB  %s", verb_names[song.verb_type]);
            break;
        case MXM_TIME: song.verb_time = clampi(song.verb_time + 2 * dir, 0, 100); break;
        case MXM_TONE: song.verb_tone = clampi(song.verb_tone + 2 * dir, 0, 100); break;
        }
        return;
    }
    switch (mix_p) {
    case MIX_LEVEL: song.vol[mix_v] = clampi(song.vol[mix_v] + 2 * dir, 0, 100); break;
    case MIX_PAN:
        if (!engine_mono_clock())
            song.pan[mix_v] = clampi(song.pan[mix_v] + 5 * dir, -100, 100);
        break;
    case MIX_DRIVE: song.drive[mix_v] = clampi(song.drive[mix_v] + 2 * dir, 0, 100); break;
    case MIX_SEND: song.send[mix_v] = clampi(song.send[mix_v] + 2 * dir, 0, 100); break;
    }
}

/* Y on SYNTH: the dice on the selected sound setting */
static void dice_param(int v, int p)
{
    int lo = param_def(v, p)->min, hi = param_max(v, p);
    *param_ptr(v, p) = lo + rand() % (hi - lo + 1);
    live.cur_kit = -1; /* the sound is no longer the kit's */
    if (!live.playing)
        engine_audition(v);
}

/* Y on FX: the dice on the selected effect setting (TYPE: a random effect) */
static void dice_fx(void)
{
    if (fx_r >= NFXSLOT) {
        say("NO DICE HERE");
        return;
    }
    FxSlot *sl = &song.fx[fx_r];
    if (fx_c == 0)
        fx_slot_set_type(sl, rand() % NFXT);
    else if (fx_c == 3)
        sl->mix = rand() % 21 * 5;
    else {
        const char *name;
        int lo, hi, *v = fx_c == 1 ? &sl->p1 : &sl->p2;
        fx_param_range(sl->type, fx_c - 1, &name, &lo, &hi);
        *v = lo + rand() % (hi - lo + 1);
    }
}

/* ------------------------------------------------ the step sequencer's pop-up (TrimUI) */

/* the position heard now, in 16ths: the audio clock's (the output's latency taken off), or the engine's */
static double heard(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    double pos, eng = engine_position();
    if (aclock_position((uint64_t)t.tv_sec * 1000000ull + (uint64_t)t.tv_nsec / 1000, &pos) && fabs(pos - eng) < 16.0)
        return pos;
    return eng;
}

/* a step's lock as text ("" none); full: the words said on screen, else the few letters in its box */
static void lock_text(const StepLock *L, int layer, char *s, int n, int full)
{
    static const char *const condb[NCOND] = {"", "1:2", "2:2", "1:3", "2:3", "3:3", "1:4", "2:4", "3:4", "4:4", "1S", "!1"};
    s[0] = 0;
    if (layer == LY_PITCH && L->pitch)
        snprintf(s, (size_t)n, "%+d", L->pitch - LOCK_PITCH0);
    else if (layer == LY_LEVEL && L->drop)
        snprintf(s, (size_t)n, "%d%s", 100 - L->drop, full ? "%" : "");
    else if (layer == LY_CHANCE && L->skip)
        snprintf(s, (size_t)n, "%d%s", 100 - L->skip, full ? "%" : "");
    else if (layer == LY_ROLL && L->roll == LOCK_OFF)
        snprintf(s, (size_t)n, "%s", full ? "NONE" : "-");
    else if (layer == LY_ROLL && L->roll)
        snprintf(s, (size_t)n, "x%d", lock_rolls[L->roll - LOCK_OFF - 1]);
    else if (layer == LY_COND && L->cond)
        snprintf(s, (size_t)n, "%s", full ? cond_names[L->cond] : condb[L->cond]);
}
static int step_locked(const StepLock *L) { return L->pitch || L->drop || L->skip || L->roll || L->cond; }

/* X / Y on the HIT row with a lock layer: the step picked set, and its lock changed */
static void lock_adjust(int d)
{
    StepLock *L = &song.st.lock[sp_v][cell_step_set(sp_v, ROW_HIT, sp_k)];
    switch (sp_layer) {
    case LY_PITCH: {
        int st = clampi((L->pitch ? L->pitch - LOCK_PITCH0 : 0) + d, -LOCK_PITCH_MAX, LOCK_PITCH_MAX);
        L->pitch = (uint8_t)(st ? LOCK_PITCH0 + st : 0);
        break;
    }
    case LY_LEVEL: L->drop = (uint8_t)clampi(L->drop - 5 * d, 0, 95); break;
    case LY_CHANCE: L->skip = (uint8_t)clampi(L->skip - 5 * d, 0, 95); break;
    case LY_ROLL: L->roll = (uint8_t)clampi(L->roll + d, 0, LOCK_OFF + NROLL_LOCK); break;
    case LY_COND: L->cond = (uint8_t)clampi(L->cond + d, 0, NCOND - 1); break;
    }
    char t[16];
    lock_text(L, sp_layer, t, sizeof t, 1);
    say("%s STEP %d  %s %s", voice_names[sp_v], sp_k + 1, layer_names[sp_layer], t[0] ? t : "AS SET");
}

/* R1 while it plays: the step nearest what is heard set on the row picked (HIT from the top one), never cleared, so
 * a rhythm can be played in as it goes round */
static void step_tap(void)
{
    if (!live.playing) {
        say("TAP IN STEPS WHILE IT PLAYS (START)");
        return;
    }
    if (!sp_row)
        sp_row = 1 + ROW_HIT;
    int r = sp_row - 1, n = song.cell[sp_v][r].steps;
    sp_k = wrap((int)floor(heard() + 0.5), n);
    cell_step_set(sp_v, r, sp_k);
    changed = 1;
    say("%s %s  TAP STEP %d  %d/%d", voice_names[sp_v], row_names[r], sp_k + 1, song.cell[sp_v][r].hits, n);
}

/* L1 held while it plays: the steps under what is heard cleared, on the row picked or on every row from the top one */
static void step_erase(void)
{
    int s = (int)floor(heard());
    for (int r = 0; r < NROW; r++)
        if ((!sp_row || r == sp_row - 1) && cell_hit(sp_v, r, s)) {
            cell_step_flip(sp_v, r, s);
            changed = 1;
        }
}

static void steppop_open(int row)
{
    sp_open = 1, sp_v = pat_v, sp_row = row, sp_k = 0;
}

/* R2 + A, X or Y on the HIT row: the step's locks copied, pasted on the step picked, or on every step set */
static int steppop_locks(int b)
{
    if (!sp_open || !song.st.seq[sp_v] || sp_row != 1 + ROW_HIT || (b != BTN_A && b != BTN_X && b != BTN_Y))
        return 0;
    StepLock *L = song.st.lock[sp_v];
    int steps = song.cell[sp_v][ROW_HIT].steps, n = 0;
    sp_k = clampi(sp_k, 0, steps - 1);
    if (b == BTN_A) {
        lclip = L[cell_step_bit(sp_v, ROW_HIT, sp_k)];
        lclip_ok = 1;
        say("STEP %d'S LOCKS COPIED", sp_k + 1);
        return 1;
    }
    if (!lclip_ok) {
        say("NOTHING COPIED: R2+A ON A STEP COPIES ITS LOCKS");
        return 1;
    }
    changed = 1;
    if (b == BTN_X) {
        L[cell_step_set(sp_v, ROW_HIT, sp_k)] = lclip;
        say("LOCKS PASTED ON STEP %d", sp_k + 1);
        return 1;
    }
    for (int i = 0; i < steps; i++)
        if (cell_hit(sp_v, ROW_HIT, i))
            L[cell_step_bit(sp_v, ROW_HIT, i)] = lclip, n++;
    say("LOCKS PASTED ON %d STEPS", n);
    return 1;
}

static void steppop_button(int b)
{
    int v = sp_v, steps = song.st.seq[v];
    switch (b) {
    case BTN_B:
    case BTN_MENU: sp_open = 0; return;
    case BTN_START: engine_set_playing(!live.playing); return;
    case BTN_L1:
        if (steps && live.playing)
            step_erase(); /* and on while it's held: ui_tick */
        else if (steps)
            say("HOLD L1 WHILE IT PLAYS TO ERASE STEPS");
        return;
    case BTN_R1:
        if (steps)
            step_tap();
        return;
    case BTN_SELECT:
        if (steps) {
            sp_layer = wrap(sp_layer + 1, NLAYER);
            say("X/Y: %s%s", layer_names[sp_layer], sp_layer ? " OF THE HIT STEP PICKED" : "");
        }
        return;
    case BTN_UP:
    case BTN_DOWN:
        if (steps)
            sp_row = wrap(sp_row + (b == BTN_DOWN ? 1 : -1), NROW + 1);
        return;
    }
    if (!sp_row) {
        if (b == BTN_A || b == BTN_LEFT || b == BTN_RIGHT) {
            lane_set_steps(v, !steps);
            changed = 1;
            say(steps ? "%s EUCLID: THE HITS SPREAD EVENLY" : "%s STEPS: THE SAME BEAT, STEP BY STEP", voice_names[v]);
        }
        return;
    }
    int r = sp_row - 1;
    Cell *c = &song.cell[v][r];
    sp_k = clampi(sp_k, 0, c->steps - 1);
    switch (b) {
    case BTN_LEFT:
    case BTN_RIGHT: sp_k = wrap(sp_k + (b == BTN_RIGHT ? 1 : -1), c->steps); return;
    case BTN_A: {
        int on = cell_step_flip(v, r, sp_k);
        say("%s %s  STEP %d %s  %d/%d", voice_names[v], row_names[r], sp_k + 1, on ? "ON" : "OFF", c->hits, c->steps);
        break;
    }
    case BTN_X:
    case BTN_Y:
        if (r == ROW_HIT && sp_layer != LY_LEN)
            lock_adjust(b == BTN_X ? 1 : -1);
        else {
            c->steps = (uint8_t)clampi(c->steps + (b == BTN_X ? 1 : -1), 1, MAX_STEPS);
            c->rot %= c->steps;
            cell_step_sync(v, r);
            say("%s %s  %d STEPS", voice_names[v], row_names[r], c->steps);
        }
        break;
    }
    changed = 1;
}

/* R2 + A / B on SYNTH: the voice's next / previous ready-made sound */
static void sound_step(int dir)
{
    if (syn_v == V_HAT) {
        say("THE HAT'S SOUNDS ARE ITS SAMPLES");
        return;
    }
    if (fm_sound_now(syn_v) >= 0)
        syn_snd[syn_v] = fm_sound_now(syn_v);
    syn_snd[syn_v] = wrap(syn_snd[syn_v] + dir, NSOUND);
    fm_sound_load(syn_v, syn_snd[syn_v]);
    if (!live.playing)
        engine_audition(syn_v);
    changed = 1;
    say("%s  %d/%d  %s", voice_names[syn_v], syn_snd[syn_v] + 1, NSOUND, fm_sound_name(syn_v, syn_snd[syn_v]));
}

/* the setting under the SYNTH page's cursor: a param, or -1 for the ready-made sound */
static int syn_at(void) { return syn_view ? syn_p : syn_v == V_HAT ? macros[syn_m].hat : macros[syn_m].fm; }

static void play_opened(int v)
{
    static const char *const rank[] = {"", "", " II", " III"};
    int id = clampi(form.got - 1, 0, NTIMB - 1);
    live.play_level = form.level;
    changed = 1;
    for (int t = 1; t < 1 << NTEX; t++) /* a level opens a fusion now and then */
        if (tex_need(t) == form.level && !(t >> TX_SPARK & 1)) {
            char keys[24] = "";
            for (int i = 0; i < NBEND; i++)
                if (t >> bender[i].tex & 1)
                    snprintf(keys + strlen(keys), sizeof keys - strlen(keys), "%s%s", keys[0] ? "+" : "", bender[i].name);
            say("%s: %s%s   %s: %s", voice_names[v], timb_name(id), rank[form.rank[id] & 3], tex_name(t), keys);
            return;
        }
    if (form.on[v] == form.got)
        say("%s: %s%s", voice_names[v], timb_name(id), rank[form.rank[id] & 3]);
    else /* (a drum set by hand keeps what it has) */
        say("FOUND %s%s", timb_name(id), rank[form.rank[id] & 3]);
}

/* the drums the hands hold here: not MIDI's, as a note whose end is lost would keep L1 / R1 from the pages */
static int play_hands(void)
{
    int m = 0;
    for (int v = 0; v < NV; v++)
        m |= (held[drum_btn[v]] || stick_drum == v) << v;
    return m;
}

/* L1 / R1 with a drum held: its timbre, back or on. With two held, L1 is the left one's and R1 the right one's, both on */
static void play_choose(int b)
{
    int drums = play_hands(), lo = -1, hi = -1;
    for (int v = 0; v < NV; v++)
        if (drums >> v & 1)
            lo = lo < 0 ? v : lo, hi = v;
    if (!form_found()) {
        say("PLAY A DRUM IN TIME TO FIND TIMBRES");
        return;
    }
    int v = b == BTN_L1 ? lo : hi;
    form_choose(v, lo == hi && b == BTN_L1 ? -1 : 1);
    live.worn[v] = form_worn(v);
    if (!live.playing)
        engine_trigger(v, 0.9f);
    changed = 1;
    say("%s: %s", voice_names[v], form.on[v] ? timb_name(form.on[v] - 1) : "PLAIN");
}

/* Call and answer (R2 + A on PLAY). The sheet plays a short phrase over a bar, the beat drawn back under it, and the next bar
 * is yours to play it back. Answered, it grows by a hit, and whole it gives way to a new one; else it is simply played again,
 * and rings of light then show where its hits fall. No score, nothing lost, and the beat never stops */
#define CALL_MAX 6
static struct {
    int n, again, idle, taps, wrong; /* its hits; played again as it was not answered; answers with no hand on it */
    int step[CALL_MAX], drum[CALL_MAX], got[CALL_MAX];
    double lit[NV];                  /* when a ring last set out through each section */
} call;

static void call_grow(void)
{
    int can[14], m = 0;
    for (int near_ = 2; !m && near_ > 0; near_--) /* on the first 14 steps, two apart where there is room */
        for (int k = 0; k < 14; k++) {
            int ok = 1;
            for (int i = 0; i < call.n; i++)
                ok &= abs(call.step[i] - k) >= near_;
            if (ok)
                can[m++] = k;
        }
    int at = call.n ? can[rand() % m] : 0, i = call.n++;
    for (; i > 0 && call.step[i - 1] > at; i--)
        call.step[i] = call.step[i - 1], call.drum[i] = call.drum[i - 1];
    int v = rand() % NV;
    while ((i > 0 && call.drum[i - 1] == v) || (i + 1 < call.n && call.drum[i + 1] == v)) /* never twice running */
        v = (v + 1) % NV;
    call.step[i] = at, call.drum[i] = v;
}

static void call_new(void) { call.n = 0, call_grow(), call_grow(); }

/* the phrase to the engine, played from step at */
static void call_out(int at)
{
    memset(live.call_mask, 0, sizeof live.call_mask);
    memset(live.call_stut, 0, sizeof live.call_stut);
    for (int i = 0; i < call.n; i++) {
        live.call_mask[call.step[i]] |= 1 << call.drum[i];
        if (i % 3 == 2) /* every third one stutters; a tap answers it */
            live.call_stut[call.step[i]] |= 1 << call.drum[i];
    }
    memset(call.got, 0, sizeof call.got);
    call.taps = call.wrong = 0;
    live.call_at = at, live.call_on = 1;
}
static int bar_after(double pos) { return ((int)floor(pos + 1.0) / 16 + 1) * 16; }

static void call_end(void)
{
    live.call_on = 0, form.hush = 0;
    for (int v = 0; v < NV; v++)
        form.rip[v] = -1.f;
}

static void call_toggle(void)
{
    if (live.call_on) {
        call_end();
        say("BACK TO THE BEAT");
        return;
    }
    if (!live.playing)
        engine_set_playing(1);
    call.again = call.idle = 0;
    for (int v = 0; v < NV; v++)
        call.lit[v] = -99.0;
    call_new();
    call_out(bar_after(engine_position()));
    say("LISTEN, THEN PLAY IT BACK");
}

/* a drum struck by hand while it is your turn */
static void call_tap(int v)
{
    double at = heard() - live.call_at - 16.0;
    if (!live.call_on || at < -0.8 || at > 15.0)
        return;
    call.taps++;
    int best = -1;
    for (int i = 0; i < call.n; i++)
        if (!call.got[i] && call.drum[i] == v && fabs(at - call.step[i]) < 0.8 &&
            (best < 0 || fabs(at - call.step[i]) < fabs(at - call.step[best])))
            best = i;
    if (best < 0)
        call.wrong++;
    else
        call.got[best] = 1, call.lit[v] = heard();
}

static void call_tick(void)
{
    if (!live.call_on)
        return;
    double now = engine_position();
    if (!live.playing || now < live.call_at - 17.0 || now > live.call_at + 32.0) { /* stopped, or the place in the song moved */
        if (live.playing)
            call_out(bar_after(now));
        else
            live.call_at = 1 << 30; /* until it plays */
    }
    else if (now >= live.call_at + 31.0) { /* how was it answered? */
        int all = call.wrong <= 1 + call.n / 3;
        for (int i = 0; i < call.n; i++)
            all &= call.got[i];
        call.idle = call.taps ? 0 : call.idle + 1;
        if (call.idle >= 3) { /* nobody there */
            call_end();
            return;
        }
        call.again = !all;
        if (all) {
            for (int i = 0; i < call.n; i++) {
                int v = call.drum[i];
                form.well[v] = 1;
                form.grow[v] = fminf(0.95f, form.grow[v] + 0.1f); /* nearer to opening: the next hit in time may */
            }
            if (call.n < CALL_MAX)
                call_grow(), say("ANSWERED: IT GROWS");
            else
                call_new(), say("THE WHOLE PHRASE. A NEW ONE");
        }
        call_out(live.call_at + 32);
    }
    double at = heard() - live.call_at;
    form.hush = at >= 0.0 && at < 15.5;
    for (int i = 0; i < call.n; i++)
        if (at >= call.step[i] && at < call.step[i] + 1.0)
            call.lit[call.drum[i]] = live.call_at + call.step[i];
    for (int v = 0; v < NV; v++) {
        float p = (float)(heard() - call.lit[v]) / 3.f;
        form.rip[v] = p >= 0.f && p < 1.3f ? p : -1.f;
    }
    for (int i = 0; i < call.n && call.again; i++) { /* a ring reaches the edge as the hit is due */
        float left = (float)(call.step[i] + 16.0 - at) / 3.f;
        if (left >= 0.f && left < 1.f && !call.got[i])
            form.rip[call.drum[i]] = 1.f - left;
    }
}

/* a drum is struck by hand: heard at once (what is held changes it already) */
static void play_strike(int v, float vel) { play_strike_by(v, vel, 0); }
static void play_strike_by(int v, float vel, int struck) /* struck: a MIDI note's, already sounding */
{
    perf_set();
    hold_ms[v] = 0;
    if (!struck)
        engine_trigger(v, vel);
    call_tap(v);
    if (form_play(v, play_now, 1.f))
        play_opened(v);
}

static void play_button(int b, int repeats)
{
    if (!repeats && b == BTN_A && held[BTN_R2])
        call_toggle();
    if (repeats || held[BTN_R2])
        return;
    for (int v = 0; v < NV; v++)
        if (b == drum_btn[v])
            play_strike(v, 1.f);
    if (b == BTN_SELECT && form_found())
        form.plain ^= 1, say(form.plain ? "THE PLAIN DRUMS" : "YOUR TIMBRES");
}

/* held: after a moment it rolls, sixteenths and from the second beat 32nds, and the longer the further it goes from a
 * valve's warmth to a memory's steps */
static float hold_open(int v) { return fmaxf(0.f, fminf(1.f, (hold_ms[v] - 220) / 2400.f)); }
static void play_rolls(int ms)
{
    int drums = play_held(), at = (int)floor(play_now * 2.0);
    for (int v = 0; v < NV; v++) {
        if (!(drums >> v & 1))
            hold_ms[v] = 0;
        else
            hold_ms[v] += ms;
        float open = hold_open(v);
        live.journey[v] = open <= 0.f ? 0 : 1 + (int)(open * 3.99f) > 4 ? 4 : 1 + (int)(open * 3.99f);
        if (at == hold_tick[v])
            continue;
        hold_tick[v] = at;
        int next = at + 1; /* the 32nd about to come */
        if (open <= 0.f || (hold_ms[v] < 1200 && next % 2))
            continue;
        float vel = 0.6f + 0.3f * open - (next % 2 ? 0.2f : 0.f);
        if (live.playing)
            live.pin_vel[v] = vel;
        else
            engine_trigger(v, vel);
        if (form_play(v, next * 0.5, 0.25f))
            play_opened(v);
    }
}

static void play_tick(int ms)
{
    if (!form.level)
        form_new(live.play_level), live.play_level = form.level;
    if (!play_on()) { /* away from it the beat is as it was */
        if (play_was_on) {
            memset(live.journey, 0, sizeof live.journey);
            memset(live.worn, 0, sizeof live.worn);
            memset(live.link, 0, sizeof live.link);
            live.bond = live.bond_turn = 0;
            call_end();
            memset(play_note, 0, sizeof play_note);
            stick_drum = -1, stick_tex = 0;
            perf_set();
        }
        play_was_on = 0;
        return;
    }
    if (!play_was_on)
        memset(play_note, 0, sizeof play_note); /* a note whose end never came */
    play_was_on = 1;
    play_now += ms * song.bpm / 15000.0;
    if (live.playing) { /* drawn towards the step that sounds */
        double d = live.step + 0.5 - play_now;
        play_now = fabs(d) > 2.0 ? live.step + 0.5 : play_now + d * 0.08;
    }
    int drums = play_held();
    form.linked = (drums & (drums - 1)) != 0;
    play_rolls(ms);
    perf_set();
    float deep = 1.f;
    for (int v = 0; v < NV; v++)
        if (drums >> v & 1)
            deep = fminf(deep, hold_open(v));
    live.link_d = 0.35f + 0.65f * deep;
    for (int v = 0; v < NV; v++)
        live.link[v] = form_next(drums, v) + 1;
    for (int v = 0; v < NV; v++)
        live.worn[v] = form_worn(v);
    float open[NV];
    for (int v = 0; v < NV; v++)
        open[v] = hold_open(v);
    int bond = form_bond(drums, open, &live.bond_a, &live.bond_b);
    if (bond && !form.pair[bond - 1]) {
        form.pair[bond - 1] = 1, live.play_level = ++form.level, changed = 1;
        say("SECRET PAIR %d/%d: %s", form_pairs(), NBOND, bond_name(bond - 1));
    }
    static int kept; /* two bars locked, and the pair turns over */
    kept = bond && bond == live.bond ? kept + ms : 0;
    int over = kept * song.bpm / 15000 >= 32;
    if (over && !live.bond_turn)
        say("%s TURNS OVER", bond_name(bond - 1));
    live.bond = bond, live.bond_turn = over;
    call_tick();
}

static int rec_tracks; /* a recording: 0 the mix, 1 each lane beside it */
int ui_rec_tracks(void) { return rec_tracks; }

void ui_play_save(char *line, int size)
{
    int n = snprintf(line, size, "%d", ui_play_level(0));
    for (int i = 0; i < NTIMB + NV; i++)
        n += snprintf(line + n, size - n, " %d", i < NTIMB ? form.rank[i] : form.on[i - NTIMB]);
    for (int i = 0; i < NV + NBOND; i++)
        n += snprintf(line + n, size - n, " %d", i < NV ? form.set[i] : form.pair[i - NV]);
    snprintf(line + n, size - n, " %d", rec_tracks);
}

void ui_play_load(const char *line)
{
    char *end;
    int level = (int)strtol(line, &end, 10);
    if (end == line)
        return;
    form_new(clampi(level, 1, 99)), live.play_level = form.level;
    for (int i = 0; i < NTIMB + NV; i++) {
        int x = (int)strtol(end, &end, 10); /* 0 past the end of the line */
        if (i < NTIMB)
            form.rank[i] = clampi(x, 0, 3);
        else
            form.on[i - NTIMB] = clampi(x, 0, NTIMB);
    }
    for (int i = 0; i < NV + NBOND; i++)
        *(i < NV ? &form.set[i] : &form.pair[i - NV]) = strtol(end, &end, 10) > 0;
    rec_tracks = strtol(end, &end, 10) > 0;
}

int ui_play_level(int set)
{
    if (set > 0)
        live.play_level = clampi(set, 1, 99), form_new(live.play_level);
    return live.play_level < 1 ? 1 : live.play_level;
}

/* the MOTION view: X / B on what is chosen */
static void motion_adjust(Mover *m, int row, int dir, int repeats)
{
    switch (row) {
    case MO_MOVES:
        m->target = (uint8_t)wrap(m->target + dir, move_targets(syn_v));
        if (m->target && !m->depth) /* heard at once */
            m->depth = 30, m->rate = m->rate ? m->rate : 2;
        break;
    case MO_SHAPE: m->shape = (uint8_t)wrap(m->shape + dir, NSHAPE); break;
    case MO_RATE: m->rate = (uint8_t)clampi(m->rate + dir, 0, NRATE - 1); break;
    case MO_DEPTH: m->depth = (int8_t)clampi(m->depth + dir * (repeats > 12 ? 5 : 1), -100, 100); break;
    }
}

static int morph_kit(void) { return song.morph_to && song.kit_used[song.morph_to - 1]; }

static void motion_button(int b, int repeats)
{
    int row = mo_r % NMOROW, dir = b == BTN_X ? 1 : -1;
    Mover *m = mo_r < MO_MORPH ? &song.mv[syn_v][mo_r / NMOROW] : NULL;
    switch (b) {
    case BTN_UP:
    case BTN_DOWN: mo_r = wrap(mo_r + (b == BTN_DOWN ? 1 : -1), MO_MORPH + 1); return;
    case BTN_LEFT:
    case BTN_RIGHT: syn_v = wrap(syn_v + (b == BTN_RIGHT ? 1 : -1), NV); syn_p = syn_p < nparam(syn_v) ? syn_p : nparam(syn_v) - 1; return;
    }
    if (m) {
        if (b != BTN_A)
            live.cur_kit = -1; /* no longer the kit's */
        if (b == BTN_A)
            engine_audition(syn_v);
        else if (b == BTN_X || b == BTN_B)
            motion_adjust(m, row, dir, repeats);
        else if (b == BTN_Y && !repeats) {
            if (row == MO_DEPTH)
                m->depth = (int8_t)-m->depth;
            else if (row == MO_SHAPE)
                m->seed++, say(m->shape >= SH_RANDOM && m->shape <= SH_PATTERN ? "NEW NUMBERS" : "RANDOM, DRIFT AND PATTERN HAVE NUMBERS TO ROLL");
            else if (row == MO_RATE)
                m->rate = (uint8_t)(rand() % NRATE);
            else
                motion_adjust(m, MO_MOVES, 1 + rand() % (move_targets(syn_v) - 1), 0);
        }
        return;
    }
    if (b == BTN_A && !repeats) { /* the next kit there is, then none */
        int i = song.morph_to;
        do
            i = wrap(i + 1, NKIT + 1);
        while (i && !song.kit_used[i - 1]);
        song.morph_to = i;
        if (!i)
            say("NO KIT  (THEY ARE SAVED ON SONG)");
    }
    else if (!morph_kit())
        say("A CHOOSES A KIT TO MORPH TO");
    else if (b == BTN_Y && !repeats)
        song.morph = song.morph < 50 ? 100 : 0;
    else if (b == BTN_X || b == BTN_B)
        song.morph = clampi(song.morph + dir * (repeats > 12 ? 5 : 1), 0, 100);
}

static void action(int b, int repeats)
{
    if (held[BTN_R2] && is_dpad(b))
        return; /* d-pad is a punch-in FX while R2 is held */
    if (held[BTN_R2] && steppop_locks(b))
        return;
    if (held[BTN_R2] && b == BTN_X) {
        tap_tempo(); /* global, on every page */
        changed = 1;
        return;
    }
    if (held[BTN_R2] && b == BTN_SELECT) { /* brickio's audio pop-up, on every page */
        if (aud_toggle)
            aud_toggle();
        else
            say("THE AUDIO POP-UP NEEDS BRICKIO");
        return;
    }
    if (sp_open) {
        steppop_button(b);
        return;
    }
    if (b == BTN_START && held[BTN_B] && page == PAGE_PATTERN) { /* B + START: the lane's sequencer */
        if (b_was.ok) {
            memcpy(song.cell[b_was.v], b_was.cell, sizeof b_was.cell);
            song.st = b_was.st;
        }
        b_was.ok = 0;
        steppop_open(0);
        return;
    }
    b_was.ok = 0;
    if (page == PAGE_PLAY && (b == BTN_L1 || b == BTN_R1) && play_hands()) {
        if (!repeats)
            play_choose(b);
        return;
    }
    if (page == PAGE_PLAY && b != BTN_L1 && b != BTN_R1 && b != BTN_START && b != BTN_MENU) {
        play_button(b, repeats);
        return;
    }
    if (page == PAGE_SYNTH && held[BTN_R2] && b == BTN_Y) {
        if (!repeats)
            syn_view = wrap(syn_view + 1, NSYN), say("%s", syn_view == SYN_ALL ? "EVERY SETTING" : syn_view ? "MOTION" : "SIMPLE");
        return;
    }
    if (page == PAGE_SYNTH && held[BTN_R2] && (b == BTN_A || b == BTN_B)) {
        if (!repeats)
            sound_step(b == BTN_A ? 1 : -1);
        return;
    }

    switch (b) {
    case BTN_L1:
        page = wrap(page - 1, PAGE_COUNT);
        return;
    case BTN_R1:
        page = wrap(page + 1, PAGE_COUNT);
        return;
    case BTN_START:
        engine_set_playing(!live.playing);
        return;
    case BTN_SELECT:
        song.sweep_rate = wrap(song.sweep_rate + 1, NSWEEP);
        say("L2 SWEEP  %s", sweep_rate_name(song.sweep_rate));
        changed = 1;
        return;
    case BTN_MENU:
        quit = 1;
        return;
    }

    changed = 1;
    if (page == PAGE_PATTERN) {
        Cell *c = &song.cell[pat_v][pat_r];
        int steps = song.st.seq[pat_v]; /* a step lane: A opens its steps, the rest work on them */
        if (b == BTN_B) {
            b_was.ok = 1, b_was.v = pat_v, b_was.st = song.st;
            memcpy(b_was.cell, song.cell[pat_v], sizeof b_was.cell);
        }
        switch (b) {
        case BTN_UP: pat_r = wrap(pat_r - 1, NROW); break;
        case BTN_DOWN: pat_r = wrap(pat_r + 1, NROW); break;
        case BTN_LEFT: pat_v = wrap(pat_v - 1, NV); break;
        case BTN_RIGHT: pat_v = wrap(pat_v + 1, NV); break;
        case BTN_A:
            if (steps)
                steppop_open(1 + pat_r);
            else
                c->on = !c->on;
            break;
        case BTN_B:
            c->hits = c->hits > 1 ? c->hits - 1 : c->steps;
            if (steps)
                cell_spread(pat_v, pat_r, c->hits);
            say("%s %s  %d/%d", voice_names[pat_v], row_names[pat_r], c->hits, c->steps);
            break;
        case BTN_Y:
            euclid_permute(c);
            if (steps)
                cell_spread(pat_v, pat_r, c->hits);
            say("%s %s  E(%d,%d) >%d", voice_names[pat_v], row_names[pat_r], c->hits, c->steps, c->rot);
            break;
        case BTN_X:
            if (steps) {
                cell_step_turn(pat_v, pat_r, 1);
                say("%s %s  STEPS TURNED", voice_names[pat_v], row_names[pat_r]);
                break;
            }
            c->rot = (c->rot + 1) % c->steps;
            say("%s %s  >%d", voice_names[pat_v], row_names[pat_r], c->rot);
            break;
        }
    }
    else if (page == PAGE_MIX) {
        switch (b) {
        case BTN_LEFT:
        case BTN_RIGHT:
            mix_v = wrap(mix_v + (b == BTN_RIGHT ? 1 : -1), NV + 1);
            if (mix_v < NV && mix_p >= NMIXROW)
                mix_p = NMIXROW - 1; /* the master's extra row has no voice equivalent */
            break;
        case BTN_UP: mix_adjust(+1); break;
        case BTN_DOWN: mix_adjust(-1); break;
        case BTN_A:
            mix_p = wrap(mix_p + 1, mix_v == NV ? NMIXROW_MASTER : NMIXROW);
            if (mix_p == MIX_PAN && mix_v < NV && engine_mono_clock())
                mix_p = MIX_DRIVE; /* no pan in mono + clock mode */
            say("%s", mix_row_names[mix_v == NV][mix_p]);
            break;
        case BTN_Y:
            if (mix_v < NV)
                song.mute[mix_v] = !song.mute[mix_v];
            break;
        case BTN_X:
            if (mix_v < NV)
                song.solo[mix_v] = !song.solo[mix_v];
            break;
        }
    }
    else if (page == PAGE_SONG)
        song_action(b);
    else if (page == PAGE_FX) {
        switch (b) {
        case BTN_UP: fx_r = wrap(fx_r - 1, NFXSLOT + 1); break;
        case BTN_DOWN: fx_r = wrap(fx_r + 1, NFXSLOT + 1); break;
        case BTN_LEFT: fx_c = wrap(fx_c - 1, 4); break;
        case BTN_RIGHT: fx_c = wrap(fx_c + 1, 4); break;
        case BTN_B: adjust_fx(-1, repeats); break; /* X up, B down (held: they keep going) */
        case BTN_X: adjust_fx(+1, repeats); break;
        case BTN_Y: if (!repeats) dice_fx(); break; /* the dice */
        }
    }
    else if (syn_view == SYN_MOTION)
        motion_button(b, repeats);
    else {
        switch (b) {
        case BTN_UP:
        case BTN_DOWN:
            if (syn_view)
                syn_p = wrap(syn_p + (b == BTN_DOWN ? 1 : -1), nparam(syn_v));
            else
                syn_m = wrap(syn_m + (b == BTN_DOWN ? 1 : -1), NMACRO);
            break;
        case BTN_LEFT:
        case BTN_RIGHT:
            syn_v = wrap(syn_v + (b == BTN_RIGHT ? 1 : -1), NV);
            if (syn_p >= nparam(syn_v))
                syn_p = nparam(syn_v) - 1;
            break;
        case BTN_B: /* X up, B down (held: they keep going) */
        case BTN_X:
            if (syn_at() < 0)
                sound_step(b == BTN_X ? 1 : -1);
            else
                adjust_param(syn_v, syn_at(), b == BTN_X ? 1 : -1, repeats);
            break;
        case BTN_Y: /* the dice */
            if (repeats)
                break;
            if (syn_at() < 0)
                sound_step(1 + rand() % (NSOUND - 1));
            else
                dice_param(syn_v, syn_at());
            break;
        case BTN_A: engine_audition(syn_v); break;
        }
    }
}

/* ---------------------------------------------------------------- AUDIO */

/* HI5's rows of brickio's pop-up (heading "HI5"), under its devices. ROUTING first: brickio's routing page
 * (mcroute.h; left / right step its presets, A opens it). With every voice in the main mix (MIX ONLY): ROUTE,
 * TARGET, DEPTH and GAIN, the input into the FM voices as before. With any on an output of its own: each FM
 * voice's own modulator (SUB IN ... PERC IN: an input or another voice) and what it does (SUB MOD ...: its
 * target, A, and depth, left / right), then GAIN. Last RECORD, what R2 + START records: the setup's, not the song's */
enum { IR_ROUTE, IR_TARGET, IR_DEPTH, IR_GAIN, IR_REC, IR_SRC0, IR_MOD0 = IR_SRC0 + MCR_NFM };
static int in_chans = 2; /* the interface's inputs, from the platform (ui_set_channels) */
void ui_set_channels(int in_ch, int out_ch) { in_chans = in_ch, (void)out_ch; }
static void in_value(char *v, int n, void *ud)
{
    int k = (int)(intptr_t)ud;
    if (k >= IR_MOD0) {
        int i = k - IR_MOD0;
        snprintf(v, (size_t)n, "%s %d", in_target_name(song.in_vtarget[i]), song.in_vdepth[i]);
        return;
    }
    if (k >= IR_SRC0) {
        int src = song.in_src[k - IR_SRC0];
        snprintf(v, (size_t)n, "%s%s%s", src >= MCR_SRC_VOICE1 ? "FM FROM " : "", mcr_src_name(src),
                 mcr_src_present(src, in_chans) ? "" : ": NOT ON THIS INTERFACE");
        return;
    }
    switch (k) {
    case IR_ROUTE: snprintf(v, (size_t)n, "%s", in_route_name(song.in_route)); break;
    case IR_TARGET: snprintf(v, (size_t)n, "%s", in_target_name(song.in_target)); break;
    case IR_DEPTH: snprintf(v, (size_t)n, "%d", song.in_depth); break;
    case IR_REC: snprintf(v, (size_t)n, "%s", rec_tracks ? "MIX + EACH DRUM" : "MIX"); break;
    case IR_GAIN: {
        /* the input's level after the gain, peak dBFS */
        float m = in_disp;
        if (m < 0.001f)
            snprintf(v, (size_t)n, "%+d DB   LEVEL --", song.in_gain);
        else
            snprintf(v, (size_t)n, "%+d DB   LEVEL %+.0f DB%s", song.in_gain, 20.f * log10f(m), m >= 1.f ? " CLIP" : "");
        break;
    }
    }
}
static void in_adjust(int dir, void *ud)
{
    ui_lock();
    int k = (int)(intptr_t)ud;
    if (k >= IR_MOD0)
        song.in_vdepth[k - IR_MOD0] = clampi(song.in_vdepth[k - IR_MOD0] + dir * 5, 0, 100);
    else if (k >= IR_SRC0)
        song.in_src[k - IR_SRC0] = wrap(song.in_src[k - IR_SRC0] + dir, NINSRC);
    switch (k) {
    case IR_ROUTE: song.in_route = wrap(song.in_route + dir, NINROUTE); break;
    case IR_TARGET: song.in_target = wrap(song.in_target + dir, NINTARGET); break;
    case IR_DEPTH: song.in_depth = clampi(song.in_depth + dir * 5, 0, 100); break;
    case IR_REC: rec_tracks = !rec_tracks; break;
    case IR_GAIN: song.in_gain = clampi(song.in_gain + dir, IN_GAIN_MIN, IN_GAIN_MAX); break;
    }
    changed = 1;
    ui_unlock();
}
static void in_route_press(void *ud) /* A: off, or back to every FM voice */
{
    (void)ud;
    ui_lock();
    song.in_route = song.in_route == IN_OFF ? IN_ALL : IN_OFF;
    changed = 1;
    ui_unlock();
}
static void in_src_press(void *ud) /* A: off, or the first pair */
{
    int v = (int)(intptr_t)ud - IR_SRC0;
    ui_lock();
    song.in_src[v] = song.in_src[v] == MCR_SRC_OFF ? MCR_SRC_PAIR1 : MCR_SRC_OFF;
    changed = 1;
    ui_unlock();
}
static void in_rec_press(void *ud) { in_adjust(1, ud); }
static void in_mod_press(void *ud) /* A: the next target */
{
    int v = (int)(intptr_t)ud - IR_MOD0;
    ui_lock();
    song.in_vtarget[v] = wrap(song.in_vtarget[v] + 1, NINTARGET);
    changed = 1;
    ui_unlock();
}
#define ROW(l, k, p) {l, in_value, in_adjust, p, (void *)(intptr_t)(k)}
#define ROUTING {"ROUTING", uar_row_value, uar_row_adjust, uar_row_press, &mcr_page, 0}
static const UapRow in_rows[] = {
    ROUTING, ROW("ROUTE", IR_ROUTE, in_route_press), ROW("TARGET", IR_TARGET, NULL),
    ROW("DEPTH", IR_DEPTH, NULL), ROW("GAIN", IR_GAIN, NULL), ROW("RECORD", IR_REC, in_rec_press),
};
static const UapRow in_rows_mc[] = {
    ROUTING,
    ROW("SUB IN", IR_SRC0 + V_SUB, in_src_press),
    ROW("SUB MOD", IR_MOD0 + V_SUB, in_mod_press),
    ROW("KICK IN", IR_SRC0 + V_KICK, in_src_press),
    ROW("KICK MOD", IR_MOD0 + V_KICK, in_mod_press),
    ROW("SNARE IN", IR_SRC0 + V_SNARE, in_src_press),
    ROW("SNARE MOD", IR_MOD0 + V_SNARE, in_mod_press),
    ROW("PERC IN", IR_SRC0 + V_PERC, in_src_press),
    ROW("PERC MOD", IR_MOD0 + V_PERC, in_mod_press),
    ROW("GAIN", IR_GAIN, NULL),
    ROW("RECORD", IR_REC, in_rec_press),
};
#undef ROW
#undef ROUTING
const UapRow *ui_input_rows(int *n)
{
    int pv = mcr_per_voice(&mcr_routing);
    *n = pv ? (int)(sizeof in_rows_mc / sizeof *in_rows_mc) : (int)(sizeof in_rows / sizeof *in_rows);
    return pv ? in_rows_mc : in_rows;
}
int ui_held(int b) { return b >= 0 && b < BTN_COUNT && held[b]; }

/* the update prompt takes the buttons while it is up; the music keeps playing */
static void update_action(int b)
{
    int st = upd->state;
    if (st == UP_INSTALLING || st == UP_INSTALLED)
        return;
    if (b == BTN_A && (st == UP_AVAILABLE || st == UP_FAILED))
        upd_install();
    else if (b == BTN_B || b == BTN_MENU) {
        upd_open = 0;
        if (st == UP_AVAILABLE)
            say("V%s IS OFFERED AGAIN NEXT TIME", upd->latest);
    }
}

/* R2 + L1 / R1: back a change, and forth again. R2 + START: record, and end it. On every page */
static int global_button(int b)
{
    char m[600];
    if (!held[BTN_R2] || (b != BTN_L1 && b != BTN_R1 && b != BTN_START))
        return 0;
    if (b == BTN_START) {
        if (wr_poll(m, sizeof m)) /* (one that has just ended, not said yet) */
            say("%s", m);
        const char *trk[MCR_NLANE]; /* the lanes engine_render_tracks makes, by the routing page's names */
        for (int l = 0; l < MCR_NLANE; l++)
            trk[l] = mcr_lane_info[l].name;
        if (wr_state() == WR_ENDING)
            say("STILL WRITING THE LAST RECORDING");
        else if (wr_state() != WR_OFF)
            wr_stop();
        else if (wr_tracks(trk, rec_tracks ? MCR_NLANE : 0), !wr_start("rec", "HI5", 16))
            say("CAN'T RECORD: %s", strerror(errno));
        else if (live.playing)
            say("RECORDS FROM THE NEXT BAR   R2+START ENDS IT");
        else {
            engine_set_playing(1);
            say("RECORDING%s   R2+START ENDS IT", rec_tracks ? " EACH DRUM" : "");
        }
        return 1;
    }
    int p = hand_step(b == BTN_L1 ? -1 : 1);
    if (p < 0)
        say(b == BTN_L1 ? "NOTHING TO UNDO" : "NOTHING TO REDO");
    else {
        say("%s: %s", b == BTN_L1 ? "UNDONE" : "REDONE", page_names[p]);
        changed = 1;
        if (sp_open && !song.st.seq[sp_v])
            sp_row = 0;
    }
    return 1;
}

static int fill_l2, fill_cc; /* what holds FILL: L2 with R2, a pedal over MIDI */
void ui_midi_gone(void)
{
    fill_cc = 0;
    live.fill = fill_l2;
}

/* a press, and what it changed kept for UNDO: each roll of the dice, switch and ready-made sound by itself, an adjustment
 * as one */
static void by_hand(int b, int repeats)
{
    int single = b == BTN_Y || b == BTN_A || (b == BTN_B && held[BTN_R2]);
    hand_begin();
    action(b, repeats);
    hand_end(single ? 0 : 1 + b, page, now_ms);
}

static int repeatable(int b)
{
    if (is_dpad(b))
        return !held[BTN_R2];
    if (b == BTN_X && held[BTN_R2])
        return 0; /* tap tempo never auto-repeats */
    if (sp_open)
        return !held[BTN_R2] && sp_row && (b == BTN_X || b == BTN_Y);
    return (page == PAGE_SYNTH || page == PAGE_FX) && (b == BTN_X || b == BTN_B);
}

void ui_button(int b, int down)
{
    if (b < 0 || b >= BTN_COUNT || held[b] == down)
        return;
    held[b] = down;
    if (!pad_ready)
        pn_init(&pad), pad.tap_mods = 0, pad_ready = 1; /* HI5's L2 is the sweep, START plays at once */
    PnAction pa;
    pn_button(&pad, b, down, (unsigned)now_ms, &pa);
    ui_lock();
    if (b == BTN_L2) { /* the sweep, or with R2 held first FILL, until L2 is let go */
        fill_l2 = down && held[BTN_R2] && !upd_open;
        live.filter_held = down && !fill_l2;
        live.fill = fill_l2 || fill_cc;
    }
    if (down && is_dpad(b) && !upd_open && !np_is_open())
        note_dpad_press(b);
    if (upd_open) {
        if (down)
            update_action(b);
    }
    else if (np_is_open()) {
        hand_begin();
        if (down)
            name_button(b);
        hand_end(0, page, now_ms);
    }
    else if (down && !global_button(b))
        by_hand(b, 0);
    update_fx(); /* also picks up FX type edits */
    ui_unlock();
}

void ui_tick(int ms)
{
    now_ms += ms;
    atomic_store_explicit(&notes_play, page != PAGE_PLAY ? 0 : play_on() ? 1 : 2, memory_order_relaxed);
    if (toast_ms > 0)
        toast_ms -= ms;
    if (upd && upd->state == UP_AVAILABLE && !upd_asked) {
        upd_asked = upd_open = 1;
        ui_lock();
        update_fx(); /* the prompt lets go of any effect held */
        ui_unlock();
    }
    char done[600];
    if (wr_poll(done, sizeof done))
        say("%s", done);
    if (pad_ready) {
        PnAction r[8];
        int n = pn_tick(&pad, (unsigned)now_ms, r, 8);
        for (int i = 0; i < n; i++) {
            int b = r[i].button;
            if (np_is_open() && !upd_open && held[b] && is_dpad(b))
                name_button(b);
            if (!held[b] || !repeatable(b) || upd_open || np_is_open())
                continue;
            ui_lock();
            by_hand(b, r[i].repeat);
            update_fx();
            ui_unlock();
        }
    }
    if (sp_open && held[BTN_L1] && !held[BTN_R2] && live.playing && song.st.seq[sp_v] && !upd_open) {
        ui_lock();
        hand_begin();
        step_erase();
        hand_end(1 + BTN_L1, page, now_ms);
        ui_unlock();
    }
    ui_lock();
    play_tick(ms);
    ui_unlock();
    float k = expf(-ms / 120.f);
    for (int v = 0; v <= NV; v++) {
        float m = live.meter[v];
        meter_disp[v] = m > meter_disp[v] * k ? m : meter_disp[v] * k;
    }
    in_disp = live.in_meter > in_disp * k ? live.in_meter : in_disp * k;
    for (int v = 0; v < NV; v++) {
        uint32_t t = live.trig_count[v];
        if (t != seen_trig[v]) {
            seen_trig[v] = t;
            flash[v] = live.call_on && live.hit_vel[v] < 0.35f ? fmaxf(flash[v], 0.15f) : 1.f; /* (the beat behind a call) */
        }
        else
            flash[v] *= expf(-ms / 90.f);
        for (int r = 0; r < NROW; r++) {
            uint32_t c = live.row_count[v][r];
            if (c != seen_row[v][r]) {
                seen_row[v][r] = c;
                rflash[v][r] = 1.f;
                if (r == ROW_HIT)
                    ripple[v] = 0.f;
            }
            else
                rflash[v][r] *= expf(-ms / (r == ROW_GLITCH ? 220.f : 130.f));
        }
        ripple[v] = fminf(1.f, ripple[v] + ms / 350.f);
        spin[v] = fmodf(spin[v] + ms * (0.0008f + 0.012f * rflash[v][ROW_GLITCH]), 6.2831853f);
    }
}

/* -------------------------------------------------------------- drawing */

static void text_c(int cx, int y, const char *s, uint32_t c, int font)
{
    gfx_text(cx - gfx_text_w(s, font) / 2, y, s, c, font);
}

/* the same over a drawing: a dark edge keeps it readable */
static void text_halo(int cx, int y, const char *s, uint32_t c, uint32_t edge)
{
    static const signed char at[4][2] = {{-2, 0}, {2, 0}, {0, -2}, {0, 2}};
    for (int i = 0; i < 4; i++)
        text_c(cx + at[i][0], y + at[i][1], s, edge, FONT_SMALL);
    text_c(cx, y, s, c, FONT_SMALL);
}

static void play_icon(int x, int y, int h, uint32_t c)
{
    for (int j = 0; j < h; j++) {
        int w = (j < h / 2 ? j : h - 1 - j) + 1;
        gfx_fill(x, y + j, w, 1, c);
    }
}

/* a small header badge, right-aligned at *bx; moves *bx left past it */
static void badge(int *bx, const char *s, uint32_t bg, uint32_t fg)
{
    int w = gfx_text_w(s, FONT_SMALL) + 10;
    *bx -= w;
    gfx_fill(*bx, 11, w, 22, bg);
    gfx_text(*bx + 5, 11, s, fg, FONT_SMALL);
    *bx -= 6;
}

static void draw_header(void)
{
    gfx_fill(0, 0, SCREEN_W, HEADER_H, C_PANEL);
    gfx_text(10, 2, "HI5", C_TEXT, FONT_LARGE);

    int x = 76;
    for (int p = 0; p < PAGE_COUNT; p++) {
        int w = gfx_text_w(page_names[p], FONT_SMALL) + 12;
        if (p == page)
            gfx_fill(x, 10, w, 24, C_ACCENT);
        else
            gfx_rect(x, 10, w, 24, 1, C_LINE);
        gfx_text(x + 6, 11, page_names[p], p == page ? 0xffffff : C_DIM, FONT_SMALL);
        x += w + 4;
    }

    char bpm[16];
    snprintf(bpm, sizeof bpm, "%.1f", song.bpm);
    int bw = gfx_text_w(bpm, FONT_LARGE);
    gfx_text(SCREEN_W - 10 - bw, 2, bpm, C_TEXT, FONT_LARGE);
    int ix = SCREEN_W - 10 - bw - 26, bx = ix - 10;
    if (song.out_mode == OUT_MONO_CLOCK)
        badge(&bx, "CLK", C_SOLO, 0x000000);
    if (song.sync_mode != SYNC_OFF) {
        const SyncStatus *ss = sync_status();
        int linked = ss->leading || ss->following;
        badge(&bx, ss->leading ? "LEAD" : ss->following ? "FOLLOW" : "SYNC", linked ? 0x50aaff : C_PANEL2,
              linked ? 0x000000 : C_DIM);
    }
    if (song.song_mode) {
        /* song mode: the chain step and slot that are playing */
        char s[16];
        int n = chain_len();
        if (n && live.chain_pos < n && song.chain_slot[live.chain_pos])
            snprintf(s, sizeof s, "%d:%c", live.chain_pos + 1, 'A' + song.chain_slot[live.chain_pos] - 1);
        else
            snprintf(s, sizeof s, "SONG");
        badge(&bx, s, C_PLAY, 0x000000);
    }
    int rec = wr_state();
    if (rec == WR_ON || rec == WR_ARMED) { /* a red light by the tempo, blinking till the bar line; the time where there is room */
        char s[16];
        snprintf(s, sizeof s, "%d:%02d", wr_seconds() / 60, wr_seconds() % 60);
        if (rec == WR_ON && bx - gfx_text_w(s, FONT_SMALL) - 12 > x)
            badge(&bx, s, C_MUTE, 0xffffff);
        gfx_disc(ix + 8, 22, 9.f, rec == WR_ON || now_ms / 250 % 2 ? C_MUTE : C_LINE);
    }
    else if (live.playing)
        play_icon(ix, 12, 20, C_PLAY);
    else {
        gfx_fill(ix, 12, 6, 20, C_DIM);
        gfx_fill(ix + 10, 12, 6, 20, C_DIM);
    }

    int cur = live.step % 16;
    for (int i = 0; i < 16; i++) {
        uint32_t c = i % 4 == 0 ? C_LINE + 0x101010 : C_LINE;
        if (i == cur && live.playing)
            c = C_TEXT;
        gfx_fill(i * 40 + 1, HEADER_H + 3, 38, 5, c);
    }
}

static void draw_footer(void)
{
    static const char *const hints[PAGE_COUNT] = {
        "A:ON/OFF B:FEWER Y:EUCLID X:ROTATE R2+X:TAP B+START:STEPS",
        "<>:VOICE ^v:ADJUST A:NEXT ROW Y:MUTE X:SOLO",
#ifdef HI5_BRICKPRO
        "X/B:+/- Y:DICE A:HIT R2+A/B:SOUND R2+Y:VIEW HOME:RANDOM",
#else
        "X/B:+/- Y:DICE A:HIT R2+A/B:SOUND R2+Y:VIEW SWITCH:RAND",
#endif
        "DPAD:SELECT B:- X:+ Y:DICE R2+DPAD:PLAY HOLD MENU:AUDIO",
        "", /* song page: depends on the cursor */
        "TAP A DRUM  HOLD:ROLL +L1/R1:TIMBRE  SELECT:PLAIN  R2+A:CALL",
    };
    const char *hint = hints[page];
    if (page == PAGE_PLAY && live.call_on)
        hint = "LISTEN, THEN PLAY IT BACK   R2+A:BACK TO THE BEAT";
    if (page == PAGE_PATTERN && song.st.seq[pat_v])
        hint = "A:STEPS B:FEWER Y:NEW X:TURN R2+X:TAP B+START:EUCLID";
    if (sp_open)
        hint = !song.st.seq[sp_v]                           ? "A OR <>: EUCLID / STEPS  B:CLOSE"
               : sp_row == 1 + ROW_HIT && held[BTN_R2] ? "R2+  A:COPY THE LOCKS  X:PASTE  Y:PASTE ON EVERY STEP"
               : sp_row ? "<>:STEP A:SET X/Y:CHANGE SELECT:WHAT R1:TAP L1:ERASE B:CLOSE"
                        : "A OR <>: EUCLID / STEPS  ^v:ROW  R1:TAP L1:ERASE B:CLOSE";
    if (page == PAGE_SYNTH && syn_view == SYN_MOTION)
        hint = mo_r == MO_MORPH ? "X/B:HOW FAR  A:THE NEXT KIT  Y:STRAIGHT ACROSS  R2+Y:VIEW"
               : mo_r % NMOROW == MO_DEPTH ? "X/B:+/-  Y:TURN IT ROUND  A:HIT  R2+Y:VIEW"
               : mo_r % NMOROW == MO_SHAPE ? "X/B:+/-  Y:NEW RANDOM NUMBERS  A:HIT  R2+Y:VIEW"
                                           : "X/B:+/-  Y:DICE  A:HIT  R2+Y:VIEW";
    if (page == PAGE_SONG)
        hint = sg_cur == SG_SYNC    ? "^v:OFF/AUTO/LEAD/FOLLOW  (WIFI MUST BE ON)"
               : sg_cur == SG_MIDI  ? "^v:MIDI CLOCK AUTO/SEND/FOLLOW/OFF  (USB)"
               : sg_cur == SG_START ? "^v:FOLLOW / IGNORE START AND STOP"
               : sg_on_chain()   ? "^v:SLOT A:BARS X:PASTE Y:COPY R2+Y:CLEAR R2+A:PLAY B:SONG"
               : sg_on_kit()     ? "KIT  A:LOAD X:SAVE SOUNDS Y:NAME R2+Y:CLEAR B:SONG"
                                 : "A:LOAD X:SAVE Y:COPY R2+Y:CLEAR B:SONG R2+B:CHAIN";
    gfx_fill(0, FOOTER_Y, SCREEN_W, SCREEN_H - FOOTER_Y, C_PANEL);
    gfx_text(8, FOOTER_Y + 2, hint, C_DIM, FONT_SMALL);

    int x = SCREEN_W - 8;
    char s[48] = "";
    if (live.fx_src >= 0)
        snprintf(s, sizeof s, "%s", fx_type_name(song.fx[live.fx_src].type));
    for (int sl = 0; sl < NFXSLOT; sl++)
        if (live.fx_held[sl] && !fx_is_source(song.fx[sl].type) && strlen(s) < 30)
            snprintf(s + strlen(s), sizeof s - strlen(s), "%s%s", s[0] ? "+" : "",
                     fx_type_name(song.fx[sl].type));
    if (live.fill && strlen(s) < 30)
        snprintf(s + strlen(s), sizeof s - strlen(s), "%sFILL", s[0] ? "+" : "");
    if (s[0]) {
        int w = gfx_text_w(s, FONT_SMALL) + 12;
        x -= w;
        gfx_fill(x, FOOTER_Y + 2, w, 20, C_MUTE);
        gfx_text(x + 6, FOOTER_Y + 2, s, 0xffffff, FONT_SMALL);
        x -= 6;
    }
    if (live.filter_held || live.sweep_hand != 0.f) {
        /* the Brick Pro's left stick pushed up: the high-pass */
        int hp = !live.filter_held && live.sweep_hand < 0.f;
        int w = 96;
        x -= w;
        gfx_fill(x, FOOTER_Y + 2, w, 20, C_PANEL2);
        gfx_fill(x, FOOTER_Y + 2, (int)(w * live.cutoff_norm), 20, C_ACCENT);
        gfx_text(x + 6, FOOTER_Y + 2, hp ? "HPF" : "LPF", 0xffffff, FONT_SMALL);
    }
}

/* a message takes the footer's place for its second and a half: no page's controls are ever under it */
static void draw_toast(void)
{
    if (toast_ms <= 0)
        return;
    gfx_fill(0, FOOTER_Y, SCREEN_W, SCREEN_H - FOOTER_Y, C_ACCENT);
    gfx_text((SCREEN_W - gfx_text_w(toast, FONT_SMALL)) / 2, FOOTER_Y + 2, toast, 0xffffff, FONT_SMALL);
}

static int voice_active(int v)
{
    int any_solo = 0;
    for (int i = 0; i < NV; i++)
        any_solo |= song.solo[i];
    return !song.mute[v] && (!any_solo || song.solo[v]);
}

static void draw_voice_headers(int sel)
{
    for (int v = 0; v < NV; v++) {
        int x = v * 128 + 3;
        uint32_t bg = gfx_mix(C_PANEL, vcol[v], 0.15f + 0.6f * flash[v]);
        gfx_fill(x, BODY_Y, 122, 22, bg);
        if (v == sel)
            gfx_fill(x, BODY_Y + 20, 122, 2, vcol[v]);
        if (vis_level(v) > 0.f)
            vis_scope(v, x + 1, BODY_Y, 120, 20, gfx_mix(bg, vcol[v], 0.55f));
        text_halo(x + 61, BODY_Y + 1, voice_names[v], voice_active(v) ? vcol[v] : C_DIM, bg);
    }
}

/* the rings react to the voice as it is heard, as RadioScan's do: HIT wears its waveform, with a ripple running out
 * from each hit; STUT's pulses are joined into a shape that lights on every ratchet; GLCH's petals burst open on a
 * glitch. A Euclidean lane's hits are round, a step lane's square. Behind them, the mix's spectrum */
static void draw_pattern(void)
{
    vis_spectrum(BODY_Y + 24, FOOTER_Y - 4, C_BG);
    draw_voice_headers(pat_v);
    const int y0 = BODY_Y + 24, rh = (FOOTER_Y - 2 - y0) / NROW;
    for (int v = 0; v < NV; v++)
        for (int r = 0; r < NROW; r++) {
            const Cell *c = &song.cell[v][r];
            int x = v * 128 + 3, y = y0 + r * rh, w = 122, h = rh - 4;
            int sel = v == pat_v && r == pat_r, steps = song.st.seq[v];
            float fl = c->on || r == ROW_HIT ? rflash[v][r] : 0.f, lv = vis_level(v);
            uint32_t col = c->on ? vcol[v] : gfx_mix(C_DIM, vcol[v], 0.25f);
            uint32_t bg = gfx_mix(c->on ? C_PANEL2 : C_PANEL, vcol[v], (sel ? 0.12f : 0.f) + 0.14f * fl);
            gfx_fill_a(x, y, w, h, bg, c->on || sel ? 205 : 170);
            if (sel)
                gfx_rect(x, y, w, h, 3, vcol[v]);
            else
                gfx_rect(x, y, w, h, 1, gfx_mix(C_LINE, vcol[v], 0.8f * fl));

            gfx_text(x + 7, y + 3, row_names[r], c->on ? col : C_DIM, FONT_SMALL);
            char s[16];
            snprintf(s, sizeof s, steps ? "STEP" : ">%d", c->rot);
            gfx_text(x + w - 7 - gfx_text_w(s, FONT_SMALL), y + 3, s, steps ? gfx_mix(C_DIM, vcol[v], 0.6f) : C_DIM,
                     FONT_SMALL);

            float cx = x + w / 2.f, cy = y + 24 + (h - 24) / 2.f, rad = (h - 24) / 2.f - 9.f;
            int n = c->steps, ph = live.step % n;
            float dot = fminf(6.f, 2.7f * rad / n); /* a long row's dots are smaller */
            gfx_ring(cx, cy, rad, 1.5f, C_LINE);
            if (r == ROW_HIT) {
                if (ripple[v] < 1.f)
                    gfx_ring(cx, cy, rad * (0.3f + 0.65f * ripple[v]), 1.5f, gfx_mix(vcol[v], bg, ripple[v]));
                vis_ring(v, cx, cy, rad * 0.55f, rad * 0.36f, gfx_mix(bg, vcol[v], 0.35f + 0.5f * lv), lv > 0.5f ? 1.6f : 1.f);
            }
            else if (r == ROW_GLITCH && c->on)
                vis_petals(cx, cy, rad * 0.45f, rad * 0.95f, 5 + v, 0.12f + 0.2f * lv + 0.68f * fl, spin[v],
                           gfx_mix(bg, vcol[v], 0.3f + 0.6f * fl));
            float px[MAX_STEPS], py[MAX_STEPS];
            int hit[MAX_STEPS], first = -1, last = -1;
            for (int i = 0; i < n; i++) {
                float a = -1.5707963f + 6.2831853f * i / n;
                px[i] = cx + rad * cosf(a), py[i] = cy + rad * sinf(a);
                hit[i] = cell_hit(v, r, i);
                if (!hit[i])
                    continue;
                if (r == ROW_STUT) { /* the pulses' shape; one alone points from the centre */
                    if (last >= 0)
                        gfx_line(px[last], py[last], px[i], py[i], 1.f + 1.5f * fl, gfx_mix(gfx_mix(bg, col, 0.45f), 0xffffff, fl));
                    if (first < 0)
                        first = i;
                }
                last = i;
            }
            if (r == ROW_STUT && first >= 0)
                gfx_line(px[last], py[last], first == last ? cx : px[first], first == last ? cy : py[first], 1.f + 1.5f * fl,
                         gfx_mix(gfx_mix(bg, col, 0.45f), 0xffffff, fl));
            for (int i = 0; i < n; i++) {
                int now = i == ph && (live.playing || live.step > 0);
                float d = hit[i] ? dot + (now && c->on ? 2.5f * fl : 0.f) : fminf(2.5f, dot * 0.6f);
                uint32_t dc = !hit[i] ? C_DIM : now && c->on ? gfx_mix(col, 0xffffff, fl) : col;
                if (steps && hit[i])
                    gfx_fill((int)(px[i] - d * 0.9f + .5f), (int)(py[i] - d * 0.9f + .5f), (int)(d * 1.8f + .5f),
                             (int)(d * 1.8f + .5f), dc);
                else
                    gfx_disc(px[i], py[i], d, dc);
                if (now)
                    gfx_ring(px[i], py[i], dot + 3.5f, 2.f, C_TEXT);
            }
            if (c->on)
                snprintf(s, sizeof s, "%d/%d", c->hits, n);
            else
                snprintf(s, sizeof s, "OFF");
            text_halo((int)cx, (int)cy - gfx_font_h(FONT_SMALL) / 2, s, c->on ? C_TEXT : C_DIM, bg);
        }
}

static void draw_steppop(void)
{
    if (!sp_open)
        return;
    int v = sp_v, steps = song.st.seq[v], x = 14, y = BODY_Y + 2, w = SCREEN_W - 28, h = FOOTER_Y - 6 - y, rh = 82;
    uint32_t col = vcol[v];
    float lv = vis_level(v);
    gfx_fill(x, y, w, h, C_PANEL);
    gfx_rect(x, y, w, h, 2, gfx_mix(col, 0xffffff, 0.5f * flash[v]));
    char s[48];
    snprintf(s, sizeof s, "%s SEQUENCER", voice_names[v]);
    gfx_text(x + 14, y + 10, s, C_TEXT, FONT_SMALL);
    if (steps) {
        snprintf(s, sizeof s, "X/Y: %s", sp_row == 1 + ROW_HIT || !sp_layer ? layer_names[sp_layer] : "LENGTH");
        gfx_text(x + w - 14 - gfx_text_w(s, FONT_SMALL), y + 10, s, sp_layer && sp_row <= 1 ? C_SOLO : C_DIM, FONT_SMALL);
    }
    /* the sequencer, either: the one in use lit */
    int fy = y + 38;
    gfx_fill(x + 12, fy, w - 24, 32, sp_row ? C_PANEL2 : gfx_mix(C_PANEL2, col, 0.18f));
    if (!sp_row)
        gfx_rect(x + 12, fy, w - 24, 32, 2, col);
    for (int k = 0; k < 2; k++) {
        int bx = x + w / 2 - 130 + k * 134, on = !steps == !k;
        if (on)
            gfx_fill(bx, fy + 5, 126, 22, col);
        text_c(bx + 63, fy + 5, k ? "STEPS" : "EUCLID", on ? 0x000000 : C_DIM, FONT_SMALL);
    }
    /* the voice, as it is heard */
    gfx_fill(x + 12, y + 78, w - 24, 44, gfx_mix(C_PANEL, col, 0.05f + 0.12f * lv));
    vis_scope(v, x + 12, y + 78, w - 24, 44, gfx_mix(C_LINE, col, 0.3f + 0.7f * lv));
    for (int r = 0; r < NROW; r++) {
        const Cell *c = &song.cell[v][r];
        int ry = y + 132 + r * rh, rs = sp_row == r + 1, n = c->steps;
        gfx_text(x + 14, ry + 10, row_names[r], rs ? C_TEXT : C_DIM, FONT_SMALL);
        snprintf(s, sizeof s, "%d/%d", c->hits, n);
        gfx_text(x + 14, ry + 34, s, c->on ? gfx_mix(C_DIM, col, rflash[v][r]) : C_LINE, FONT_SMALL);
        int gx = x + 74, gw = w - 86, gy = ry + 4, gh = rh - 16;
        int cur = live.playing ? live.step % n : -1, k = rs && steps ? clampi(sp_k, 0, n - 1) : -1;
        for (int i = 0; i < n; i++) {
            int x0 = gx + gw * i / n, x1 = gx + gw * (i + 1) / n - 2, hit = c->on && cell_hit(v, r, i);
            uint32_t fc = hit ? (steps ? col : gfx_mix(C_PANEL2, col, 0.45f)) : i % 4 ? C_PANEL2 : C_LINE;
            gfx_fill(x0, gy, x1 - x0, gh, fc);
            if (i == cur) { /* the step playing fills with the voice's level */
                gfx_fill(x0, gy, x1 - x0, gh, hit ? gfx_mix(fc, 0xffffff, 0.4f + 0.6f * rflash[v][r]) : C_DIM);
                int f = (int)(gh * lv);
                if (!hit)
                    gfx_fill(x0, gy + gh - f, x1 - x0, f, gfx_mix(C_DIM, col, 0.5f));
            }
            if (steps && r == ROW_HIT && hit) { /* its locks: the layer's value, or a mark for any */
                const StepLock *L = &song.st.lock[v][cell_step_bit(v, r, i)];
                char t[16];
                lock_text(L, sp_layer, t, sizeof t, 0);
                if (t[0] && gfx_text_w(t, FONT_SMALL) <= x1 - x0)
                    text_c((x0 + x1) / 2, gy + gh / 2 - 11, t, 0x000000, FONT_SMALL);
                else if (t[0] || (sp_layer == LY_LEN && step_locked(L)))
                    gfx_fill(x0 + 3, gy + 3, 6, 6, 0x000000);
            }
            if (i == k)
                gfx_rect(x0 - 2, gy - 3, x1 - x0 + 4, gh + 6, 2, C_TEXT);
        }
    }
}

static void draw_mix(void)
{
    const int cw = SCREEN_W / (NV + 1), ty = BODY_Y + 46, th = 136;
    for (int i = 0; i <= NV; i++) {
        int x = i * cw + 2, w = cw - 4;
        int is_master = i == NV;
        uint32_t col = is_master ? C_TEXT : vcol[i];
        int on = is_master || voice_active(i);
        int vol = is_master ? song.master : song.vol[i];
        if (i == mix_v) {
            gfx_fill(x, BODY_Y, w, FOOTER_Y - 4 - BODY_Y, gfx_mix(C_PANEL2, col, 0.10f));
            gfx_rect(x, BODY_Y, w, FOOTER_Y - 4 - BODY_Y, 3, col);
        }
        else
            gfx_fill(x, BODY_Y, w, FOOTER_Y - 4 - BODY_Y, C_PANEL);
        text_c(x + w / 2, BODY_Y + 8, is_master ? "MASTER" : voice_names[i], on ? col : C_DIM, FONT_SMALL);

        if (vis_level(i) > 0.f) /* what it plays (after the fader), under its name */
            vis_scope(i, x + 6, BODY_Y + 29, w - 12, 15, gfx_mix(C_PANEL2, col, 0.4f + 0.6f * vis_level(i)));
        int fx = x + w / 2 - 16;
        int lvl_sel = i == mix_v && mix_p == MIX_LEVEL;
        gfx_fill(fx, ty, 14, th, C_LINE);
        int fh = th * vol / 100;
        gfx_fill(fx, ty + th - fh, 14, fh, on ? col : C_DIM);
        gfx_fill(fx - 8, ty + th - fh - 4, 30, 8, lvl_sel || i != mix_v ? 0xffffff : 0x9a9aaa);

        float m = sqrtf(fminf(1.f, meter_disp[i]));
        int mh = (int)(th * m);
        gfx_fill(fx + 26, ty, 10, th, C_PANEL2);
        gfx_fill(fx + 26, ty + th - mh, 10, mh, m > 0.95f ? C_MUTE : C_PLAY);

        char s[8];
        snprintf(s, sizeof s, "%d", vol);
        text_c(x + w / 2, ty + th + 6, s, C_TEXT, FONT_SMALL);

        /* rows under the fader: label, value, and a thin bar */
        for (int row = 1; row < (is_master ? NMIXROW_MASTER : NMIXROW); row++) {
            int ry = ty + th + 34 + (row - 1) * 34, bx = x + 8, bw = w - 16;
            int sel = i == mix_v && mix_p == row;
            int pan = row == MIX_PAN && !is_master;
            int mono = pan && engine_mono_clock();
            int val, bar = 1;
            if (is_master) {
                val = row == MXM_DRIVE  ? song.master_drive
                      : row == MXM_TIME ? song.verb_time
                      : row == MXM_TONE ? song.verb_tone
                                        : song.verb_type;
                if (row == MXM_VERB) {
                    snprintf(s, sizeof s, "%s", verb_names[song.verb_type]);
                    bar = 0;
                }
                else
                    snprintf(s, sizeof s, "%d", val);
            }
            else {
                val = pan ? song.pan[i] : row == MIX_DRIVE ? song.drive[i] : song.send[i];
                if (mono)
                    snprintf(s, sizeof s, "MONO");
                else if (pan)
                    snprintf(s, sizeof s, val == 0 ? "C" : val < 0 ? "L%d" : "R%d", abs(val));
                else
                    snprintf(s, sizeof s, "%d", val);
            }
            gfx_text(bx, ry, mix_row_names[is_master][row], sel ? 0xffffff : C_DIM, FONT_SMALL);
            if (!bar) {
                /* a word, not a number: put it where the bar would go */
                gfx_text(bx + bw - gfx_text_w(s, FONT_SMALL), ry + 14, s, sel ? col : C_TEXT, FONT_SMALL);
                continue;
            }
            gfx_text(bx + bw - gfx_text_w(s, FONT_SMALL), ry, s, mono ? C_DIM : sel ? col : C_TEXT, FONT_SMALL);
            gfx_fill(bx, ry + 20, bw, 6, C_LINE);
            if (mono)
                continue; /* pan is greyed out: the output is summed to mono */
            if (pan) {
                int cx = bx + bw / 2, dx = val * (bw / 2) / 100;
                gfx_fill(dx < 0 ? cx + dx : cx, ry + 20, abs(dx) + 1, 6, sel ? col : C_DIM);
                gfx_fill(cx - 1, ry + 18, 2, 10, 0xffffff);
            }
            else
                gfx_fill(bx, ry + 20, bw * val / 100, 6, sel ? col : C_DIM);
        }

        if (!is_master) {
            int by = FOOTER_Y - 40;
            gfx_fill(x + 8, by, 38, 28, song.mute[i] ? C_MUTE : C_PANEL2);
            text_c(x + 27, by + 4, "M", song.mute[i] ? 0xffffff : C_DIM, FONT_SMALL);
            gfx_fill(x + w - 46, by, 38, 28, song.solo[i] ? C_SOLO : C_PANEL2);
            text_c(x + w - 27, by + 4, "S", song.solo[i] ? 0x000000 : C_DIM, FONT_SMALL);
        }
    }
}

static void draw_synth_simple(void)
{
    const int y0 = BODY_Y + 24, rh = (FOOTER_Y - 2 - y0) / NMACRO;
    for (int v = 0; v < NV; v++)
        for (int m = 0; m < NMACRO; m++) {
            int p = v == V_HAT ? macros[m].hat : macros[m].fm;
            int x = v * 128 + 3, y = y0 + m * rh, w = 122, h = rh - 4, sel = v == syn_v && m == syn_m;
            gfx_fill(x, y, w, h, sel ? gfx_mix(C_PANEL2, vcol[v], 0.2f) : C_PANEL);
            if (sel)
                gfx_rect(x, y, w, h, 2, vcol[v]);
            const char *name = v == V_HAT && p == NPARAM + HX_SHINE ? "SHINE" : v == V_HAT && p == H_LOOP ? "LOOP" : v == V_HAT && p == H_START ? "START" : macros[m].name;
            char s[16];
            float t;
            int lo = 0;
            if (p < 0) { /* the ready-made sound: its name across, a dot for each */
                int now = fm_sound_now(v);
                snprintf(s, sizeof s, "%s", now < 0 ? "OWN SOUND" : fm_sound_name(v, now));
                gfx_text(x + 6, y + 2, s, sel ? vcol[v] : C_TEXT, FONT_SMALL);
                for (int i = 0; i < NSOUND; i++)
                    gfx_disc(x + 11 + i * (w - 22) / (float)(NSOUND - 1), y + h - 11, i == now ? 4.5f : 2.f, i == now ? vcol[v] : C_LINE);
                continue;
            }
            param_format(v, p, s, sizeof s);
            gfx_text(x + 6, y + 2, name, sel ? vcol[v] : C_DIM, FONT_SMALL);
            gfx_text(x + w - 6 - gfx_text_w(s, FONT_SMALL), y + 2, s, C_TEXT, FONT_SMALL);
            lo = param_def(v, p)->min;
            int hi = param_max(v, p), bx = x + 6, bw = w - 12, by = y + h - 18, bh = 12;
            t = hi > lo ? (float)(*param_ptr(v, p) - lo) / (hi - lo) : 0.f;
            gfx_fill(bx, by, bw, bh, C_LINE);
            /* brighter as the voice sounds */
            uint32_t c = gfx_mix(gfx_mix(C_LINE, vcol[v], 0.65f), vcol[v], flash[v]);
            if (lo < 0) {
                int mid = bx + bw / 2, end = bx + (int)(bw * t);
                gfx_fill(end < mid ? end : mid, by, abs(end - mid) + 2, bh, c);
            }
            else
                gfx_fill(bx, by, (int)(bw * t), bh, c);
        }
}

/* the MOTION view: each voice's two modulators, what they move first, their shape as it runs over them; the morph below */
static void draw_motion(void)
{
    const int y0 = BODY_Y + 26, rh = 30, scope = 40, ph = scope + NMOROW * rh + 6;
    static const char *const names[NMOROW] = {"", "", "RATE", "DEPTH"};
    for (int v = 0; v < NV; v++)
        for (int k = 0; k < NMOVE; k++) {
            const Mover *m = &song.mv[v][k];
            int x = v * 128 + 3, w = 122, y = y0 + k * ph, on = m->target != 0;
            uint32_t col = on ? vcol[v] : C_LINE;
            /* one cycle of it (eight of the held values' steps), a dot where it stands */
            gfx_fill(x, y, w, scope - 4, C_PANEL);
            gfx_fill(x + 6, y + (scope - 4) / 2, w - 12, 1, C_LINE);
            float mid = y + (scope - 4) * 0.5f, amp = 13.f, last = 0.f;
            int runs = m->shape == SH_RANDOM || m->shape == SH_DRIFT;
            if (m->shape < SH_FOLLOW)
                for (int i = 0; i <= w - 24; i++) {
                    float at = move_shape(m, (double)i / (w - 23) * (runs ? 8 : 1));
                    float yy = mid - amp * at;
                    if (i)
                        gfx_fill(x + 6 + i, (int)fminf(yy, last), 2, (int)fabsf(yy - last) + 2, gfx_mix(C_PANEL, col, 0.7f));
                    last = yy;
                }
            else {
                char s[16];
                snprintf(s, sizeof s, "%s", voice_names[m->shape - SH_FOLLOW]);
                gfx_text(x + 6, y + 8, s, on ? vcol[m->shape - SH_FOLLOW] : C_DIM, FONT_SMALL);
            }
            if (on)
                gfx_disc(x + w - 9, mid - amp * live.move_out[v][k], 4.f, 0xffffff);

            for (int r = 0; r < NMOROW; r++) {
                int yy = y + scope - 2 + r * rh, h = rh - 3, sel = v == syn_v && mo_r == k * NMOROW + r;
                gfx_fill(x, yy, w, h, sel ? gfx_mix(C_PANEL2, vcol[v], 0.2f) : C_PANEL);
                char s[16];
                if (r == MO_MOVES)
                    snprintf(s, sizeof s, "%s", on ? move_target_name(v, m->target) : "MOVES -");
                else if (r == MO_SHAPE)
                    snprintf(s, sizeof s, "%s", move_shape_name(m->shape));
                else if (r == MO_RATE)
                    move_rate_name(m, s, sizeof s);
                else
                    snprintf(s, sizeof s, m->depth ? "%+d%%" : "0%%", m->depth);
                uint32_t tc = !on ? C_DIM : r == MO_MOVES ? vcol[v] : C_TEXT;
                if (r == MO_DEPTH) {
                    int cx = x + w / 2, dx = m->depth * (w / 2 - 6) / 100;
                    gfx_fill(x + 6, yy + h - 5, w - 12, 2, C_LINE);
                    gfx_fill(dx < 0 ? cx + dx : cx, yy + h - 5, abs(dx) + 1, 2, on ? vcol[v] : C_DIM);
                }
                int ty = yy + (r == MO_DEPTH ? 0 : 3);
                if (names[r][0]) {
                    gfx_text(x + 6, ty, r == MO_RATE && m->shape >= SH_FOLLOW ? "FALL" : names[r], sel ? vcol[v] : C_DIM, FONT_SMALL);
                    gfx_text(x + w - 6 - gfx_text_w(s, FONT_SMALL), ty, s, tc, FONT_SMALL);
                }
                else
                    gfx_text(x + 6, ty, s, tc, FONT_SMALL);
                if (sel)
                    gfx_rect(x, yy, w, h, 2, vcol[v]);
            }
        }

    int y = y0 + NMOVE * ph + 2, h = FOOTER_Y - 4 - y, sel = mo_r == MO_MORPH, there = morph_kit();
    gfx_fill(3, y, SCREEN_W - 9, h, sel ? gfx_mix(C_PANEL2, C_ACCENT, 0.2f) : C_PANEL);
    if (sel)
        gfx_rect(3, y, SCREEN_W - 9, h, 2, C_ACCENT);
    int ty = y + (h - gfx_font_h(FONT_SMALL)) / 2, bx = 250, bw = 310;
    gfx_text(12, ty, "MORPH TO", sel ? C_TEXT : C_DIM, FONT_SMALL);
    char s[KIT_NAME + 12];
    snprintf(s, sizeof s, there ? "KIT %s" : "NO KIT", there ? kit_label(song.morph_to - 1) : "");
    for (int n = (int)strlen(s); n > 0 && gfx_text_w(s, FONT_SMALL) > bx - 126;)
        s[--n] = 0;
    gfx_text(120, ty, s, there ? C_TEXT : C_DIM, FONT_SMALL);
    gfx_fill(bx, y + h / 2 - 3, bw, 6, C_LINE);
    if (there) {
        gfx_fill(bx, y + h / 2 - 3, bw * song.morph / 100, 6, C_ACCENT);
        gfx_disc(bx + bw * song.morph / 100, y + h / 2, 6.f, 0xffffff);
        snprintf(s, sizeof s, "%d%%", song.morph);
        gfx_text(SCREEN_W - 16 - gfx_text_w(s, FONT_SMALL), ty, s, C_TEXT, FONT_SMALL);
    }
}

/* the PLAY page: the world, and as few words as will do */
/* a button on the screen: its letter or arrow in a ring, lit while it is down; a drum's in the shape it has (v, or -1) */
static void draw_key(int cx, int cy, int btn, uint32_t c, int down, int v)
{
    static const char *const letter[BTN_COUNT] = {[BTN_A] = "A", [BTN_B] = "B", [BTN_X] = "X", [BTN_Y] = "Y"};
    if (v >= 0)
        form_key(v, cx, cy, c, down);
    else {
        if (down)
            gfx_disc(cx, cy, 15.f, c);
        gfx_ring(cx, cy, 15.f, 2.f, c);
    }
    uint32_t ink = down ? C_BG : gfx_mix(c, C_TEXT, 0.4f);
    if (letter[btn]) {
        text_c(cx, cy - gfx_font_h(FONT_SMALL) / 2, letter[btn], ink, FONT_SMALL);
        return;
    }
    for (int i = 0; i < 10; i++) { /* a triangle */
        int w = i + 1;
        if (btn == BTN_UP)
            gfx_fill(cx - w / 2, cy - 6 + i, w, 1, ink);
        else if (btn == BTN_DOWN)
            gfx_fill(cx - w / 2, cy + 5 - i, w, 1, ink);
        else if (btn == BTN_LEFT)
            gfx_fill(cx - 6 + i, cy - w / 2, 1, w, ink);
        else
            gfx_fill(cx + 5 - i, cy - w / 2, 1, w, ink);
    }
}

static void draw_play(void)
{
    int tex = textures(), drums = play_held(), on[NV], fused = (tex & (tex - 1)) != 0;
    float open[NV];
    for (int v = 0; v < NV; v++)
        on[v] = !drums || drums >> v & 1 ? tex : 0, open[v] = hold_open(v);
    form_draw(play_now, flash, (const float (*)[NROW])rflash, vcol, on, drums, open);
    for (int v = 0; v < NV; v++) {
        int x = FORM_X(v), id = (live.worn[v] & 255) - 1;
        float fx, fy; /* every button has its line into its section; held, it is live */
        form_foot(v, &fx, &fy);
        if (drums >> v & 1)
            form_wire(x, 345, fx, fy, v, gfx_mix(vcol[v], C_TEXT, 0.5f), 1.f);
        else
            gfx_line(x, 344, fx, fy, 1.f, gfx_mix(C_BG, vcol[v], 0.35f));
        draw_key(x, 362, drum_btn[v], vcol[v], drums >> v & 1, v);
        text_c(x, 383, voice_names[v], id >= 0 ? gfx_mix(vcol[v], C_TEXT, 0.4f) : C_DIM, FONT_SMALL);
    }
    for (int i = 0; i < NBEND; i++) {
        int x = 182 + i * 150, down = tex >> bender[i].tex & 1;
        for (int v = 0; v < NV && down; v++) /* into the drums it changes */
            if (!drums || drums >> v & 1)
                form_wire(x - 32, 417, FORM_X(v), 402, v, gfx_mix(0xa886ff, vcol[v], 0.4f), drums ? 1.f : 0.6f);
        draw_key(x - 32, 432, bender[i].btn, down ? C_ACCENT : gfx_mix(C_DIM, C_ACCENT, 0.45f), down, -1);
        gfx_text(x - 10, 432 - gfx_font_h(FONT_SMALL) / 2, bender[i].name, down ? C_TEXT : C_DIM, FONT_SMALL);
    }
    char s[48];
    snprintf(s, sizeof s, "LEVEL %d", form.level);
    gfx_text(10, 56, s, C_DIM, FONT_SMALL);
    if (form_pairs())
        snprintf(s, sizeof s, "TIMBRES %d/%d  PAIRS %d/%d", form_found(), NTIMB, form_pairs(), NBOND);
    else
        snprintf(s, sizeof s, "TIMBRES %d/%d", form_found(), NTIMB);
    gfx_text(630 - gfx_text_w(s, FONT_SMALL), 56, s, C_DIM, FONT_SMALL);
    double turn = heard() - live.call_at;
    if (live.call_on)
        text_c(320, 56, turn < 0.0 ? "A CALL IS COMING" : turn < 15.5 ? "LISTEN" : "YOUR TURN", turn < 15.5 ? C_DIM : C_TEXT, FONT_SMALL);
    else if (live.bond)
        text_c(320, 56, bond_name(live.bond - 1), C_TEXT, FONT_SMALL);
    else if (fused && tex_need(tex) <= live.play_level)
        text_c(320, 56, tex_name(tex), 0xa886ff, FONT_SMALL);
}

static void draw_synth(void)
{
    draw_voice_headers(syn_v);
    if (syn_view != SYN_ALL) {
        if (syn_view == SYN_MOTION)
            draw_motion();
        else
            draw_synth_simple();
        return;
    }
    /* two screens of it, the one the cursor is on: the nine every voice has, and the ones after them */
    const int y0 = BODY_Y + 24, after = syn_p >= NPARAM, rh = (FOOTER_Y - 2 - y0) / NFMX;
    if (!after)
        gfx_text(8, y0 + NPARAM * rh + 14, "DOWN: WAVEFORMS, GRAINS, CLICK, SNAP, FM BY ANOTHER DRUM", C_DIM, FONT_SMALL);
    for (int v = 0; v < NV; v++) {
        int first = after ? NPARAM : 0, np = after ? nparam(v) : NPARAM;
        for (int p = first; p < np; p++) {
            const ParamDef *d = param_def(v, p);
            int x = v * 128 + 3, y = y0 + (p - first) * rh, w = 122, h = rh - 3;
            int sel = v == syn_v && p == syn_p;
            gfx_fill(x, y, w, h, sel ? gfx_mix(C_PANEL2, vcol[v], 0.15f) : C_PANEL);
            if (sel)
                gfx_rect(x, y, w, h, 2, vcol[v]);
            int ty = y + 1;
            gfx_text(x + 5, ty, d->name, sel ? vcol[v] : C_DIM, FONT_SMALL);
            char s[16];
            param_format(v, p, s, sizeof s);
            gfx_text(x + w - 5 - gfx_text_w(s, FONT_SMALL), ty, s, C_TEXT, FONT_SMALL);

            int bh = 5, bx = x + 5, bw = w - 10, by = y + h - 9;
            gfx_fill(bx, by, bw, bh, C_LINE);
            int hi = param_max(v, p), lo = d->min, val = *param_ptr(v, p);
            float t = hi > lo ? (float)(val - lo) / (hi - lo) : 0.f;
            if (lo < 0) {
                int mid = bx + bw / 2, end = bx + (int)(bw * t);
                gfx_fill(end < mid ? end : mid, by, abs(end - mid) + 1, bh, vcol[v]);
            }
            else
                gfx_fill(bx, by, (int)(bw * t), bh, vcol[v]);
        }
    }
}

/* the song page keeps the pattern page's rings: each slot is a small ring
 * whose 15 dots are the voice rows it holds, and the chain is one big ring
 * of 16 nodes that the playhead walks around */
static void draw_song(void)
{
    gfx_text(14, BODY_Y + 2, "PATTERNS", C_DIM, FONT_SMALL);
    for (int i = 0; i < NSLOT; i++) {
        float cx = 50 + (i % 4) * 74, cy = BODY_Y + 64 + (i / 4) * 86;
        int used = song.slot_used[i], sel = sg_cur == i, cur = live.cur_slot == i;
        if (sel)
            gfx_ring(cx, cy, 35, 2.5f, C_ACCENT);
        gfx_ring(cx, cy, 22, cur ? 2.5f : 1.5f, used ? (cur ? C_TEXT : C_DIM) : C_LINE);
        char l[2] = {(char)('A' + i), 0};
        text_c((int)cx, (int)cy - gfx_font_h(FONT_LARGE) / 2, l, used ? C_TEXT : C_LINE, FONT_LARGE);
        if (!used)
            continue;
        for (int v = 0; v < NV; v++)
            for (int r = 0; r < NROW; r++) {
                float a = -1.5707963f + 6.2831853f * (v * NROW + r) / (NV * NROW);
                int on = song.slot_cell[i][v][r].on && !song.slot_mute[i][v];
                gfx_disc(cx + 28.5f * cosf(a), cy + 28.5f * sinf(a), on ? 2.5f : 1.3f, on ? vcol[v] : C_DIM);
            }
    }

    /* kits: a row of eight small rings, one dot per voice sized by its level */
    /* and the name of the one chosen, or else of the one that plays */
    gfx_text(14, BODY_Y + 186, "KITS", C_DIM, FONT_SMALL);
    int named = sg_on_kit() ? sg_cur - SG_KIT0 : live.cur_kit;
    if (named >= 0 && song.kit_name[named][0])
        gfx_text(66, BODY_Y + 186, song.kit_name[named], sg_on_kit() ? C_TEXT : C_DIM, FONT_SMALL);
    for (int i = 0; i < NKIT; i++) {
        float cx = 32 + i * 38, cy = BODY_Y + 236;
        int used = song.kit_used[i], sel = sg_cur == SG_KIT0 + i, cur = live.cur_kit == i;
        if (sel)
            gfx_ring(cx, cy, 27, 2.5f, C_ACCENT);
        gfx_ring(cx, cy, 15, cur ? 2.5f : 1.5f, used ? (cur ? C_TEXT : C_DIM) : C_LINE);
        char l[2] = {(char)('1' + i), 0};
        text_c((int)cx, (int)cy - gfx_font_h(FONT_SMALL) / 2, l, used ? C_TEXT : C_LINE, FONT_SMALL);
        if (!used)
            continue;
        for (int v = 0; v < NV; v++) {
            float a = -1.5707963f + 6.2831853f * v / NV;
            gfx_disc(cx + 21.f * cosf(a), cy + 21.f * sinf(a), 1.5f + 2.f * song.kit_vol[i][v] / 100.f,
                     song.kit_vol[i][v] ? vcol[v] : C_DIM);
        }
    }

    const float cx = 466.f, cy = BODY_Y + 200.f, R = 136.f;
    int n = chain_len();
    vis_ring(VIS_MIX, cx, cy, R * 0.68f, R * 0.17f, gfx_mix(C_BG, C_ACCENT, 0.25f + 0.55f * vis_level(VIS_MIX)), 1.5f);
    gfx_ring(cx, cy, R, 1.5f, C_LINE);
    for (int i = 0; i < NCHAIN; i++) {
        float a = -1.5707963f + 6.2831853f * i / NCHAIN;
        float px = cx + R * cosf(a), py = cy + R * sinf(a);
        int s = song.chain_slot[i], sel = sg_cur == SG_CHAIN0 + i, in = i < n;
        int playing = song.song_mode && in && live.chain_pos == i;
        if (s) {
            uint32_t disc = in ? gfx_mix(C_PANEL2, C_ACCENT, 0.55f) : C_PANEL2;
            gfx_disc(px, py, 15.f, disc);
            char l[2] = {(char)('A' + s - 1), 0};
            text_c((int)px, (int)py - gfx_font_h(FONT_SMALL) / 2, l, in ? 0xffffff : C_DIM, FONT_SMALL);
            if (song.chain_bars[i] > 1) {
                char b[6];
                snprintf(b, sizeof b, "x%d", song.chain_bars[i]);
                text_c((int)(cx + (R + 36.f) * cosf(a)), (int)(cy + (R + 36.f) * sinf(a)) - 9, b,
                       in ? C_TEXT : C_DIM, FONT_SMALL);
            }
        }
        else
            gfx_disc(px, py, 3.f, C_DIM);
        if (playing)
            gfx_ring(px, py, 19.f, 2.f, C_TEXT);
        if (sel)
            gfx_ring(px, py, playing ? 24.f : 20.f, 2.5f, C_ACCENT);
    }

    /* the MIDI clock over USB, between the kits and Wi-Fi sync: LINK while
     * Bricks follow this one (or it follows one); the mode blue while
     * following a clock, green while sending one */
    for (int k = 0; k < 2; k++) {
        int x = 14 + k * 144, y = BODY_Y + 268, w = 138, h = 28, sel = sg_cur == (k ? SG_START : SG_MIDI);
        gfx_fill(x, y, w, h, sel ? gfx_mix(C_PANEL2, C_ACCENT, 0.18f) : C_PANEL);
        if (sel)
            gfx_rect(x, y, w, h, 2, C_ACCENT);
        uint32_t lc = sel ? C_ACCENT + 0x303030 : C_DIM;
        if (k) {
            gfx_text(x + 8, y + 4, "START", lc, FONT_SMALL);
            const char *v = song.midi_clock_only ? "IGNORE" : "FOLLOW";
            gfx_text(x + w - 8 - gfx_text_w(v, FONT_SMALL), y + 4, v, song.midi_clock_only ? C_ACCENT : C_TEXT,
                     FONT_SMALL);
            continue;
        }
        int links = midi_links(), lf = link_follow_state(), in = midi_following();
        int out = live.playing && midi_ports() && !in && (song.midi_mode == MIDI_AUTO || song.midi_mode == MIDI_SEND);
        gfx_text(x + 8, y + 4, links || lf == 2 ? "LINK" : "MIDI", lc, FONT_SMALL);
        const char *v = midi_mode_names[clampi(song.midi_mode, 0, NMIDIMODE - 1)];
        gfx_text(x + w - 8 - gfx_text_w(v, FONT_SMALL), y + 4, v,
                 in ? 0x46b4ff : out ? C_PLAY : song.midi_mode == MIDI_OFF || !midi_ports() ? C_DIM : C_TEXT, FONT_SMALL);
    }

    /* wifi sync panel under the slots */
    {
        const SyncStatus *ss = sync_status();
        int x = 14, y = BODY_Y + 300, w = 282, h = FOOTER_Y - 10 - y, sel = sg_cur == SG_SYNC;
        int on = song.sync_mode != SYNC_OFF, linked = ss->leading || ss->following;
        gfx_fill(x, y, w, h, sel ? gfx_mix(C_PANEL2, C_ACCENT, 0.18f) : C_PANEL);
        if (sel)
            gfx_rect(x, y, w, h, 2, C_ACCENT);
        gfx_text(x + 8, y + 4, "WIFI SYNC", sel ? C_ACCENT + 0x303030 : C_DIM, FONT_SMALL);
        gfx_text(x + 7, y + 25, sync_mode_names[song.sync_mode], on ? 0x50aaff : C_TEXT, FONT_LARGE);
        char st[40];
        if (!on)
            snprintf(st, sizeof st, "SYNC TEMPO WITH OTHER HI5S");
        else if (ss->following)
            snprintf(st, sizeof st, "FOLLOWING  %d PEER%s  %+dms", ss->peers, ss->peers == 1 ? "" : "S",
                     (int)ss->offset_ms);
        else if (ss->leading)
            snprintf(st, sizeof st, "LEADING  %d PEER%s", ss->peers, ss->peers == 1 ? "" : "S");
        else
            snprintf(st, sizeof st, "NO PEERS YET");
        gfx_text(x + 8, y + h - 24, st, linked ? C_TEXT : C_DIM, FONT_SMALL);
    }

    /* centre: mode and where the playhead is */
    char s[32];
    text_c((int)cx, (int)cy - 30, song.song_mode ? "SONG" : "LOOP", song.song_mode ? C_PLAY : C_DIM, FONT_LARGE);
    if (song.song_mode && n && live.chain_pos < n && song.chain_slot[live.chain_pos])
        snprintf(s, sizeof s, "%c  BAR %d/%d", 'A' + song.chain_slot[live.chain_pos] - 1, live.chain_bar + 1,
                 song.chain_bars[live.chain_pos]);
    else if (n == 0)
        snprintf(s, sizeof s, "CHAIN EMPTY");
    else if (live.cur_slot >= 0)
        snprintf(s, sizeof s, "PATTERN %c", 'A' + live.cur_slot);
    else
        snprintf(s, sizeof s, "%d STEPS", n);
    text_c((int)cx, (int)cy + 4, s, C_TEXT, FONT_SMALL);
    if (clip.has) {
        snprintf(s, sizeof s, "CLIP %c x%d", 'A' + clip.slot - 1, clip.bars);
        text_c((int)cx, (int)cy + 26, s, C_DIM, FONT_SMALL);
    }
}

static void arrow(int cx, int cy, int r, int dir, uint32_t c)
{
    for (int j = 0; j <= r; j++) {
        int len = 2 * j + 1;
        switch (dir) {
        case BTN_UP: gfx_fill(cx - j, cy - r / 2 + j, len, 1, c); break;
        case BTN_DOWN: gfx_fill(cx - j, cy + r / 2 - j, len, 1, c); break;
        case BTN_LEFT: gfx_fill(cx - r / 2 + j, cy - j, 1, len, c); break;
        case BTN_RIGHT: gfx_fill(cx + r / 2 - j, cy - j, 1, len, c); break;
        }
    }
}

static void fx_cell(int x, int y, int w, int h, int sel, int dim, const char *label,
                    const char *value, uint32_t vcolr, float bar)
{
    gfx_fill(x, y, w, h, sel ? gfx_mix(C_PANEL2, C_ACCENT, 0.18f) : C_PANEL);
    if (sel)
        gfx_rect(x, y, w, h, 2, C_ACCENT);
    gfx_text(x + 8, y + 4, label, sel ? C_ACCENT + 0x303030 : C_DIM, FONT_SMALL);
    gfx_text(x + 7, y + 25, value, dim ? C_DIM : vcolr, FONT_LARGE);
    if (bar >= 0.f) {
        gfx_fill(x + 8, y + h - 10, w - 16, 5, C_LINE);
        gfx_fill(x + 8, y + h - 10, (int)((w - 16) * bar), 5, dim ? C_DIM : C_ACCENT);
    }
}

static void draw_fx(void)
{
    const int lx = 3, lw = 58, cw = 143, x0 = lx + lw + 4;
    const int rh = (FOOTER_Y - 2 - BODY_Y) / (NFXSLOT + 1), h = rh - 4;
    char v[24];
    for (int r = 0; r <= NFXSLOT; r++) {
        int y = BODY_Y + r * rh;
        if (r < NFXSLOT) {
            const FxSlot *sl = &song.fx[r];
            int on = live.fx_held[r] && (live.fx_src == r || !fx_is_source(sl->type));
            gfx_fill(lx, y, lw, h, on ? C_MUTE : C_PANEL2);
            gfx_text(lx + 11, y + 6, "R2", on ? 0xffffff : C_DIM, FONT_SMALL);
            arrow(lx + lw / 2, y + 48, 12, r, on ? 0xffffff : C_TEXT);

            int src = fx_is_source(sl->type);
            fx_cell(x0, y, cw - 3, h, fx_r == r && fx_c == 0, 0, src ? "TYPE  BUFFER" : "TYPE  INSERT",
                    fx_type_name(sl->type), src ? 0xff7a6a : 0x50aaff, -1.f);
            for (int k = 0; k < 2; k++) {
                const char *name;
                int lo, hi, val = k ? sl->p2 : sl->p1;
                fx_param_range(sl->type, k, &name, &lo, &hi);
                fx_param_format(sl->type, k, val, v, sizeof v);
                fx_cell(x0 + cw * (k + 1), y, cw - 3, h, fx_r == r && fx_c == k + 1, 0, name, v,
                        C_TEXT, (float)(val - lo) / (hi - lo));
            }
            snprintf(v, sizeof v, "%d%%", sl->mix);
            fx_cell(x0 + cw * 3, y, cw - 3, h, fx_r == r && fx_c == 3, 0, "MIX", v, C_TEXT, sl->mix / 100.f);
        }
        else {
            int clk = song.out_mode == OUT_MONO_CLOCK;
            gfx_fill(lx, y, lw, h, clk ? C_SOLO : C_PANEL2);
            text_c(lx + lw / 2, y + 26, "OUT", clk ? 0x000000 : C_DIM, FONT_SMALL);
            fx_cell(x0, y, cw - 3, h, fx_r == r && fx_c == 0, 0, "OUTPUT", clk ? "MONO+CLK" : "STEREO",
                    clk ? C_SOLO : C_TEXT, -1.f);
            fx_cell(x0 + cw, y, cw - 3, h, fx_r == r && fx_c == 1, !clk, "CLOCK ON",
                    song.clk_side ? "LEFT" : "RIGHT", C_TEXT, -1.f);
            int ppqn = clk_ppqn_value(song.clk_ppqn);
            snprintf(v, sizeof v, "%d", ppqn);
            fx_cell(x0 + cw * 2, y, cw - 3, h, fx_r == r && fx_c == 2, !clk,
                    ppqn == 2 ? "PPQN  PO/VOLCA" : ppqn == 24 ? "PPQN  DIN" : "PPQN", v, C_TEXT,
                    (float)song.clk_ppqn / (NPPQN - 1));
            snprintf(v, sizeof v, "%dms", song.clk_width);
            fx_cell(x0 + cw * 3, y, cw - 3, h, fx_r == r && fx_c == 3, !clk, "PULSE", v, C_TEXT,
                    (song.clk_width - 1) / 19.f);
        }
    }
}

static void np_fill(int x, int y, int w, int h, unsigned rgb, void *ud) { (void)ud, gfx_fill(x, y, w, h, rgb); }
static void np_text(int x, int y, const char *t, unsigned rgb, void *ud) { (void)ud, gfx_text(x, y, t, rgb, FONT_SMALL); }
static void draw_name(void)
{
    if (!np_is_open())
        return;
    const UapDraw d = {np_fill, np_text, gfx_text_w("M", FONT_SMALL), gfx_font_h(FONT_SMALL) + 4, 0, C_PANEL, C_ACCENT,
                       C_ACCENT, C_TEXT, C_DIM, C_PANEL2, C_PLAY, C_MUTE, NULL};
    gfx_fill_a(0, 0, SCREEN_W, SCREEN_H, 0x000000, 150);
    np_draw(&d, 8, 8, SCREEN_W - 16, SCREEN_H - 16);
}

static void draw_update(void)
{
    if (!upd_open)
        return;
    int st = upd->state, w = 500, h = 230, x = (SCREEN_W - w) / 2, y = 120;
    char s[200];
    gfx_fill_a(0, 0, SCREEN_W, SCREEN_H, 0x000000, 150);
    gfx_fill(x, y, w, h, C_PANEL);
    gfx_rect(x, y, w, h, 2, C_ACCENT);
    snprintf(s, sizeof s, "V%s IS OUT", upd->latest);
    text_c(SCREEN_W / 2, y + 16, s, C_ACCENT, FONT_LARGE);
    text_c(SCREEN_W / 2, y + 58, "THIS IS V" HI5_VERSION, C_DIM, FONT_SMALL);
    if (st == UP_INSTALLING || st == UP_INSTALLED) {
        int bw = 360, bx = (SCREEN_W - bw) / 2, p = st == UP_INSTALLED ? 100 : clampi(upd->progress, 0, 100);
        gfx_rect(bx, y + 104, bw, 16, 1, C_LINE);
        gfx_fill(bx + 2, y + 106, (bw - 4) * p / 100, 12, C_ACCENT);
        if (st == UP_INSTALLED)
            snprintf(s, sizeof s, "UPDATED - RESTARTING...");
        else
            snprintf(s, sizeof s, "DOWNLOADING... %d%%", p);
        text_c(SCREEN_W / 2, y + 136, s, C_TEXT, FONT_SMALL);
        return;
    }
    if (st == UP_FAILED) {
        int n = snprintf(s, sizeof s, "%s", upd->err);
        for (int i = 0; s[i]; i++)
            s[i] = (char)toupper((unsigned char)s[i]);
        while (n > 3 && gfx_text_w(s, FONT_SMALL) > w - 24) /* a long path: cut it short */
            memcpy(s + (n -= 4), "...", 4);
        text_c(SCREEN_W / 2, y + 100, s, C_MUTE, FONT_SMALL);
        text_c(SCREEN_W / 2, y + 126, "NOTHING WAS CHANGED", C_DIM, FONT_SMALL);
        text_c(SCREEN_W / 2, y + h - 40, "A:TRY AGAIN  B:CLOSE", C_TEXT, FONT_SMALL);
        return;
    }
    text_c(SCREEN_W / 2, y + 100, "DOWNLOAD IT AND RESTART?", C_TEXT, FONT_SMALL);
    text_c(SCREEN_W / 2, y + 126, "YOUR SONG AND SAMPLES STAY AS THEY ARE", C_DIM, FONT_SMALL);
    text_c(SCREEN_W / 2, y + h - 40, "A:UPDATE AND RESTART  B:NOT NOW", C_TEXT, FONT_SMALL);
}

void ui_draw(uint32_t *fb)
{
    gfx_target(fb);
    gfx_clear(C_BG);
    vis_update();
    draw_header();
    if (page == PAGE_PATTERN)
        draw_pattern();
    else if (page == PAGE_MIX)
        draw_mix();
    else if (page == PAGE_SONG)
        draw_song();
    else if (page == PAGE_SYNTH)
        draw_synth();
    else if (page == PAGE_PLAY)
        draw_play(), draw_header(); /* (the world may reach up behind it) */
    else
        draw_fx();
    draw_steppop();
    draw_footer();
    draw_name();
    draw_update();
    draw_toast();
}

void ui_draw_loading(uint32_t *fb, const char *msg)
{
    gfx_target(fb);
    gfx_clear(C_BG);
    gfx_fill(270, 200, 10, 60, C_ACCENT);
    gfx_text(290, 196, "HI5", C_TEXT, FONT_LARGE);
    text_c(SCREEN_W / 2, 300, msg, C_DIM, FONT_SMALL);
}

/* ---------------------------------------------------------------- MIDI CC */

/* The important voice, mixer, pattern and play settings have a MIDI CC, all
 * on one channel (any channel is heard). The voice settings act on the voice
 * CC 2 chooses (SUB, KICK, SNARE, PERC, HAT). The numbers are ones MIDI
 * leaves free, in blocks: 14-24 the voice's params (in the order of its page;
 * the last two the hat's RESO and SHINE or an FM voice's ALGO and RATIO2; 31, 118, 119,
 * 3 and 9 its other FM extras), 25-30 its mixer strip, 85-90 the tempo and
 * bus, 102-113 its HIT, STUT and GLITCH cells, 114-115 the pattern slot and
 * the kit. A CC's 0-127 spans the setting's range; an on / off is on from 64. */
enum { CCK_VOICE, CCK_PARAM, CCK_LEVEL, CCK_PAN, CCK_DRIVE, CCK_SEND, CCK_MUTE, CCK_SOLO, CCK_BPM, CCK_MASTER,
       CCK_MDRIVE, CCK_VTYPE, CCK_VTIME, CCK_VTONE, CCK_CELL, CCK_SLOT, CCK_KIT, CCK_IN_ROUTE, CCK_IN_DEPTH, CCK_MORPH, CCK_FILL };
typedef struct {
    unsigned char cc, kind, a, b; /* a, b: the param, or the row and field (0 on, 1 steps, 2 hits, 3 rotate) */
} CcMap;
static const CcMap cc_map[] = {
    {1, CCK_MORPH, 0, 0},   {2, CCK_VOICE, 0, 0},
    {14, CCK_PARAM, 0, 0},  {15, CCK_PARAM, 1, 0},  {16, CCK_PARAM, 2, 0},  {17, CCK_PARAM, 3, 0},
    {18, CCK_PARAM, 4, 0},  {19, CCK_PARAM, 5, 0},  {20, CCK_PARAM, 6, 0},  {21, CCK_PARAM, 7, 0},
    {22, CCK_PARAM, 8, 0},  {23, CCK_PARAM, 9, 0},  {24, CCK_PARAM, 10, 0},
    {31, CCK_PARAM, 11, 0}, {118, CCK_PARAM, 12, 0}, {119, CCK_PARAM, 13, 0}, {3, CCK_PARAM, 14, 0}, {9, CCK_PARAM, 15, 0},
    {80, CCK_PARAM, 16, 0}, {81, CCK_PARAM, 17, 0}, {82, CCK_PARAM, 18, 0}, {83, CCK_PARAM, 19, 0}, /* FM only */
    {25, CCK_LEVEL, 0, 0},  {26, CCK_PAN, 0, 0},    {27, CCK_DRIVE, 0, 0},  {28, CCK_SEND, 0, 0},
    {29, CCK_MUTE, 0, 0},   {30, CCK_SOLO, 0, 0},
    {85, CCK_BPM, 0, 0},    {86, CCK_MASTER, 0, 0}, {87, CCK_MDRIVE, 0, 0}, {88, CCK_VTYPE, 0, 0},
    {89, CCK_VTIME, 0, 0},  {90, CCK_VTONE, 0, 0},
    {102, CCK_CELL, ROW_HIT, 0},    {103, CCK_CELL, ROW_HIT, 1},    {104, CCK_CELL, ROW_HIT, 2},
    {105, CCK_CELL, ROW_HIT, 3},    {106, CCK_CELL, ROW_STUT, 0},   {107, CCK_CELL, ROW_STUT, 1},
    {108, CCK_CELL, ROW_STUT, 2},   {109, CCK_CELL, ROW_STUT, 3},   {110, CCK_CELL, ROW_GLITCH, 0},
    {111, CCK_CELL, ROW_GLITCH, 1}, {112, CCK_CELL, ROW_GLITCH, 2}, {113, CCK_CELL, ROW_GLITCH, 3},
    {114, CCK_SLOT, 0, 0},  {115, CCK_KIT, 0, 0},
    {116, CCK_IN_ROUTE, 0, 0}, {117, CCK_IN_DEPTH, 0, 0}, {69, CCK_FILL, 0, 0},
};
#define NCC_MAP ((int)(sizeof cc_map / sizeof cc_map[0]))
static int cc_v; /* the voice the voice CCs act on */
static int cc_last_slot = -1, cc_last_kit = -1;

static int cc_scale(int v, int lo, int hi) { return lo + ((hi - lo) * v + 63) / 127; }

/* a program change is A on a slot or a kit of the SONG page: 1-8 the pattern slots, 9-16 the kits. The rest are
 * for something else on the cable. */
static int midi_program(int n)
{
    if (n >= NSLOT + NKIT)
        return 0;
    ui_lock();
    hand_begin();
    int k = n - NSLOT;
    if (k < 0 && song.slot_used[n]) {
        slot_load(n);
        say("LOADED %c", 'A' + n);
        changed = 1;
    }
    else if (k < 0)
        say("SLOT %c IS EMPTY", 'A' + n);
    else if (song.kit_used[k]) {
        kit_load(k);
        say("LOADED KIT %s", kit_label(k));
        changed = 1;
    }
    else
        say("KIT %d IS EMPTY", k + 1);
    hand_end(0, k < 0 ? page : PAGE_SYNTH, now_ms);
    ui_unlock();
    return 1;
}

int ui_midi_cc(int ch, int cc, int v)
{
    (void)ch;
    if (cc == CC_PROGRAM)
        return midi_program(v);
    const CcMap *m = NULL;
    for (int i = 0; i < NCC_MAP; i++)
        if (cc_map[i].cc == cc)
            m = &cc_map[i];
    if (!m)
        return 0;
    v = clampi(v, 0, 127);
    int on = v >= 64;
    ui_lock();
    if (m->kind == CCK_FILL) { /* played, not a setting: nothing to undo or save */
        fill_cc = on;
        live.fill = fill_l2 || fill_cc;
        ui_unlock();
        return 1;
    }
    hand_begin();
    switch (m->kind) {
    case CCK_VOICE: {
        int nv = v * NV / 128;
        if (nv != cc_v) {
            cc_v = nv;
            say("MIDI: %s", voice_names[cc_v]);
        }
        break;
    }
    case CCK_PARAM:
        if (m->a < nparam(cc_v)) {
            const ParamDef *d = param_def(cc_v, m->a);
            *param_ptr(cc_v, m->a) = cc_scale(v, d->min, param_max(cc_v, m->a));
        }
        break;
    case CCK_LEVEL: song.vol[cc_v] = cc_scale(v, 0, 100); break;
    case CCK_PAN: song.pan[cc_v] = cc_scale(v, -100, 100); break;
    case CCK_DRIVE: song.drive[cc_v] = cc_scale(v, 0, 100); break;
    case CCK_SEND: song.send[cc_v] = cc_scale(v, 0, 100); break;
    case CCK_MUTE: song.mute[cc_v] = (uint8_t)on; break;
    case CCK_SOLO: song.solo[cc_v] = (uint8_t)on; break;
    case CCK_BPM: song.bpm = (float)cc_scale(v, 40, 250); break;
    case CCK_MASTER: song.master = cc_scale(v, 0, 100); break;
    case CCK_MDRIVE: song.master_drive = cc_scale(v, 0, 100); break;
    case CCK_VTYPE: song.verb_type = v * NVERB / 128; break;
    case CCK_VTIME: song.verb_time = cc_scale(v, 0, 100); break;
    case CCK_VTONE: song.verb_tone = cc_scale(v, 0, 100); break;
    case CCK_CELL: {
        Cell *c = &song.cell[cc_v][m->a];
        switch (m->b) {
        case 0: c->on = (uint8_t)on; break;
        case 1: c->steps = (uint8_t)cc_scale(v, 1, EUCLID_STEPS); break;
        case 2: c->hits = (uint8_t)cc_scale(v, 0, c->steps); break;
        case 3: c->rot = (uint8_t)cc_scale(v, 0, c->steps - 1); break;
        }
        if (c->hits > c->steps)
            c->hits = c->steps;
        c->rot %= c->steps;
        if (song.st.seq[cc_v] && m->b == 2) /* a step lane: HITS spreads them, STEPS keeps what's set */
            cell_spread(cc_v, m->a, c->hits);
        else if (song.st.seq[cc_v] && m->b == 1)
            cell_step_sync(cc_v, m->a);
        break;
    }
    case CCK_SLOT: { /* a turn of the knob loads each slot it passes once */
        int i = v * NSLOT / 128;
        if (i != cc_last_slot && song.slot_used[i]) {
            slot_load(i);
            say("LOADED %c", 'A' + i);
        }
        cc_last_slot = i;
        break;
    }
    case CCK_KIT: {
        int i = v * NKIT / 128;
        if (i != cc_last_kit && song.kit_used[i]) {
            kit_load(i);
            say("LOADED KIT %s", kit_label(i));
        }
        cc_last_kit = i;
        break;
    }
    case CCK_IN_ROUTE: song.in_route = v * NINROUTE / 128; break;
    case CCK_IN_DEPTH: song.in_depth = cc_scale(v, 0, 100); break;
    case CCK_MORPH: song.morph = cc_scale(v, 0, 100); break;
    }
    changed = 1;
    hand_end(100 + cc, m->kind == CCK_PARAM || m->kind == CCK_MORPH || m->kind == CCK_KIT ? PAGE_SYNTH : page, now_ms);
    ui_unlock();
    return 1;
}

/* MIDI notes: the General MIDI drum map, the nearest voice for each */
static const struct {
    unsigned char note, voice;
} note_map[] = {
    {35, V_SUB}, {36, V_KICK}, {37, V_PERC}, {38, V_SNARE}, {39, V_PERC},
    {40, V_SNARE}, {42, V_HAT}, {44, V_HAT}, {46, V_HAT},
};
#define NNOTE_MAP ((int)(sizeof note_map / sizeof note_map[0]))

static int note_voice(int note) /* by the map; -1: not in it */
{
    int mapped = -1;
    for (int i = 0; i < NNOTE_MAP; i++)
        if (note_map[i].note == note)
            mapped = note_map[i].voice;
    return mapped;
}

static int midi_note(int note, int vel, int struck)
{
    note &= 127;
    int mapped = note_voice(note);
    if (page == PAGE_PLAY) { /* a drum by hand: by the map, any other note by its place in fives; held, it rolls */
        int v = mapped >= 0 ? mapped : note % NV;
        ui_lock();
        if (vel > 0 && play_on())
            play_note[v] = note + 1, play_strike_by(v, vel / 127.f, struck);
        else if (play_note[v] == note + 1)
            play_note[v] = 0;
        perf_set();
        ui_unlock();
        return 1;
    }
    if (mapped >= 0 && vel > 0 && !struck) {
        ui_lock();
        engine_trigger(mapped, vel / 127.f);
        ui_unlock();
    }
    return mapped >= 0;
}

int ui_midi_note(int ch, int note, int vel) { return (void)ch, midi_note(note, vel, 0); }
int ui_midi_played(int note, int vel) { return midi_note(note, vel, 1); }

int ui_midi_strike(int note, int vel, uint64_t t_ns)
{
    note &= 127;
    int where = atomic_load_explicit(&notes_play, memory_order_relaxed), v = note_voice(note);
    if (where && v < 0)
        v = note % NV;
    return vel > 0 && v >= 0 && where != 2 && engine_hit_at(v, vel / 127.f, where, t_ns);
}

/* the implementation chart's CC table, as Markdown */
void ui_midi_chart(FILE *f)
{
    static const char *const names[] = {"VOICE: the one the voice CCs act on", "", "Voice LEVEL", "Voice PAN",
                                        "Voice DRIVE", "Voice SEND (reverb)", "Voice MUTE", "Voice SOLO", "BPM",
                                        "MASTER", "MASTER DRIVE", "REVERB type", "REVERB TIME", "REVERB TONE", "",
                                        "Pattern SLOT", "KIT", "Audio input ROUTE", "Audio input DEPTH",
                                        "MORPH: how far into MOTION's kit", "FILL, while it is on"};
    static const char *const rows[NROW] = {"HIT", "STUT", "GLITCH"}, *const fields[4] = {"ON", "STEPS", "HITS", "ROTATE"};
    fprintf(f, "| CC | Setting | Range |\n|---|---|---|\n");
    for (int i = 0; i < NCC_MAP; i++) {
        const CcMap *m = &cc_map[i];
        switch (m->kind) {
        case CCK_VOICE:
            fprintf(f, "| %d | %s | 0-25 SUB, 26-50 KICK, 51-76 SNARE, 77-101 PERC, 102-127 HAT |\n", m->cc,
                    names[m->kind]);
            break;
        case CCK_PARAM: {
            fprintf(f, "| %d | Voice param %d |", m->cc, m->a + 1);
            const char *sep = " ";
            for (int vv = 0; vv < NV; vv++) {
                if (m->a >= nparam(vv))
                    continue;
                const ParamDef *d = param_def(vv, m->a);
                if (param_max(vv, m->a) > d->min)
                    fprintf(f, "%s%s: %s %d to %d", sep, voice_names[vv], d->name, d->min, param_max(vv, m->a));
                else
                    fprintf(f, "%s%s: %s (what is loaded)", sep, voice_names[vv], d->name);
                sep = "; ";
            }
            fprintf(f, " |\n");
            break;
        }
        case CCK_MUTE:
        case CCK_FILL:
        case CCK_SOLO: fprintf(f, "| %d | %s | 0-63 off, 64-127 on |\n", m->cc, names[m->kind]); break;
        case CCK_PAN: fprintf(f, "| %d | %s | -100 to 100 |\n", m->cc, names[m->kind]); break;
        case CCK_BPM: fprintf(f, "| %d | %s | 40 to 250 |\n", m->cc, names[m->kind]); break;
        case CCK_VTYPE: fprintf(f, "| %d | %s | 0-63 DIGITAL, 64-127 SPRING |\n", m->cc, names[m->kind]); break;
        case CCK_CELL:
            fprintf(f, "| %d | Voice %s cell %s | %s |\n", m->cc, rows[m->a], fields[m->b],
                    m->b == 0 ? "0-63 off, 64-127 on" : m->b == 1 ? "1 to 16" : m->b == 2 ? "0 to its steps"
                                                                                       : "0 to its steps - 1");
            break;
        case CCK_SLOT: fprintf(f, "| %d | %s | 0-15 A, 16-31 B ... 112-127 H (saved slots) |\n", m->cc, names[m->kind]); break;
        case CCK_KIT: fprintf(f, "| %d | %s | 0-15 1, 16-31 2 ... 112-127 8 (saved kits) |\n", m->cc, names[m->kind]); break;
        case CCK_IN_ROUTE:
            fprintf(f, "| %d | %s | 0-21 OFF, 22-42 ALL FM, 43-63 SUB, 64-85 KICK, 86-106 SNARE, 107-127 PERC |\n", m->cc,
                    names[m->kind]);
            break;
        default: fprintf(f, "| %d | %s | 0 to 100 |\n", m->cc, names[m->kind]); break;
        }
    }
}
