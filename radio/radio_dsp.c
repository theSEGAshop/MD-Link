/* radio_dsp.c - see radio_dsp.h. TSS Studios. */
#include <string.h>
#include <math.h>
#define MINIMP3_IMPLEMENTATION
#define MINIMP3_ONLY_MP3
#define MINIMP3_NO_SIMD
#include "minimp3.h"
#include "radio_dsp.h"
#include "msmc_gate.h"
#include "radio_link.h"

#if defined(__arm__)
#define BARRIER() __asm volatile ("dmb" ::: "memory")
#else
#define BARRIER() __sync_synchronize()
#endif

mp3q_t mp3q;
dsp_t dsp;

static mp3dec_t dec;
static uint8_t lin[8192];                 /* the MP3 bytes being decoded, in one piece */
static uint32_t lin_n;
static int16_t pcm16[MINIMP3_MAX_SAMPLES_PER_FRAME];
static uint32_t junk_bytes;               /* bytes gone by without a frame */

/* resampler: windowed sinc, NTAPS taps, NPH phases */
#define NTAPS 24
#define NPH   64
static float fir[NPH + 1][NTAPS];
static float hist[NTAPS * 2];
static uint32_t hpos;
static float frac;                        /* where the next output falls: 0..1 = between taps NTAPS/2-1 and NTAPS/2 */
static uint32_t fir_in, fir_out;
static float adj = 0.0f, fill_avg = 3.0f;
static uint32_t rng = 0x12345678u;
static float vol_g = 0.75f, qerr;          /* to_u8: the volume now, the last step's rounding error */

uint32_t mp3q_put(const uint8_t *p, uint32_t n)
{
    const uint32_t room = mp3q_room();
    if (n > room) n = room;
    uint32_t w = mp3q.w;
    for (uint32_t i = 0; i < n; i++) mp3q.b[(w + i) % MP3Q_SIZE] = p[i];
    BARRIER();
    mp3q.w = w + n;
    return n;
}

static void make_fir(uint32_t in_hz, uint32_t out_hz)
{
    /* cut-off just under the lower Nyquist frequency, as a fraction of the input rate */
    float fc = 0.45f * (float)(out_hz < in_hz ? out_hz : in_hz) / (float)in_hz;
    for (int ph = 0; ph <= NPH; ph++) {
        float sum = 0;
        for (int k = 0; k < NTAPS; k++) {
            /* tap k sits (k - NTAPS/2 + 1 - ph/NPH) input samples from the output point */
            const float x = (float)(k - NTAPS / 2 + 1) - (float)ph / NPH;
            const float s = fabsf(x) < 1e-6f ? 2 * fc : sinf(2 * (float)M_PI * fc * x) / ((float)M_PI * x);
            const float wpos = (x + NTAPS / 2.0f) / NTAPS;                 /* 0..1 across the window */
            const float w = 0.42f - 0.5f * cosf(2 * (float)M_PI * wpos) + 0.08f * cosf(4 * (float)M_PI * wpos);  /* Blackman */
            fir[ph][k] = s * (wpos < 0 || wpos > 1 ? 0 : w);
            sum += fir[ph][k];
        }
        for (int k = 0; k < NTAPS; k++) fir[ph][k] /= sum;      /* unity gain at DC */
    }
    fir_in = in_hz; fir_out = out_hz;
}

static void reset_all(void)
{
    mp3dec_init(&dec);
    lin_n = 0; junk_bytes = 0;
    memset(hist, 0, sizeof hist); hpos = 0; frac = 0; adj = 0; qerr = 0; fill_avg = 3.0f;
    dsp.ready = 0; dsp.bad_format = 0; dsp.frames_ms = 0; dsp.starved = 0; dsp.frames = dsp.errors = 0; dsp.hz = dsp.channels = dsp.kbps = 0;
    mp3q.r = mp3q.w;
}

void dsp_init(void)
{
    memset(&dsp, 0, sizeof dsp);
    mp3q.w = mp3q.r = 0;
    reset_all();
}

