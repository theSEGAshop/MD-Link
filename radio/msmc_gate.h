/* msmc_gate.h - the Master System's noise gate, and its quantiser (TSS Studios).
 * With only 16 levels, the adapter dithers each sample by about one level (radio_dsp.c, to_lvl): it smooths quiet
 * music but it is a steady hiss of its own, plain to hear wherever the station goes quiet. The gate listens to the
 * signal before that: when it stays below the threshold for the hold time, the output stops dithering and holds
 * one level (MSMC_SILENCE), which the PSG plays as true silence. It opens again at once when the signal comes
 * back. Two thresholds (open higher than close) and the hold stop it chattering on the edge.
 * Levels are of the signal after the volume, -1..1 (one of the 16 levels is 2/15 = 0.133 of that range). */
#ifndef MSMC_GATE_H
#define MSMC_GATE_H

#include <math.h>
#include <stdint.h>
#include "msmc_levels.h"

#define MSMC_GATE_OPEN   0.040f   /* ~ -28 dB: opens above this (under a third of a level) */
#define MSMC_GATE_CLOSE  0.022f   /* ~ -33 dB: may close below this ... */
#define MSMC_GATE_HOLD   0.25f    /* ... once it has stayed there this long (s) */
#define MSMC_GATE_DECAY  0.020f   /* the level follower's fall time (s); it rises at once */

typedef struct { float env; uint32_t quiet; uint8_t open; } msmc_gate_t;

/* one sample in (after the volume), at rate_hz; true: let it through (dithered), false: hold silence */
static inline int msmc_gate(msmc_gate_t *g, float y, float rate_hz)
{
    const float a = fabsf(y);
    if (a > g->env) g->env = a;
    else g->env += (a - g->env) * (1.0f / (MSMC_GATE_DECAY * rate_hz));
    if (g->env >= MSMC_GATE_OPEN) { g->open = 1; g->quiet = 0; }
    else if (g->env < MSMC_GATE_CLOSE) {
        if (g->open && ++g->quiet >= (uint32_t)(MSMC_GATE_HOLD * rate_hz)) g->open = 0;
    } else g->quiet = 0;
    return g->open;
}

/* ---- the whole Master System quantiser (radio_dsp.c and the test bench's virtual adapter use this) ----
 * y: the resampled signal, -1..1. Volume (0..16, smoothed), a soft knee above 0.8, the gate, then TPDF dither of
 * about one level and half the last error fed back, to the nearest of the 16 real levels (msmc_levels.h). */
/* ---- loudness (firmware 15): an AGC lifts quiet stations and passages, a limiter catches the peaks ----
 * The hiss is a fixed size, about one level; music mastered with headroom (and the volume) used only the middle few
 * of the 16 levels, so the hiss was loud beside it. Like an AM transmitter, keep the average up near the top:
 * the gain follows the signal's average level (RMS over ~0.3 s) toward MSMC_AGC_TARGET, between x1 and x4 (+12 dB);
 * it comes down within milliseconds, goes up over about a second, and holds still while the gate is shut (silence
 * isn't lifted into hiss). Then the volume, then a soft limiter instead of clipping. */
#define MSMC_AGC_TARGET  0.42f    /* the RMS level to aim for (a sine of 0.6 peak) */
#define MSMC_AGC_MAX     4.0f     /* +12 dB at most */
#define MSMC_AGC_UP      1.0f     /* (s) the gain's rise time */
#define MSMC_AGC_DOWN    0.005f   /* (s) its fall time */

typedef struct { float vol, qerr, ms, gain; uint32_t rng; msmc_gate_t gate; uint8_t gate_off, agc_off; } msmc_quant_t;

static inline uint8_t msmc_quant(msmc_quant_t *q, float y, uint8_t volume, float rate_hz)
{
    if (!q->rng) { q->rng = 0x12345678u; q->vol = 0.75f; q->gain = 1.0f; q->ms = 0.0f; }
    q->vol += ((float)volume * (1.0f / 16.0f) - q->vol) * 0.002f;
    const int open = msmc_gate(&q->gate, y * q->vol, rate_hz);                   /* the gate hears it as it came */
    if (!q->agc_off) {
        q->ms += (y * y - q->ms) * (1.0f / (0.3f * rate_hz));
        if (open) {
            const float rms = sqrtf(q->ms) + 1e-4f;
            float want = MSMC_AGC_TARGET / rms;
            want = want < 1.0f ? 1.0f : want > MSMC_AGC_MAX ? MSMC_AGC_MAX : want;
            q->gain += (want - q->gain) * (1.0f / ((want < q->gain ? MSMC_AGC_DOWN : MSMC_AGC_UP) * rate_hz));
        }
        y *= q->gain;
    }
    y *= q->vol;
    if (!open && !q->gate_off) { q->qerr = 0; return MSMC_SILENCE; }               /* quiet: no hiss */
    /* the limiter: straight up to 0.7, then bending smoothly toward 1 (no clipping, however hot) */
    const float a = fabsf(y);
    if (a > 0.7f) { const float over = a - 0.7f; y = (y < 0 ? -1 : 1) * (0.7f + 0.3f * over / (over + 0.3f)); }
    q->rng = q->rng * 1664525u + 1013904223u;
    const float d = ((float)(q->rng >> 24) - (float)((q->rng >> 16) & 255)) * (1.0f / 256.0f / 15.0f);
    const float x = (y * 0.5f + 0.5f) - q->qerr * 0.5f;      /* 0..1 */
    const float t = x + d;
    int v = (int)lrintf(t * 15.0f);
    v = v < 0 ? 0 : v > 15 ? 15 : v;
    if (v > 0 && fabsf(msmc_level[v - 1] - t) < fabsf(msmc_level[v] - t)) v--;          /* the nearest real level */
    else if (v < 15 && fabsf(msmc_level[v + 1] - t) < fabsf(msmc_level[v] - t)) v++;
    q->qerr = msmc_level[v] - x;
    if (q->qerr > 0.15f || q->qerr < -0.15f) q->qerr = 0;
    return (uint8_t)v;
}

#endif
