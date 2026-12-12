/* radio_dsp.h - MP3 to the Mega Drive's DAC: decode (minimp3), mix to mono, filter and resample to the
 * console's line rate (15700 Hz NTSC, 15557 Hz PAL), 8-bit with dither, into the PCM ring (radio_link.h).
 * Platform independent (the test bench runs it on a PC). TSS Studios.
 *
 * The network side puts the stream's MP3 bytes in mp3q; dsp_poll() (the Pico's core 1) decodes while the PCM
 * ring has room. The console takes samples at its own clock, which never quite matches the station's, so the
 * resampler runs a touch faster or slower to keep mp3q near DSP_TARGET_S seconds. */
#ifndef RADIO_DSP_H
#define RADIO_DSP_H

#include <stdint.h>
#include <stdbool.h>

#ifndef MP3Q_SIZE
#define MP3Q_SIZE   (96 * 1024)          /* ~6 s at 128 kbps */
#endif
#define DSP_TARGET_S 3                   /* seconds of MP3 kept waiting in mp3q */
#define DSP_START_S  2                   /* seconds in mp3q before playing starts */

typedef struct { uint8_t b[MP3Q_SIZE]; volatile uint32_t w, r; } mp3q_t;
extern mp3q_t mp3q;
static inline uint32_t mp3q_fill(void) { return mp3q.w - mp3q.r; }
static inline uint32_t mp3q_room(void) { return MP3Q_SIZE - 1 - (mp3q.w - mp3q.r); }
uint32_t mp3q_put(const uint8_t *p, uint32_t n);    /* network side: returns bytes taken */

typedef struct {
    volatile uint8_t  reset_req;         /* network side sets it for a new station; dsp_poll clears it */
    volatile uint8_t  ready;             /* enough buffered to start playing */
    volatile uint8_t  bad_format;        /* the bytes didn't decode as MP3 (AAC etc.) */
    volatile uint32_t hz, channels, kbps;
    volatile uint32_t frames, errors, samples_out, starved;
    volatile int32_t  adj_ppm;           /* the rate correction now */
    volatile uint32_t out_hz;            /* the console's rate in use */
    volatile uint32_t frames_ms;         /* when the first frame decoded (rlk.last_ms) */
} dsp_t;
extern dsp_t dsp;

void dsp_init(void);
void dsp_poll(bool pal);                 /* decodes while there is room; pal = the console runs at 50 Hz */

#endif
