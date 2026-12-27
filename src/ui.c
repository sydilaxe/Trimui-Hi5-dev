/* HI5's pages: the state they share, the buttons and what they do, UNDO, the tick (ui_int.h: how the UI's files share it) */
#include "ui_int.h"
#include "sketch.h"

#include <errno.h>
#include <math.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "aclock.h"
#include "padnav.h"
#include "mcroute.h"
#include "namepop.h" /* brickio's */
#include "undo.h"
#include "wavrec.h"

const char *const sync_mode_names[NSYNCMODE] = {"OFF", "AUTO", "LEAD", "FOLLOW"};
const char *const midi_mode_names[NMIDIMODE] = {"AUTO", "SEND", "FOLLOW", "OFF"};

static void nop(void) {}
void (*ui_lock)(void) = nop;
void (*ui_unlock)(void) = nop;

const uint32_t vcol[NV] = {0xff465a, 0xffa028, 0xfae63c, 0x3cdca0, 0x50aaff};
const char *const row_names[NROW] = {"HIT", "STUT", "GLCH"};
const char *const page_names[PAGE_COUNT] = {"PLAY", "PATTERN", "MIX", "SYNTH", "FX", "SONG"};

int page;
int pat_v, pat_r, mix_v, mix_p, syn_v, syn_p, fx_r, fx_c;
int sg_cur;
int ch_open, ch_q, ch_i[2], ch_hand[2];
const char *const mix_row_names[2][NMIXROW_MASTER] = {{"LEVEL", "PAN", "DRIVE", "SEND", ""},
                                                      {"LEVEL", "DRIVE", "VERB", "TIME", "TONE"}};
const char *const verb_names[NVERB] = {"DIGITAL", "SPRING"};
int held[BTN_COUNT];
/* brickio's shared controls pace the repeats: the d-pad steady, X / B faster the longer they're held (L2 stays the
 * filter sweep here, so there is no fine step) */
_Static_assert((int)BTN_UP == (int)PN_UP && (int)BTN_A == (int)PN_A && (int)BTN_L2 == (int)PN_L2 &&
                   (int)BTN_START == (int)PN_START && (int)BTN_MENU == (int)PN_COUNT, "HI5's buttons are padnav's, in its order");
static PadNav pad;
static int pad_ready;
static int fx_order[NFXSLOT], fx_norder; /* d-pad presses, most recent last */
uint32_t now_ms;
static uint32_t taps[6];
static int ntaps;
char toast[64];
int toast_ms;
int changed;
static int quit;
float meter_disp[NV + 1], flash[NV];
static uint32_t seen_trig[NV];
/* TrimUI: a flash for each row played, and a ripple running out from its last hit (0 at the hit, 1 gone) */
float rflash[NV][NROW], ripple[NV] = {1.f, 1.f, 1.f, 1.f, 1.f}, spin[NV];
static uint32_t seen_row[NV][NROW];
/* the SEQUENCER pop-up (TrimUI, as Columbia Street's): up, its lane, its row (0 the sequencer, 1 + a cell), the step
 * picked, and what X / Y change on the HIT row (SELECT goes round them) */
int sp_open, sp_v, sp_row, sp_k, sp_layer;
const char *const layer_names[NLAYER] = {"LENGTH", "PITCH", "LEVEL", "CHANCE", "ROLL", "COND"};
static StepLock lclip; /* a HIT step's locks copied */
static int lclip_ok;
static struct { /* the lane as it was before B took a hit off it, given back when B turns out to be B + START */
    int ok, v;
    Cell cell[NROW];
    StepLanes st;
} b_was;
/* the SYNTH page as it starts: eight settings a voice, by what they do. -1 is the ready-made sound; R2 + Y shows all */
const Macro macros[NMACRO] = {
    {"SOUND", -1, H_SAMPLE},    {"PITCH", P_TUNE, H_PITCH},           {"BRIGHT", P_INDEX, H_TONE},
    {"LENGTH", P_DECAY, P_DECAY}, {"SNAP", NPARAM + FX_SNAP, H_START}, {"GRAINS", NPARAM + FX_MICRO, H_LOOP}, {"KEYS", NPARAM + FX_CLICK, NPARAM + HX_SHINE},
    {"CHAOS", P_GLITCH, P_GLITCH}};
int syn_view, syn_m;
int mo_r;
static int syn_snd[NV]; /* the sound last loaded into each voice: the ready-made ones (the hat has none), then one's own */
static int stick_slot = -1; /* the FX slot the Brick Pro's right stick plays, or -1 */
const UpdateStatus *upd;
static void (*upd_install)(void);
int upd_open;
static int upd_asked; /* the update prompt is up; it has been shown this session */

/* brickio's audio pop-up (R2 + SELECT, or hold MENU): the platform's */
static void (*aud_toggle)(void);
static int (*aud_is_open)(void);
int aud_up(void) { return aud_is_open && aud_is_open(); }
float in_disp; /* the input's meter, as shown */

