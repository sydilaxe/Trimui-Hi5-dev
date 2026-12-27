/* The songs kept by name: songs/NAME.sav in the app folder, each a whole song as hi5.sav is, and their pop-up (A on SONGS,
 * on the SONG page). hi5.sav stays the one being worked on, and knows its own name (Song.name, "" for none).
 *
 * Whatever touches the card runs on a thread of its own, one thing at a time, so neither the sound nor the screen waits for
 * it. ui_tick takes in what it did, under the lock. */
#include <dirent.h>
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "gfx.h"
#include "namepop.h"
#include "ui.h"
#include "ui_int.h"
#include "undo.h"
#include "visual.h"

#define NLIST 200
#define ROWS 9

enum { J_LIST, J_SAVE, J_LOAD, J_RENAME, J_DELETE };
static struct {
    pthread_t th;
    int on, done; /* done: atomic, the thread's last word */
    int op, keep, fresh;     /* keep: the song there is written first, as own; fresh: only if none has that name */
    char own[SONG_NAME], name[SONG_NAME], to[SONG_NAME]; /* name: the song loaded ("" a new one), renamed (to) or deleted */
    Song song;
    int err, found;          /* errno, and whether it was the first half, keep, that failed */
    unsigned char raw[sizeof(Song) + 1];
    size_t got;
    char list[NLIST][SONG_NAME];
    int n;
} job;

int so_open;
static char list[NLIST][SONG_NAME];
static int nlist, at, sure; /* at: 0 NEW SONG, then the songs; sure: the one R2 + Y was pressed on once */
static char dir[400] = "songs";
void ui_set_songs(const char *d) { snprintf(dir, sizeof dir, "%s", d); }

/* a name with nothing left behind its end: songs are compared byte by byte */
static void set_name(char *to, const char *from)
{
    size_t n = strnlen(from, SONG_NAME - 1);
    memmove(to, from, n), memset(to + n, 0, SONG_NAME - n);
}
static void path_of(char *out, size_t n, const char *name) { snprintf(out, n, "%s/%s.sav", dir, name); }
static int by_name(const void *a, const void *b) { return strcasecmp(a, b); }

static void scan(void)
{
    job.n = 0;
    DIR *d = opendir(dir);
    if (!d)
        return;
    for (struct dirent *e; job.n < NLIST && (e = readdir(d));) {
        size_t l = strlen(e->d_name);
        if (l < 5 || l - 4 >= SONG_NAME || e->d_name[0] == '.' || strcasecmp(e->d_name + l - 4, ".sav"))
            continue;
        memcpy(job.list[job.n], e->d_name, l - 4);
        job.list[job.n++][l - 4] = 0;
    }
    closedir(d);
    qsort(job.list, (size_t)job.n, sizeof job.list[0], by_name);
}
static int there(const char *name) /* (whatever its case, as on the card) */
{
    for (int i = 0; i < job.n; i++)
        if (!strcasecmp(job.list[i], name))
            return 1;
    char p[500];
    path_of(p, sizeof p, name);
    return access(p, F_OK) == 0; /* (one past the list's end) */
}

static void *run(void *ud)
{
    (void)ud;
    char p[500], q[500];
    if (job.op != J_LIST && mkdir(dir, 0755) != 0 && errno != EEXIST)
        job.err = errno;
    scan();
    if (!job.err && job.keep) {
        for (int i = 1; !job.own[0] || (i > 1 && there(job.own)); i++) /* no name yet: the first SONG-n free */
            memset(job.own, 0, SONG_NAME), snprintf(job.own, sizeof job.own, "SONG-%d", i);
        memcpy(job.song.name, job.own, SONG_NAME);
        path_of(p, sizeof p, job.own);
        if (job.fresh && there(job.own))
            job.err = EEXIST;
        else if (!song_write(&job.song, p))
            job.err = errno ? errno : EIO;
        job.found = job.err != 0;
    }
    path_of(p, sizeof p, job.name);
    if (!job.err && job.op == J_LOAD && job.name[0]) {
        FILE *f = fopen(p, "rb");
        if (f) {
            job.got = fread(job.raw, 1, sizeof job.raw, f);
            job.err = ferror(f) ? EIO : 0;
            fclose(f);
        }
        else
            job.err = errno;
    }
    if (!job.err && job.op == J_RENAME) {
        path_of(q, sizeof q, job.to);
        job.err = there(job.to) && strcasecmp(job.to, job.name) ? EEXIST : rename(p, q) ? errno : 0;
    }
    if (!job.err && job.op == J_DELETE && unlink(p) != 0)
        job.err = errno;
    scan();
    __atomic_store_n(&job.done, 1, __ATOMIC_RELEASE);
    return NULL;
}

static void start(int op)
{
    job.op = op, job.err = job.found = 0, job.got = 0, job.done = 0;
    if (pthread_create(&job.th, NULL, run, NULL) == 0)
        job.on = 1;
    else
        say("COULD NOT START: TRY AGAIN");
}
/* the song there is, to be written as name; "" and it gets one */
static void keep_as(const char *name, int fresh)
{
    job.song = song, job.keep = 1, job.fresh = fresh;
    set_name(job.own, name);
}

