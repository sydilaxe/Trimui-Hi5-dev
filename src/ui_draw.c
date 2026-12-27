/* What is on the screen: the header, the footer, the pages and their pop-ups (ui_int.h: how the UI's files share it) */
#include "ui_int.h"

#include <ctype.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "gfx.h"
#include "form.h" /* form_sign: a timbre kept from PLAY */
#include "hi5midi.h"
#include "visual.h"
#include "link.h" /* brickio's: link_follow_state */
#include "namepop.h" /* brickio's */
#include "wavrec.h"

void text_c(int cx, int y, const char *s, uint32_t c, int font)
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
        if (live.remix_to > 0 && live.step - cur + i >= live.remix_from && live.step - cur + i < live.remix_to)
            c = C_ACCENT; /* where the remix plays */
        if (i == cur && live.playing)
            c = C_TEXT;
        gfx_fill(i * 40 + 1, HEADER_H + 3, 38, 5, c);
    }
}

/* what the buttons do on the MOTION view's setting under the cursor */
static const char *motion_hint(void)
{
    if (mo_r == MO_SWITCH)
        return "X:ON  B:OFF, SETTINGS KEPT  Y:SWITCH  A:HIT  v:SETTINGS";
    if (mo_r == MO_MORPH)
        return "X/B:HOW FAR  A:THE NEXT KIT  Y:ALL THE WAY  R2+Y:VIEW";
    int shape = song.mv[syn_v][(mo_r - MO_MOD0) / NMOROW].shape;
    switch ((mo_r - MO_MOD0) % NMOROW) {
    case MO_MOVES: return "X/B:WHAT IT MOVES  Y:DICE  A:HIT  R2+Y:VIEW";
    case MO_SHAPE:
        return shape >= SH_RANDOM && shape <= SH_PATTERN ? "X/B:CHANGE THE WAVE  Y:NEW NUMBERS  A:HIT  R2+Y:VIEW"
                                                         : "X/B:CHANGE THE WAVE  A:HIT  R2+Y:VIEW";
    case MO_RATE: return shape >= SH_FOLLOW ? "X/B:HOW SLOWLY IT LETS GO  Y:DICE  A:HIT  R2+Y:VIEW" : "X/B:SLOWER/FASTER  Y:DICE  A:HIT  R2+Y:VIEW";
    default: return "X/B:HOW FAR IT MOVES  Y:TURN IT ROUND  A:HIT  R2+Y:VIEW";
    }
}