void say(const char *fmt, ...)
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
void hand_begin(void) { hand_get(&hand_was); }
/* key: which control it was, 0 for a change of its own; at: the page it was made on */
void hand_end(int key, int at, uint32_t ms)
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
void update_fx(void);
int ui_page(void) { return page; }
void ui_set_page(int p) { page = p, sp_open = ch_open = so_open = 0; }
void ui_synth_full(int on) { syn_view = on ? SYN_ALL : SYN_SIMPLE; }

int ui_take_changed(void)
{
    int c = changed;
    changed = 0;
    return c;
}

int wrap(int x, int n) { return (x % n + n) % n; }

/* ---------------------------------------------------------------- input */

static int is_dpad(int b) { return b <= BTN_RIGHT; }

/* what a MIDI note plays now, for the reader's thread: 0 the map's drums, 1 the PLAY page's, 2 none (it is covered) */
atomic_int notes_play;
/* d-pad directions double as FX slot indices. The Brick Pro's right stick
 * holds a slot too; of the buffer effects, R2's d-pad wins over it. */
void update_fx(void)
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

/* every setting of a drum at random (its modulators stay) */
static void dice_voice(int v)
{
    for (int p = 0; p < nparam(v); p++) {
        int lo = param_def(v, p)->min, hi = param_dice_max(v, p), x = lo + rand() % (hi - lo + 1);
        /* grains, and another drum's sound in this one, about one time in three: not under everything */
        if (v != V_HAT && (p == NPARAM + FX_MICRO || p == NPARAM + FX_BY) && rand() % 3)
            x = 0;
        *param_ptr(v, p) = x;
    }
    wear_off(v);
    live.cur_kit = -1; /* the sound is no longer the kit's */
}

void ui_randomize_sounds(void)
{
    if (upd_open)
        return;
    ui_lock();
    hand_begin();
    for (int v = 0; v < NV; v++)
        dice_voice(v);
    hand_end(0, PAGE_SYNTH, now_ms);
    changed = 1;
    ui_unlock();
    say("SOUNDS RANDOMIZED   R2+L1:UNDO");
}

/* F1 saves the pattern to the next open slot, its mutes with it; F2 the sounds to the next open kit, as they are heard: with
 * PLAY's on the drums under the hands (kit_keep). Neither changes what plays */
void ui_keep(int kit)
{
    if (upd_open || np_is_open())
        return;
    ui_lock();
    hand_begin();
    int i = kit ? kit_keep() : 0;
    int turned = 0;
    if (!kit) { /* (on PLAY the beat as it is turned and rolled) */
        uint32_t rolls[NV];
        play_roll_bits(rolls);
        i = pattern_keep(rolls, &turned);
    }
    changed |= i >= 0;
    hand_end(0, PAGE_SONG, now_ms);
    ui_unlock();
    if (i < 0)
        say(kit ? "CAN'T SAVE: ALL %d KITS ARE FULL" : "CAN'T SAVE: ALL %d PATTERNS ARE FULL", kit ? NKIT : NSLOT);
    else if (kit)
        say("SOUNDS SAVED TO KIT %d", i + 1);
    else
        say(turned ? "THE BEAT AS YOU HEAR IT SAVED TO PATTERN %c" : "PATTERN SAVED TO %c", 'A' + i);
}

/* GRAINS (the hat's LOOP) put at OFF, or once more towards it: no grains kept from PLAY either */
static void grains_look(int v, int p)
{
    if (grains_off(v, p))
        say("%s: PLAY'S CLOUD IS OFF TOO   R2+L1:UNDO", voice_names[v]);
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
    grains_look(v, p);
}

int clampi(int x, int lo, int hi) { return x < lo ? lo : x > hi ? hi : x; }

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
const char *kit_label(int i)
{
    static char s[KIT_NAME + 8];
    snprintf(s, sizeof s, song.kit_name[i][0] ? "%d %s" : "%d", i + 1, song.kit_name[i]);
    return s;
}

