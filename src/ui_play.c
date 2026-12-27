/* The PLAY page: the drums under the hands, their rolls and timbres, call and answer, its drawing
 * (ui_int.h: how the UI's files share it) */
#include "ui_int.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "gfx.h"
#include "form.h"
#include "sketch.h"

/* the thumbs' order: the low drums under the left one, the high ones under the right; and three buttons that
 * change the drums being held, or with none held the whole beat (with a mutator each) */
static const int drum_btn[NV] = {BTN_LEFT, BTN_B, BTN_Y, BTN_X, BTN_A};
static const struct { int btn, tex, mut; const char *name; } bender[] = {
    {BTN_UP, TX_BEND, PF_MIRROR, "BEND"}, {BTN_RIGHT, TX_DUST, PF_LIMP, "DUST"}, {BTN_DOWN, TX_HOLLOW, PF_TRADE, "HOLLOW"}};
#define NBEND 3
/* their places on the page, as on the device: the drums, the other three */
static const short bx[NV] = {82, 518, 478, 518, 558}, by[NV] = {396, 431, 396, 361, 396};
static const short px[NBEND] = {122, 162, 122}, py[NBEND] = {361, 396, 431};
/* what the buttons do to the whole beat beside their sounds, each from its level (perf_need); before that they only add up */
static const struct { int tex, twice, pf; } turns[] = {
    {1 << TX_DUST | 1 << TX_HOLLOW, 0, PF_THIN}, {1 << TX_BEND | 1 << TX_DUST, 0, PF_FALL}, {1 << TX_DUST, 1, PF_PAIRS},
    {1 << TX_BEND | 1 << TX_HOLLOW, 0, PF_GAPS}, {1 << TX_BEND, 1, PF_HALF},
    {1 << TX_BEND | 1 << TX_DUST | 1 << TX_HOLLOW, 0, PF_GATHER}, {1 << TX_HOLLOW, 1, PF_TOLL}};
#define NTURN ((int)(sizeof turns / sizeof *turns))
/* The three buttons in sets, SELECT goes through them: one held does one thing, with no other button to it. The first set is
 * bender's. An effect is on the drums held, or with none on all of them; a turn is always the whole beat's */
enum { PAD_TEX, PAD_TAIL, PAD_TURN };
#define NSET 6
static const struct { const char *name; signed char kind, id; } pads[NSET][NBEND] = {
    {{"BEND", PAD_TEX, TX_BEND}, {"DUST", PAD_TEX, TX_DUST}, {"HOLLOW", PAD_TEX, TX_HOLLOW}},
    {{"ECHO", PAD_TAIL, TAIL_ECHO}, {"CLOUD", PAD_TAIL, TAIL_CLOUD}, {"BACK", PAD_TAIL, TAIL_BACK}},
    {{"APART", PAD_TURN, PF_APART}, {"RUSH", PAD_TURN, PF_RUSH}, {"ANSWER", PAD_TURN, PF_ANSWER}},
    {{"BARE", PAD_TURN, PF_THIN}, {"FALL", PAD_TURN, PF_FALL}, {"PAIRS", PAD_TURN, PF_PAIRS}},
    {{"GAPS", PAD_TURN, PF_GAPS}, {"HALF", PAD_TURN, PF_HALF}, {"CLOSE", PAD_TURN, PF_GATHER}},
    {{"TOLL", PAD_TURN, PF_TOLL}, {"ALONE", PAD_TURN, PF_ALONE}, {"SPILL", PAD_TURN, PF_SPILL}}};
