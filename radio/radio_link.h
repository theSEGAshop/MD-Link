/* radio_link.h - the adapter's side of the MDMC link, platform independent (TSS Studios).
 *
 * The Pico glue (radio_pico.c) hands each command from the console to rlk_command() and streams back what it
 * builds; the emulator's virtual adapter (tools/emu/vradio.c) does the same, so both run this code.
 * Up-messages from the console are put back together here and queued for the network side (rlk_up_get);
 * the network side queues down-messages (rlk_down_put) and sets the state. Audio comes from the PCM ring
 * (radio_dsp.h), 8-bit unsigned at the console's rate (rlk_hz()).
 *
 * Threads: rlk_command runs where the link is serviced (the Pico: an interrupt on core 1); rlk_up_get and
 * rlk_down_put on the network side (core 0). Each queue has one writer and one reader. */
#ifndef RADIO_LINK_H
#define RADIO_LINK_H

#include <stdint.h>
#include <stdbool.h>
#include "mdmc_proto.h"

#define RLK_OUT_MAX (MDMC_HDR_BYTES + MDMC_AUDIO_MAX_HI + MDMC_MSG_MAX + 4)

typedef struct {
    volatile uint8_t  state, detail;     /* MDMC_ST_*, set by the network side */
    volatile uint8_t  pal;               /* the console said it runs at 50 Hz */
    volatile uint8_t  volume;            /* 0..16, from the console */
    volatile uint8_t  paused;
    volatile uint8_t  insync;            /* the console keeps in step (MDMC_VERSION 3): chunks wait for its ack */
    volatile uint32_t repeats, resends;  /* up-bytes seen twice (ignored), down chunks sent again */
    volatile uint8_t  sms;               /* a Master System (MSMC): 4-bit samples at its rate, two a byte */
    volatile uint8_t  rate;              /* MDMC_RATE_*: the Mega Drive's sound rate (its HELLO's byte 6) */
    volatile uint32_t commands, hellos, bad;   /* statistics */
    volatile uint32_t last_ms;           /* time of the last good command (rlk_command's now_ms) */
    volatile uint32_t audio_bytes;
    uint8_t  frame;
} rlk_t;
extern rlk_t rlk;

void rlk_init(void);
float rlk_hz(void);                                  /* the console's sample rate now */
/* a whole command (8 bytes) from the console: builds the stream (header, audio, messages, padding) in out,
   returns its length in bytes (a multiple of 4) */
uint16_t rlk_command(const uint8_t cmd[8], uint8_t *out, uint32_t now_ms);

/* the network side */
int  rlk_up_get(uint8_t *type, uint8_t *p);          /* a whole up-message: payload length, or -1 */
bool rlk_down_put(uint8_t type, const uint8_t *p, uint8_t n);   /* false: no room now */
bool rlk_down_text(uint8_t type, const uint8_t *pre, uint8_t npre, const char *s);
void rlk_down_clear(void);                           /* drop what hasn't gone yet (a new list replaces the old) */
uint16_t rlk_down_room(void);

/* the PCM ring (radio_dsp.c fills it; rlk_command empties it): 8-bit samples for a Mega Drive, one 4-bit level
   (0..15, msmc_levels.h) a byte for a Master System */
#define PCM_RING 16384
typedef struct { uint8_t b[PCM_RING]; volatile uint32_t w, r; } pcm_ring_t;
extern pcm_ring_t pcm;
static inline uint32_t pcm_fill(void) { return pcm.w - pcm.r; }
static inline uint32_t pcm_room(void) { return PCM_RING - 1 - (pcm.w - pcm.r); }
void pcm_clear(void);
extern volatile uint8_t pcm_flush_req;               /* set by the network side: the consumer empties the ring */                                 /* from the consumer's side only, or with it stopped */

#endif
