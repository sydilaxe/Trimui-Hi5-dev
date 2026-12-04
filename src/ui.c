#include "ui.h"

#include <ctype.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "engine.h"
#include "gfx.h"
#include "hi5midi.h"
#include "link.h" /* brickio's: link_follow_state */
#include "sync.h"
#include "update.h"

static const char *const sync_mode_names[NSYNCMODE] = {"OFF", "AUTO", "LEAD", "FOLLOW"};
static const char *const midi_mode_names[NMIDIMODE] = {"AUTO", "SEND", "FOLLOW", "OFF"};

#define C_BG 0x0d0d14
#define C_PANEL 0x161622
#define C_PANEL2 0x222234
#define C_LINE 0x34344a
#define C_TEXT 0xe8e8f2
#define C_DIM 0x6e6e88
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
static const char *const page_names[PAGE_COUNT] = {"PATTERN", "MIX", "SYNTH", "FX", "SONG"};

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
static int held[BTN_COUNT], hold_ms[BTN_COUNT], rep_ms[BTN_COUNT], rep_n[BTN_COUNT];
static int fx_order[NFXSLOT], fx_norder; /* d-pad presses, most recent last */
static uint32_t now_ms;
static uint32_t taps[6];
static int ntaps;
static char toast[64];
static int toast_ms;
static int quit, changed;
static float meter_disp[NV + 1], flash[NV];
static uint32_t seen_trig[NV];
static int stick_slot = -1; /* the FX slot the Brick Pro's right stick plays, or -1 */
static const UpdateStatus *upd;
static void (*upd_install)(void);
static int upd_open, upd_asked; /* the update prompt is up; it has been shown this session */

/* the AUDIO pop-up (R2 + SELECT): the devices, then the input into the FM voices */
enum { AU_OUT, AU_OUTCH, AU_IN, AU_INCH, AU_BUFFER, AU_LATENCY, AU_ROUTE, AU_TARGET, AU_DEPTH, AU_GAIN, NAUROW };
static const char *const au_names[NAUROW] = {"OUTPUT", "OUT CH", "INPUT", "IN CH", "BUFFER",
                                             "LATENCY", "ROUTE", "TARGET", "DEPTH", "GAIN"};
static const UiAudio *aud;
static int aud_open, aud_row = AU_ROUTE;
static float in_disp; /* the input's meter, as shown */
/* what a device row asked for, done after ui_lock is let go (a device being
 * reopened waits for the audio thread, which may be waiting for the lock) */
enum { AUP_DEVICE, AUP_PAIR, AUP_BUFFER, AUP_TEST };
static struct {
    int kind, capture, dir;
} aud_todo[8];
static int aud_ntodo;

static void say(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(toast, sizeof toast, fmt, ap);
    va_end(ap);
    toast_ms = 1400;
}

void ui_init(void)
{
    for (int v = 0; v < NV; v++)
        seen_trig[v] = live.trig_count[v];
}

void ui_set_update(const UpdateStatus *status, void (*install)(void))
{
    upd = status;
    upd_install = install;
}

void ui_notice(const char *msg) { say("%s", msg); }
int ui_quit_requested(void) { return quit; }
void ui_set_audio(const UiAudio *a) { aud = a; }
int ui_audio_is_open(void) { return aud_open; }
static void update_fx(void);
void ui_audio_open(int open)
{
    ui_lock();
    aud_open = open;
    if (!aud && aud_row < AU_ROUTE)
        aud_row = AU_ROUTE;
    update_fx();
    ui_unlock();
}
int ui_page(void) { return page; }
void ui_set_page(int p) { page = p; }

int ui_take_changed(void)
{
    int c = changed;
    changed = 0;
    return c;
}

static int wrap(int x, int n) { return (x % n + n) % n; }

/* ---------------------------------------------------------------- input */

static int is_dpad(int b) { return b <= BTN_RIGHT; }

/* d-pad directions double as FX slot indices. The Brick Pro's right stick
 * holds a slot too; of the buffer effects, R2's d-pad wins over it. */
static void update_fx(void)
{
    live.fx_src = -1;
    for (int sl = 0; sl < NFXSLOT; sl++)
        live.fx_held[sl] = !upd_open && !aud_open && ((held[BTN_R2] && held[sl]) || sl == stick_slot);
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
    tap_tempo();
    changed = 1;
    ui_unlock();
}