static inline uint8_t to_u8(float y)
{
    /* the console's volume, applied here before the 8 bits (a table on the 8-bit samples made a coarse, buzzy
       copy of them), eased so a change doesn't click */
    const float want = (float)rlk.volume * (1.0f / 16.0f);
    vol_g += (want - vol_g) * 0.002f;
    y *= vol_g;
    /* soft knee above 0.8 */
    const float a = fabsf(y);
    if (a > 0.8f) { const float over = a - 0.8f; y = (y < 0 ? -1 : 1) * (0.8f + over / (1.0f + over * 5.0f)); }
    /* 8 bits: full TPDF dither (+-1 step, so the error is noise, not a buzz that follows the music), with half
       the last step's error fed back (pushes some of that noise up, away from where the ear is keenest) */
    rng = rng * 1664525u + 1013904223u;
    const float d = ((float)(rng >> 24) - (float)((rng >> 16) & 255)) * (1.0f / 256.0f);
    const float x = y * 127.0f + 128.0f - qerr * 0.5f;
    int v = (int)lrintf(x + d);
    v = v < 0 ? 0 : v > 255 ? 255 : v;
    qerr = (float)v - x;
    if (qerr > 2.0f || qerr < -2.0f) qerr = 0;           /* (clipped: don't carry it) */
    return (uint8_t)v;
}

/* the same for a Master System: one of its 16 levels, through the noise gate (msmc_gate.h) */
static msmc_quant_t msq;

/* one mono input sample in; zero or more output samples into the PCM ring */
static void push(float x, float step)
{
    hist[hpos] = hist[hpos + NTAPS] = x;
    hpos = (hpos + 1) % NTAPS;
    frac -= 1.0f;                                           /* the window has moved on one input sample */
    while (frac < 1.0f) {                                   /* the next output falls inside this window */
        const float p = frac < 0.0f ? 0.0f : frac;
        int ph = (int)(p * NPH + 0.5f); if (ph > NPH) ph = NPH;
        const float *h = fir[ph];
        const float *s = &hist[hpos];                       /* oldest .. newest */
        float y = 0;
        for (int k = 0; k < NTAPS; k++) y += s[k] * h[k];
        pcm.b[pcm.w % PCM_RING] = rlk.sms ? msmc_quant(&msq, y, rlk.volume, 7800.0f) : to_u8(y);   /* (the gate needs the rate roughly) */
        BARRIER();
        pcm.w++;
        dsp.samples_out++;
        frac += step;
    }
}

