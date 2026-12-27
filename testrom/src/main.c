/* MD-Link Adapter Test Software (TSS Studios). A Mega Drive ROM for checking a link adapter on controller port 2:
 *   LINE TEST     one console: each of the six wires on its own (linetest.h; adapter firmware test 10 or later)
 *   LINK TEST     two consoles talking through their adapters (or a link cable)
 *   STRESS TEST   the same while the console gets busier and busier; both consoles run it together
 *   OSCILLOSCOPE  the wires as the console sees them (high or low, not volts)
 *   LAST REPORT   how the last link or stress test went */
#include <genesis.h>
#include "version.h"
#include "art.h"
#include "canvas.h"
#include "port.h"
#include "linetest.h"
#include "linkdbg.h"

enum { S_TITLE, S_LINE, S_DIAGRAM, S_ONE, S_LINK, S_STRESS, S_SCOPE, S_REPORT, S_DROPS };
static const screen_art_t *const ART[] = { &art_title, &art_line, &art_diagram, &art_one, &art_link, &art_stress, &art_scope, &art_report, &art_droplog };
static u8 scr; static u16 pad, pressed, tick; static u8 menu;
static u16 hz(void) { return SYS_isPAL() ? 50 : 60; }
static u32 now_ms(void) { return SYS_isPAL() ? vtimer * 20 : vtimer * 50 / 3; }

static const char *const WN[6] = { "D0", "D1", "D2", "D3", "TR", "TH" };
static const u8 PIN[6] = { 1, 2, 3, 4, 9, 7 }, GP[6] = { 2, 3, 4, 5, 6, 7 }, PICO[6] = { 4, 5, 6, 7, 9, 10 };
static const char *const ROLE[6] = { "data 0", "data 1", "data 2", "data 3", "strobe", "strobe" };

/* ------------------------------------------------------------------ sound: the PSG alone */
static u8 snd_t;
static void snd_off(void) { for (u8 c = 0; c < 4; c++) PSG_setEnvelope(c, 15); }
static void beep(u16 f, u8 t) { PSG_setFrequency(0, f); PSG_setEnvelope(0, 3); snd_t = t; }
static void snd_frame(void) { if (snd_t && !--snd_t) PSG_setEnvelope(0, 15); }

/* ------------------------------------------------------------------ the screens */
static void sprites(const s16 (*at)[4], u8 marks, u8 green)  /* red box and name tag on every wire in marks; a green box */
{
    u16 n = 0;
    if (at) for (u8 i = 0; i < 6; i++) {
        if ((marks >> i) & 1) {
            if ((tick & 31) < 24) VDP_setSpriteFull(n, at[i][0], at[i][1], SPRITE_SIZE(3, 3), TILE_ATTR_FULL(PAL1, 1, 0, 0, VR_SPR), n + 1), n++;
            VDP_setSpriteFull(n, at[i][2], at[i][3], SPRITE_SIZE(3, 2), TILE_ATTR_FULL(PAL1, 1, 0, 0, VR_SPR + 18 + i * 6), n + 1); n++;
        } else if (green == i + 1) { VDP_setSpriteFull(n, at[i][0], at[i][1], SPRITE_SIZE(3, 3), TILE_ATTR_FULL(PAL0, 1, 0, 0, VR_SPR + 9), n + 1); n++; }
    }
    if (!n) { VDP_setSpriteFull(0, -32, -32, SPRITE_SIZE(1, 1), 0, 0); n = 1; }
    VDP_setSpriteLink(n - 1, 0);
    VDP_updateSprites(n, DMA_QUEUE);
}
static bool was_good;                                   /* LINE TEST: the wide word GOOD is up */
static void show(u8 s)
{
    was_good = FALSE;
    static u16 row[40];
    const screen_art_t *a = ART[s];
    scr = s; tick = 0;
    VDP_setEnable(FALSE);
    VDP_loadTileData(a->tiles, VR_BG, a->n, DMA);
    for (u16 y = 0; y < 28; y++) {
        for (u16 x = 0; x < 40; x++) row[x] = a->map[y * 40 + x] + VR_BG;
        VDP_setTileMapDataRow(BG_B, row, y, 0, 40, CPU);
    }
    cv_reset();
    sprites(NULL, 0, 0);
    VDP_setEnable(TRUE);
}

/* ------------------------------------------------------------------ LINE TEST's engine: under the title, LINE TEST and the scope */
static lines_t lnt; static bool blocked; static u8 pulling, missed;     /* missed: the wires whose last try got no answer */
static void lines_begin(u8 only) { link_stop(&lk); port_pull(0); pulling = 0; lines_only(&lnt, only); missed = 0; blocked = port_device(); }
static void lines_step(void)
{
    static u8 wait;
    if (++wait >= 60 && !pulling && (blocked || lnt.step == 0 || lnt.step == 8)) { wait = 0; blocked = port_device(); if (blocked) lines_only(&lnt, lnt.only); }
    if (blocked) { pulling = 0; port_pull(0); return; }
    const u8 w = lnt.line; const u16 t0 = lnt.r[w].tries, k0 = lnt.r[w].ok;
    pulling = lines_frame(&lnt, now_ms(), port_six());
    port_pull(pulling);
    if (lnt.r[w].tries != t0) { if (lnt.r[w].ok != k0) missed &= ~(1 << w); else missed |= 1 << w; }
}
static u8 lines_bad(void) { u8 m = 0; for (u8 i = 0; i < 6; i++) if (lnt.r[i].res > LR_OK) m |= 1 << i; return m; }