static int pad_set, stick_pad = -1; /* the set; the one the right stick points at */
static uint32_t set_at;             /* when SELECT went down: held, it is the plain drums instead */
static int set_was;
static int pad_need(int set, int i)
{
    int id = pads[set][i].id;
    return pads[set][i].kind == PAD_TAIL ? tail_need(id) : pads[set][i].kind == PAD_TURN ? perf_need(id) : 1;
}
static int set_open(int set) { return live.play_level >= pad_need(set, 0) || live.play_level >= pad_need(set, 1) || live.play_level >= pad_need(set, 2); }
/* ... and to one drum's roll, held with it: BEND a ball let fall, DUST in threes, HOLLOW between the beats */
enum { ROLL_PLAIN, ROLL_FALL, ROLL_THREES, ROLL_BETWEEN };
static const struct { int tex, roll, need; } rolls[] = {
    {1 << TX_BEND, ROLL_FALL, 8}, {1 << TX_DUST, ROLL_THREES, 10}, {1 << TX_HOLLOW, ROLL_BETWEEN, 12}};
static int twice;                 /* the button pressed twice and held, by its texture's bit */
static uint32_t bend_at[NBEND];   /* when each was pressed last */
static double play_now; /* the song's place in steps, smooth between them */
static int hold_ms[NV], hold_tick[NV]; /* how long a drum has been held; the last 32nd its roll was on */
int play_note[NV]; /* the MIDI note holding it, + 1 */
static int play_was_on, stick_tex, stick_drum = -1;

int play_on(void) { return page == PAGE_PLAY && !upd_open && !aud_up(); }

int play_held(void) /* a bit for each drum held */
{
    int on = 0;
    if (!play_on())
        return 0;
    for (int v = 0; v < NV; v++)
        on |= ((held[drum_btn[v]] && !held[BTN_R2]) || play_note[v] || stick_drum == v) << v;
    return on;
}

static int pad_held(void) /* the one of the set that is on, the last one pressed: 0 to 2, or -1; BEND's set is textures() */
{
    int is = play_on() && pad_set ? stick_pad : -1;
    for (int i = 0; i < NBEND && play_on() && pad_set && !held[BTN_R2]; i++)
        if (held[bender[i].btn] && live.play_level >= pad_need(pad_set, i) && (is < 0 || !held[bender[is].btn] || bend_at[i] >= bend_at[is]))
            is = i;
    return is >= 0 && live.play_level >= pad_need(pad_set, is) ? is : -1;
}

int textures(void)
{
    int on = play_on() && !pad_set ? stick_tex : 0;
    for (int i = 0; i < NBEND && !pad_set && play_on() && !held[BTN_R2]; i++)
        on |= held[bender[i].btn] << bender[i].tex;
    return on;
}

static int turn_of(int tex, int drums) /* the turn the buttons held make of the beat, a PF_* or -1 */
{
    if (drums & (drums - 1)) /* two drums and HOLLOW: they are alone */
        return tex == 1 << TX_HOLLOW && live.play_level >= perf_need(PF_ALONE) ? PF_ALONE : -1;
    for (int i = 0; i < NTURN && !drums; i++)
        if (tex == turns[i].tex && (!turns[i].twice || twice == tex) && live.play_level >= perf_need(turns[i].pf))
            return turns[i].pf;
    return -1;
}
static int roll_of(int tex, int drums)
{
    for (int i = 0; i < 3 && drums && !(drums & (drums - 1)); i++)
        if (tex == rolls[i].tex && live.play_level >= rolls[i].need)
            return rolls[i].roll;
    return ROLL_PLAIN;
}

void perf_set(void)
{
    int tex = textures(), on = tex << NPERF, drums = play_held(), turn = turn_of(tex, drums);
    if (turn >= 0)
        on |= 1 << turn;
    for (int i = 0; i < NBEND && !drums && turn < 0; i++)
        on |= (tex >> bender[i].tex & 1) << bender[i].mut;
    int pad = pad_held();
    live.pad = pad_set;
    live.tail = pad >= 0 && pads[pad_set][pad].kind == PAD_TAIL ? pads[pad_set][pad].id : 0;
    if (pad >= 0 && pads[pad_set][pad].kind == PAD_TURN)
        on |= 1 << pads[pad_set][pad].id;
    live.tex_drums = drums;
    live.perf = on;
}