/* Y on a kit: brickio's name pop-up takes the buttons while it is up; the music keeps playing */
enum { NAME_KIT, NAME_SOUND, NAME_SONG };
static int name_what, name_i; /* the kit's number, or the voice whose sound it is */
static void name_open(int i)
{
    char title[24], plain[16];
    snprintf(title, sizeof title, "NAME KIT %d", i + 1);
    snprintf(plain, sizeof plain, "KIT-%d", i + 1);
    np_open(&(NpOpen){.title = title, .name = song.kit_name[i][0] ? song.kit_name[i] : plain});
    name_what = NAME_KIT, name_i = i;
}
void name_song_open(const char *title, const char *from)
{
    np_open(&(NpOpen){.title = title, .name = from});
    name_what = NAME_SONG;
}
static int ready(int v);
static void name_button(int b)
{
    static const int8_t key[BTN_COUNT] = {
        [BTN_UP] = NP_UP + 1,   [BTN_DOWN] = NP_DOWN + 1, [BTN_LEFT] = NP_LEFT + 1, [BTN_RIGHT] = NP_RIGHT + 1,
        [BTN_A] = NP_A + 1,     [BTN_B] = NP_B + 1,       [BTN_X] = NP_X + 1,       [BTN_Y] = NP_Y + 1,
        [BTN_L1] = NP_L1 + 1,   [BTN_R1] = NP_R1 + 1,     [BTN_START] = NP_START + 1};
    if (b == BTN_MENU)
        np_close();
    if (!key[b] || np_button(key[b] - 1) != NP_SAVED || (name_what == NAME_KIT && !song.kit_used[name_i]))
        return;
    char nm[KIT_NAME], plain[16];
    if (name_what == NAME_SONG) {
        char sn[SONG_NAME];
        np_result(sn, sizeof sn, NULL, NULL, 0);
        songs_named(sn);
        return;
    }
    np_result(nm, sizeof nm, NULL, NULL, 0);
    if (name_what == NAME_SOUND) {
        int over = my_find(name_i, nm) >= 0, i = my_save(name_i, nm);
        if (i < 0)
            say(nm[0] ? "%d SOUNDS KEPT: USE ONE'S NAME TO SAVE OVER IT" : "NOT SAVED: IT NEEDS A NAME", NMY);
        else
            say("%s %s  R2+A/B:SOUNDS", over ? "SAVED OVER" : "SAVED", nm), syn_snd[name_i] = ready(name_i) + i, changed = 1;
        return;
    }
    snprintf(plain, sizeof plain, "KIT-%d", name_i + 1);
    memset(song.kit_name[name_i], 0, KIT_NAME); /* (its plain name is none) */
    if (strcmp(nm, plain))
        memcpy(song.kit_name[name_i], nm, strlen(nm));
    say("KIT %s", kit_label(name_i));
    changed = 1;
}

/* song page cursor stops: pattern slots, kit slots, chain nodes, sync panel */
int sg_on_kit(void) { return sg_cur >= SG_KIT0 && sg_cur < SG_PLAY; }

/* the chains' pop-up: two rings, the patterns' (q 0) and the kits' (1), with the same buttons */
static uint8_t *ch_what(int q) { return q ? song.kchain_kit : song.chain_slot; }
static uint8_t *ch_reps(int q) { return q ? song.kchain_bars : song.chain_bars; }
int ch_len(int q) { return q ? kchain_len() : chain_len(); }
static int ch_saved(int q, int k) { return q ? song.kit_used[k - 1] : song.slot_used[k - 1]; }
static const char *ch_name(int q, int k)
{
    static char s[KIT_NAME + 24];
    if (q)
        snprintf(s, sizeof s, "KIT %s", kit_label(k - 1));
    else
        snprintf(s, sizeof s, "%c", 'A' + k - 1);
    return s;
}

/* the next one with something in it from k on, either way; 0 when none has */
static int ch_next(int q, int k, int dir)
{
    int n = q ? NKIT : NSLOT;
    for (int i = 0; i <= n; i++) {
        k = wrap(k + dir, n + 1);
        if (k && ch_saved(q, k))
            return k;
    }
    return 0;
}

/* k at step i, or at the end when i is past it: 0 when there is no room */
static int ch_put(int q, int i, int k)
{
    int n = ch_len(q);
    if (i >= n)
        i = n;
    if (i < 0 || i >= NCHAIN)
        return 0;
    if (i == n)
        ch_reps(q)[i] = 1;
    ch_what(q)[i] = (uint8_t)k;
    return i + 1;
}

static void chain_open(void)
{
    ch_open = 1;
    if (sg_cur < NSLOT && song.slot_used[sg_cur])
        ch_q = 0, ch_hand[0] = sg_cur + 1;
    else if (sg_on_kit() && song.kit_used[sg_cur - SG_KIT0])
        ch_q = 1, ch_hand[1] = sg_cur - SG_KIT0 + 1;
    for (int q = 0; q < 2; q++) {
        int cur = q ? live.cur_kit : live.cur_slot;
        if (!ch_hand[q] || !ch_saved(q, ch_hand[q]))
            ch_hand[q] = cur >= 0 ? cur + 1 : ch_next(q, 0, 1);
        ch_i[q] = ch_len(q) < NCHAIN ? ch_len(q) : 0; /* where the next one goes */
    }
}

