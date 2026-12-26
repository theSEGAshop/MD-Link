/* linetest.c - see linetest.h. */
#include "linetest.h"

#define MS 1000u
#define PULSE_MIN (12 * MS)
#define PULSE_MAX (90 * MS)
#define WAIT_US   (20 * MS)            /* after the console lets go, before we pull */
#define ACTIVE_US (4000 * MS)

enum { HIGH, LOW1, GAP, LOW2, HELD };

void linetest_init(linetest_t *t)
{
    uint8_t *z = (uint8_t *)t;
    for (unsigned i = 0; i < sizeof *t; i++) z[i] = 0;
    t->line = -1;
}

uint8_t linetest_poll(linetest_t *t, uint32_t now, uint8_t lines)
{
    if (t->active && t->line < 0 && now - t->last > ACTIVE_US) t->active = false;
    if (t->line >= 0) {                                /* answering */
        const uint32_t d = now - t->t0, len = (uint32_t)(t->line + 1) * LNT_SLOT_MS * MS;
        if (d < WAIT_US) return 0;
        if (d < WAIT_US + len) return (uint8_t)(1u << t->line);
        if (d < WAIT_US + len + 2 * MS) return 0;      /* our own line rising again */
        t->line = -1; t->last = now;
        for (int i = 0; i < LNT_LINES; i++) t->st[i] = HELD;
    }
    for (int i = 0; i < LNT_LINES; i++) {
        const bool low = !((lines >> i) & 1);
        const uint32_t d = now - t->at[i];
        switch (t->st[i]) {
        case HIGH: if (low) { t->st[i] = LOW1; t->at[i] = now; } break;
        case LOW1: case LOW2:
            if (low) { if (d > PULSE_MAX) t->st[i] = HELD; break; }
            if (d < PULSE_MIN) { t->st[i] = HIGH; break; }
            if (t->st[i] == LOW1) { t->st[i] = GAP; t->at[i] = now; break; }
            t->line = (int8_t)i; t->t0 = now; t->active = true; t->last = now; t->answers++;
            return 0;
        case GAP:
            if (low) { t->st[i] = d < PULSE_MIN ? HELD : LOW2; t->at[i] = now; }
            else if (d > PULSE_MAX) t->st[i] = HIGH;
            break;
        default: if (!low) t->st[i] = HIGH; break;     /* HELD: low too long; wait for it to be let go */
        }
    }
    return 0;
}