static void play_opened(int shape) /* what is found is seen, not named */
{
    live.play_level = form.level;
    changed = 1;
    form_show(shape);
    char s[80] = ""; /* a level opens a pad or two now and then, or another roll */
    for (int k = 1; k < NSET; k++)
        for (int i = 0; i < NBEND; i++)
            if (pad_need(k, i) == form.level)
                snprintf(s + strlen(s), sizeof s - strlen(s), "%s%s", s[0] ? ", " : "NEW ON SELECT: ", pads[k][i].name);
    for (int i = 0; i < 3; i++)
        for (int k = 0; k < NBEND; k++)
            if (rolls[i].need == form.level && rolls[i].tex == 1 << bender[k].tex)
                snprintf(s + strlen(s), sizeof s - strlen(s), "%sHOLD A DRUM + %s", s[0] ? "   " : "NEW: ", bender[k].name);
    if (s[0])
        say("%s", s);
}

/* the drums the hands hold here: not MIDI's, as a note whose end is lost would keep L1 / R1 from the pages */
int play_hands(void)
{
    int m = 0;
    for (int v = 0; v < NV; v++)
        m |= (held[drum_btn[v]] || stick_drum == v) << v;
    return m;
}

/* L1 / R1 with a drum held: its timbre, back or on. With two held, L1 is the left one's and R1 the right one's, both on */
void play_choose(int b)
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
    changed = 1; /* (its petals and its button turn into the shape) */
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
void play_strike_by(int v, float vel, int struck) /* struck: a MIDI note's, already sounding */
{
    perf_set();
    hold_ms[v] = 0;
    if (!struck)
        engine_trigger(v, vel);
    call_tap(v);
    if (form_play(v, play_now, 1.f))
        play_opened(form.got);
}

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
    stick_pad = d < 0.5f ? -1 : fabsf(rx) > fabsf(ry) ? (rx > 0.f ? 1 : 2) : ry < 0.f ? 0 : -1;
    perf_set();
    ui_unlock();
}

void play_button(int b, int repeats)
{
    if (!repeats && b == BTN_A && held[BTN_R2])
        call_toggle();
    if (repeats || held[BTN_R2])
        return;
    for (int v = 0; v < NV; v++)
        if (b == drum_btn[v])
            play_strike(v, 1.f);
    for (int i = 0; i < NBEND; i++)
        if (b == bender[i].btn) { /* twice within 400 ms */
            twice = bend_at[i] && now_ms + 1 - bend_at[i] < 400 ? 1 << bender[i].tex : 0;
            bend_at[i] = now_ms + 1;
            if (live.play_level < pad_need(pad_set, i))
                say("%s OPENS AT LEVEL %d", pads[pad_set][i].name, pad_need(pad_set, i));
        }
    if (b == BTN_SELECT) { /* the next set that has anything open */
        set_was = pad_set, set_at = now_ms + 1;
        do
            pad_set = (pad_set + 1) % NSET;
        while (!set_open(pad_set));
        twice = 0;
    }
}

/* held: after a moment it rolls, sixteenths and from the second beat 32nds, and the longer the further it goes from a
 * valve's warmth to a memory's steps */