/* what belongs to the device and not to a song: the sync, MIDI's ways and the output */
static void keep_device(Song *s, const Song *was)
{
    s->sync_mode = was->sync_mode, s->midi_mode = was->midi_mode, s->midi_clock_only = was->midi_clock_only;
    s->out_mode = was->out_mode, s->clk_side = was->clk_side, s->clk_ppqn = was->clk_ppqn, s->clk_width = was->clk_width;
}
/* a song nobody has touched, as one starts */
static void blank(Song *out)
{
    static Song was;
    int slot = live.cur_slot, kit = live.cur_kit; /* (making it moves them) */
    was = song;
    song_first();
    live.cur_slot = slot, live.cur_kit = kit;
    keep_device(&song, &was);
    *out = song;
    song = was;
    song_fit(out);
}

/* the same with its chains gone on to where they are now: only what a hand has changed is a change */
static void blank_now(Song *out)
{
    static Song was;
    blank(out);
    was = song, song = *out;
    if (live.cur_slot >= 0)
        slot_load(live.cur_slot);
    if (live.cur_kit >= 0)
        kit_load(live.cur_kit);
    *out = song, song = was;
    song_fit(out);
}

static void take(void)
{
    static Song was, s;
    was = song;
    if (!job.name[0])
        blank(&s), song_take(&s, sizeof s);
    else if (!song_take(job.raw, job.got)) {
        say("%s ISN'T A SONG THIS HI5 CAN READ", job.name);
        return;
    }
    keep_device(&song, &was);
    memcpy(song.name, job.name, SONG_NAME);
    if (song.song_mode)
        song_mode_set(1); /* its chains from their first steps */
    undo_reset();
    so_open = 0;
    if (job.name[0])
        say("LOADED %s", job.name);
    else if (job.keep)
        say("A NEW SONG   %s IS SAVED", job.own);
    else
        say("A NEW SONG");
}

/* the last one's end, waited for or not. Under the lock */
static void finish(int wait)
{
    if (!job.on || (!wait && !__atomic_load_n(&job.done, __ATOMIC_ACQUIRE)))
        return;
    pthread_join(job.th, NULL);
    job.on = 0;
    memcpy(list, job.list, sizeof list), nlist = job.n;
    const char *who = job.found ? job.own : job.op == J_RENAME ? job.to : job.name;
    if (job.keep && !job.found && !job.err)
        memcpy(song.name, job.own, SONG_NAME), changed = 1;
    if (job.err == EEXIST)
        say("THERE IS A SONG CALLED %s ALREADY", who);
    else if (job.err)
        say("%s %s: %s", job.found ? "COULD NOT SAVE" : "COULD NOT OPEN", who, strerror(job.err));
    else if (job.op == J_SAVE)
        say("SAVED %s", job.own);
    else if (job.op == J_LOAD)
        take(), changed = 1;
    else if (job.op == J_RENAME) {
        if (!strcmp(song.name, job.name))
            memcpy(song.name, job.to, SONG_NAME), changed = 1;
        say("NOW CALLED %s", job.to);
    }
    else if (job.op == J_DELETE) {
        if (!strcmp(song.name, job.name))
            memset(song.name, 0, SONG_NAME), changed = 1;
        say("DELETED %s", job.name);
    }
    const char *to = job.op == J_RENAME && !job.err ? job.to : job.op == J_DELETE || job.err ? "" : song.name;
    for (int i = 0; i < nlist; i++)
        if (to[0] && !strcmp(list[i], to))
            at = i + 1;
    at = clampi(at, 0, nlist), sure = 0;
    job.keep = job.fresh = 0;
    memset(job.name, 0, sizeof job.name);
}
int songs_busy(void) { return job.on; }
void songs_tick(void)
{
    if (!job.on || !__atomic_load_n(&job.done, __ATOMIC_ACQUIRE))
        return;
    ui_lock();
    finish(0);
    update_fx();
    ui_unlock();
}

void ui_songs_end(void)
{
    finish(1);
    if (!song.name[0])
        return;
    char p[500];
    path_of(p, sizeof p, song.name);
    if (mkdir(dir, 0755), !song_write(&song, p))
        fprintf(stderr, "could not save %s: %s\n", p, strerror(errno));
}

void songs_open(void)
{
    so_open = 1, sure = 0;
    if (!song.name[0])
        at = 0;
    if (!job.on)
        start(J_LIST);
}