static void chain_button(int b)
{
    int q = ch_q, n = ch_len(q), i = ch_i[q] = clampi(ch_i[q], 0, n < NCHAIN ? n : NCHAIN - 1);
    uint8_t *what = ch_what(q), *reps = ch_reps(q);
    switch (b) {
    case BTN_L1:
    case BTN_R1: ch_q = !q; return;
    case BTN_LEFT:
    case BTN_RIGHT: ch_i[q] = wrap(i + (b == BTN_RIGHT ? 1 : -1), n < NCHAIN ? n + 1 : NCHAIN); return;
    case BTN_START: engine_set_playing(!live.playing); return;
    case BTN_B:
    case BTN_MENU: ch_open = 0; return;
    case BTN_UP:
    case BTN_DOWN: { /* another at this step, and the one A pastes from now on */
        int k = ch_next(q, i < n ? what[i] : 0, b == BTN_UP ? 1 : -1);
        if (k)
            ch_put(q, i, k), ch_hand[q] = k, changed = 1;
        else
            say(q ? "NO KITS SAVED YET: X ON A KIT" : "NO PATTERNS SAVED YET: X ON A SLOT");
        return;
    }
    case BTN_A:
        if (held[BTN_R2]) {
            if (i < n)
                q ? kchain_play_from(i) : chain_play_from(i), say("%s FROM STEP %d", q ? "KITS" : "PATTERNS", i + 1), changed = 1;
            return;
        }
        if (!ch_hand[q] || !ch_saved(q, ch_hand[q]))
            say(q ? "NO KITS SAVED YET: X ON A KIT" : "NO PATTERNS SAVED YET: X ON A SLOT");
        else
            ch_put(q, i, ch_hand[q]), ch_i[q] = i + 1 < NCHAIN ? i + 1 : i, changed = 1;
        return;
    case BTN_X:
    case BTN_Y:
        if (i >= n)
            return;
        changed = 1;
        if (held[BTN_R2]) { /* (R2 + Y: X with it is the tempo) the ones after it move up */
            say("REMOVED %s", ch_name(q, what[i]));
            memmove(what + i, what + i + 1, (size_t)(NCHAIN - 1 - i));
            memmove(reps + i, reps + i + 1, (size_t)(NCHAIN - 1 - i));
            what[NCHAIN - 1] = 0, reps[NCHAIN - 1] = 1;
        }
        else
            reps[i] = (uint8_t)(1 + wrap(reps[i] - 1 + (b == BTN_X ? 1 : -1), CHAIN_REP));
        return;
    }
}

static void play_chain(void)
{
    song_mode_set(!song.song_mode);
    say("%s", !song.song_mode ? "CHAIN OFF: THE PATTERN REPEATS" : chain_len() || kchain_len() ? "THE CHAIN PLAYS" : "THE CHAIN IS EMPTY: R2+A ON A PATTERN ADDS IT");
}

/* the d-pad over SONG: the slots and the kits are one grid, four rows of twelve; what is under them, a row */
static void song_move(int b)
{
    static int col;
    const int w = SLOT_ROW + KIT_ROW, side = b == BTN_RIGHT ? 1 : -1;
    int row = -1;
    if (sg_cur < SG_PLAY) {
        int k = sg_cur - SG_KIT0;
        row = k < 0 ? sg_cur / SLOT_ROW : k / KIT_ROW;
        col = k < 0 ? sg_cur % SLOT_ROW : SLOT_ROW + k % KIT_ROW;
    }
    if (b == BTN_LEFT || b == BTN_RIGHT) {
        if (row < 0) {
            sg_cur = SG_PLAY + wrap(sg_cur - SG_PLAY + side, SG_SYNC - SG_PLAY + 1);
            return;
        }
        col = wrap(col + side, w);
    }
    else if (sg_cur == SG_PLAY && b == BTN_DOWN) { /* (one over the other) */
        sg_cur = SG_SONGS;
        return;
    }
    else if (sg_cur == SG_SONGS && b == BTN_UP) {
        sg_cur = SG_PLAY;
        return;
    }
    else if (row < 0)
        row = b == BTN_UP ? NSLOT / SLOT_ROW - 1 : 0;
    else {
        row += b == BTN_UP ? -1 : 1;
        if (row < 0 || row >= NSLOT / SLOT_ROW) {
            sg_cur = col < 3 ? (b == BTN_UP ? SG_SONGS : SG_PLAY) : col < 7 ? SG_CHAIN : SG_MIDI;
            return;
        }
    }
    sg_cur = col < SLOT_ROW ? row * SLOT_ROW + col : SG_KIT0 + row * KIT_ROW + col - SLOT_ROW;
}
_Static_assert(NSLOT / SLOT_ROW == NKIT / KIT_ROW, "the slots and the kits are rows side by side");