/* ------------------------------------------------------------------ traces: a column of 8 dots is 12 (title: 6) tiles, one DMA */
#define DOTS 288
static u8 tv[DOTS], to[DOTS];                          /* each dot: the six wires (1 high); the ones we pulled ourselves */
static u32 tt[36][6][2][8];
static u32 rep8(u8 c) { u32 l = c; l |= l << 4; l |= l << 8; return l | l << 16; }
static const u8 TCOL[6] = { 5, 5, 5, 5, 3, 4 };        /* the third palette */
static u8 t_red;                                       /* wires drawn red */
static void trace_col(u16 c, u16 upto, bool tall)      /* dots c*8.. ; nothing from dot upto on */
{
    for (u8 n = 0; n < 6; n++) {
        const u8 b = 1 << n; const u32 col = rep8((t_red & b) ? 7 : TCOL[n]), white = rep8(6);
        u32 hi = 0, lo = 0, ed = 0, own = 0;
        for (u16 k = 0, i = c * 8; k < 8; k++, i++) {
            hi <<= 4; lo <<= 4; ed <<= 4; own <<= 4;
            if (i >= upto) continue;
            if (tv[i] & b) hi |= 15; else lo |= 15;
            if (i && ((tv[i] ^ tv[i - 1]) & b)) { ed |= 15; if ((to[i] | to[i - 1]) & b) own |= 15; }
            if (to[i] & b) own |= 15;
        }
        const u32 ink = (own & white) | (~own & col), H = (hi | ed) & ink, E = ed & ink, L = (lo | ed) & ink;
        u32 *t = tt[c][tall ? n : n >> 1][tall ? 0 : n & 1];
        if (tall) { t[0] = 0; t[1] = H; for (u8 r = 2; r < 14; r++) t[r] = E; t[14] = L; t[15] = 0; }
        else { t[0] = H; for (u8 r = 1; r < 7; r++) t[r] = E; t[7] = L; }
    }
    const u16 per = tall ? 12 : 6;
    VDP_loadTileData(&tt[c][0][0][0], VR_TR + c * per, per, DMA_QUEUE);
}
static void trace_map(bool tall)
{
    memset(tt, 0, sizeof tt);
    VDP_fillTileData(0, VR_TR, 34 * 12, TRUE);
    for (u16 c = 0; c < (tall ? 34 : 36); c++) for (u8 n = 0; n < 6; n++) {
        if (tall) for (u8 r = 0; r < 2; r++) VDP_setTileMapXY(BG_A, TILE_ATTR_FULL(PAL2, 0, 0, 0, VR_TR + c * 12 + n * 2 + r), 4 + c, 4 + n * 3 + r);
        else if (4 + c < 11 || 4 + c >= 30) VDP_setTileMapXY(BG_A, TILE_ATTR_FULL(PAL2, 0, 0, 0, VR_TR + c * 6 + n), 4 + c, 13 + n * 2);
    }
}
static u16 sw;                                         /* the sweep: one dot a frame, left to right, over and over */
static void sweep_begin(bool tall) { sw = 0; t_red = 0; memset(tv, 0x3F, sizeof tv); memset(to, 0, sizeof to); trace_map(tall); }
static void sweep(u16 dots, bool tall, u8 v, u8 own)
{
    tv[sw] = v; to[sw] = own;
    trace_col(sw >> 3, sw + 1, tall);
    const u16 next = (sw >> 3) + 1;                    /* a gap in front of it */
    if ((sw & 7) == 0 && next < dots >> 3) trace_col(next, 0, tall);
    if (++sw >= dots) sw = 0;
}

/* ------------------------------------------------------------------ the title */
static const char *const MENU[5] = { "LINE TEST", "LINK TEST", "STRESS TEST", "OSCILLOSCOPE", "LAST REPORT" };
static void title_open(void)
{
    link_stop(&lk); port_open(); snd_off(); ld.off = TRUE;
    show(S_TITLE);
    lines_begin(0);
    sweep_begin(FALSE);
}
static void title_draw(void)
{
    for (u8 i = 0; i < 5; i++) { cv_text(13, 115 + i * 12, i == menu ? ">" : " ", 1, C_WHITE); cv_text(15, 115 + i * 12, MENU[i], 12, i == menu ? C_WHITE : C_MENU); }
    cv_centre(88, blocked ? "UNPLUG THE PAD FROM PORT 2" : "", 28, C_AMB);
}

