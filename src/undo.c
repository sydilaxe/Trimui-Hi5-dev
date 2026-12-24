#include "undo.h"

#include <string.h>

#include "engine.h"

#define DEPTH 32
typedef struct {
    Song a, b; /* before, after */
    int kit_a, kit_b, slot_a, slot_b, page;
} Change;
static Change ring[DEPTH];
static int first, count, at; /* the oldest; how many; how many of them stand (the rest can be done again) */
static Song before;
static int kit_before, slot_before, open_key;
static uint32_t open_ms;

static Change *nth(int i) { return &ring[(first + i) % DEPTH]; }

void undo_reset(void) { first = count = at = open_key = 0; }
void undo_close(void) { open_key = 0; }

void undo_begin(void)
{
    before = song;
    kit_before = live.cur_kit, slot_before = live.cur_slot;
}

void undo_end(int key, int page, uint32_t ms)
{
    if (!memcmp(&before, &song, sizeof song)) {
        if (key != open_key) /* another control in between: the cursor moved, say */
            open_key = 0;
        return;
    }
    if (!(key && key == open_key && ms - open_ms < 600 && at == count && at > 0)) {
        count = at; /* what was taken back is gone now */
        if (count == DEPTH)
            first = (first + 1) % DEPTH, count--;
        Change *c = nth(count++);
        at = count;
        c->a = before, c->kit_a = kit_before, c->slot_a = slot_before, c->page = page;
    }
    nth(at - 1)->b = song;
    nth(at - 1)->kit_b = live.cur_kit, nth(at - 1)->slot_b = live.cur_slot;
    open_key = key, open_ms = ms;
}

int undo_step(int dir)
{
    if (dir < 0 ? at == 0 : at == count)
        return -1;
    const Change *c = nth(dir < 0 ? at - 1 : at);
    const Song *from = dir < 0 ? &c->b : &c->a, *to = dir < 0 ? &c->a : &c->b;
    uint32_t x, y;
    for (size_t i = 0; i + 4 <= sizeof(Song); i += 4) {
        memcpy(&x, (const char *)from + i, 4), memcpy(&y, (const char *)to + i, 4);
        if (x != y)
            memcpy((char *)&song + i, &y, 4);
    }
    for (int v = 0; v < NV; v++) /* a pattern the chain has changed since: still one that can be played */
        for (int r = 0; r < NROW; r++) {
            Cell *k = &song.cell[v][r];
            k->hits = k->hits > k->steps ? k->steps : k->hits;
            k->rot %= k->steps;
        }
    if (c->kit_a != c->kit_b)
        live.cur_kit = dir < 0 ? c->kit_a : c->kit_b;
    if (c->slot_a != c->slot_b)
        live.cur_slot = dir < 0 ? c->slot_a : c->slot_b;
    at += dir, open_key = 0;
    return c->page;
}