void dsp_poll(bool pal)
{
    if (dsp.reset_req) { reset_all(); BARRIER(); dsp.reset_req = 0; return; }
    /* the console plays one sample a scanline: a fixed rate set by its crystal (53.693175 MHz NTSC, 53.203424 MHz
       PAL, 3420 clocks a line). Kept fixed: firmware 02-10 "measured" it from what the console took, but that
       comes in lumps, so the rate (and the pitch) wandered by up to 1% every few seconds - a vibrato. */
    /* a Master System (MSMC) plays a sample every other line: its own rate (mdmc_proto.h) */
    /* ROM 17 on: or a Z80 at 17.8, 21.3 or 26.6 kHz, timed by the YM2612 (rlk.rate, mdmc_proto.h) */
    (void)pal;
    const float out_hzf = rlk_hz();
    const uint32_t out_hz = (uint32_t)(out_hzf + 0.5f);
    dsp.out_hz = out_hz;
    for (int guard = 0; guard < 4; guard++) {
        if (pcm_room() < 1300) {                           /* a frame makes up to ~1100 samples (8 kHz input) */
            if (!dsp.ready && dsp.frames) {
                const uint32_t start = (dsp.kbps ? dsp.kbps : 128) * 125 * DSP_START_S;
                if (mp3q_fill() + lin_n >= start || rlk.last_ms - dsp.frames_ms > 8000 || mp3q_room() < 16384) dsp.ready = 1;
            }
            return;
        }
        /* top up the linear buffer */
        uint32_t have = mp3q_fill();
        if (lin_n < sizeof lin && have) {
            uint32_t k = sizeof lin - lin_n;
            if (k > have) k = have;
            const uint32_t r = mp3q.r;
            for (uint32_t i = 0; i < k; i++) lin[lin_n + i] = mp3q.b[(r + i) % MP3Q_SIZE];
            BARRIER();
            mp3q.r = r + k;
            lin_n += k;
        }
        if (!dsp.ready && lin_n < 4096 && mp3q_fill() == 0) return;   /* wait for more before decoding the first frames */
        if (lin_n < 2048 && mp3q_fill() == 0) { if (dsp.ready) dsp.starved++; return; }
        mp3dec_frame_info_t info;
        const int ns = mp3dec_decode_frame(&dec, lin, (int)lin_n, pcm16, &info);
        if (info.frame_bytes == 0) {                       /* not even one frame in the buffer */
            if (lin_n == sizeof lin) { lin_n = 0; junk_bytes += sizeof lin; }
            if (junk_bytes > 32768 && !dsp.frames) dsp.bad_format = 1;
            return;
        }
        memmove(lin, lin + info.frame_bytes, lin_n - (uint32_t)info.frame_bytes);
        lin_n -= (uint32_t)info.frame_bytes;
        if (ns <= 0) { junk_bytes += (uint32_t)info.frame_bytes; dsp.errors++; if (junk_bytes > 32768 && !dsp.frames) dsp.bad_format = 1; continue; }
        junk_bytes = 0;
        dsp.frames++;
        dsp.hz = (uint32_t)info.hz; dsp.channels = (uint32_t)info.channels; dsp.kbps = (uint32_t)info.bitrate_kbps;
        if (fir_in != (uint32_t)info.hz || (fir_out > out_hz ? fir_out - out_hz : out_hz - fir_out) > 200) make_fir((uint32_t)info.hz, out_hz);
        /* the station's clock and the console's differ a little: over hours mp3q would slowly fill (harmless: the
           network just waits) or empty (a gap). So only if it stays low, play very slightly slower; the change is
           at most 0.1 % and creeps (~0.1 % over half a minute), far too slow to hear as a change of pitch.
           (Firmware 02-10 steered on every swing of mp3q, which the network's bursts move all the time.) */
        {
            const float sec = (float)mp3q_fill() / (float)((dsp.kbps ? dsp.kbps : 128) * 125);
            fill_avg += (sec - fill_avg) * 0.002f;                  /* ~20 s average */
            const float want = fill_avg < 1.5f ? -0.001f : 0.0f;
            if (adj < want) adj += 1e-6f; else if (adj > want) adj -= 1e-6f;
            dsp.adj_ppm = (int32_t)(adj * 1e6f);
        }
        const float step = (float)info.hz / out_hzf * (1.0f + adj);
        const float g = info.channels == 2 ? (1.0f / 65536.0f) : (1.0f / 32768.0f);
        for (int i = 0; i < ns; i++) {
            const float x = info.channels == 2 ? ((float)pcm16[2 * i] + (float)pcm16[2 * i + 1]) * g : (float)pcm16[i] * g;
            push(x, step);
        }
        if (!dsp.frames_ms) dsp.frames_ms = rlk.last_ms | 1;
        if (!dsp.ready && pcm_fill() > 6000) {
            /* start once DSP_START_S seconds of MP3 are waiting too (a cushion for the network's hiccups), or
               after 8 s for a station that only sends in real time, or if mp3q is nearly full */
            const uint32_t start = (dsp.kbps ? dsp.kbps : 128) * 125 * DSP_START_S;
            if (mp3q_fill() + lin_n >= start || rlk.last_ms - dsp.frames_ms > 8000 || mp3q_room() < 16384) dsp.ready = 1;
        }
    }
}