/* ------------------------------------------------------------------ LINE TEST */
static u8 one;                                         /* the wire on the ONE WIRE screen */
static const char *res_word(u8 i, char *b)
{
    switch (lnt.r[i].res) {
    case LR_OK: return "OK"; case LR_DEAD: return "NO ANSWER"; case LR_LOOSE: return "LOOSE"; case LR_STUCK: return "STUCK LOW";
    case LR_CROSSED: sprintf(b, "SWAP %s", WN[lnt.r[i].other]); return b;
    case LR_JOINED: sprintf(b, "JOINED %s", WN[lnt.r[i].other]); return b;
    default: return "...";
    }
}
static void line_draw(void)
{
    char b[16], c[12]; u8 seen = 0, good = 0, dead = 0, bads = 0, worst = 0xFF;
    for (u8 i = 0; i < 6; i++) {
        const u8 r = lnt.r[i].res;
        if (r) seen++; if (r == LR_OK) good++; if (r == LR_DEAD) dead++;
        if (r > LR_OK) { bads++; if (worst == 0xFF) worst = i; }
        cv_text(21, 130 + i * 11, res_word(i, b), 9, r == LR_OK ? C_OK : r == LR_LOOSE ? C_AMB : r ? C_BAD : C_DIM);
        sprintf(c, "%u/%u", lnt.r[i].ok, lnt.r[i].tries); cv_right(38, 130 + i * 11, c, 7, C_WHITE);
    }
    const char *h = "", *l1 = "", *l2 = "", *l3 = "", *big = ""; u16 hc = C_BAD; char b1[12], b2[12], b3[18];
    if (blocked) { hc = C_AMB; h = "PAD IN PORT 2:"; l3 = "UNPLUG IT"; }
    else if (seen < 6) { hc = C_AMB; h = "TESTING..."; }
    else if (good == 6) { hc = C_OK; h = "ALL SIX WIRES"; big = "GOOD"; }
    else if (dead == 6) { h = "NO ADAPTER"; l3 = "IS IT POWERED?"; }
    else {
        const u8 r = lnt.r[worst].res;
        h = r == LR_DEAD ? "BROKEN WIRE:" : r == LR_LOOSE ? "LOOSE WIRE:" : r == LR_CROSSED ? "SWAPPED WIRES:" : r == LR_JOINED ? "WIRES TOUCH:" : "STUCK LOW:";
        if (r == LR_LOOSE) hc = C_AMB;
        big = WN[worst];
        sprintf(b1, "HOLE %u", PIN[worst]); sprintf(b2, "HV%u LV%u", worst + 1, worst + 1); sprintf(b3, "PICO GP%u PIN %u", GP[worst], PICO[worst]);
        if (r == LR_CROSSED || r == LR_JOINED) {
            const u8 o = lnt.r[worst].other;
            sprintf(b1, "AND %s", WN[o]); sprintf(b2, "HOLES %u+%u", PIN[worst], PIN[o]); sprintf(b3, "HV%u AND HV%u", worst + 1, o + 1); bads = bads > 2 ? 2 : 1;
        }
        l1 = b1; l2 = b2; l3 = b3;
    }
    cv_text(23, 52, h, 14, hc);
    const bool all = good == 6 && !blocked;
    if (all != was_good) { if (was_good) cv_fill(216, 66, 88, 16, 0); was_good = all; }     /* the wide word GOOD goes first */
    if (all) { cv_text(28, 66, "", 9, C_WHITE); cv_text(28, 76, "", 9, C_WHITE); cv_big(23, 66, big, 4, C_OK); }
    else { cv_big(23, 66, big, 2, C_WHITE); cv_text(28, 66, l1, 9, C_WHITE); cv_text(28, 76, l2, 9, C_WHITE); }
    cv_text(23, 90, l3, 15, C_WHITE);
    cv_text(23, 100, dead == 6 && !blocked ? "NEW FIRMWARE?" : bads > 1 && dead < 6 ? "AND MORE BELOW" : "", 15, bads > 1 && dead < 6 ? C_BAD : C_WHITE);
    sprites(art_hole_a, lines_bad(), 0);
}
static void one_open(void) { show(S_ONE); lines_begin(one + 1); }
static void one_draw(void)
{
    char b[18];
    cv_big(23, 54, WN[one], 2, C_LITE);
    sprintf(b, "HOLE %u", PIN[one]); cv_text(28, 54, b, 8, C_WHITE);
    cv_text(28, 64, ROLE[one], 8, C_DIM);
    sprintf(b, "HV%u - LV%u", one + 1, one + 1); cv_text(23, 82, b, 12, C_WHITE);
    sprintf(b, "PICO GP%u PIN %u", GP[one], PICO[one]); cv_text(23, 94, b, 15, C_WHITE);
    const bool on = lnt.hist & 1, any = lnt.hist_n != 0;
    cv_big(10, 131, blocked ? "PAD: PORT2" : !any ? " TESTING  " : on ? " CONTACT  " : "NO CONTACT", 10, blocked || !any ? C_AMB : on ? C_OK : C_BAD);
    if (lnt.news) {
        for (u8 i = 0; i < 24; i++) {
            const bool have = i < lnt.hist_n, o = (lnt.hist >> i) & 1;
            cv_fill(64 + i * 8, 150, 7, 10, have && o ? C_OK : 0);
            cv_fill(64 + i * 8, 160, 7, 6, have ? (o ? C_OK : C_BAD) : 0);
        }
        if (lnt.news == 1) beep(1400, 2);
        lnt.news = 0;
    }
    sprites(art_hole_a, any && !on ? 1 << one : 0, one + 1);
}

/* ------------------------------------------------------------------ the exchange under LINK TEST, STRESS TEST and the scope's link view */
#define PKT 24
#define ST_DONE 8                                      /* x_stage once the stress test is over: its result stays */
#define ST_FORCED 7                                    /* the stress test's stage that drops the link on purpose */
static bool host = TRUE;
static u32 x_sent, x_got, x_wrong, x_expect, x_bytes0, x_speed; static u8 x_tick, x_stage, x_peer; static bool x_first, x_bye, x_up;
/* Over Wi-Fi a message from the test before can still be on its way when the next one starts (the other adapter keeps it).
 * So every run has a number: b[6] mine, b[7] the one I've heard from you; a message that doesn't carry my own number
 * back isn't for this run, and only tells me yours. */