void ui_randomize_sounds(void)
{
    if (upd_open)
        return;
    ui_lock();
    for (int v = 0; v < NV; v++)
        for (int p = 0; p < nparam(v); p++) {
            int lo = param_def(v, p)->min, hi = param_max(v, p);
            *param_ptr(v, p) = lo + rand() % (hi - lo + 1);
        }
    live.cur_kit = -1; /* the sounds are no longer the kit's */
    changed = 1;
    ui_unlock();
    say("SOUNDS RANDOMIZED");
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
                say("LOADED KIT %d", i + 1);
            }
            else
                say("KIT %d IS EMPTY", i + 1);
            break;
        case BTN_X:
            kit_save(i);
            say("SAVED SOUNDS TO KIT %d", i + 1);
            break;
        case BTN_Y:
            if (held[BTN_R2]) {
                kit_clear(i);
                say("CLEARED KIT %d", i + 1);
            }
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
        if (song.out_mode != OUT_MONO_CLOCK)
            song.pan[mix_v] = clampi(song.pan[mix_v] + 5 * dir, -100, 100);
        break;
    case MIX_DRIVE: song.drive[mix_v] = clampi(song.drive[mix_v] + 2 * dir, 0, 100); break;
    case MIX_SEND: song.send[mix_v] = clampi(song.send[mix_v] + 2 * dir, 0, 100); break;
    }
}

static void action(int b, int repeats)
{
    if (held[BTN_R2] && is_dpad(b))
        return; /* d-pad is a punch-in FX while R2 is held */
    if (held[BTN_R2] && b == BTN_X) {
        tap_tempo(); /* global, on every page */
        changed = 1;
        return;
    }
    if (held[BTN_R2] && b == BTN_SELECT) { /* the AUDIO pop-up, on every page */
        aud_open = 1;
        if (!aud && aud_row < AU_ROUTE)
            aud_row = AU_ROUTE;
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
        switch (b) {
        case BTN_UP: pat_r = wrap(pat_r - 1, NROW); break;
        case BTN_DOWN: pat_r = wrap(pat_r + 1, NROW); break;
        case BTN_LEFT: pat_v = wrap(pat_v - 1, NV); break;
        case BTN_RIGHT: pat_v = wrap(pat_v + 1, NV); break;
        case BTN_A: c->on = !c->on; break;
        case BTN_B:
            c->hits = c->hits > 1 ? c->hits - 1 : c->steps;
            say("%s %s  %d/%d", voice_names[pat_v], row_names[pat_r], c->hits, c->steps);
            break;
        case BTN_Y:
            euclid_permute(c);
            say("%s %s  E(%d,%d) >%d", voice_names[pat_v], row_names[pat_r], c->hits, c->steps, c->rot);
            break;
        case BTN_X:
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
            if (mix_p == MIX_PAN && mix_v < NV && song.out_mode == OUT_MONO_CLOCK)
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
        case BTN_Y: adjust_fx(-1, repeats); break;
        case BTN_X: adjust_fx(+1, repeats); break;
        }
    }
    else {
        switch (b) {
        case BTN_UP: syn_p = wrap(syn_p - 1, nparam(syn_v)); break;
        case BTN_DOWN: syn_p = wrap(syn_p + 1, nparam(syn_v)); break;
        case BTN_LEFT:
        case BTN_RIGHT:
            syn_v = wrap(syn_v + (b == BTN_RIGHT ? 1 : -1), NV);
            if (syn_p >= nparam(syn_v))
                syn_p = nparam(syn_v) - 1;
            break;
        case BTN_Y: adjust_param(syn_v, syn_p, -1, repeats); break;
        case BTN_X: adjust_param(syn_v, syn_p, +1, repeats); break;
        case BTN_A: engine_audition(syn_v); break;
        }
    }
}

/* ---------------------------------------------------------------- AUDIO */

static void aud_later(int kind, int capture, int dir)
{
    if (aud && aud_ntodo < (int)(sizeof aud_todo / sizeof aud_todo[0]))
        aud_todo[aud_ntodo].kind = kind, aud_todo[aud_ntodo].capture = capture, aud_todo[aud_ntodo++].dir = dir;
}

/* the device rows' requests, outside the lock */
static void aud_flush(void)
{
    for (int i = 0; i < aud_ntodo && aud; i++) {
        int c = aud_todo[i].capture, d = aud_todo[i].dir;
        switch (aud_todo[i].kind) {
        case AUP_DEVICE: aud->cycle_device(c, d); break;
        case AUP_PAIR: aud->cycle_pair(c, d); break;
        case AUP_BUFFER: aud->cycle_buffer(d); break;
        case AUP_TEST: aud->latency_test(); break;
        }
    }
    aud_ntodo = 0;
}