static void song_action(int b)
{
    if (held[BTN_R2] && b == BTN_B) {
        chain_open();
        return;
    }
    int own = sg_cur == SG_MIDI || sg_cur == SG_START || sg_cur == SG_SYNC; /* up / down change it */
    if (b == BTN_LEFT || b == BTN_RIGHT || (!own && is_dpad(b))) {
        song_move(b);
        return;
    }
    if (b == BTN_B) {
        play_chain();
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
    if (sg_cur == SG_PLAY) {
        if (b == BTN_A)
            play_chain();
        return;
    }
    if (sg_cur == SG_SONGS) {
        if (b == BTN_A)
            songs_open();
        return;
    }
    if (sg_cur == SG_CHAIN) {
        if (b == BTN_A)
            chain_open();
        return;
    }
    if (held[BTN_R2] && b == BTN_A) { /* at the chain's end, without its pop-up */
        int q = sg_on_kit(), k = 1 + sg_cur - (q ? SG_KIT0 : 0), at = ch_saved(q, k) ? ch_put(q, NCHAIN, k) : 0;
        if (at)
            ch_hand[q] = k, say("%s ADDED: STEP %d OF THE CHAIN", ch_name(q, k), at);
        else
            say(ch_saved(q, k) ? "THE CHAIN IS FULL: %d STEPS" : "NOTHING SAVED THERE YET", NCHAIN);
        return;
    }
    if (sg_on_kit()) {
        int i = sg_cur - SG_KIT0;
        switch (b) {
        case BTN_A:
            if (song.kit_used[i]) {
                kit_load(i);
                say("LOADED KIT %s", kit_label(i));
            }
            else
                say("KIT %d IS EMPTY", i + 1);
            break;
        case BTN_X:
            if (held[BTN_A]) { /* a default kit, as it came: never over a kit of the player's own (R2 + X is the tempo) */
                int k = first_kit_for(i), was = song.kit_used[i];
                if (k >= 0) {
                    first_kit_put(i, k);
                    say(was ? "KIT %s IS AS IT CAME" : "KIT %s IS HERE", kit_label(i));
                }
                else if (k == FIRST_OWN)
                    say("KIT %d IS YOUR OWN: HOLD A + X ON AN EMPTY ONE", i + 1);
                else
                    say("THE DEFAULT KITS ARE HERE: HOLD A + X ON ONE RESETS IT");
                break;
            }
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
    int i = sg_cur;
    switch (b) {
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
    int lo = param_def(v, p)->min, hi = param_dice_max(v, p);
    *param_ptr(v, p) = lo + rand() % (hi - lo + 1);
    grains_look(v, p);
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
double heard(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    double pos, eng = engine_position();
    if (aclock_position((uint64_t)t.tv_sec * 1000000ull + (uint64_t)t.tv_nsec / 1000, &pos) && fabs(pos - eng) < 16.0)
        return pos;
    return eng;
}

/* a step's lock as text ("" none); full: the words said on screen, else the few letters in its box */
void lock_text(const StepLock *L, int layer, char *s, int n, int full)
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
int step_locked(const StepLock *L) { return L->pitch || L->drop || L->skip || L->roll || L->cond; }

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
    if (!SP_ON_ROW)
        sp_row = 1 + ROW_HIT;
    int r = sp_row - 1, n = song.cell[sp_v][r].steps;
    sp_k = wrap((int)floor(lane_pos(sp_v, heard()) + 0.5), n);
    cell_step_set(sp_v, r, sp_k);
    changed = 1;
    say("%s %s  TAP STEP %d  %d/%d", voice_names[sp_v], row_names[r], sp_k + 1, song.cell[sp_v][r].hits, n);
}

/* L1 held while it plays: the steps under what is heard cleared, on the row picked or on every row from the top one */
static void step_erase(void)
{
    int s = (int)floor(lane_pos(sp_v, heard()) + 1e-6);
    for (int r = 0; r < NROW; r++)
        if ((!SP_ON_ROW || r == sp_row - 1) && cell_hit(sp_v, r, s)) {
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
        /* down the screen: EUCLID / STEPS, RATE, COMP, and in STEPS the rows */
        sp_row = !sp_row ? 0 : sp_row >= SP_RATE ? 1 + sp_row - SP_RATE : sp_row + 2;
        sp_row = wrap(sp_row + (b == BTN_DOWN ? 1 : -1), steps ? NROW + 3 : 3);
        sp_row = !sp_row ? 0 : sp_row <= 2 ? SP_RATE + sp_row - 1 : sp_row - 2;
        return;
    }
    if (sp_row == SP_RATE) {
        int r = song.rate[v], d = b == BTN_LEFT || b == BTN_Y ? -1 : b == BTN_RIGHT || b == BTN_X ? 1 : 0;
        r = b == BTN_A ? 0 : clampi(r + d, RATE_SLOW, RATE_FAST);
        song.rate[v] = (int8_t)r;
        changed = 1;
        say("%s RATE %s", voice_names[v], lane_rate_names[r - RATE_SLOW]);
        return;
    }
    if (sp_row == SP_COMP) { /* left / right what it does, X / Y the drum it listens to */
        int d = b == BTN_LEFT || b == BTN_Y ? -1 : b == BTN_RIGHT || b == BTN_X ? 1 : 0;
        if (b == BTN_X || b == BTN_Y)
            song.comp_with[v] = (uint8_t)wrap(song.comp_with[v] + d, NV - 1);
        else
            song.comp[v] = (uint8_t)(b == BTN_A ? COMP_OFF : clampi(song.comp[v] + d, 0, NCOMP - 1));
        changed = 1;
        const char *w = voice_names[comp_drum(v, song.comp_with[v])];
        if (song.comp[v])
            say(song.comp[v] == COMP_AVOID ? "%s LEAVES OUT WHAT LANDS WITH %s" : "%s MOVES WHAT LANDS WITH %s", voice_names[v], w);
        else
            say("%s COMP OFF  (WITH %s)", voice_names[v], w);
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

/* the SYNTH page's sounds for a voice: the ready-made ones, then those saved by name */
static int ready(int v) { return v == V_HAT ? 0 : NSOUND; }
int sound_count(int v) { return ready(v) + my_count(v); }
const char *sound_name(int v, int i) { return i < ready(v) ? fm_sound_name(v, i) : song.my[v][i - ready(v)].name; }
static int sound_is(int v, int i) { return i < ready(v) ? fm_sound_now(v) == i : my_is(v, i - ready(v)); }
int sound_now(int v) /* the one it is set to, or -1 */
{
    if (syn_snd[v] < sound_count(v) && sound_is(v, syn_snd[v])) /* (two may be the same) */
        return syn_snd[v];
    for (int i = sound_count(v) - 1; i >= 0; i--)
        if (sound_is(v, i))
            return i;
    return -1;
}

/* R2 + A / B on SYNTH: the voice's next / previous sound */
static void sound_step(int dir)
{
    int v = syn_v, n = sound_count(v), at = sound_now(v);
    if (!n) {
        say("HOLD A, PRESS START: KEEPS THIS SOUND BY NAME");
        return;
    }
    int from = at >= 0 ? at : clampi(syn_snd[v], 0, n - 1);
    syn_snd[v] = v == V_HAT && at < 0 ? from : wrap(from + dir, n);
    if (syn_snd[v] < ready(v))
        fm_sound_load(v, syn_snd[v]);
    else
        my_load(v, syn_snd[v] - ready(v));
    if (!live.playing)
        engine_audition(v);
    changed = 1;
    say("%s  %d/%d  %s%s", voice_names[v], syn_snd[v] + 1, n, sound_name(v, syn_snd[v]),
        song.mv[v][0].off && (song.mv[v][0].target || song.mv[v][1].target) ? "   ITS MOTION IS OFF" : "");
}

/* A held on SYNTH, START: the voice's sound kept by name; SELECT: the one it is set to deleted */
static void sound_keep(void)
{
    int v = syn_v, own = syn_snd[v] - ready(v);
    char title[24], plain[KIT_NAME];
    for (int i = 1; snprintf(plain, sizeof plain, "%s-%d", voice_names[v], i), my_find(v, plain) >= 0;)
        i++;
    snprintf(title, sizeof title, "KEEP THIS %s", voice_names[v]);
    np_open(&(NpOpen){.title = title, .name = own >= 0 && own < my_count(v) ? song.my[v][own].name : plain});
    name_what = NAME_SOUND, name_i = v;
}
static void sound_drop(void)
{
    int v = syn_v, i = sound_now(v) - ready(v);
    if (i < 0) {
        say("ONLY A SOUND YOU SAVED CAN BE DELETED");
        return;
    }
    say("DELETED %s   R2+L1 BRINGS IT BACK", song.my[v][i].name);
    my_clear(v, i);
    syn_snd[v] = ready(v) ? 0 : clampi(syn_snd[v], 0, NMY);
    changed = 1;
}

/* the setting under the SYNTH page's cursor: a param, or -1 for the ready-made sound */
static int syn_at(void) { return syn_view ? syn_p : syn_v == V_HAT ? macros[syn_m].hat : macros[syn_m].fm; }

int rec_tracks; /* a recording: 0 the mix, 1 each lane beside it */
int ui_rec_tracks(void) { return rec_tracks; }

/* the MOTION view: X / B on what is chosen */
static void motion_adjust(Mover *m, int row, int dir, int repeats)
{
    switch (row) {
    case MO_MOVES:
        if (!song.mv[syn_v][0].target && !song.mv[syn_v][1].target)
            song.mv[syn_v][0].off = 0; /* the voice's first one: heard at once too */
        m->target = (uint8_t)wrap(m->target + dir, move_targets(syn_v));
        if (m->target && !m->depth) /* heard at once */
            m->depth = 30, m->rate = m->rate ? m->rate : 2;
        if (syn_v != V_HAT && m->target == TG_PARAM + NPARAM + FX_MICRO && !song.fm_x[syn_v][FX_MICRO])
            say("MICRO IS OFF: TURN IT ON FOR THIS TO MOVE IT");
        if (syn_v == V_HAT && m->target == TG_PARAM + H_LOOP && song.param[V_HAT][H_LOOP] >= 100)
            say("LOOP IS OFF: TURN IT ON FOR THIS TO MOVE IT");
        break;
    case MO_SHAPE: m->shape = (uint8_t)wrap(m->shape + dir, NSHAPE); break;
    case MO_RATE: m->rate = (uint8_t)clampi(m->rate + dir, 0, NRATE - 1); break;
    case MO_DEPTH: m->depth = (int8_t)clampi(m->depth + dir * (repeats > 12 ? 5 : 1), -100, 100); break;
    }
}

int morph_kit(void) { return song.morph_to && song.kit_used[song.morph_to - 1]; }

/* a voice's switch: off, nothing of this page is heard on it, and all of it is kept; on with nothing set, it is given
 * something to start from */
static void motion_switch(int v, int on)
{
    if (on == move_on(v))
        return;
    live.cur_kit = -1; /* no longer the kit's */
    song.mv[v][0].off = !on;
    if (on && !move_on(v)) {
        motion_adjust(&song.mv[v][0], MO_MOVES, 1, 0);
        say("%s: %s MOVES NOW   CHOOSE ANOTHER ON MOVE", voice_names[v], move_target_name(v, song.mv[v][0].target));
    }
    else
        say(on ? "%s MOTION ON" : "%s MOTION OFF   ITS SETTINGS ARE KEPT", voice_names[v]);
}

static void motion_button(int b, int repeats)
{
    int row = (mo_r - MO_MOD0) % NMOROW, dir = b == BTN_X ? 1 : -1;
    Mover *m = mo_r >= MO_MOD0 && mo_r < MO_MORPH ? &song.mv[syn_v][(mo_r - MO_MOD0) / NMOROW] : NULL;
    switch (b) {
    case BTN_UP:
    case BTN_DOWN: mo_r = wrap(mo_r + (b == BTN_DOWN ? 1 : -1), MO_MORPH + 1); return;
    case BTN_LEFT:
    case BTN_RIGHT: syn_v = wrap(syn_v + (b == BTN_RIGHT ? 1 : -1), NV); syn_p = syn_p < nparam(syn_v) ? syn_p : nparam(syn_v) - 1; return;
    }
    if (mo_r == MO_SWITCH) {
        if (b == BTN_A)
            engine_audition(syn_v);
        else if ((b == BTN_X || b == BTN_B || b == BTN_Y) && !repeats) /* (R2 and L2 come here too) */
            motion_switch(syn_v, b == BTN_Y ? !move_on(syn_v) : b == BTN_X);
        return;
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
    if (ch_open) {
        chain_button(b);
        return;
    }
    if (so_open) {
        songs_button(b);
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
    if (page == PAGE_SYNTH && held[BTN_A] && !held[BTN_R2] && b == BTN_X) { /* a timbre kept from PLAY taken off */
        if (repeats)
            return;
        int on = song.wear[syn_v] || song.deep[syn_v];
        wear_off(syn_v), changed = 1;
        engine_audition(syn_v);
        say(on ? "%s: PLAY'S SOUND IS OFF   R2+L1:UNDO" : "%s HAS NOTHING FROM PLAY", voice_names[syn_v]);
        return;
    }
    if (page == PAGE_SYNTH && held[BTN_A] && !held[BTN_R2] && b == BTN_Y) { /* the whole drum at random */
        if (repeats)
            return;
        dice_voice(syn_v), changed = 1;
        engine_audition(syn_v);
        say("%s: EVERY SETTING AT RANDOM   R2+L1:UNDO", voice_names[syn_v]);
        return;
    }
    if (page == PAGE_SYNTH && held[BTN_A] && !held[BTN_R2] && (b == BTN_START || b == BTN_SELECT)) {
        b == BTN_START ? sound_keep() : sound_drop();
        return;
    }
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
                sound_step(1 + rand() % (sound_count(syn_v) - 1));
            else
                dice_param(syn_v, syn_at());
            break;
        case BTN_A: engine_audition(syn_v); break;
        }
    }
}

/* ---------------------------------------------------------------- AUDIO */

/* HI5's rows of brickio's pop-up, under its devices, kept to what fits its one page. With every voice in the main mix (MIX
 * ONLY): INPUT TO, MODULATES and DEPTH, the input into the FM voices. With any on an output of its own: a row for each FM
 * voice, SUB to PERC, its own modulator (an input or another voice), the target and the depth; A goes from one of the three
 * to the next, left / right change it. Then INPUT GAIN; ROUTING, brickio's routing page (mcroute.h; left / right step its
 * presets, A opens it); and RECORD, what R2 + START records: the setup's, not the song's */
enum { IR_ROUTE, IR_TARGET, IR_DEPTH, IR_GAIN, IR_REC, IR_FLOWER, IR_V0 };
enum { VP_SRC, VP_TARGET, VP_DEPTH, NVP };
static int v_part; /* which of the three left / right change, on every voice's row alike */
static int in_chans = 2; /* the interface's inputs, from the platform (ui_set_channels) */
void ui_set_channels(int in_ch, int out_ch) { in_chans = in_ch, (void)out_ch; }
static void in_value(char *v, int n, void *ud)
{
    int k = (int)(intptr_t)ud;
    if (k >= IR_V0) { /* the part left / right change in brackets */
        int i = k - IR_V0, src = song.in_src[i], p = v_part;
        if (src == MCR_SRC_OFF)
            snprintf(v, (size_t)n, "OFF");
        else
            snprintf(v, (size_t)n, "%s%s%s%s%s > %s%s%s %s%d%s", p == VP_SRC ? "[" : "", src >= MCR_SRC_VOICE1 ? "FM FROM " : "",
                     mcr_src_name(src), mcr_src_present(src, in_chans) ? "" : ": NOT HERE", p == VP_SRC ? "]" : "",
                     p == VP_TARGET ? "[" : "", in_target_name(song.in_vtarget[i]), p == VP_TARGET ? "]" : "",
                     p == VP_DEPTH ? "[" : "", song.in_vdepth[i], p == VP_DEPTH ? "]" : "");
        return;
    }
    switch (k) {
    case IR_ROUTE: snprintf(v, (size_t)n, "%s", in_route_name(song.in_route)); break;
    case IR_TARGET: snprintf(v, (size_t)n, "%s", in_target_name(song.in_target)); break;
    case IR_DEPTH: snprintf(v, (size_t)n, "%d", song.in_depth); break;
    case IR_FLOWER: /* and what it costs to draw, for tuning */
        if (flower == FLOWER_LOTUS || !sketch_ready())
            snprintf(v, (size_t)n, "LOTUS%s", flower == FLOWER_LOTUS ? "" : " (NO SKETCH.ART)");
        else
            snprintf(v, (size_t)n, "%s  %.1f MS, MOST %.1f", flower == FLOWER_PLAIN ? "SKETCH, NO BLUE" : "SKETCH", flower_ms, flower_worst);
        break;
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
    if (k >= IR_V0) {
        int v = k - IR_V0;
        if (song.in_src[v] == MCR_SRC_OFF) /* OFF has only its source to change */
            v_part = VP_SRC;
        switch (v_part) {
        case VP_SRC: song.in_src[v] = wrap(song.in_src[v] + dir, NINSRC); break;
        case VP_TARGET: song.in_vtarget[v] = wrap(song.in_vtarget[v] + dir, NINTARGET); break;
        default: song.in_vdepth[v] = clampi(song.in_vdepth[v] + dir * 5, 0, 100);
        }
    }
    switch (k) {
    case IR_ROUTE: song.in_route = wrap(song.in_route + dir, NINROUTE); break;
    case IR_TARGET: song.in_target = wrap(song.in_target + dir, NINTARGET); break;
    case IR_DEPTH: song.in_depth = clampi(song.in_depth + dir * 5, 0, 100); break;
    case IR_FLOWER: flower = wrap(flower + dir, NFLOWER), flower_ms = flower_worst = 0.f; break;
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
static void in_voice_press(void *ud) /* A: from OFF the first pair, else the next part of the row */
{
    int v = (int)(intptr_t)ud - IR_V0;
    ui_lock();
    if (song.in_src[v] == MCR_SRC_OFF)
        song.in_src[v] = MCR_SRC_PAIR1, v_part = VP_SRC, changed = 1;
    else
        v_part = wrap(v_part + 1, NVP);
    ui_unlock();
}
static void in_rec_press(void *ud) { in_adjust(1, ud); }
#define ROW(l, k, p) {l, in_value, in_adjust, p, (void *)(intptr_t)(k), 0}
#define ROUTING {"ROUTING", uar_row_value, uar_row_adjust, uar_row_press, &mcr_page, UAP_ROW_GAP}
static const UapRow in_rows[] = {
    ROW("INPUT TO", IR_ROUTE, in_route_press), ROW("MODULATES", IR_TARGET, NULL), ROW("DEPTH", IR_DEPTH, NULL),
    ROW("INPUT GAIN", IR_GAIN, NULL), ROUTING, ROW("FLOWER", IR_FLOWER, in_rec_press), ROW("RECORD", IR_REC, in_rec_press),
};
static const UapRow in_rows_mc[] = {
    ROW("SUB", IR_V0 + V_SUB, in_voice_press), ROW("KICK", IR_V0 + V_KICK, in_voice_press),
    ROW("SNARE", IR_V0 + V_SNARE, in_voice_press), ROW("PERC", IR_V0 + V_PERC, in_voice_press),
    ROW("INPUT GAIN", IR_GAIN, NULL), ROUTING, ROW("RECORD", IR_REC, in_rec_press),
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
        if (sp_open && !song.st.seq[sp_v] && SP_ON_ROW)
            sp_row = 0;
    }
    return 1;
}

/* the REMIX, for the Brick Pro's L3, L2 + START and a pad over MIDI: down, or let go. Under the lock */
void remix_press(int down)
{
    int r = engine_remix(down);
    if (down)
        say(r > 0 ? "REMIX: %s   HELD, IT GOES ON" : r < 0 ? "THE REMIX PLAYS WHILE THE BEAT DOES" : "NO REMIX", remix_names[live.remix_style]);
}
void ui_remix(int down)
{
    if (down && (upd_open || np_is_open()))
        return;
    ui_lock();
    remix_press(down);
    ui_unlock();
}

int fill_l2, fill_cc; /* what holds FILL: L2 with R2, a pedal over MIDI */
int remix_cc;         /* a pad over MIDI holds the remix */
void ui_midi_gone(void)
{
    if (remix_cc)
        remix_cc = 0, remix_press(0);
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
    if (so_open)
        return 0;
    if (ch_open)
        return !held[BTN_R2] && (b == BTN_X || b == BTN_Y);
    if (sp_open)
        return !held[BTN_R2] && SP_ON_ROW && (b == BTN_X || b == BTN_Y);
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
    static int remix_start; /* START holds the remix */
    if (b == BTN_START && !down && remix_start)
        remix_start = 0, remix_press(0);
    int remix = down && b == BTN_START && held[BTN_L2] && !held[BTN_R2] && live.playing && !upd_open && !np_is_open();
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
    else if (remix) { /* L2 + START; the sweep opens again, so it is heard */
        remix_start = 1, live.filter_held = 0;
        remix_press(1);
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
    songs_tick();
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