static u8 x_id, x_yours, x_from; static bool x_again, x_anew, x_runs;   /* the other one came back with a new run (and for the stress test to see); it's at the stress test too */
static u8 x_chk; static u32 x_back;                 /* reconnects, up to the other one saying goodbye */
static void x_begin(u8 stage)
{
    link_stop(&lk); port_pull(0);
    blocked = port_device();
    x_id = (u8)(x_id + 1 + (getSubTick() & 0x3F)); if (!x_id) x_id = 1;
    x_yours = x_from = 0; x_again = x_anew = x_runs = FALSE;
    x_back = x_sent = x_got = x_wrong = x_expect = x_bytes0 = x_speed = 0; x_tick = 0; x_first = TRUE; x_bye = x_up = FALSE; x_stage = stage; x_peer = 0;
    lk.frames_bad = lk.resyncs = lk.bytes = lk.moves = 0;
    ld_clear();
    if (!blocked) link_start(&lk, host);
}
static void x_packet(u8 *b, u8 kind)
{
    b[0] = (u8)(x_sent >> 24); b[1] = (u8)(x_sent >> 16); b[2] = (u8)(x_sent >> 8); b[3] = (u8)x_sent; b[4] = x_stage; b[5] = kind;
    b[6] = x_id; b[7] = x_yours;
    for (u8 i = 8; i < PKT; i++) b[i] = (u8)(x_sent * 31 + i * 7);
}
static void x_frame(void)
{
    u8 b[LINK_MAX]; int n;
    if (lk.state != LK_RUN && ++x_chk >= 60) {
        x_chk = 0;
        const bool d = port_device();
        if (d != blocked) { blocked = d; if (d) link_stop(&lk); else link_start(&lk, host); }
    }
    if (blocked) return;
    link_frame(&lk);
    if (link_connected(&lk)) {
        if (!x_up) { x_up = TRUE; ld_clear(); lk.frames_bad = lk.resyncs = 0; }      /* the clock starts at the first hello */
        while ((n = link_recv(&lk, b)) >= 0) {
            const u32 k = (u32)b[0] << 24 | (u32)b[1] << 16 | (u32)b[2] << 8 | b[3];
            bool ok = n == PKT && (b[5] == 0x5A || b[5] == 0x5B);
            for (u8 i = 8; ok && i < PKT; i++) ok = b[i] == (u8)(k * 31 + i * 7);
            if (ok) { x_yours = b[6]; if (b[7] != x_id) continue; if (x_from != b[6]) { if (x_from) x_again = TRUE; x_from = b[6]; x_first = TRUE; x_runs = FALSE; } }
            /* a message on its way when the link is cut on purpose (the stress test's last stage) is allowed to go missing */
            const bool forced = (x_stage != 0xFF && x_stage >= ST_FORCED) || (ok && b[4] != 0xFF && b[4] >= ST_FORCED);
            if (!ok || (!x_first && !forced && k != x_expect)) x_wrong++;
            x_first = FALSE; x_expect = k + 1; x_got++;
            if (ok) { x_peer = b[4]; if (x_peer < ST_DONE) x_runs = TRUE; if (b[5] == 0x5B && !x_bye) { x_bye = TRUE; if (!ld.off) ld_keep(0, &lk); } }
        }
        if (link_can_send(&lk)) {
            x_packet(b, 0x5A);
            if (link_send(&lk, b, PKT)) x_sent++;
        }
    }
    if (x_again && x_stage != ST_DONE) {                  /* the count starts afresh for its new run */
        x_anew = TRUE;
        x_got = x_wrong = 0; x_bye = FALSE; ld_clear(); lk.frames_bad = lk.resyncs = 0;
    }
    x_again = FALSE;
    if (!x_bye) x_back = lk.resyncs;
    if (++x_tick >= hz()) { x_tick = 0; x_speed = lk.bytes - x_bytes0; x_bytes0 = lk.bytes; }
}
/* leaving: tell the other console, so it doesn't count our going as a drop */
static struct { u8 kind; u32 wrong; bool forced; u8 stages; } rep;     /* 0 nothing yet, 1 link test, 2 stress test */
static void x_leave(u8 kind)
{
    if (x_up && !ld.off) ld_keep(0, &lk);
    if (x_up) { rep.kind = kind; rep.wrong = x_wrong; }
    if (link_connected(&lk)) {
        u8 b[PKT], after = 0; bool said = FALSE;
        for (u8 t = 0; t < 20 && link_connected(&lk); t++) {
            link_frame(&lk);
            u8 r[LINK_MAX]; while (link_recv(&lk, r) >= 0) ;
            if (!said && link_can_send(&lk)) {
                x_packet(b, 0x5B);
                said = link_send(&lk, b, PKT);
            } else if (said && (!lk.out_wait || ++after > 6)) break;
            port_vblank();
        }
    }
    link_stop(&lk); port_pull(0);
}

/* ------------------------------------------------------------------ LINK TEST */
static void link_open(void) { show(S_LINK); x_begin(0xFF); }
static void num(u16 end, s16 y, u32 v, u16 w, u16 c) { char b[12]; sprintf(b, "%lu", v); cv_right(end, y, b, w, c); }
static void link_draw(void)
{
    if (tick >= 2 && (tick & 3)) return;
    const bool on = link_connected(&lk);
    const char *s = blocked ? "UNPLUG THE PAD" : x_bye && !on ? "OTHER ONE LEFT" : on ? "CONNECTED" : lk.state == LK_RUN ? "STARTING" : lk.state == LK_READY || lk.state == LK_QUIET ? "FOUND IT..." : "WAITING...";
    cv_centre(76, s, 14, on ? C_OK : C_AMB);
    for (u8 i = 0; i < 16; i++) cv_fill(97 + i * 8, 66, 5, 4, !on ? C_GRID : ((i - (tick >> 2)) & 3) ? C_OK : C_WHITE);
    cv_centre(98, host ? "THIS CONSOLE IS  < HOST >" : "THIS CONSOLE IS  < JOIN >", 26, C_LITE);
    num(19, 118, x_sent, 8, C_WHITE); num(37, 118, x_got, 7, C_WHITE);
    num(19, 132, x_wrong, 6, x_wrong ? C_BAD : C_WHITE); num(37, 132, lk.frames_bad, 5, lk.frames_bad ? C_BAD : C_WHITE);
    num(19, 146, x_back, 5, x_back ? C_AMB : C_WHITE); num(37, 146, x_speed, 6, C_WHITE);
    const u8 v = port_six();
    for (u8 i = 0; i < 6; i++) cv_fill(99 + i * 36, 164, 6, 6, (v >> i) & 1 ? C_OK : C_GRID);
    cv_centre(180, on ? "" : "ONE HOST, ONE JOIN", 18, C_DIM);
}