static float hold_open(int v) { return fmaxf(0.f, fminf(1.f, (hold_ms[v] - 220) / 2400.f)); }
static int roll_hits(int roll, int next, int early) /* whether it strikes on this 32nd */
{
    static const uint32_t fall = 1u | 1u << 8 | 1u << 14 | 1u << 18 | 1u << 22 | 1u << 25 | 1u << 27 | 7u << 29; /* closer and closer, over a bar */
    switch (roll) {
    case ROLL_FALL: return fall >> (next & 31) & 1;
    case ROLL_THREES: return next % 3 == 0;
    case ROLL_BETWEEN: return next % 4 == 2;
    default: return !early || next % 2 == 0;
    }
}
/* the rolls the hands hold, as they fall in this bar: a bit for each 32nd (F1: pattern_keep) */
void play_roll_bits(uint32_t bits[NV])
{
    int drums = play_held(), bar = live.step & ~15, roll = roll_of(textures(), drums);
    for (int v = 0; v < NV; v++) {
        bits[v] = 0;
        for (int q = 0; q < 32 && drums >> v & 1 && hold_open(v) > 0.f; q++)
            bits[v] |= (uint32_t)roll_hits(roll, bar * 2 + q, hold_ms[v] < 1200) << q;
    }
}
static void play_rolls(int ms)
{
    int drums = play_held(), at = (int)floor(play_now * 2.0), roll = roll_of(textures(), drums);
    for (int v = 0; v < NV; v++) {
        if (!(drums >> v & 1))
            hold_ms[v] = 0, live.pin_vel[v] = 0.f; /* (nor the roll's next hit, which would wait for START) */
        else
            hold_ms[v] += ms;
        float open = hold_open(v);
        live.journey[v] = open <= 0.f ? 0 : 1 + (int)(open * 3.99f) > 4 ? 4 : 1 + (int)(open * 3.99f);
        if (at == hold_tick[v])
            continue;
        hold_tick[v] = at;
        int next = at + 1; /* the 32nd about to come */
        if (open <= 0.f || !roll_hits(roll, next, hold_ms[v] < 1200))
            continue;
        float vel = roll == ROLL_FALL ? 1.f - 0.45f * (next & 31) / 32.f : 0.6f + 0.3f * open - (next % 2 && roll != ROLL_THREES ? 0.2f : 0.f);
        if (live.playing)
            live.pin_vel[v] = vel;
        else
            engine_trigger(v, vel);
        if (form_play(v, next * 0.5, 0.25f))
            play_opened(form.got);
    }
}

void play_tick(int ms)
{
    if (!form.level)
        form_new(live.play_level), live.play_level = form.level;
    if (!play_on()) { /* away from it the beat is as it was */
        if (play_was_on) {
            memset(live.journey, 0, sizeof live.journey);
            memset(live.worn, 0, sizeof live.worn);
            memset(live.link, 0, sizeof live.link);
            for (int v = 0; v < NV; v++)
                live.pin_vel[v] = 0.f;
            live.bond = live.bond_turn = 0;
            call_end();
            memset(play_note, 0, sizeof play_note);
            stick_drum = -1, stick_tex = 0, stick_pad = -1, set_at = 0;
            perf_set();
        }
        play_was_on = 0;
        return;
    }
    if (!play_was_on)
        memset(play_note, 0, sizeof play_note); /* a note whose end never came */
    play_was_on = 1;
    if (!held[BTN_SELECT])
        set_at = 0;
    else if (set_at && now_ms + 1 - set_at > 600) { /* SELECT held */
        set_at = 0, pad_set = set_was;
        if (form_found())
            form.plain ^= 1, say(form.plain ? "THE PLAIN DRUMS" : "YOUR TIMBRES");
    }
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
        form.pair[bond - 1] = 1, form.level++;
        play_opened(NTIMB + bond);
    }
    static int kept; /* two bars locked, and the pair turns over */
    kept = bond && bond == live.bond ? kept + ms : 0;
    int over = kept * song.bpm / 15000 >= 32;
    if (over && !live.bond_turn)
        form_show(NTIMB + bond);
    live.bond = bond, live.bond_turn = over;
    call_tick();
    if (!(textures() & twice)) /* let go */
        twice = 0;
}