/* the pop-up takes the buttons while it is up, but START and the L2 filter;
 * the music keeps playing */
static void audio_action(int b, int repeats)
{
    int first = aud ? 0 : AU_ROUTE, dir = 0;
    switch (b) {
    case BTN_UP: aud_row = aud_row <= first ? NAUROW - 1 : aud_row - 1; return;
    case BTN_DOWN: aud_row = aud_row >= NAUROW - 1 ? first : aud_row + 1; return;
    case BTN_LEFT:
    case BTN_Y: dir = -1; break;
    case BTN_RIGHT:
    case BTN_X: dir = +1; break;
    case BTN_A:
        if (aud_row == AU_LATENCY)
            aud_later(AUP_TEST, 0, 0);
        else if (aud_row == AU_ROUTE) { /* A: off, or back to every FM voice */
            song.in_route = song.in_route == IN_OFF ? IN_ALL : IN_OFF;
            changed = 1;
        }
        return;
    case BTN_B:
    case BTN_MENU:
        aud_open = 0;
        return;
    case BTN_SELECT:
        if (held[BTN_R2])
            aud_open = 0;
        return;
    case BTN_START: engine_set_playing(!live.playing); return;
    default: return;
    }
    int step = repeats > 12 ? 5 : 1;
    switch (aud_row) {
    case AU_OUT: aud_later(AUP_DEVICE, 0, dir); break;
    case AU_IN: aud_later(AUP_DEVICE, 1, dir); break;
    case AU_OUTCH: aud_later(AUP_PAIR, 0, dir); break;
    case AU_INCH: aud_later(AUP_PAIR, 1, dir); break;
    case AU_BUFFER: aud_later(AUP_BUFFER, 0, dir); break;
    case AU_LATENCY: break;
    case AU_ROUTE: song.in_route = wrap(song.in_route + dir, NINROUTE); changed = 1; break;
    case AU_TARGET: song.in_target = wrap(song.in_target + dir, NINTARGET); changed = 1; break;
    case AU_DEPTH: song.in_depth = clampi(song.in_depth + dir * step, 0, 100); changed = 1; break;
    case AU_GAIN: song.in_gain = clampi(song.in_gain + dir, IN_GAIN_MIN, IN_GAIN_MAX); changed = 1; break;
    }
}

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

static int repeatable(int b)
{
    if (aud_open) /* the rows, and the values that are numbers; never a device (each reopens it) */
        return b == BTN_UP || b == BTN_DOWN ||
               ((aud_row == AU_DEPTH || aud_row == AU_GAIN) && (b == BTN_LEFT || b == BTN_RIGHT || b == BTN_X || b == BTN_Y));
    if (is_dpad(b))
        return !held[BTN_R2];
    if (b == BTN_X && held[BTN_R2])
        return 0; /* tap tempo never auto-repeats */
    return (page == PAGE_SYNTH || page == PAGE_FX) && (b == BTN_X || b == BTN_Y);
}

void ui_button(int b, int down)
{
    if (b < 0 || b >= BTN_COUNT || held[b] == down)
        return;
    held[b] = down;
    hold_ms[b] = rep_ms[b] = rep_n[b] = 0;
    ui_lock();
    if (b == BTN_L2)
        live.filter_held = down;
    if (down && is_dpad(b) && !upd_open && !aud_open)
        note_dpad_press(b);
    if (upd_open) {
        if (down)
            update_action(b);
    }
    else if (aud_open) {
        if (down)
            audio_action(b, 0);
    }
    else if (down)
        action(b, 0);
    update_fx(); /* also picks up FX type edits */
    ui_unlock();
    aud_flush();
}

void ui_tick(int ms)
{
    now_ms += ms;
    if (toast_ms > 0)
        toast_ms -= ms;
    if (upd && upd->state == UP_AVAILABLE && !upd_asked) {
        upd_asked = upd_open = 1;
        ui_lock();
        update_fx(); /* the prompt lets go of any effect held */
        ui_unlock();
    }
    for (int b = 0; b < BTN_COUNT; b++) {
        if (!held[b] || !repeatable(b) || upd_open)
            continue;
        hold_ms[b] += ms;
        if (hold_ms[b] < 300)
            continue;
        rep_ms[b] += ms;
        int interval = hold_ms[b] > 1500 ? 35 : 75;
        while (rep_ms[b] >= interval) {
            rep_ms[b] -= interval;
            ui_lock();
            if (aud_open)
                audio_action(b, ++rep_n[b]);
            else
                action(b, ++rep_n[b]);
            update_fx();
            ui_unlock();
            aud_flush();
        }
    }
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
            flash[v] = 1.f;
        }
        else
            flash[v] *= expf(-ms / 90.f);
    }
}