/* ------------------------------------------------------------------ STRESS TEST */
typedef struct { const char *name; u8 secs, sound, busy; u16 burn; u8 stop; } stage_t;
static const stage_t ST[] = {
    { "LINK ONLY",    10, 0, 0,   0,  0 }, { "SOUND",        10, 1, 0,   0,  0 }, { "BUSY SCREEN",  15, 1, 1,   0,  0 },
    { "+100% WORK",   20, 1, 1, 100,  0 }, { "+200% WORK",   20, 1, 1, 200,  0 }, { "+400% WORK",   20, 1, 1, 400,  0 },
    { "LONG PAUSES",  15, 1, 0,   0, 12 }, { "FORCED DROPS", 30, 0, 0,   0, 50 },
};
#define ST_N ST_DONE
static struct { u16 load, gap, drops; bool done; } sr[ST_N];
static u8 sst; static bool srun, sdone; static u32 st_t0, st_stopped; static u16 st_drop0; static volatile u32 burnt;
static void stage_begin(u8 n) { sst = n; x_stage = n; st_t0 = st_stopped = vtimer; st_drop0 = ld.ndrop; ld_stage(n); if (!ST[n].sound) snd_off(); }
static void stage_end(void)
{
    const u32 t = ld.frames ? ld.work_sum / ld.frames : 0;
    sr[sst].load = ld_pct(t); sr[sst].gap = ld.gap; sr[sst].drops = ld.ndrop - st_drop0; sr[sst].done = TRUE;
}
static void stress_open(void)
{
    show(S_STRESS); memset(sr, 0, sizeof sr); srun = sdone = FALSE; sst = 0;
    x_begin(0);
}
static void busy_screen(bool on)                       /* a game's load: 40 moving sprites and 3 KB of tiles a frame */
{
    static bool was;
    if (on) {
        for (u8 i = 0; i < 40; i++) {
            const u16 a = tick * (2 + (i & 3)) + i * 41;
            VDP_setSpriteFull(i, (s16)((a >> 1) % 336) - 8, (i & 1) ? 23 + (i % 5) : 196 - (i % 4) + ((a >> 4) & 3), SPRITE_SIZE(1, 1), TILE_ATTR_FULL(PAL0, 0, 0, 0, VR_TR), i == 39 ? 0 : i + 1);
        }
        VDP_updateSprites(40, DMA_QUEUE);
        VDP_loadTileData(art_title.tiles, VR_TR + 100, 96, DMA_QUEUE);
    } else if (was) sprites(NULL, 0, 0);
    was = on;
}
static void tune(void)                                 /* a little three-part pattern, a new note every 8 frames */
{
    static const u16 N[8] = { 262, 330, 392, 523, 440, 349, 294, 392 };
    const u16 k = tick >> 3;
    if (tick & 7) { if ((tick & 7) == 5) PSG_setEnvelope(1, 11); return; }
    PSG_setFrequency(1, N[k & 7]); PSG_setEnvelope(1, 7);
    PSG_setFrequency(2, N[(k >> 2) & 7] >> 1); PSG_setEnvelope(2, 9);
}
static void stress_leave(void) { x_leave(2); snd_off(); busy_screen(FALSE); }
static void stress_frame(void)
{
    x_frame();
    if (x_anew) { x_anew = FALSE; show(S_STRESS); memset(sr, 0, sizeof sr); srun = FALSE; sst = 0; x_stage = 0; snd_off(); }
    if (!srun && !sdone && x_up && x_runs) { srun = TRUE; stage_begin(0); }
    if (!srun) { busy_screen(FALSE); return; }
    if (!sdone && !host && x_runs && x_peer > sst && x_peer != 0xFF) {
        stage_end();
        if (x_peer >= ST_N) sdone = TRUE; else stage_begin(x_peer);
    }
    const stage_t *s = &ST[sst];
    const u32 t = vtimer - st_t0;
    if (!sdone && t >= (u32)(s->secs + (host ? 0 : 8)) * hz()) {      /* the joiner by itself only if it can't hear the host */
        stage_end();
        if (sst + 1 >= ST_N) { sdone = TRUE; x_stage = ST_N; } else stage_begin(sst + 1);
        return;
    }
    if (sdone) {
        if (!ld.off) { ld_keep(0, &lk); rep.kind = 2; rep.wrong = x_wrong; rep.forced = TRUE; snd_off(); x_stage = ST_N; beep(880, 12); }
        busy_screen(FALSE);
        return;
    }
    if (s->sound) tune();
    busy_screen(s->busy);
    if (s->burn) { const u32 t0 = getSubTick(), want = (u32)s->burn * (SYS_isPAL() ? 1536 : 1280) / 100; while (getSubTick() - t0 < want) burnt = burnt * 5 + 1; }
    if (s->stop && t > hz() && vtimer - st_stopped > (s->stop > 30 ? 6 : 1) * hz() && (s->stop <= 30 || host)) {
        const u32 v = vtimer; while (vtimer - v < s->stop) ;
        st_stopped = vtimer;
    }
}
static bool stress_ok(void) { for (u8 i = 0; i < ST_FORCED; i++) if (!sr[i].done || sr[i].drops) return FALSE; return !rep.wrong; }
static void stress_draw(void)
{
    static u8 drawn[ST_N];                             /* 1 waiting, 2 running, 3 finished. sprintf is slow: a finished row once */
    char b[12];
    if (tick < 2) memset(drawn, 0, sizeof drawn);
    for (u8 i = 0; i < ST_N; i++) {
        const s16 y = 66 + i * 12; const bool now = srun && !sdone && i == sst;
        const u8 st = sr[i].done ? 3 : now ? 2 : 1;
        if (drawn[i] == st && (st != 2 || (tick & 15))) continue;
        drawn[i] = st;
        cv_text(3, y, ST[i].name, 12, now ? C_AMB : sr[i].done ? C_WHITE : C_DIM);
        if (sr[i].done) {
            const bool forced = i == ST_FORCED, bad = !forced && sr[i].drops;
            sprintf(b, "%u", sr[i].load); strcat(b, "%"); cv_right(23, y, b, 7, C_WHITE);
            sprintf(b, "%u", sr[i].gap); cv_right(31, y, b, 7, C_WHITE);
            sprintf(b, "%u", sr[i].drops); cv_right(36, y, b, 4, bad ? C_BAD : forced ? C_LITE : C_OK);
        } else if (now) {
            sprintf(b, "%u", ld_pct(ld.work)); strcat(b, "%"); cv_right(23, y, b, 7, C_AMB);
            sprintf(b, "%u", ld.gap); cv_right(31, y, b, 7, C_AMB); sprintf(b, "%u", ld.ndrop - st_drop0); cv_right(36, y, b, 4, C_AMB);
        }
    }
    if (tick >= 2 && (tick & 7) != 4) return;
    u32 all = 0, got = 0;
    for (u8 i = 0; i < ST_N; i++) { all += ST[i].secs; if (sr[i].done) got += ST[i].secs; }
    if (srun && !sdone) { const u32 t = (vtimer - st_t0) / hz(); got += t > ST[sst].secs ? ST[sst].secs : t; }
    static u16 bar; const u16 w = (u16)(got * 266 / all);
    if (tick < 2) bar = 0;
    if (w > bar) { cv_fill(27 + bar, 168, w - bar, 5, C_OK); bar = w; }
    const char *m = blocked ? "UNPLUG THE PAD FROM PORT 2" : sdone ? (stress_ok() ? "PASSED" : "FAILED: SEE LAST REPORT") : !srun ? (host ? "< HOST >  START IT ON BOTH" : "< JOIN >  START IT ON BOTH") : link_connected(&lk) ? "BOTH CONSOLES RUN IT TOGETHER" : sst == ST_N - 1 ? "DROPPED ON PURPOSE" : "LINK LOST - TRYING AGAIN";
    cv_centre(181, m, 30, blocked || (!srun && !sdone) ? C_AMB : sdone ? (stress_ok() ? C_OK : C_BAD) : C_DIM);
}

