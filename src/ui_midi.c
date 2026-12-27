/* MIDI: the control changes, the notes and the programs, and their chart (ui_int.h: how the UI's files share it) */
#include "ui_int.h"

#include <string.h>

#include "hi5midi.h"

/* The important voice, mixer, pattern and play settings have a MIDI CC, all
 * on one channel (any channel is heard). The voice settings act on the voice
 * CC 2 chooses (SUB, KICK, SNARE, PERC, HAT). The numbers are ones MIDI
 * leaves free, in blocks: 14-24 the voice's params (in the order of its page;
 * the last two the hat's RESO and SHINE or an FM voice's ALGO and RATIO2; 31, 118, 119,
 * 3 and 9 its other FM extras), 25-30 its mixer strip, 85-90 the tempo and
 * bus, 102-113 its HIT, STUT and GLITCH cells, 114-115 the pattern slot and
 * the kit. A CC's 0-127 spans the setting's range; an on / off is on from 64. */
enum { CCK_VOICE, CCK_PARAM, CCK_LEVEL, CCK_PAN, CCK_DRIVE, CCK_SEND, CCK_MUTE, CCK_SOLO, CCK_BPM, CCK_MASTER,
       CCK_MDRIVE, CCK_VTYPE, CCK_VTIME, CCK_VTONE, CCK_CELL, CCK_SLOT, CCK_KIT, CCK_IN_ROUTE, CCK_IN_DEPTH, CCK_MORPH, CCK_FILL, CCK_REMIX };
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
    {116, CCK_IN_ROUTE, 0, 0}, {117, CCK_IN_DEPTH, 0, 0}, {69, CCK_FILL, 0, 0}, {68, CCK_REMIX, 0, 0},
};
#define NCC_MAP ((int)(sizeof cc_map / sizeof cc_map[0]))
static int cc_v; /* the voice the voice CCs act on */
static int cc_last_slot = -1, cc_last_kit = -1;

static int cc_scale(int v, int lo, int hi) { return lo + ((hi - lo) * v + 63) / 127; }

/* a program change is A on a slot or a kit of the SONG page: 1-8 the pattern slots A-H, 9-32 the kits, 33-48 the slots
 * I-X (which came later). The rest are for something else on the cable. */
static int midi_program(int n)
{
    if (n >= NSLOT + NKIT)
        return 0;
    if (n >= 8) /* (the slots after H come after the kits; here, before) */
        n = n >= 8 + NKIT ? n - NKIT : n + NSLOT - 8;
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

/* no note is held any more: told so, or the controller that held them is gone */
void ui_midi_let_go(void)
{
    ui_lock();
    memset(play_note, 0, sizeof play_note);
    perf_set();
    ui_unlock();
}

int ui_midi_cc(int ch, int cc, int v)
{
    (void)ch;
    if (cc == CC_PROGRAM)
        return midi_program(v);
    if (cc == 120 || cc >= 123) { /* all sound off, all notes off and the modes, which are that too */
        ui_midi_let_go();
        return 1;
    }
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
    if (m->kind == CCK_REMIX) {
        if (on != remix_cc)
            remix_press(on);
        remix_cc = on;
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
            grains_off(cc_v, m->a);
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
        int i = v * 8 / 128; /* (the first eight, as before there were more) */
        if (i != cc_last_slot && song.slot_used[i]) {
            slot_load(i);
            say("LOADED %c", 'A' + i);
        }
        cc_last_slot = i;
        break;
    }
    case CCK_KIT: {
        int i = v * 8 / 128; /* the first eight, as before there were more: program changes reach them all */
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
                                        "Pattern SLOT", "KIT", "Audio INPUT TO", "Audio input DEPTH",
                                        "MORPH: how far into MOTION's kit", "FILL, while it is on", "REMIX, as the button: on is the press, off lets go"};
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
        case CCK_REMIX:
        case CCK_SOLO: fprintf(f, "| %d | %s | 0-63 off, 64-127 on |\n", m->cc, names[m->kind]); break;
        case CCK_PAN: fprintf(f, "| %d | %s | -100 to 100 |\n", m->cc, names[m->kind]); break;
        case CCK_BPM: fprintf(f, "| %d | %s | 40 to 250 |\n", m->cc, names[m->kind]); break;
        case CCK_VTYPE: fprintf(f, "| %d | %s | 0-63 DIGITAL, 64-127 SPRING |\n", m->cc, names[m->kind]); break;
        case CCK_CELL:
            fprintf(f, "| %d | Voice %s cell %s | %s |\n", m->cc, rows[m->a], fields[m->b],
                    m->b == 0 ? "0-63 off, 64-127 on" : m->b == 1 ? "1 to 16" : m->b == 2 ? "0 to its steps"
                                                                                       : "0 to its steps - 1");
            break;
        case CCK_SLOT: fprintf(f, "| %d | %s | 0-15 A, 16-31 B ... 112-127 H (saved slots; I-X by program change) |\n", m->cc, names[m->kind]); break;
        case CCK_KIT: fprintf(f, "| %d | %s | 0-15 1, 16-31 2 ... 112-127 8 (saved kits) |\n", m->cc, names[m->kind]); break;
        case CCK_IN_ROUTE:
            fprintf(f, "| %d | %s | 0-21 OFF, 22-42 ALL FM, 43-63 SUB, 64-85 KICK, 86-106 SNARE, 107-127 PERC |\n", m->cc,
                    names[m->kind]);
            break;
        default: fprintf(f, "| %d | %s | 0 to 100 |\n", m->cc, names[m->kind]); break;
        }
    }
}
