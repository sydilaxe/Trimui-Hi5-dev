/* UNDO (TrimUI): the song's changes made by hand, one by one, back and forth.
 *
 * undo_begin and undo_end go round whatever may change the song, with the engine's lock held. Only what changed between
 * them is taken back: what the song itself did meanwhile (a chain's next pattern, a leader's tempo) stays. */
#pragma once
#include <stdint.h>

void undo_begin(void);
/* key: which control it was; the same one again within 600 ms goes on with the same change, unless it is 0. page: where */
void undo_end(int key, int page, uint32_t ms);
void undo_close(void); /* the next change is one of its own */
/* dir -1 back, 1 forth: the page it was made on, or -1 when there is none */
int undo_step(int dir);
void undo_reset(void);