/* ------------------------------------------------------------------ OSCILLOSCOPE */
static u8 v_link, v_speed, v_trig = 6; static bool frozen, sc_have; static u8 sc_col;
static const u8 LOOKS[2] = { 1, 2 };                   /* the line view: a burst's looks to a dot */
static void scope_begin(void)
{
    frozen = FALSE; sc_have = FALSE; sc_col = 34; log_state = LOG_OFF; t_red = 0;
    if (v_link) x_begin(0xFF); else lines_begin(0);
    sweep_begin(TRUE);
}
static void scope_open(void) { show(S_SCOPE); v_speed = 0; scope_begin(); }
static u8 trig_mask(void) { return v_trig == 6 ? 0x3F : 1 << v_trig; }
static const u8 TICKS[3] = { 1, 4, 16 };               /* the link view: sub-ticks (13 us) to a dot */
static void scope_dots(void)                           /* the recording into dots, at this speed; the trigger at dot 16 */
{
    u16 k = 0;
    if (v_link) {
        const u8 m = TICKS[v_speed]; u8 v = ev_v[0], o = ev_own[0];
        k = 1;
        for (u16 i = 0; i < 272; i++) {
            const u8 was = i ? tv[i - 1] : v; u8 show = v;
            const s16 t = ((s16)i - 16) * m;
            while (k < ev_n && t >= 0 && ev_t[k] < (u16)t + m) {     /* a change that came and went inside one dot shows too */
                o |= ev_own[k]; show = ev_v[k] ^ ((v ^ was) & (ev_v[k] ^ v)); v = ev_v[k]; k++;
                if (k < ev_n && ev_t[k] < (u16)t + m) show = v; else o = ev_own[k - 1];
            }
            tv[i] = show; to[i] = o;
        }
    } else {
        const u8 st = LOOKS[v_speed - 1];
        for (u16 i = 0; i < 272; i++) {
            u8 v = cap[k]; const u8 was = i ? tv[i - 1] : v;
            for (u8 j = 1; j < st; j++) { const u8 ch = (u8)(cap[k + j] ^ v) & (u8)~(v ^ was); v ^= ch; }
            k += st; tv[i] = v; to[i] = 0;
        }
    }
    sc_col = 0;
}
static void scope_frame(void)
{
    if (v_link) {
        x_frame();
        if (frozen) return;
        if (log_state == LOG_DONE && sc_col >= 34) {
            scope_dots(); sc_have = TRUE; log_state = LOG_OFF;
        } else if (log_state == LOG_OFF && sc_col >= 34 && (tick & 31) == 0 && link_connected(&lk)) log_arm(trig_mask());
        return;
    }
    const u8 v = port_six(), own = pulling;
    if (frozen && v_speed == 0) return;
    lines_step();
    t_red = missed;
    if (v_speed == 0) { sweep(272, TRUE, v, own); return; }
}
/* the zoomed-in LINE VIEW: the answer comes 20 ms after we let go, so the frame after that one starts by waiting for it
 * (before anything else is done, or at 50 Hz it would be too late) */