/* -------------------------------------------------------------- drawing */

static void text_c(int cx, int y, const char *s, uint32_t c, int font)
{
    gfx_text(cx - gfx_text_w(s, font) / 2, y, s, c, font);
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
        int w = gfx_text_w(page_names[p], FONT_SMALL) + 18;
        if (p == page)
            gfx_fill(x, 10, w, 24, C_ACCENT);
        else
            gfx_rect(x, 10, w, 24, 1, C_LINE);
        gfx_text(x + 9, 11, page_names[p], p == page ? 0xffffff : C_DIM, FONT_SMALL);
        x += w + 6;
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
        int linked = ss->leading || ss->have_leader;
        badge(&bx, ss->leading ? "LEAD" : ss->have_leader ? "FOLLOW" : "SYNC", linked ? 0x50aaff : C_PANEL2,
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
    if (live.playing)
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
        "A:ON/OFF B:FEWER Y:EUCLID X:ROTATE R2+X:TAP",
        "<>:VOICE ^v:ADJUST A:NEXT ROW Y:MUTE X:SOLO",
#ifdef HI5_BRICKPRO
        "DPAD:SELECT Y:- X:+ A:AUDITION HOME:RANDOM",
#else
        "DPAD:SELECT Y:- X:+ A:AUDITION SWITCH:RANDOM",
#endif
        "DPAD:SELECT Y:- X:+ R2+DPAD:PLAY R2+SELECT:AUDIO",
        "", /* song page: depends on the cursor */
    };
    const char *hint = hints[page];
    if (page == PAGE_SONG)
        hint = sg_cur == SG_SYNC    ? "^v:OFF/AUTO/LEAD/FOLLOW  (WIFI MUST BE ON)"
               : sg_cur == SG_MIDI  ? "^v:MIDI CLOCK AUTO/SEND/FOLLOW/OFF  (USB)"
               : sg_cur == SG_START ? "^v:FOLLOW / IGNORE START AND STOP"
               : sg_on_chain()   ? "^v:SLOT A:BARS X:PASTE Y:COPY R2+Y:CLEAR R2+A:PLAY B:SONG"
               : sg_on_kit()     ? "KIT  A:LOAD X:SAVE SOUNDS R2+Y:CLEAR B:SONG"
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

static void draw_toast(void)
{
    if (toast_ms <= 0)
        return;
    int w = gfx_text_w(toast, FONT_SMALL) + 32, h = 34;
    int x = (SCREEN_W - w) / 2, y = FOOTER_Y - h - 8;
    gfx_fill_a(x, y, w, h, 0x000000, 210);
    gfx_rect(x, y, w, h, 2, C_ACCENT);
    gfx_text(x + 16, y + 6, toast, C_TEXT, FONT_SMALL);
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
        text_c(x + 61, BODY_Y + 1, voice_names[v], voice_active(v) ? vcol[v] : C_DIM, FONT_SMALL);
    }
}

