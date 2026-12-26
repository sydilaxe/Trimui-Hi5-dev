/* The PLAY page's picture and its small game (TrimUI): a lotus on its water, four rings of petals round a core, seen from a
 * little above, with its mirror behind. Each drum has the petals over its own button, in the order of the thumbs: struck they
 * open, and what is done to a drum is seen on its petals and nowhere else. They go between two states, pools of colour that
 * run into each other and the drum's own waveforms, slowly by themselves; struck and held the waveform comes out, and as it
 * rings away the colour runs back. The shape of a petal is the timbre's. Under it the tide, rings on the water. Slow, no
 * flashing, nothing there that is not a drum or a control.
 *
 * A drum played in time grows, and full, it opens: a level up, and it takes on a timbre that is yours from then on. It has
 * no name: its shape is its symbol, and found, the whole flower turns into it for a moment. The same one again is a rank stronger, three at most. Nothing is ever lost.
 *
 * Only the game and the picture: ui.c has the buttons and the sound. */
#pragma once
#include "engine.h"

typedef struct {
    int level;
    float grow[NV];   /* 0..1, full: it opens */
    double last[NV];  /* when it grew last, in steps */
    int rank[NTIMB];  /* the timbres: 0 not found yet */
    int on[NV];       /* what each drum wears, from 1; 0 nothing */
    int set[NV];      /* chosen by hand: what is found goes to the others, and to the collection */
    int pair[NBOND];  /* the secret pairs found */
    int got;          /* the timbre found last, from 1 */
    int linked;       /* two drums or more are held: neither changes its timbre under the hands */
    float rip[NV];    /* call and answer: a ring of light on its way through a section, 0 the core to 1 its edge; below 0 none */
    int hush;         /* the sheet listens: only what is called is lit */
    int well[NV];     /* its part was answered: it opens a little */
    int plain;        /* the timbres off for now */
    int show;         /* the shape the whole flower is turning into (form_show), 0 none */
    float show_t;     /* 0..1, how far that is */
    int turn;         /* what the hands make of the whole beat (PF_THIN up), 0 none: the flower takes its form */
    int tail;         /* the effect on the drums held, or on all (TAIL_*) */
    int roll;         /* the drum held rolls in another way: 1 falling closer, 2 in threes, 3 between the beats */
} Form;
extern Form form;

void form_new(int level);            /* the level, nothing found */
int form_play(int v, double now, float much); /* played at now (steps): 1 if it opened */
int form_found(void);
int form_pairs(void);                /* how many secret pairs are found */
void form_choose(int v, int dir);    /* the next timbre found, or none, for a drum */
int form_mate(int v);                /* the other drum that wears what belongs with v's timbre, or -1 */
/* two drums held long enough that belong together: the pair, from 1, and which they are; 0 none */
int form_bond(int held, const float open[NV], int *a, int *b);
int form_worn(int v);                /* live.worn for a drum */
/* t in steps; flash, rows as ui.c has them; tex[v] the textures on each drum (TX_* bits), held a bit a drum, open[v] how
 * long it has been held, 0..1 */
int form_next(int held, int v); /* the drum held that plays into v, or -1: the next one round */
void form_draw(double t, const float flash[NV], const float rows[NV][NROW], const uint32_t col[NV], const int tex[NV], int held,
               const float open[NV]);
#define FORM_X(v) (320 + ((v) - 2) * 120) /* where a drum's button is */
/* a drum's button, in the shape its section has */
void form_key(int v, float x, float y, uint32_t c, int down);
/* a symbol: shape k is a timbre's (from 1), or a secret pair's (NTIMB + it, from 1); deep: its rank */
void form_sign(int k, float cx, float cy, float size, int deep, uint32_t c);
void form_fuse(int tex, float cx, float cy, float size, uint32_t c); /* the buttons held together (TX_* bits) */
void form_show(int k); /* found: the picture turns into it */
void form_foot(int v, float *x, float *y); /* where a current from it goes in: the edge of its section */
void form_foot_at(int v, float x, float y); /* another picture's, drawn in its place */
/* a current from one place to another, drawn with a drum's sound: a button into what it changes */
void form_wire(float x0, float y0, float x1, float y1, int v, uint32_t c, float light);