int flower; /* PLAY's picture, the device's: FLOWER_* */
float flower_ms, flower_worst; /* what it takes to draw: about, and the most since it was last set */
void ui_play_save(char *line, int size)
{
    int n = snprintf(line, size, "%d", ui_play_level(0));
    for (int i = 0; i < NTIMB + NV; i++)
        n += snprintf(line + n, size - n, " %d", i < NTIMB ? form.rank[i] : form.on[i - NTIMB]);
    for (int i = 0; i < NV + NBOND; i++)
        n += snprintf(line + n, size - n, " %d", i < NV ? form.set[i] : form.pair[i - NV]);
    snprintf(line + n, size - n, " %d %d", rec_tracks, flower);
}

void ui_play_load(const char *line)
{
    char *end;
    int level = (int)strtol(line, &end, 10);
    if (end == line)
        return;
    form_new(clampi(level, 1, 99)), live.play_level = form.level, pad_set = 0;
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
    flower = clampi((int)strtol(end, &end, 10), 0, NFLOWER - 1);
}

int ui_play_level(int set)
{
    if (set > 0)
        live.play_level = clampi(set, 1, 99), form_new(live.play_level);
    return live.play_level < 1 ? 1 : live.play_level;
}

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

/* PLAY's picture out of a sketchbook (sketch.c), in the lotus's place: 0 when the lotus is chosen or sketch.art isn't there. All
 * that draw_play knows of it is this */
static int draw_sketch(int drums)
{
    struct timespec t0, t1;
    if (flower == FLOWER_LOTUS || !sketch_ready())
        return 0;
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t0);
    gfx_fill(0, 52, SCREEN_W, 404, C_BG);
    sketch_draw(page_fb, play_now, flash, vcol, drums, flower == FLOWER_SKETCH);
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t1);
    float ms = (float)(t1.tv_sec - t0.tv_sec) * 1e3f + (float)(t1.tv_nsec - t0.tv_nsec) * 1e-6f;
    flower_ms += (ms - flower_ms) * 0.05f, flower_worst = fmaxf(ms, flower_worst);
    for (int v = 0; v < NV; v++) { /* a held drum's line goes to these petals */
        float x, y;
        sketch_tip(v, &x, &y), form_foot_at(v, x, y);
    }
    if (form.show && (form.show_t += 1.f / 60.f) >= 1.f) /* (form_draw counts it otherwise) */
        form.show = 0;
    return 1;
}