static void draw_pattern(void)
{
    draw_voice_headers(pat_v);
    const int y0 = BODY_Y + 24, rh = (FOOTER_Y - 2 - y0) / NROW;
    for (int v = 0; v < NV; v++)
        for (int r = 0; r < NROW; r++) {
            const Cell *c = &song.cell[v][r];
            int x = v * 128 + 3, y = y0 + r * rh, w = 122, h = rh - 4;
            int sel = v == pat_v && r == pat_r;
            uint32_t col = c->on ? vcol[v] : gfx_mix(C_DIM, vcol[v], 0.25f);
            gfx_fill(x, y, w, h, sel ? gfx_mix(C_PANEL2, vcol[v], 0.12f) : (c->on ? C_PANEL2 : C_PANEL));
            if (sel)
                gfx_rect(x, y, w, h, 3, vcol[v]);
            else
                gfx_rect(x, y, w, h, 1, C_LINE);

            gfx_text(x + 7, y + 3, row_names[r], c->on ? col : C_DIM, FONT_SMALL);
            char s[16];
            snprintf(s, sizeof s, ">%d", c->rot);
            gfx_text(x + w - 7 - gfx_text_w(s, FONT_SMALL), y + 3, s, C_DIM, FONT_SMALL);

            float cx = x + w / 2.f, cy = y + 24 + (h - 24) / 2.f, rad = (h - 24) / 2.f - 9.f;
            gfx_ring(cx, cy, rad, 1.5f, C_LINE);
            int n = c->steps, ph = live.step % n;
            for (int i = 0; i < n; i++) {
                float a = -1.5707963f + 6.2831853f * i / n;
                float px = cx + rad * cosf(a), py = cy + rad * sinf(a);
                if (euclid_hit(c, i))
                    gfx_disc(px, py, 6.f, col);
                else
                    gfx_disc(px, py, 2.5f, C_DIM);
                if (i == ph && (live.playing || live.step > 0)) {
                    gfx_ring(px, py, 9.5f, 2.f, C_TEXT);
                    if (c->on && euclid_hit(c, i) && flash[v] > 0.3f)
                        gfx_disc(px, py, 6.f, 0xffffff);
                }
            }
            if (c->on)
                snprintf(s, sizeof s, "%d/%d", c->hits, n);
            else
                snprintf(s, sizeof s, "OFF");
            text_c((int)cx, (int)cy - gfx_font_h(FONT_SMALL) / 2, s, c->on ? C_TEXT : C_DIM, FONT_SMALL);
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
            int mono = pan && song.out_mode == OUT_MONO_CLOCK;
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

static void draw_synth(void)
{
    draw_voice_headers(syn_v);
    const int y0 = BODY_Y + 24;
    for (int v = 0; v < NV; v++) {
        int np = nparam(v), rh = (FOOTER_Y - 2 - y0) / np;
        for (int p = 0; p < np; p++) {
            const ParamDef *d = param_def(v, p);
            int x = v * 128 + 3, y = y0 + p * rh, w = 122, h = rh - 3;
            int sel = v == syn_v && p == syn_p;
            gfx_fill(x, y, w, h, sel ? gfx_mix(C_PANEL2, vcol[v], 0.15f) : C_PANEL);
            if (sel)
                gfx_rect(x, y, w, h, 2, vcol[v]);
            gfx_text(x + 5, y + 1, d->name, sel ? vcol[v] : C_DIM, FONT_SMALL);
            char s[16];
            param_format(v, p, s, sizeof s);
            gfx_text(x + w - 5 - gfx_text_w(s, FONT_SMALL), y + 1, s, C_TEXT, FONT_SMALL);

            int bx = x + 5, bw = w - 10, by = y + h - 9;
            gfx_fill(bx, by, bw, 5, C_LINE);
            int hi = param_max(v, p), lo = d->min, val = *param_ptr(v, p);
            float t = hi > lo ? (float)(val - lo) / (hi - lo) : 0.f;
            if (lo < 0) {
                int mid = bx + bw / 2, end = bx + (int)(bw * t);
                gfx_fill(end < mid ? end : mid, by, abs(end - mid) + 1, 5, vcol[v]);
            }
            else
                gfx_fill(bx, by, (int)(bw * t), 5, vcol[v]);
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
    gfx_text(14, BODY_Y + 186, "KITS", C_DIM, FONT_SMALL);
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
        int on = song.sync_mode != SYNC_OFF, linked = ss->leading || ss->have_leader;
        gfx_fill(x, y, w, h, sel ? gfx_mix(C_PANEL2, C_ACCENT, 0.18f) : C_PANEL);
        if (sel)
            gfx_rect(x, y, w, h, 2, C_ACCENT);
        gfx_text(x + 8, y + 4, "WIFI SYNC", sel ? C_ACCENT + 0x303030 : C_DIM, FONT_SMALL);
        gfx_text(x + 7, y + 25, sync_mode_names[song.sync_mode], on ? 0x50aaff : C_TEXT, FONT_LARGE);
        char st[40];
        if (!on)
            snprintf(st, sizeof st, "SYNC TEMPO WITH OTHER HI5S");
        else if (ss->have_leader)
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

/* a value cut to fit w pixels, "..." at the end */
static void text_fit(int x, int y, int w, const char *s, uint32_t c)
{
    char b[96];
    int n = snprintf(b, sizeof b, "%s", s);
    if (n >= (int)sizeof b)
        n = (int)sizeof b - 1;
    while (n > 3 && gfx_text_w(b, FONT_SMALL) > w)
        memcpy(b + (n -= 4), "...", 4);
    gfx_text(x, y, b, c, FONT_SMALL);
}

static void draw_audio(void)
{
    if (!aud_open)
        return;
    UiAudioStatus st;
    memset(&st, 0, sizeof st);
    if (aud)
        aud->status(&st);
    const int x = 20, y = 14, w = SCREEN_W - 40, h = SCREEN_H - 28, rh = 25, lx = x + 22, vx = x + 140;
    const int vw = x + w - 16 - vx;
    char s[160];
    gfx_fill_a(0, 0, SCREEN_W, SCREEN_H, 0x000000, 150);
    gfx_fill(x, y, w, h, C_PANEL);
    gfx_rect(x, y, w, h, 2, C_ACCENT);
    gfx_text(x + 14, y + 2, "AUDIO", C_ACCENT, FONT_LARGE);
    const char *by = aud ? "BRICKIO" : "SDL: NO AUDIO INPUT";
    gfx_text(x + w - 14 - gfx_text_w(by, FONT_SMALL), y + 12, by, aud ? C_DIM : C_MUTE, FONT_SMALL);

    int ry = y + 46;
    for (int r = 0; r < NAUROW; r++) {
        if (r == AU_OUT || r == AU_ROUTE) { /* the two sections' titles */
            if (r == AU_ROUTE) {
                /* how the devices run, under them */
                if (aud) {
                    snprintf(s, sizeof s, "%s%s%s", st.path, st.hw[0] ? "  " : "", st.hw);
                    text_fit(lx, ry - 2, w - 44, s, C_DIM);
                }
                ry += rh;
            }
            gfx_text(x + 14, ry, r == AU_OUT ? "DEVICES" : "INPUT INTO THE FM VOICES", C_ACCENT + 0x303030, FONT_SMALL);
            gfx_fill(x + 14, ry + 22, w - 28, 1, C_LINE);
            ry += rh + 2;
        }
        int sel = r == aud_row, dev = r < AU_ROUTE;
        if (sel)
            gfx_fill(x + 10, ry - 1, w - 20, rh - 1, gfx_mix(C_PANEL2, C_ACCENT, 0.22f));
        uint32_t lc = sel ? C_TEXT : C_DIM, vc = C_TEXT;
        gfx_text(lx, ry, au_names[r], dev && !aud ? C_LINE : lc, FONT_SMALL);
        s[0] = 0;
        if (dev && !aud) {
            if (r == AU_OUT)
                snprintf(s, sizeof s, "THE SOUND ISN'T THROUGH BRICKIO");
            else if (r == AU_OUTCH)
                snprintf(s, sizeof s, "(HI5_AUDIO_PATH=sdl IN LAUNCH.SH)");
            vc = C_LINE;
        }
        else
            switch (r) {
            case AU_OUT:
            case AU_IN: {
                const char *n = r == AU_OUT ? st.out : st.in;
                int a = r == AU_OUT ? st.out_auto : st.in_auto;
                snprintf(s, sizeof s, "%s%s", a ? "AUTO: " : "", *n ? n : "NONE");
                for (char *c = s; *c; c++)
                    *c = (char)toupper((unsigned char)*c);
                if (!*n)
                    vc = C_DIM;
                break;
            }
            case AU_OUTCH:
            case AU_INCH: {
                int np = r == AU_OUTCH ? st.out_pairs : st.in_pairs, p = r == AU_OUTCH ? st.out_pair : st.in_pair;
                if (r == AU_INCH && !st.have_input)
                    snprintf(s, sizeof s, "-"), vc = C_DIM;
                else if (np > 1)
                    snprintf(s, sizeof s, "%d-%d  (OF %d)", 2 * p + 1, 2 * p + 2, 2 * np);
                else
                    snprintf(s, sizeof s, "1-2");
                break;
            }
            case AU_BUFFER:
                snprintf(s, sizeof s, "%s%d FRAMES  %.1f MS", st.buffer_auto ? "AUTO: " : "", st.buffer, st.latency_ms);
                break;
            case AU_LATENCY:
                if (st.test == 1)
                    snprintf(s, sizeof s, "MEASURING...");
                else if (st.test == 2)
                    snprintf(s, sizeof s, "%.1f MS ROUND TRIP  (A: AGAIN)", st.test_ms);
                else if (st.test < 0)
                    snprintf(s, sizeof s, "NOTHING CAME BACK  (A: AGAIN)"), vc = C_MUTE;
                else
                    snprintf(s, sizeof s, "A: MEASURE (A CABLE FROM OUT TO IN)"), vc = sel ? C_TEXT : C_DIM;
                break;
            case AU_ROUTE: {
                snprintf(s, sizeof s, "%s", in_route_name(song.in_route));
                vc = song.in_route == IN_OFF ? C_DIM : song.in_route == IN_ALL ? C_ACCENT + 0x303030
                                                                              : vcol[song.in_route - IN_SUB];
                /* the four FM voices, lit where it goes */
                int bx = x + w - 16;
                for (int v = V_PERC; v >= V_SUB; v--) {
                    int on = song.in_route == IN_ALL || song.in_route - IN_SUB == v;
                    bx -= gfx_text_w(voice_names[v], FONT_SMALL);
                    gfx_text(bx, ry, voice_names[v], on ? vcol[v] : C_LINE, FONT_SMALL);
                    bx -= 12;
                }
                break;
            }
            case AU_TARGET: snprintf(s, sizeof s, "%s", in_target_name(song.in_target)); break;
            case AU_DEPTH: {
                snprintf(s, sizeof s, "%d", song.in_depth);
                int bw = vw - 60;
                gfx_fill(vx + 50, ry + 7, bw, 8, C_PANEL2);
                gfx_fill(vx + 50, ry + 7, bw * song.in_depth / 100, 8, song.in_route == IN_OFF ? C_DIM : C_ACCENT);
                break;
            }
            case AU_GAIN: {
                snprintf(s, sizeof s, "%+d DB", song.in_gain);
                /* the input's level, after the gain: red past full scale */
                int bw = vw - 90;
                float m = in_disp > 1.2f ? 1.2f : in_disp;
                gfx_fill(vx + 80, ry + 7, bw, 8, C_PANEL2);
                gfx_fill(vx + 80, ry + 7, (int)(bw * m / 1.2f), 8, in_disp >= 1.f ? C_MUTE : C_PLAY);
                gfx_fill(vx + 80 + (int)(bw / 1.2f), ry + 4, 1, 14, C_DIM);
                break;
            }
            }
        if (sel && dev && aud && r != AU_LATENCY && !(r == AU_INCH && !st.have_input)) {
            snprintf(s + strlen(s), sizeof s - strlen(s), "  <>");
        }
        if (r == AU_DEPTH || r == AU_GAIN || r == AU_ROUTE)
            gfx_text(vx, ry, s, vc, FONT_SMALL);
        else
            text_fit(vx, ry, vw, s, vc);
        ry += rh;
    }
    if (!st.have_input)
        text_c(SCREEN_W / 2, ry + 2, aud ? "NO INPUT OPEN: PLUG IN A USB AUDIO INTERFACE" : "THE INPUT NEEDS BRICKIO'S AUDIO",
               C_SOLO, FONT_SMALL);
    text_c(SCREEN_W / 2, y + h - 26, "^v:ROW  <> Y X:CHANGE  A:TEST/ON-OFF  B:CLOSE", C_DIM, FONT_SMALL);
}

void ui_draw(uint32_t *fb)
{
    gfx_target(fb);
    gfx_clear(C_BG);
    draw_header();
    if (page == PAGE_PATTERN)
        draw_pattern();
    else if (page == PAGE_MIX)
        draw_mix();
    else if (page == PAGE_SONG)
        draw_song();
    else if (page == PAGE_SYNTH)
        draw_synth();
    else
        draw_fx();
    draw_footer();
    draw_audio();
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
 * the last two only for the hat), 25-30 its mixer strip, 85-90 the tempo and
 * bus, 102-113 its HIT, STUT and GLITCH cells, 114-115 the pattern slot and
 * the kit. A CC's 0-127 spans the setting's range; an on / off is on from 64. */
enum { CCK_VOICE, CCK_PARAM, CCK_LEVEL, CCK_PAN, CCK_DRIVE, CCK_SEND, CCK_MUTE, CCK_SOLO, CCK_BPM, CCK_MASTER,
       CCK_MDRIVE, CCK_VTYPE, CCK_VTIME, CCK_VTONE, CCK_CELL, CCK_SLOT, CCK_KIT, CCK_IN_ROUTE, CCK_IN_DEPTH };
typedef struct {
    unsigned char cc, kind, a, b; /* a, b: the param, or the row and field (0 on, 1 steps, 2 hits, 3 rotate) */
} CcMap;
static const CcMap cc_map[] = {
    {2, CCK_VOICE, 0, 0},
    {14, CCK_PARAM, 0, 0},  {15, CCK_PARAM, 1, 0},  {16, CCK_PARAM, 2, 0},  {17, CCK_PARAM, 3, 0},
    {18, CCK_PARAM, 4, 0},  {19, CCK_PARAM, 5, 0},  {20, CCK_PARAM, 6, 0},  {21, CCK_PARAM, 7, 0},
    {22, CCK_PARAM, 8, 0},  {23, CCK_PARAM, 9, 0},  {24, CCK_PARAM, 10, 0},
    {25, CCK_LEVEL, 0, 0},  {26, CCK_PAN, 0, 0},    {27, CCK_DRIVE, 0, 0},  {28, CCK_SEND, 0, 0},
    {29, CCK_MUTE, 0, 0},   {30, CCK_SOLO, 0, 0},
    {85, CCK_BPM, 0, 0},    {86, CCK_MASTER, 0, 0}, {87, CCK_MDRIVE, 0, 0}, {88, CCK_VTYPE, 0, 0},
    {89, CCK_VTIME, 0, 0},  {90, CCK_VTONE, 0, 0},
    {102, CCK_CELL, ROW_HIT, 0},    {103, CCK_CELL, ROW_HIT, 1},    {104, CCK_CELL, ROW_HIT, 2},
    {105, CCK_CELL, ROW_HIT, 3},    {106, CCK_CELL, ROW_STUT, 0},   {107, CCK_CELL, ROW_STUT, 1},
    {108, CCK_CELL, ROW_STUT, 2},   {109, CCK_CELL, ROW_STUT, 3},   {110, CCK_CELL, ROW_GLITCH, 0},
    {111, CCK_CELL, ROW_GLITCH, 1}, {112, CCK_CELL, ROW_GLITCH, 2}, {113, CCK_CELL, ROW_GLITCH, 3},
    {114, CCK_SLOT, 0, 0},  {115, CCK_KIT, 0, 0},
    {116, CCK_IN_ROUTE, 0, 0}, {117, CCK_IN_DEPTH, 0, 0},
};
#define NCC_MAP ((int)(sizeof cc_map / sizeof cc_map[0]))
static int cc_v; /* the voice the voice CCs act on */
static int cc_last_slot = -1, cc_last_kit = -1;

static int cc_scale(int v, int lo, int hi) { return lo + ((hi - lo) * v + 63) / 127; }

int ui_midi_cc(int ch, int cc, int v)
{
    (void)ch;
    const CcMap *m = NULL;
    for (int i = 0; i < NCC_MAP; i++)
        if (cc_map[i].cc == cc)
            m = &cc_map[i];
    if (!m)
        return 0;
    v = clampi(v, 0, 127);
    int on = v >= 64;
    ui_lock();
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
        case 1: c->steps = (uint8_t)cc_scale(v, 1, MAX_STEPS); break;
        case 2: c->hits = (uint8_t)cc_scale(v, 0, c->steps); break;
        case 3: c->rot = (uint8_t)cc_scale(v, 0, c->steps - 1); break;
        }
        if (c->hits > c->steps)
            c->hits = c->steps;
        c->rot %= c->steps;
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
            say("LOADED KIT %d", i + 1);
        }
        cc_last_kit = i;
        break;
    }
    case CCK_IN_ROUTE: song.in_route = v * NINROUTE / 128; break;
    case CCK_IN_DEPTH: song.in_depth = cc_scale(v, 0, 100); break;
    }
    changed = 1;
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

int ui_midi_note(int ch, int note, int vel)
{
    (void)ch;
    for (int i = 0; i < NNOTE_MAP; i++)
        if (note_map[i].note == note) {
            if (vel > 0) {
                ui_lock();
                engine_trigger(note_map[i].voice, vel / 127.f);
                ui_unlock();
            }
            return 1;
        }
    return 0;
}

/* the implementation chart's CC table, as Markdown */
void ui_midi_chart(FILE *f)
{
    static const char *const names[] = {"VOICE: the one the voice CCs act on", "", "Voice LEVEL", "Voice PAN",
                                        "Voice DRIVE", "Voice SEND (reverb)", "Voice MUTE", "Voice SOLO", "BPM",
                                        "MASTER", "MASTER DRIVE", "REVERB type", "REVERB TIME", "REVERB TONE", "",
                                        "Pattern SLOT", "KIT", "Audio input ROUTE", "Audio input DEPTH"};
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