static void draw_footer(void)
{
    static const char *const hints[PAGE_COUNT] = {
        "TAP A DRUM  HOLD:ROLL +L1/R1:TIMBRE  F1/F2:SAVE THE BEAT/SOUNDS",
        "A:ON/OFF B:FEWER Y:EUCLID X:ROTATE R2+X:TAP B+START:STEPS",
        "<>:VOICE ^v:ADJUST A:NEXT ROW Y:MUTE X:SOLO",
#ifdef HI5_BRICKPRO
        "X/B:+/- Y:DICE A:HIT A+START:SAVE R2+A/B:SOUND R2+Y:VIEW",
#else
        "X/B:+/- Y:DICE A:HIT A+START:SAVE R2+A/B:SOUND R2+Y:VIEW",
#endif
        "DPAD:SELECT B:- X:+ Y:DICE R2+DPAD:PLAY HOLD MENU:AUDIO",
        "", /* song page: depends on the cursor */
    };
    const char *hint = hints[page];
    if (page == PAGE_SYNTH && held[BTN_A] && !held[BTN_R2])
        hint = "A+  Y:ROLL IT ALL  X:PLAY'S SOUND OFF  START:SAVE  SELECT:DEL";
    if (page == PAGE_SYNTH && !held[BTN_A] && !held[BTN_R2] && syn_view != SYN_MOTION && (tail_now(syn_v) || wear_now(syn_v))) {
        static char s[72]; /* what no setting shows says how it is taken off */
        if (tail_now(syn_v))
            snprintf(s, sizeof s, "%s HAS PLAY'S %s   HOLD A + X:TAKE IT OFF", voice_names[syn_v], tail_names[tail_now(syn_v)]);
        else
            snprintf(s, sizeof s, "%s HAS A TIMBRE FROM PLAY   HOLD A + X:TAKE IT OFF", voice_names[syn_v]);
        hint = s;
    }
    if (page == PAGE_PLAY && held[BTN_R2])
        hint = "R2+  A:CALL AND ANSWER    WITHOUT R2  HOLD SELECT:THE PLAIN DRUMS";
    if (page == PAGE_PLAY && live.call_on)
        hint = "LISTEN, THEN PLAY IT BACK   R2+A:BACK TO THE BEAT";
    if (page == PAGE_PATTERN && song.st.seq[pat_v])
        hint = "A:STEPS B:FEWER Y:NEW X:TURN R2+X:TAP B+START:EUCLID";
    if (sp_open)
        hint = sp_row == SP_RATE ? "<>:HOW FAST THIS DRUM GOES  A:1/16  ^v:ROW  B:CLOSE"
               : sp_row == SP_COMP ? "<>:OFF/AVOID/GAPS  X/Y:THE DRUM IT HEARS  A:OFF  B:CLOSE"
               : !song.st.seq[sp_v]                         ? "A OR <>: EUCLID / STEPS  v:RATE, COMP  B:CLOSE"
               : sp_row == 1 + ROW_HIT && held[BTN_R2] ? "R2+  A:COPY THE LOCKS  X:PASTE  Y:PASTE ON EVERY STEP"
               : sp_row ? "<>:STEP A:SET X/Y:CHANGE SELECT:WHAT R1:TAP L1:ERASE B:CLOSE"
                        : "A OR <>: EUCLID / STEPS  ^v:ROW  R1:TAP L1:ERASE B:CLOSE";
    if (page == PAGE_SYNTH && syn_view == SYN_MOTION)
        hint = motion_hint();
    if (page == PAGE_SONG)
        hint = sg_cur == SG_SYNC    ? "^v:OFF/AUTO/LEAD/FOLLOW  (WIFI MUST BE ON)"
               : sg_cur == SG_MIDI  ? "^v:MIDI CLOCK AUTO/SEND/FOLLOW/OFF  (USB)"
               : sg_cur == SG_START ? "^v:FOLLOW / IGNORE START AND STOP"
               : sg_cur == SG_PLAY  ? "A:PLAY THE CHAIN, OR THE PATTERN ALONE"
               : sg_cur == SG_SONGS ? "A:SONGS TO SAVE AND LOAD  B:PLAY CHAIN"
               : sg_cur == SG_CHAIN ? "A:OPEN THE CHAINS  B:PLAY CHAIN"
               : sg_on_kit() && first_kit_for(sg_cur - SG_KIT0) >= 0
                   ? (song.kit_used[sg_cur - SG_KIT0] ? "A:LOAD X:SAVE Y:NAME HOLD A+X:AS IT CAME R2+  A:CHAIN Y:CLEAR"
                                                      : "X:SAVE HERE  HOLD A + X:A DEFAULT KIT HERE  R2+B:CHAIN")
               : sg_on_kit()     ? "A:LOAD X:SAVE Y:NAME R2+  A:ADD TO CHAIN B:CHAIN Y:CLEAR"
                                 : "A:LOAD X:SAVE B:PLAY R2+  A:ADD TO CHAIN B:CHAIN Y:CLEAR";
    if (so_open)
        hint = "A:OPEN X:SAVE Y:RENAME SELECT:SAVE A COPY R2+Y:DELETE B:CLOSE";
    if (ch_open)
        hint = "A:PASTE ^v:CHANGE X/Y:REPEATS L1/R1:RING R2+Y:REMOVE B:CLOSE";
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
    if (live.remix_to > 0 && strlen(s) < 30)
        snprintf(s + strlen(s), sizeof s - strlen(s), "%s%s", s[0] ? "+" : "", remix_names[clampi(live.remix_style, 0, NREMIX - 1)]);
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
            int n = c->steps, ph = lane_now(v) % n;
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
            signed char comp[MAX_STEPS]; /* the hits as COMP leaves them, this time round; the ones left out hollow */
            uint32_t left = r == ROW_HIT ? comp_row(v, lane_now(v) / n, comp) : 0;
            if (r == ROW_HIT && !c->on)
                for (int i = 0; i < n; i++)
                    comp[i] = (signed char)(cell_hit(v, r, i) ? i : -1);
            int hit[MAX_STEPS], first = -1, last = -1;
            for (int i = 0; i < n; i++) {
                float a = -1.5707963f + 6.2831853f * i / n;
                px[i] = cx + rad * cosf(a), py[i] = cy + rad * sinf(a);
                hit[i] = r == ROW_HIT ? comp[i] >= 0 : cell_hit(v, r, i);
                if (!hit[i])
                    continue;
                if (r == ROW_STUT) { /* the pulses' shape; one alone points from the centre */
                    if (last >= 0)
                        gfx_stroke(px[last], py[last], px[i], py[i], 1.f + 1.5f * fl, gfx_mix(gfx_mix(bg, col, 0.45f), 0xffffff, fl));
                    if (first < 0)
                        first = i;
                }
                last = i;
            }
            if (r == ROW_STUT && first >= 0)
                gfx_stroke(px[last], py[last], first == last ? cx : px[first], first == last ? cy : py[first], 1.f + 1.5f * fl,
                         gfx_mix(gfx_mix(bg, col, 0.45f), 0xffffff, fl));
            for (int i = 0; i < n; i++) {
                int now = i == ph && (live.playing || live.step > 0);
                float d = hit[i] ? dot + (now && c->on ? 2.5f * fl : 0.f) : fminf(2.5f, dot * 0.6f);
                uint32_t dc = !hit[i] ? C_DIM : now && c->on ? gfx_mix(col, 0xffffff, fl) : col;
                if (left >> i & 1) {
                    if (steps)
                        gfx_rect((int)(px[i] - dot * 0.9f + .5f), (int)(py[i] - dot * 0.9f + .5f), (int)(dot * 1.8f + .5f),
                                 (int)(dot * 1.8f + .5f), 2, col);
                    else
                        gfx_ring(px[i], py[i], dot - 0.5f, 1.8f, col);
                }
                else if (steps && hit[i])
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
            int rated = r == ROW_HIT && song.rate[v]; /* not at 16ths: its rate under its hits */
            if (rated)
                text_halo((int)cx, (int)cy - 2, lane_rate_names[song.rate[v] - RATE_SLOW], col, bg);
            text_halo((int)cx, (int)cy - (rated ? 17 : gfx_font_h(FONT_SMALL) / 2), s, c->on ? C_TEXT : C_DIM, bg);
        }
}