/* the name pop-up's answer: a song renamed, or the one there is saved under it */
static int naming; /* 0 the one there is, or a song of the list */
static char named[SONG_NAME];
static void ask_name(const char *title, const char *from, int row)
{
    naming = row;
    set_name(named, row ? list[row - 1] : "");
    name_song_open(title, from);
}
void songs_named(const char *nm)
{
    if (!nm[0])
        say("NOT SAVED: IT NEEDS A NAME");
    else if (job.on)
        say("THE CARD IS BUSY: TRY AGAIN");
    else if (naming) {
        set_name(job.name, named), set_name(job.to, nm);
        start(J_RENAME);
    }
    else
        keep_as(nm, strcmp(nm, song.name) != 0), start(J_SAVE);
}

void songs_button(int b)
{
    static Song fresh, now;
    if (b == BTN_R2 || b == BTN_L2)
        return; /* (R2 let go and held again for the second R2 + Y) */
    int was = sure;
    sure = 0;
    if (b == BTN_START) {
        engine_set_playing(!live.playing);
        return;
    }
    if (job.on)
        return; /* (a moment: what it does comes first) */
    switch (b) {
    case BTN_UP: at = wrap(at - 1, nlist + 1); break;
    case BTN_DOWN: at = wrap(at + 1, nlist + 1); break;
    case BTN_L1: at = clampi(at - ROWS, 0, nlist); break;
    case BTN_R1: at = clampi(at + ROWS, 0, nlist); break;
    case BTN_B:
    case BTN_MENU: so_open = 0; break;
    case BTN_A: /* another one; what there is is kept first, unless it is as a new one starts */
        if (at && !strcmp(list[at - 1], song.name)) {
            say("%s IS THE SONG YOU ARE ON", song.name);
            break;
        }
        blank_now(&fresh), now = song, song_fit(&now); /* (a loaded one is that already) */
        if (song.name[0] || memcmp(&fresh, &now, sizeof now))
            keep_as(song.name, 0);
        else if (!at) {
            say("THIS ONE IS NEW ALREADY");
            break;
        }
        set_name(job.name, at ? list[at - 1] : "");
        start(J_LOAD);
        break;
    case BTN_X:
        if (song.name[0])
            keep_as(song.name, 0), start(J_SAVE);
        else
            ask_name("NAME THIS SONG", "", 0);
        break;
    case BTN_SELECT: ask_name("SAVE A COPY AS", song.name, 0); break;
    case BTN_Y:
        if (!at)
            break;
        if (!held[BTN_R2])
            ask_name("RENAME THE SONG", list[at - 1], at);
        else if (was != at)
            sure = at, say("R2+Y AGAIN DELETES %s FOR GOOD", list[at - 1]);
        else
            set_name(job.name, list[at - 1]), start(J_DELETE);
        break;
    }
}

void draw_songs(void)
{
    if (!so_open)
        return;
    int x = 14, y = BODY_Y + 2, w = SCREEN_W - 28, h = FOOTER_Y - 6 - y;
    char s[80];
    gfx_fill(x, y, w, h, C_PANEL);
    gfx_rect(x, y, w, h, 2, C_ACCENT);
    gfx_text(x + 14, y + 10, "SONGS", C_TEXT, FONT_SMALL);
    snprintf(s, sizeof s, job.on ? "..." : "%d", nlist);
    gfx_text(x + w - 14 - gfx_text_w(s, FONT_SMALL), y + 10, s, C_DIM, FONT_SMALL);
    int top = clampi(at - ROWS / 2, 0, nlist + 1 > ROWS ? nlist + 1 - ROWS : 0);
    for (int r = 0; r < ROWS && top + r <= nlist; r++) {
        int i = top + r, ry = y + 38 + r * 32, sel = i == at, on = i && !strcmp(list[i - 1], song.name);
        gfx_fill(x + 12, ry, w - 24, 29, sel ? gfx_mix(C_PANEL2, C_ACCENT, 0.18f) : C_PANEL2);
        if (sel)
            gfx_rect(x + 12, ry, w - 24, 29, 2, i && i == sure ? C_MUTE : C_ACCENT);
        gfx_text(x + 52, ry + 5, i ? list[i - 1] : "NEW SONG", on ? C_PLAY : sel || i ? C_TEXT : C_DIM, FONT_SMALL);
        if (!i)
            gfx_text(x + 27, ry + 5, "+", sel ? C_TEXT : C_DIM, FONT_SMALL);
        else if (on) { /* the one you are on wears the sound */
            vis_ring(VIS_MIX, x + 32.f, ry + 14.5f, 8.f, 4.f, C_PLAY, 2.f);
            gfx_text(x + w - 22 - gfx_text_w("THIS ONE", FONT_SMALL), ry + 5, "THIS ONE", C_PLAY, FONT_SMALL);
        }
        else
            gfx_disc(x + 32.f, ry + 14.5f, 3.f, C_DIM);
    }
    gfx_text(x + 14, y + h - 50, song.name[0] ? "X SAVES THIS SONG NOW." : "THIS SONG HAS NO NAME YET: X GIVES IT ONE.", C_TEXT, FONT_SMALL);
    gfx_text(x + 14, y + h - 28, "OPENING ANOTHER SAVES THIS ONE FIRST.", C_DIM, FONT_SMALL);
}