/* the world, and as few words as will do */
void draw_play(void)
{
    int tex = textures(), drums = play_held(), on[NV], fused = (tex & (tex - 1)) != 0;
    float open[NV];
    for (int v = 0; v < NV; v++)
        on[v] = !drums || drums >> v & 1 ? tex : 0, open[v] = hold_open(v);
    form.turn = 0;
    for (int i = PF_THIN; i < NPERF; i++)
        form.turn = live.perf >> i & 1 ? i : form.turn;
    form.roll = roll_of(tex, drums);
    form.tail = live.tail;
    int pad = pad_held();
    if (!draw_sketch(drums))
        form_draw(play_now, flash, (const float (*)[NROW])rflash, vcol, on, drums, open);
    for (int v = 0; v < NV; v++) {
        int id = (live.worn[v] & 255) - 1, left = v == V_SUB || v == V_SNARE, fh = gfx_font_h(FONT_SMALL) / 2;
        draw_key(bx[v], by[v], drum_btn[v], vcol[v], drums >> v & 1, v);
        gfx_text(left ? bx[v] - 25 - gfx_text_w(voice_names[v], FONT_SMALL) : bx[v] + 27, by[v] - fh, voice_names[v],
                 id >= 0 ? gfx_mix(vcol[v], C_TEXT, 0.4f) : C_DIM, FONT_SMALL);
    }
    for (int i = 0; i < NBEND; i++) {
        int down = pad_set ? pad == i : tex >> bender[i].tex & 1, open_ = form.level >= pad_need(pad_set, i);
        draw_key(px[i], py[i], bender[i].btn, down ? C_ACCENT : open_ ? gfx_mix(C_DIM, C_ACCENT, 0.45f) : C_LINE, down, -1);
        char name[16];
        if (open_)
            snprintf(name, sizeof name, "%s", pads[pad_set][i].name);
        else
            snprintf(name, sizeof name, "LEVEL %d", pad_need(pad_set, i));
        gfx_text(px[i] + 26, py[i] - gfx_font_h(FONT_SMALL) / 2, name, down ? C_TEXT : open_ ? gfx_mix(C_DIM, C_ACCENT, 0.45f) : C_LINE, FONT_SMALL);
    }
    static const short ex[NV] = {82, 503, 476, 503, 573}, ey[NV] = {381, 431, 380, 361, 388}; /* a held drum's line leaves its button here */
    static const short kx[NV] = {40, 395, 470, 540, 622}, ky[NV] = {330, 424, 345, 330, 372}; /* and bends round here */
    for (int v = 0; v < NV; v++) {
        float x0, y0;
        if (!(drums >> v & 1))
            continue;
        form_foot(v, &x0, &y0);
        float lx = x0, ly = y0;
        for (int i = 1; i <= 40; i++) {
            float z = i / 40.f, w = sinf(3.14159f * z) * 4.f * sinf(z * 31.f - (float)play_now * 2.f), p = (1 - z) * (1 - z), q = 2 * z * (1 - z);
            float x = x0 * p + kx[v] * q + ex[v] * z * z + w, y = y0 * p + ky[v] * q + ey[v] * z * z + w;
            gfx_stroke(lx, ly, x, y, 1.8f, gfx_mix(vcol[v], C_TEXT, 0.4f));
            lx = x, ly = y;
        }
    }
    text_c(320, 431 - gfx_font_h(FONT_SMALL) / 2, "SELECT", C_DIM, FONT_SMALL);
    for (int i = 0; i < NSET; i++)
        gfx_disc(295 + i * 10, 446, i == pad_set ? 3.5f : 2.f, i == pad_set ? C_ACCENT : set_open(i) ? C_DIM : C_LINE);
    char s[48];
    snprintf(s, sizeof s, "LEVEL %d", form.level);
    gfx_text(10, 56, s, C_DIM, FONT_SMALL);
    /* what is found, by its symbol: the timbres, in the colour of a drum that has one on; under them the secret pairs */
    for (int i = 0; i < NTIMB; i++) {
        int x = 624 - (NTIMB - 1 - i) * 17;
        uint32_t c = C_DIM;
        for (int v = 0; v < NV; v++)
            if (form_worn(v) && (form_worn(v) & 255) == i + 1)
                c = vcol[v];
        if (form.rank[i])
            form_sign(i + 1, x, 65, 6.f, form.rank[i], form.show == i + 1 ? C_TEXT : c);
        else
            gfx_disc(x, 65, 1.2f, C_LINE);
        if (i < NBOND && form.pair[i])
            form_sign(NTIMB + 1 + i, x, 82, 5.f, 1, live.bond == i + 1 || form.show == NTIMB + 1 + i ? C_TEXT : C_DIM);
    }
    double turn = heard() - live.call_at;
    if (live.call_on)
        text_c(320, 56, turn < 0.0 ? "A CALL IS COMING" : turn < 15.5 ? "LISTEN" : "YOUR TURN", turn < 15.5 ? C_DIM : C_TEXT, FONT_SMALL);
    else if (live.bond)
        form_sign(NTIMB + live.bond, 320, 64, 9.f, 1, C_TEXT);
    else if (form.turn && !fused) /* its shape once more in itself */
        form_fuse(tex, 320, 64, 11.f, 0xa886ff), form_fuse(tex, 320, 64, 5.f, 0xa886ff);
    else if (fused && tex_need(tex) <= live.play_level)
        form_fuse(tex, 320, 64, 11.f, 0xa886ff);
}

int ui_flower_cost(float *ms, float *most)
{
    *ms = flower_ms, *most = flower_worst;
    return page == PAGE_PLAY && flower_ms > 0.f;
}
