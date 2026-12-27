/* linetest.c - see linetest.h. */
#include "linetest.h"

#define PULSE 33                       /* ms: 2 frames at 60 Hz (33.3), and at 50 Hz (40) */
#define ALL_MS 440                     /* the longest answer is over by then (20 + 6 x 60, and some) */
#define SLOT 60                        /* the answer is this x (line number + 1) */

void lines_init(lines_t *t)
{
    uint8_t *z = (uint8_t *)t;
    for (unsigned i = 0; i < sizeof *t; i++) z[i] = 0;
    t->step = 10;
}

void lines_only(lines_t *t, uint8_t only)
{
    lines_init(t);
    t->only = only;
    if (only) t->line = (uint8_t)(only - 1);
}

static void done(lines_t *t, uint8_t res, uint8_t other)
{
    const uint8_t i = t->line;
    if (t->only) {
        t->news = res == LR_OK ? 1 : 2;
        t->hist = (t->hist << 1) | (res == LR_OK);
        if (t->hist_n < 24) t->hist_n++;
    }
    if (t->r[i].tries >= 999) t->r[i].tries = t->r[i].ok = 0;
    t->r[i].tries++;
    if (res == LR_OK) t->r[i].ok++;
    if (res == LR_CROSSED) {                           /* a break in the middle of an answer can look like this: twice running */
        if (t->r[i].cross_n < 2 && !(t->r[i].cross_n && t->r[i].other == other)) { t->r[i].cross_n = 1; res = LR_DEAD; }
        else t->r[i].cross_n = 2;
        t->r[i].other = other;
    } else { t->r[i].cross_n = 0; if (res == LR_JOINED) t->r[i].other = other; }
    if ((res == LR_OK || res == LR_DEAD) && t->r[i].ok && t->r[i].ok != t->r[i].tries) res = LR_LOOSE;
    t->r[i].res = res;
    t->step = 0;
    if (t->only) return;
    if (++t->line >= LT6) { t->line = 0; if (t->rounds < 9999) t->rounds++; }
}

static uint8_t first_low(uint8_t high, uint8_t not_line)
{
    for (uint8_t i = 0; i < LT6; i++) if (i != not_line && !((high >> i) & 1)) return (uint8_t)(i + 1);
    return 0;
}

uint8_t lines_frame(lines_t *t, uint32_t now, uint8_t high)
{
    const uint8_t me = (uint8_t)(1u << t->line);
    const uint32_t d = now - t->at;
    switch (t->step) {
    case 0:                                            /* nobody pulls now */
        t->joined = 0;
        if (!(high & me)) { t->at = now; t->step = 7; break; }
        t->idle = high;                                /* a line stuck low is not joined to this one */
        t->at = now; t->step = 1;
        return me;
    case 1: case 3:                                    /* we pull; another line low as well is joined to it */
        if (d < 10) return me;
        if (!t->joined) t->joined = first_low((uint8_t)(high | ~t->idle), t->line);
        if (d < PULSE - 5) return me;
        t->at = t->let_go = now; t->step++;
        break;
    case 2:
        if (d < PULSE - 5) break;
        t->at = now; t->step = 3;
        return me;
    case 4:                                            /* the answer comes 20 ms after we let go */
        if (d < 10) break;
        if (!(high & me)) { t->fell = now; t->step = 5; }
        else if (d > (t->only ? 90 : 150)) { if (t->joined) done(t, LR_JOINED, (uint8_t)(t->joined - 1)); else done(t, LR_DEAD, 0); t->step = 9; }
        break;
    case 5: {
        const uint32_t len = now - t->fell;
        if (!(high & me)) { if (len > 600) done(t, LR_STUCK, 0); break; }
        const int k = (int)((len + SLOT / 2) / SLOT) - 1;
        const bool good = !t->joined && k == t->line;
        if (t->joined) done(t, LR_JOINED, (uint8_t)(t->joined - 1));
        else if (good) done(t, LR_OK, 0);
        else if (k >= 0 && k < LT6) done(t, LR_CROSSED, (uint8_t)k);
        else done(t, LR_DEAD, 0);
        t->step = good ? 8 : 9; t->at = now;
        break; }
    case 10: t->let_go = now; t->step = 9; break;      /* the start: LINK TEST's beacon or an old answer may still be on the lines */
    case 7:                                            /* low before we touched it: give it a moment */
        if (high & me) t->step = 0;
        else if (d > 500) done(t, LR_STUCK, 0);
        break;
    case 9:
        /* on one line only its own answer can still be coming, and once that's over it's tried again at once */
        if (now - t->let_go >= (t->only && t->hist_n ? 60u + SLOT * t->only : ALL_MS)) t->step = 0;
        break;   /* the adapter may still be answering: not the next line's fault */
    case 8: if (d >= 30) t->step = 0; break;           /* a pause between lines */
    }
    return 0;
}