static void draw_steppop(void)
{
    if (!sp_open)
        return;
    int v = sp_v, steps = song.st.seq[v], x = 14, y = BODY_Y + 2, w = SCREEN_W - 28, h = FOOTER_Y - 6 - y, rh = 80;
    uint32_t col = vcol[v];
    float lv = vis_level(v);
    gfx_fill(x, y, w, h, C_PANEL);
    gfx_rect(x, y, w, h, 2, gfx_mix(col, 0xffffff, 0.5f * flash[v]));
    char s[48];
    snprintf(s, sizeof s, "%s SEQUENCER", voice_names[v]);
    gfx_text(x + 14, y + 10, s, C_TEXT, FONT_SMALL);
    if (steps) {
        snprintf(s, sizeof s, "X/Y: %s", sp_row == 1 + ROW_HIT || !sp_layer ? layer_names[sp_layer] : "LENGTH");
        gfx_text(x + w - 14 - gfx_text_w(s, FONT_SMALL), y + 10, s, sp_layer && (sp_row <= 1 || !SP_ON_ROW) ? C_SOLO : C_DIM, FONT_SMALL);
    }
    /* the sequencer, either: the one in use lit */
    int fy = y + 34;
    gfx_fill(x + 12, fy, w - 24, 30, sp_row ? C_PANEL2 : gfx_mix(C_PANEL2, col, 0.18f));
    if (!sp_row)
        gfx_rect(x + 12, fy, w - 24, 30, 2, col);
    for (int k = 0; k < 2; k++) {
        int bx = x + w / 2 - 130 + k * 134, on = !steps == !k;
        if (on)
            gfx_fill(bx, fy + 4, 126, 22, col);
        text_c(bx + 63, fy + 4, k ? "STEPS" : "EUCLID", on ? 0x000000 : C_DIM, FONT_SMALL);
    }
    /* how fast its rows go, behind it the voice as it is heard */
    int ry = y + 68, rw = (w - 24 - 52) / NLRATE, rs = sp_row == SP_RATE;
    gfx_fill(x + 12, ry, w - 24, 32, gfx_mix(rs ? C_PANEL2 : C_PANEL, col, rs ? 0.18f : 0.05f + 0.12f * lv));
    vis_scope(v, x + 12, ry, w - 24, 32, gfx_mix(C_LINE, col, 0.15f + 0.35f * lv));
    if (rs)
        gfx_rect(x + 12, ry, w - 24, 32, 2, col);
    gfx_text(x + 20, ry + 5, "RATE", rs ? C_TEXT : C_DIM, FONT_SMALL);
    for (int k = 0; k < NLRATE; k++) {
        int bx = x + 12 + 52 + k * rw, on = k == song.rate[v] - RATE_SLOW;
        if (on)
            gfx_fill(bx + 1, ry + 5, rw - 2, 22, col);
        text_c(bx + rw / 2, ry + 5, lane_rate_names[k], on ? 0x000000 : C_DIM, FONT_SMALL);
    }
    /* COMP, and the drum it listens to in that drum's colour */
    ry = y + 102, rs = sp_row == SP_COMP;
    gfx_fill(x + 12, ry, w - 24, 32, rs ? gfx_mix(C_PANEL2, col, 0.18f) : C_PANEL2);
    if (rs)
        gfx_rect(x + 12, ry, w - 24, 32, 2, col);
    gfx_text(x + 20, ry + 5, "COMP", rs ? C_TEXT : C_DIM, FONT_SMALL);
    for (int k = 0; k < NCOMP; k++) {
        int on = k == song.comp[v];
        if (on)
            gfx_fill(x + 65 + k * 70, ry + 5, 68, 22, col);
        text_c(x + 99 + k * 70, ry + 5, comp_names[k], on ? 0x000000 : C_DIM, FONT_SMALL);
    }
    gfx_text(x + 290, ry + 5, "WITH", rs ? C_TEXT : C_DIM, FONT_SMALL);
    for (int k = 0; k < NV - 1; k++) {
        int w = comp_drum(v, k), on = k == song.comp_with[v], bx = x + 336 + k * 64;
        if (on && song.comp[v])
            gfx_fill(bx, ry + 5, 62, 22, vcol[w]);
        else if (on)
            gfx_rect(bx, ry + 5, 62, 22, 1, C_DIM);
        text_c(bx + 31, ry + 5, voice_names[w], on && song.comp[v] ? 0x000000 : C_DIM, FONT_SMALL);
    }
    for (int r = 0; r < NROW; r++) {
        const Cell *c = &song.cell[v][r];
        int ry = y + 140 + r * rh, rs = sp_row == r + 1, n = c->steps;
        signed char comp[MAX_STEPS]; /* HIT as COMP leaves it: the ones left out hollow, one moved dimmer where it lands */
        uint32_t left = r == ROW_HIT ? comp_row(v, lane_now(v) / n, comp) : 0;
        gfx_text(x + 14, ry + 10, row_names[r], rs ? C_TEXT : C_DIM, FONT_SMALL);
        snprintf(s, sizeof s, "%d/%d", c->hits, n);
        gfx_text(x + 14, ry + 34, s, c->on ? gfx_mix(C_DIM, col, rflash[v][r]) : C_LINE, FONT_SMALL);
        int gx = x + 74, gw = w - 86, gy = ry + 4, gh = rh - 16;
        int cur = live.playing ? lane_now(v) % n : -1, k = rs && steps ? clampi(sp_k, 0, n - 1) : -1;
        for (int i = 0; i < n; i++) {
            int x0 = gx + gw * i / n, x1 = gx + gw * (i + 1) / n - 2, hit = c->on && cell_hit(v, r, i);
            uint32_t fc = hit ? (steps ? col : gfx_mix(C_PANEL2, col, 0.45f)) : i % 4 ? C_PANEL2 : C_LINE;
            if (r == ROW_HIT && song.comp[v] && c->on && comp[i] != i && (hit || comp[i] >= 0)) {
                hit = comp[i] >= 0; /* (moved here; from here, or left out: hollow) */
                fc = hit ? gfx_mix(C_PANEL2, col, 0.65f) : C_PANEL2;
            }
            gfx_fill(x0, gy, x1 - x0, gh, fc);
            if (left >> i & 1)
                gfx_rect(x0, gy, x1 - x0, gh, 2, col);
            if (i == cur) { /* the step playing fills with the voice's level */
                gfx_fill(x0, gy, x1 - x0, gh, hit ? gfx_mix(fc, 0xffffff, 0.4f + 0.6f * rflash[v][r]) : C_DIM);
                int f = (int)(gh * lv);
                if (!hit)
                    gfx_fill(x0, gy + gh - f, x1 - x0, f, gfx_mix(C_DIM, col, 0.5f));
            }
            if (steps && r == ROW_HIT && hit) { /* its locks: the layer's value, or a mark for any */
                const StepLock *L = &song.st.lock[v][cell_step_bit(v, r, comp[i] >= 0 ? comp[i] : i)];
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
                int now = sound_now(v), n = sound_count(v);
                snprintf(s, sizeof s, "%.15s", now < 0 ? "OWN SOUND" : sound_name(v, now));
                for (int e = (int)strlen(s); e > 0 && gfx_text_w(s, FONT_SMALL) > w - 10;)
                    s[--e] = 0;
                gfx_text(x + 6, y + 2, s, sel ? vcol[v] : C_TEXT, FONT_SMALL);
                for (int i = 0; i < n; i++) /* (one's own a little brighter) */
                    gfx_disc(x + 11 + i * (w - 22) / (float)(n - 1), y + h - 11, i == now ? 4.5f : n > 20 ? 1.5f : 2.f,
                             i == now ? vcol[v] : i < NSOUND ? C_LINE : C_DIM);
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

/* a modulator's wave in its box: one cycle of it (eight of the held values' steps), BY a drum a hit of it dying away; a
 * dot where it stands while it is heard */
static void draw_wave(const Mover *m, int x, int y, int w, int h, uint32_t col, float at)
{
    float mid = y + h * 0.5f, amp = h * 0.5f - 3.f, last = 0.f;
    int cycles = m->shape == SH_RANDOM || m->shape == SH_DRIFT ? 8 : 1;
    gfx_fill(x, (int)mid, w, 1, C_LINE);
    for (int i = 0; i < w; i++) {
        float t = (float)i / w, yy = mid - amp * (m->shape >= SH_FOLLOW ? expf(-4.f * t) : move_shape(m, t * cycles));
        if (i)
            gfx_fill(x + i - 1, (int)fminf(yy, last), 2, (int)fabsf(yy - last) + 2, col);
        last = yy;
    }
    if (at > -2.f)
        gfx_disc(x + w - 1, mid - amp * at, 3.5f, 0xffffff);
}

/* the MOTION view: each voice's switch, then its two modulators: what they move, their wave, its rate and depth; the
 * morph below. Off, all of it is there still, in grey */
static void draw_motion(void)
{
    enum { SW = 28, RH = 27, WAVE = 60, GAP = 7, PH = 3 * RH + WAVE + GAP };
    const int y0 = BODY_Y + 24 + SW + 2;
    static const char *const names[NMOROW] = {"MOVE", "WAVE", "RATE", "DEPTH"};
    for (int v = 0; v < NV; v++) {
        int x = v * 128 + 3, w = 122, heard = move_on(v), y = BODY_Y + 24, sel = v == syn_v && mo_r == MO_SWITCH;
        gfx_fill(x, y, w, SW, sel ? gfx_mix(C_PANEL2, vcol[v], 0.2f) : C_PANEL2);
        gfx_text(x + 6, y + 4, "MOTION", sel || heard ? C_TEXT : C_DIM, FONT_SMALL);
        if (heard)
            gfx_fill(x + w - 40, y + 4, 35, SW - 8, vcol[v]);
        else
            gfx_rect(x + w - 40, y + 4, 35, SW - 8, 1, C_DIM);
        text_c(x + w - 22, y + 4, heard ? "ON" : "OFF", heard ? 0x000000 : C_DIM, FONT_SMALL);
        if (sel)
            gfx_rect(x, y, w, SW, 2, vcol[v]);

        for (int k = 0; k < NMOVE; k++) {
            const Mover *m = &song.mv[v][k];
            int set = m->target != 0, on = set && heard, yy = y0 + k * PH;
            for (int r = 0; r < NMOROW; r++) {
                int h = (r == MO_SHAPE ? WAVE : RH) - 3;
                sel = v == syn_v && mo_r == MO_MOD0 + k * NMOROW + r;
                gfx_fill(x, yy, w, h, sel ? gfx_mix(C_PANEL2, vcol[v], 0.2f) : C_PANEL);
                char s[16];
                if (r == MO_MOVES)
                    snprintf(s, sizeof s, "%s", set ? move_target_name(v, m->target) : "NONE");
                else if (r == MO_SHAPE)
                    snprintf(s, sizeof s, "%s", move_shape_name(m->shape));
                else if (r == MO_RATE)
                    move_rate_name(m, s, sizeof s);
                else
                    snprintf(s, sizeof s, m->depth ? "%+d%%" : "0%%", m->depth);
                uint32_t tc = !on ? C_DIM : r == MO_MOVES ? vcol[v] : C_TEXT;
                if (r == MO_DEPTH) {
                    int cx = x + w / 2, dx = m->depth * (w / 2 - 6) / 100;
                    gfx_fill(x + 6, yy + h - 4, w - 12, 2, C_LINE);
                    gfx_fill(dx < 0 ? cx + dx : cx, yy + h - 4, abs(dx) + 1, 2, on ? vcol[v] : C_DIM);
                }
                int ty = yy + (r == MO_DEPTH ? 0 : 2);
                gfx_text(x + 6, ty, r == MO_RATE && m->shape >= SH_FOLLOW ? "FADE" : names[r], sel ? vcol[v] : C_DIM, FONT_SMALL);
                if (r == MO_SHAPE) { /* the wave beside its label, its name under both */
                    uint32_t c = vcol[m->shape >= SH_FOLLOW ? m->shape - SH_FOLLOW : v];
                    draw_wave(m, x + 54, yy + 4, w - 62, 28, on ? gfx_mix(C_PANEL, c, 0.8f) : sel ? C_DIM : C_LINE, on ? live.move_out[v][k] : -9.f);
                    ty = yy + h - 23;
                }
                gfx_text(x + w - 6 - gfx_text_w(s, FONT_SMALL), ty, s, tc, FONT_SMALL);
                if (sel)
                    gfx_rect(x, yy, w, h, 2, vcol[v]);
                yy += h + 3;
            }
        }
    }

    int y = y0 + NMOVE * PH, h = FOOTER_Y - 4 - y, sel = mo_r == MO_MORPH, there = morph_kit();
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

static void draw_synth(void)
{
    draw_voice_headers(syn_v);
    for (int v = 0; v < NV; v++)
        if (wear_now(v))
            form_sign(wear_now(v) & 15, v * 128 + 112.f, BODY_Y + 11.f, 6.f, wear_now(v) >> 8, vcol[v]);
    for (int v = 0; v < NV; v++) /* an effect of PLAY's kept with it: as many rings as its number */
        for (int i = 0; i < tail_now(v); i++)
            gfx_ring(v * 128 + 15, BODY_Y + 11, 3.f + 2.5f * i, 1.2f, vcol[v]);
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
        gfx_text(8, y0 + NPARAM * rh + 14, "DOWN: WAVEFORMS, GRAINS, CLICK, SNAP, FM BY A DRUM OR INPUT", C_DIM, FONT_SMALL);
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

/* one of the chains as a ring its playhead walks round: in the pop-up (big) with each step's name and repeats, on the SONG
 * page as dots. In the middle what plays, inside the sound itself */
static void draw_chain(int q, float cx, float cy, float R, int big)
{
    const uint8_t *what = q ? song.kchain_kit : song.chain_slot, *reps = q ? song.kchain_bars : song.chain_bars;
    int n = ch_len(q), pos = q ? live.kchain_pos : live.chain_pos, on = song.song_mode && n && pos < n, focus = big && ch_q == q;
    uint32_t hue = q ? C_PLAY : C_ACCENT;
    float lv = vis_level(VIS_MIX);
    char s[24];
    gfx_ring(cx, cy, R, 1.5f, focus ? gfx_mix(C_LINE, hue, 0.4f) : C_LINE);
    vis_ring(VIS_MIX, cx, cy, big ? R * 0.42f : R * 0.72f, R * 0.12f, gfx_mix(C_BG, hue, on ? 0.35f + 0.5f * lv : 0.2f), 1.5f);
    for (int i = 0; i < NCHAIN; i++) {
        float a = -1.5707963f + 6.2831853f * i / NCHAIN, c = cosf(a), z = sinf(a), px = cx + R * c, py = cy + R * z;
        int in = i < n, playing = on && pos == i, sel = focus && ch_i[q] == i;
        if (!big) {
            gfx_disc(px, py, playing ? 5.5f : in ? 4.f : 1.5f, playing ? 0xffffff : in ? gfx_mix(C_BG, hue, on ? 0.9f : 0.5f) : C_LINE);
            continue;
        }
        if (in) {
            int there = q ? song.kit_used[what[i] - 1] : song.slot_used[what[i] - 1];
            gfx_disc(px, py, 15.f + (playing ? 3.f * lv : 0.f), gfx_mix(C_PANEL2, hue, playing ? 0.8f : on ? 0.5f : 0.3f));
            snprintf(s, sizeof s, q ? "%d" : "%c", q ? what[i] : 'A' + what[i] - 1);
            text_c((int)px, (int)py - gfx_font_h(FONT_SMALL) / 2, s, there ? 0xffffff : C_DIM, FONT_SMALL);
            if (reps[i] > 1) {
                snprintf(s, sizeof s, "x%d", reps[i]);
                text_c((int)(cx + (R - 31.f) * c), (int)(cy + (R - 31.f) * z) - 9, s, sel ? C_TEXT : C_DIM, FONT_SMALL);
            }
        }
        else if (i == n && focus) /* the next one goes here */
            text_c((int)px, (int)py - gfx_font_h(FONT_SMALL) / 2, "+", C_TEXT, FONT_SMALL);
        else
            gfx_disc(px, py, 2.f, C_DIM);
        if (playing)
            gfx_ring(px, py, 20.f, 2.f, C_TEXT);
        if (sel)
            gfx_ring(px, py, playing ? 24.f : 20.f, 2.5f, q ? C_PLAY : C_ACCENT);
    }
    if (on) {
        snprintf(s, sizeof s, q ? "%d" : "%c", q ? what[pos] : 'A' + what[pos] - 1);
        text_c((int)cx, (int)cy - (big ? 28 : 16), s, gfx_mix(hue, 0xffffff, 0.35f), FONT_LARGE);
        snprintf(s, sizeof s, "%d/%d", (q ? live.kchain_bar : live.chain_bar) + 1, reps[pos]);
        if (big)
            text_c((int)cx, (int)cy + 6, s, C_TEXT, FONT_SMALL);
    }
    else
        text_c((int)cx, (int)cy - 10, n ? "OFF" : big ? "EMPTY" : "-", C_DIM, FONT_SMALL);
}

/* the chains' pop-up: the patterns' ring and the kits' side by side */
static void draw_chainpop(void)
{
    if (!ch_open)
        return;
    int x = 14, y = BODY_Y + 2, w = SCREEN_W - 28, h = FOOTER_Y - 6 - y;
    char s[48];
    gfx_fill(x, y, w, h, C_PANEL);
    gfx_rect(x, y, w, h, 2, ch_q ? C_PLAY : C_ACCENT);
    for (int q = 0; q < 2; q++) {
        int cx = x + w / 4 + q * (w / 2), n = ch_len(q), i = ch_i[q], k = ch_hand[q], sel = ch_q == q;
        uint32_t hue = q ? C_PLAY : gfx_mix(C_ACCENT, 0xffffff, 0.3f);
        text_c(cx, y + 12, q ? "KITS" : "PATTERNS", sel ? hue : C_DIM, FONT_SMALL);
        draw_chain(q, (float)cx, y + 190.f, 118.f, 1);
        if (!sel) {
            text_c(cx, y + h - 46, q ? "R1" : "L1", C_DIM, FONT_SMALL);
            continue;
        }
        if (i < n)
            snprintf(s, sizeof s, "STEP %d: PLAYS %d TIME%s", i + 1, (q ? song.kchain_bars : song.chain_bars)[i],
                     (q ? song.kchain_bars : song.chain_bars)[i] > 1 ? "S" : "");
        else
            snprintf(s, sizeof s, "THE NEXT STEP");
        text_c(cx, y + h - 58, s, C_TEXT, FONT_SMALL);
        if (!k)
            snprintf(s, sizeof s, "NOTHING SAVED YET");
        else if (q)
            snprintf(s, sizeof s, "A PASTES KIT %s", kit_label(k - 1));
        else
            snprintf(s, sizeof s, "A PASTES %c", 'A' + k - 1);
        text_c(cx, y + h - 34, s, hue, FONT_SMALL);
    }
}

/* the song page keeps the pattern page's rings: each slot is a small ring whose 15 dots are the voice rows it holds, the
 * one loaded with its sound going round it, and the kits beside them; under them the chains, going round small */
static void draw_song(void)
{
    const int y0 = BODY_Y + 54, rh = 63;
    float lv = vis_level(VIS_MIX);
    gfx_text(14, BODY_Y + 2, "PATTERNS", C_DIM, FONT_SMALL);
    for (int i = 0; i < NSLOT; i++) {
        float cx = 40 + (i % SLOT_ROW) * 50, cy = y0 + (i / SLOT_ROW) * rh;
        int used = song.slot_used[i], sel = sg_cur == i, cur = live.cur_slot == i;
        if (sel)
            gfx_ring(cx, cy, 27, 2.5f, C_ACCENT);
        if (cur && live.playing)
            vis_ring(VIS_MIX, cx, cy, 17.f, 3.f, gfx_mix(C_TEXT, C_ACCENT, lv), 2.5f);
        else
            gfx_ring(cx, cy, 17, cur ? 2.5f : 1.5f, used ? (cur ? C_TEXT : C_DIM) : C_LINE);
        char l[2] = {(char)('A' + i), 0};
        text_c((int)cx, (int)cy - gfx_font_h(FONT_LARGE) / 2, l, used ? C_TEXT : C_LINE, FONT_LARGE);
        if (!used)
            continue;
        for (int v = 0; v < NV; v++)
            for (int r = 0; r < NROW; r++) {
                float a = -1.5707963f + 6.2831853f * (v * NROW + r) / (NV * NROW);
                int on = song.slot_cell[i][v][r].on && !song.slot_mute[i][v];
                float d = on ? 2.2f + (cur && live.playing ? 1.8f * rflash[v][r] : 0.f) : 1.2f;
                gfx_disc(cx + 22.f * cosf(a), cy + 22.f * sinf(a), d, on ? vcol[v] : C_DIM);
            }
    }

    /* kits: small rings, one dot per voice sized by its level; the name of the one chosen, or else of the one that plays */
    gfx_text(324, BODY_Y + 2, "KITS", C_DIM, FONT_SMALL);
    int named = sg_on_kit() ? sg_cur - SG_KIT0 : live.cur_kit;
    char kn[KIT_NAME] = "";
    if (named >= 0)
        memcpy(kn, song.kit_name[named], KIT_NAME);
    gfx_text(376, BODY_Y + 2, kn, sg_on_kit() ? C_TEXT : C_DIM, FONT_SMALL);
    for (int i = 0; i < NKIT; i++) {
        float cx = 350 + i % KIT_ROW * 50, cy = y0 + i / KIT_ROW * rh;
        int used = song.kit_used[i], sel = sg_cur == SG_KIT0 + i, cur = live.cur_kit == i;
        if (sel)
            gfx_ring(cx, cy, 27, 2.5f, C_ACCENT);
        gfx_ring(cx, cy, 17, cur ? 2.5f : 1.5f, used ? (cur ? C_TEXT : C_DIM) : C_LINE);
        char l[4];
        snprintf(l, sizeof l, "%d", (i + 1) % 100);
        text_c((int)cx, (int)cy - gfx_font_h(FONT_SMALL) / 2, l, used ? C_TEXT : C_LINE, FONT_SMALL);
        if (!used)
            continue;
        for (int v = 0; v < NV; v++) {
            float a = -1.5707963f + 6.2831853f * v / NV, d = 1.5f + 1.7f * song.kit_vol[i][v] / 100.f;
            if (cur && live.playing)
                d += 2.f * flash[v];
            gfx_disc(cx + 22.f * cosf(a), cy + 22.f * sinf(a), d, song.kit_vol[i][v] ? vcol[v] : C_DIM);
        }
    }

    /* PLAY CHAIN, the songs, and the two chains: A there opens their pop-up */
    const int py = BODY_Y + 280, ph = FOOTER_Y - 6 - py;
    for (int k = 0; k < 3; k++) {
        int x = k == 2 ? 184 : 14, w = k == 2 ? 214 : 164, h = k == 2 ? ph : (ph - 4) / 2, y = py + (k == 1 ? h + 4 : 0);
        int sel = sg_cur == (k == 2 ? SG_CHAIN : k ? SG_SONGS : SG_PLAY);
        gfx_fill(x, y, w, h, sel ? gfx_mix(C_PANEL2, C_ACCENT, 0.18f) : C_PANEL);
        if (sel)
            gfx_rect(x, y, w, h, 2, C_ACCENT);
        if (k == 2) {
            draw_chain(0, x + 57.f, y + h / 2.f, 43.f, 0);
            draw_chain(1, x + 157.f, y + h / 2.f, 43.f, 0);
            continue;
        }
        gfx_text(x + 8, y + 4, k ? "SONGS" : "PLAY CHAIN", sel ? C_ACCENT + 0x303030 : C_DIM, FONT_SMALL);
        char s[SONG_NAME];
        snprintf(s, sizeof s, "%s", !k ? (song.song_mode ? "ON" : "OFF") : song.name[0] ? song.name : "NO NAME YET");
        for (int e = (int)strlen(s); e > 0 && gfx_text_w(s, FONT_SMALL) > w - 16;)
            s[--e] = 0;
        gfx_text(x + 8, y + h - 27, s, k ? (song.name[0] ? C_TEXT : C_DIM) : song.song_mode ? C_PLAY : C_TEXT, FONT_SMALL);
    }

    /* the MIDI clock over USB, over Wi-Fi sync: LINK while
     * Bricks follow this one (or it follows one); the mode blue while
     * following a clock, green while sending one */
    for (int k = 0; k < 2; k++) {
        int x = 404, y = py + k * 29, w = 222, h = 26, sel = sg_cur == (k ? SG_START : SG_MIDI);
        gfx_fill(x, y, w, h, sel ? gfx_mix(C_PANEL2, C_ACCENT, 0.18f) : C_PANEL);
        if (sel)
            gfx_rect(x, y, w, h, 2, C_ACCENT);
        uint32_t lc = sel ? C_ACCENT + 0x303030 : C_DIM;
        if (k) {
            gfx_text(x + 8, y + 3, "START", lc, FONT_SMALL);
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

    /* wifi sync panel */
    {
        const SyncStatus *ss = sync_status();
        int x = 404, y = py + 58, w = 222, h = py + ph - y, sel = sg_cur == SG_SYNC;
        int on = song.sync_mode != SYNC_OFF, linked = ss->leading || ss->following;
        gfx_fill(x, y, w, h, sel ? gfx_mix(C_PANEL2, C_ACCENT, 0.18f) : C_PANEL);
        if (sel)
            gfx_rect(x, y, w, h, 2, C_ACCENT);
        gfx_text(x + 8, y + 4, "WIFI SYNC", sel ? C_ACCENT + 0x303030 : C_DIM, FONT_SMALL);
        const char *mode = sync_mode_names[song.sync_mode];
        gfx_text(x + w - 8 - gfx_text_w(mode, FONT_SMALL), y + 4, mode, on ? 0x50aaff : C_TEXT, FONT_SMALL);
        char st[40];
        if (!on)
            snprintf(st, sizeof st, "TEMPO WITH OTHER HI5S");
        else if (ss->following)
            snprintf(st, sizeof st, "FOLLOWS %d PEER%s %+dms", ss->peers, ss->peers == 1 ? "" : "S",
                     (int)ss->offset_ms);
        else if (ss->leading)
            snprintf(st, sizeof st, "LEADING  %d PEER%s", ss->peers, ss->peers == 1 ? "" : "S");
        else
            snprintf(st, sizeof st, "NO PEERS YET");
        gfx_text(x + 8, y + h - 24, st, linked ? C_TEXT : C_DIM, FONT_SMALL);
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

uint32_t *page_fb;
void ui_draw(uint32_t *fb)
{
    page_fb = fb;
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
    draw_chainpop();
    draw_songs();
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