static void scope_catch(void)
{
    if (v_link || !v_speed || frozen || blocked || lnt.step != 4 || (v_trig != 6 && v_trig != lnt.line)) return;
    const u32 d = now_ms() - lnt.let_go;
    if (d >= 10 && d < 30 && port_burst(0x3F, 16)) { scope_dots(); sc_have = TRUE; }
}
static void scope_draw(void)
{
    char b[28];
    if (sc_col < 34 && (v_link || v_speed)) for (u8 k = 0; k < 6 && sc_col < 34; k++) trace_col(sc_col++, 272, TRUE);
    cv_text(1, 177, v_link ? "LINK VIEW" : "LINE VIEW", 10, C_LITE);
    if (!v_link && !v_speed) sprintf(b, "%u mS A SQUARE", SYS_isPAL() ? 320 : 267);
    else if (!sc_have) strcpy(b, "- uS A SQUARE");
    else if (v_link) strcpy(b, v_speed == 0 ? "208 uS A SQUARE" : v_speed == 1 ? "833 uS A SQUARE" : "3.3 mS A SQUARE");
    else sprintf(b, "%u uS A SQUARE", 25 * LOOKS[v_speed - 1]);
    cv_text(12, 177, b, 15, C_LITE);
    cv_right(39, 177, frozen ? "FROZEN" : "LIVE", 7, frozen ? C_AMB : C_OK);
    if (!v_link && !v_speed) strcpy(b, "TRIGGER: NOT USED HERE"); else sprintf(b, "TRIGGER: %s", v_trig == 6 ? "ANY WIRE" : WN[v_trig]);
    cv_text(1, 190, b, 23, C_DIM);
    cv_right(39, 190, blocked ? "PAD IN PORT 2" : !v_link ? "" : link_connected(&lk) ? (host ? "HOST: LINKED" : "JOIN: LINKED") : host ? "HOST: NO LINK" : "JOIN: NO LINK", 13, blocked || !link_connected(&lk) ? C_AMB : C_DIM);
    cv_text(4, 23, "WHITE: CONSOLE  COLOUR: ADAPTER", 32, C_WHITE);
    if (!v_link) for (u8 i = 0; i < 6; i++) cv_text(28, 48 + i * 24, !((missed >> i) & 1) ? "" : lnt.r[i].res == LR_STUCK ? "STUCK LOW" : lnt.r[i].res == LR_JOINED ? "JOINED" : lnt.r[i].res == LR_CROSSED ? "SWAPPED" : "NO ANSWER", 9, C_BAD);
}

/* ------------------------------------------------------------------ LAST REPORT */
static void report_draw(void)
{
    char b[24]; const ld_t *d = &ld_last;
    const u16 real = rep.kind == 2 ? ({ u16 n = 0; for (u8 i = 0; i < ST_N - 1; i++) n += sr[i].drops; n; }) : d->ndrop;
    const bool ok = rep.kind == 2 ? rep.forced && stress_ok() : !d->ndrop && !d->bad && !rep.wrong;
    if (!rep.kind) { cv_big(10, 54, "NO TEST YET", 11, C_AMB); return; }
    cv_big(13, 54, ok ? "PASSED" : rep.kind == 2 && !rep.forced && !real ? "STOPPED" : "FAILED", 7, ok ? C_OK : rep.kind == 2 && !rep.forced && !real ? C_AMB : C_BAD);
    const u32 s = (d->t1 - d->t0) / hz();
    sprintf(b, "%lu:%02lu", s / 60, s % 60); cv_right(37, 82, b, 15, C_WHITE);
    if (rep.kind == 2 && d->ndrop != real) sprintf(b, "%u + %u FORCED", real, d->ndrop - real); else sprintf(b, "%u", d->ndrop);
    cv_right(37, 96, b, 15, real ? C_BAD : C_WHITE);
    u16 gap = d->gap; if (rep.kind == 2) { gap = 0; for (u8 i = 0; i < ST_N - 1; i++) if (sr[i].gap > gap) gap = sr[i].gap; }
    sprintf(b, "%u OF %u FRAMES", gap, LINK_TIMEOUT); cv_right(37, 110, b, 15, C_WHITE);
    sprintf(b, "%lu", d->glitch + d->unsteady); cv_right(37, 124, b, 15, C_WHITE);
    sprintf(b, "%u", d->bad); cv_right(37, 138, b, 15, d->bad ? C_BAD : C_WHITE);
    sprintf(b, "%lu", rep.wrong); cv_right(37, 152, b, 15, rep.wrong ? C_BAD : C_WHITE);
    u16 busy = ld_pct(d->work_max); if (rep.kind == 2) { busy = 0; for (u8 i = 0; i < ST_N; i++) if (sr[i].load > busy) busy = sr[i].load; }
    sprintf(b, "%u", busy); strcat(b, "%"); cv_right(37, 166, b, 15, C_WHITE);
    sprintf(b, "V%s  %s  %s", MLT_VERSION, d->host ? "HOST" : "JOIN", SYS_isPAL() ? "PAL" : "NTSC"); cv_text(3, 182, b, 24, C_DIM);
}
static void drops_draw(void)
{
    char b[40]; const ld_t *d = &ld_last;
    cv_text(3, 52, "#  TIME  WHY       BACK AFTER", 34, C_DIM);
    if (!rep.kind || !d->ndrop) { cv_centre(100, rep.kind ? "NONE. NOTHING DROPPED" : "NO TEST YET", 24, C_OK); return; }
    for (u16 i = 0; i < LD_LOG && i < d->ndrop; i++) {
        const ld_drop_t *e = &d->log[i]; const u32 s = e->vt / hz(), k = e->back * 10 / hz();
        sprintf(b, "%-2u %2lu:%02lu %-10s", i == LD_LOG - 1 ? d->ndrop : i + 1, s / 60, s % 60, e->cause == 'T' ? "SILENCE" : "LOST STEP");
        if (e->back) sprintf(b + strlen(b), "%lu.%lu S", k / 10, k % 10); else strcat(b, "NOT YET");
        cv_text(3, 68 + i * 14, b, 32, C_WHITE);
    }
}

