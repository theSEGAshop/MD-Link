/* chan_check.c - the channel between two adapters (chan.c) with a slow console: packets lost, repeated and out of order,
 * and the bridge's queue full now and then. Everything must arrive once, in order, and never stop.
 * cc -O2 -Ilink -o tests/chan_check tests/chan_check.c chan.c && tests/chan_check */
#include "../chan.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static bridge_t B[2]; static chan_t C[2]; static uint32_t now, rng;
static uint32_t rnd(void) { rng = rng * 1103515245u + 12345u; return (rng >> 8) & 0xFFFF; }
typedef struct { uint32_t at; int to, n; uint8_t m[80]; } msg_t;
static msg_t Q[4096]; static int qn;
void bridge_relay_up(bridge_t *b, bool up) { (void)b; (void)up; }
void bridge_relay_in(bridge_t *b, const uint8_t *f, uint16_t n)
{
    if (f[0] != 'D' || b->qn >= BR_QUEUE) return;
    const uint8_t i = (uint8_t)((b->qh + b->qn) % BR_QUEUE);
    memcpy(b->q[i], f + 1, n - 1); b->qlen[i] = (uint8_t)(n - 1); b->qn++;
}
static bool out(void *ctx, const uint8_t *m, uint16_t n)
{
    const int to = 1 - (int)(long)ctx, copies = rnd() % 100 < 8 ? 0 : rnd() % 100 < 5 ? 2 : 1;
    for (int c = 0; c < copies && qn < 4096; c++) { msg_t *x = &Q[qn++]; x->at = now + 40 + rnd() % 120; x->to = to; x->n = n; memcpy(x->m, m, n); }
    return true;
}
int main(void)
{
    int bad = 0;
    for (int seed = 1; seed <= 200; seed++) {
        rng = (uint32_t)seed * 7919; qn = 0; now = 0; memset(B, 0, sizeof B);
        uint32_t sent[2] = { 0, 0 }, got[2] = { 0, 0 }; int wrong = 0;
        for (long i = 0; i < 2; i++) { chan_init(&C[i], &B[i], out, (void *)i); chan_up(&C[i], true, (uint16_t)(i + 1), 0); }
        uint8_t s[3] = { 'S', 0, 1 };
        for (int t = 0; t < 40000; t++) {
            now += 4;
            for (int i = 0; i < qn; ) if (Q[i].at <= now) { msg_t x = Q[i]; Q[i] = Q[--qn]; chan_in(&C[x.to], x.to ? "aaaa0001" : "bbbb0002", x.m, (uint16_t)x.n); } else i++;
            for (int i = 0; i < 2; i++) {
                if (t % 100 == 0) chan_from_bridge(&C[i], s, 3);
                if (C[i].peer) { uint8_t p[7] = { 'D', (uint8_t)(sent[i] >> 24), (uint8_t)(sent[i] >> 16), (uint8_t)(sent[i] >> 8), (uint8_t)sent[i], 1, 2 }; if (chan_from_bridge(&C[i], p, 7)) sent[i]++; }
                const bool asleep = (t / 1500 + i) % 3 == 0;       /* the console stops collecting for six seconds */
                if (!asleep && B[i].qn) {
                    const uint8_t *q = B[i].q[B[i].qh]; const uint32_t k = (uint32_t)q[0] << 24 | (uint32_t)q[1] << 16 | (uint32_t)q[2] << 8 | q[3];
                    if (k != got[i]) wrong++;
                    got[i] = k + 1; B[i].qh = (uint8_t)((B[i].qh + 1) % BR_QUEUE); B[i].qn--;
                }
                chan_tick(&C[i], now);
            }
        }
        const bool stuck = got[0] + 200 < sent[1] || got[1] + 200 < sent[0] || got[0] < 1000 || got[1] < 1000;
        if (wrong || stuck) { if (bad++ < 5) printf("seed %d: %d wrong, sent %u/%u got %u/%u\n", seed, wrong, sent[0], sent[1], got[1], got[0]); }
    }
    printf("chan_check: %d of 200 runs bad\n", bad);
    return bad != 0;
}