/* ------------------------------------------------------------------ */
int main(bool hard)
{
    (void)hard;
    JOY_init();
    VDP_setScreenWidth320();
    VDP_setBackgroundColor(0);
    PAL_setColors(0, art_pal, 48, CPU);
    VDP_loadTileData(art_spr, VR_SPR, ART_SPR_TILES, DMA);
    PSG_reset(); snd_off();
    port_open();
    ld_clear();
    pad = JOY_readJoypad(JOY_1);
    title_open();
    while (TRUE) {
        if (scr == S_SCOPE) scope_catch();
        const u16 p = JOY_readJoypad(JOY_1); pressed = p & ~pad; pad = p;
        const s8 ud = (pressed & BUTTON_DOWN) ? 1 : (pressed & BUTTON_UP) ? -1 : 0, lr = (pressed & BUTTON_RIGHT) ? 1 : (pressed & BUTTON_LEFT) ? -1 : 0;
        const bool go = pressed & (BUTTON_A | BUTTON_START), back = pressed & BUTTON_B;
        switch (scr) {
        case S_TITLE: {
            const u8 v = port_six(), own = pulling;
            lines_step();
            sweep(288, FALSE, v, own);
            if (ud) { menu = (menu + 5 + ud) % 5; beep(700, 2); }
            title_draw();
            if (go) {
                beep(1000, 4);
                if (menu == 0) { show(S_LINE); lines_begin(0); } else if (menu == 1) link_open(); else if (menu == 2) stress_open(); else if (menu == 3) scope_open();
                else { link_stop(&lk); port_pull(0); show(S_REPORT); }
            }
            break; }
        case S_LINE:
            lines_step(); lnt.news = 0; if (tick < 2 || !(tick & 3)) line_draw();
            if (back) title_open(); else if (pressed & BUTTON_A) show(S_DIAGRAM); else if (ud) { one = ud > 0 ? 0 : 5; one_open(); } else if (pressed & BUTTON_START) lines_begin(0);
            break;
        case S_DIAGRAM:
            lines_step(); sprites(art_hole_b, lines_bad(), 0);
            if (back) title_open(); else if (go) show(S_LINE);
            break;
        case S_ONE:
            lines_step(); one_draw();
            if (back) { show(S_LINE); lines_begin(0); } else if (ud) { one = (one + 6 + ud) % 6; one_open(); } else if (pressed & BUTTON_START) one_open();
            break;
        case S_LINK:
            x_frame(); link_draw();
            if (lr) { host = !host; beep(700, 2); x_begin(0xFF); } else if (back) { x_leave(1); title_open(); }
            break;
        case S_STRESS:
            stress_frame(); stress_draw();
            if (lr && !srun && !sdone) { host = !host; beep(700, 2); x_begin(0); } else if (back) { stress_leave(); title_open(); } else if ((pressed & BUTTON_START) && sdone) stress_open();
            break;
        case S_SCOPE:
            scope_frame(); scope_draw();
            if (back) { if (v_link) x_leave(1); log_state = LOG_OFF; title_open(); }
            else if (ud) { if (v_link) x_leave(1); v_link ^= 1; v_speed = 0; show(S_SCOPE); scope_begin(); }
            else if (lr) {
                const u8 was = v_speed; v_speed = (v_speed + 3 + lr) % 3;
                if (v_link) { if (sc_have) scope_dots(); }
                else if (!was || !v_speed) { const bool h = sc_have; sweep_begin(TRUE); frozen = FALSE; sc_col = 34; if (v_speed && h) scope_dots(); else sc_have = FALSE; }
                else if (sc_have) scope_dots();
            } else if ((pressed & BUTTON_START) && v_link) { x_leave(1); host = !host; beep(700, 2); scope_begin(); }
            else if (pressed & BUTTON_A) { frozen = !frozen; beep(700, 2); }
            else if (pressed & BUTTON_C) { v_trig = (v_trig + 1) % 7; if (v_link && !frozen) log_state = LOG_OFF; beep(700, 2); }
            break;
        case S_REPORT: report_draw(); if (back) title_open(); else if (lr) show(S_DROPS); break;
        case S_DROPS: drops_draw(); if (back) title_open(); else if (lr) show(S_REPORT); break;
        }
        if (cv_full) cv_text(0, 0, "CANVAS FULL", 11, C_BAD);
        snd_frame();
        cv_flush();
        tick++;
        port_vblank();
    }
    return 0;
}
