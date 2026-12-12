/* radio_link.c - the adapter's side of the MDMC link (see radio_link.h). TSS Studios. */
#include <string.h>
#include "radio_link.h"
#if PICO_ON_DEVICE
#include "pico.h"
#define RLK_FAST(f) __not_in_flash_func(f)       /* run from RAM: the answer is built inside the link interrupt */
#else
#define RLK_FAST(f) f
#endif

rlk_t rlk;
pcm_ring_t pcm;
volatile uint8_t pcm_flush_req;

/* ---- queues: one writer, one reader each ---- */
#define UPB 512                          /* up-message bytes, as they arrive (4 a frame) */
static uint8_t up_raw[UPB]; static volatile uint32_t up_rw, up_rr;
#define DNB 2048                         /* down-message bytes, framed */
static uint8_t dn[DNB]; static volatile uint32_t dn_w, dn_r, dn_clear_to; static volatile uint8_t dn_clear_req;

/* ---- keeping in step (MDMC_VERSION 3, mdmc_proto.h): nothing is dropped until the other side has it ----
   up:   each FRAME's up-bytes carry a bit (U); a FRAME whose U isn't the one we expect is a repeat (the console
         didn't see our answer) and its bytes are ignored. The header's bit 7 says the last U we took.
   down: the bytes of an answer (a chunk) stay ours until the console's next FRAME says it took them (its A bit =
         the chunk's D bit, header bit 6); until then every answer repeats the same chunk. */
static uint8_t up_exp;                   /* the U bit the next new up-bytes will carry */
static uint8_t dn_pend;                  /* bytes of the chunk in flight (sent, not yet taken) */
static uint8_t dn_bit;                   /* its D bit */
static uint8_t dn_left;                  /* bytes of the message that dn_r is in the middle of (0: at a start) */

/* dn_r moves on by n bytes; dn_left follows the messages' length bytes */
static void dn_commit(uint32_t n)
{
    uint32_t r = dn_r;
    while (n--) {
        const uint8_t c = dn[r % DNB];
        if (dn_left) dn_left--;
        else dn_left = c;                    /* a length byte: that many follow */
        r++;
    }
    dn_r = r;
}

static uint8_t rate_answer;              /* a HELLO asked for a rate: answer MDMC_DN_RATE */

/* puts [2, MDMC_DN_RATE, rate] just before dn_r (at a message boundary: the HELLO code makes sure), so it goes
   next, before whatever was queued. dn_r only moves here and in the link interrupt (this runs in it). */
static void dn_insert_rate(uint8_t r)
{
    if (DNB - (dn_w - dn_r) < 4) return;   /* (full: the console times out and stays at rate 0) */
    uint32_t p = dn_r - 3;
    dn[p % DNB] = 2; dn[(p + 1) % DNB] = MDMC_DN_RATE; dn[(p + 2) % DNB] = r;
    dn_r = p;
}

#if defined(__arm__)
#define BARRIER() __asm volatile ("dmb" ::: "memory")
#else
#define BARRIER() __sync_synchronize()
#endif

void pcm_clear(void) { pcm.r = pcm.w; }

/* the console's sample rate: a scanline's worth (rate 0), or a number of the YM2612's ticks (mdmc_proto.h) */
float rlk_hz(void)
{
    if (rlk.sms) return rlk.pal ? MSMC_HZ_PAL : MSMC_HZ_NTSC;
    const float fm = rlk.pal ? MDMC_FM_HZ_PAL : MDMC_FM_HZ_NTSC;
    switch (rlk.rate) {
    case MDMC_RATE_17K: return fm / 3.0f;
    case MDMC_RATE_21K: return fm / 2.5f;
    case MDMC_RATE_26K: return fm / 2.0f;
    default: return rlk.pal ? 15556.5f : 15699.8f;
    }
}

void rlk_init(void)
{
    memset((void *)&rlk, 0, sizeof rlk);
    rlk.volume = 12;
    up_rw = up_rr = 0;
    dn_w = dn_r = dn_clear_to = 0; dn_clear_req = 0;
    up_exp = 0; dn_pend = 0; dn_bit = 0; dn_left = 0;
    pcm.w = pcm.r = 0;
}


uint16_t rlk_down_room(void) { return (uint16_t)(DNB - 1 - (dn_w - dn_r)); }

bool rlk_down_put(uint8_t type, const uint8_t *p, uint8_t n)
{
    if (n > 250) n = 250;
    if ((uint32_t)n + 2 > rlk_down_room()) return false;
    uint32_t w = dn_w;
    dn[w++ % DNB] = (uint8_t)(n + 1);
    dn[w++ % DNB] = type;
    for (uint8_t i = 0; i < n; i++) dn[w++ % DNB] = p[i];
    BARRIER();
    dn_w = w;
    return true;
}

bool rlk_down_text(uint8_t type, const uint8_t *pre, uint8_t npre, const char *s)
{
    uint8_t b[250];
    uint8_t n = 0;
    for (uint8_t i = 0; i < npre && n < sizeof b; i++) b[n++] = pre[i];
    while (*s && n < sizeof b) b[n++] = (uint8_t)*s++;
    return rlk_down_put(type, b, n);
}

void rlk_down_clear(void) { dn_clear_to = dn_w; BARRIER(); dn_clear_req = 1; }   /* drops what was queued up to now */

int rlk_up_get(uint8_t *type, uint8_t *p)
{
    const uint32_t r = up_rr, have = up_rw - r;
    if (!have) return -1;
    BARRIER();
    const uint8_t len = up_raw[r % UPB];
    if (len == 0) { up_rr = r + 1; return -1; }       /* never sent by the console: skip it */
    if (have < (uint32_t)len + 1) return -1;          /* not all there yet */
    *type = up_raw[(r + 1) % UPB];
    for (uint8_t i = 1; i < len; i++) p[i - 1] = up_raw[(r + 1 + i) % UPB];
    BARRIER();
    up_rr = r + 1 + len;
    return len - 1;
}

static void RLK_FAST(hdr)(uint8_t *out, uint16_t na, uint8_t nm, uint8_t asum, uint8_t bits)
{
    uint32_t fill = pcm_fill();
    out[0] = MDMC_MAGIC;
    out[1] = (uint8_t)((rlk.state & 15) | (rlk.detail << 4));
    out[2] = (uint8_t)na;
    out[3] = (uint8_t)(na >> 8);
    out[4] = (uint8_t)(nm | bits);                 /* bits 7, 6: keeping in step (MDMC_VERSION 3) */
    out[5] = (uint8_t)(fill * 255 / PCM_RING);
    out[6] = asum;                                 /* the audio bytes' sum: the console drops a damaged lot */
    out[7] = mdmc_check(out);
}

uint16_t RLK_FAST(rlk_command)(const uint8_t cmd[8], uint8_t *out, uint32_t now_ms)
{
    uint16_t na = 0;
    uint8_t nm = 0, asum = 0;
    if (dn_clear_req && !rlk.insync) { if ((int32_t)(dn_clear_to - dn_r) > 0) dn_r = dn_clear_to; dn_clear_req = 0; }
    if (pcm_flush_req) { pcm.r = pcm.w; pcm_flush_req = 0; }

    if (cmd[0] == 'M' && (cmd[1] == 'D' || cmd[1] == 'S') && cmd[2] == 'M' && cmd[3] == 'C') {   /* MDMC / MSMC */
        rlk.hellos++;
        rlk.pal = (cmd[5] & MDMC_F_PAL) ? 1 : 0;
        rlk.sms = (cmd[1] == 'S' || (cmd[5] & MDMC_F_SMS)) ? 1 : 0;
        rlk.last_ms = now_ms;
        {   /* the sound rate (byte 6; older consoles send 0): a change empties the PCM ring, which holds the old one */
            const uint8_t r = (!rlk.sms && cmd[4] >= 3 && cmd[6] < MDMC_RATES) ? cmd[6] : MDMC_RATE_LINE;
            if (r != rlk.rate) { rlk.rate = r; pcm.r = pcm.w; }
            rate_answer = r ? 1 : 0;           /* answered below, once the queue is at a message boundary */
        }
        /* a fresh start for both streams, each at a message boundary (the console does the same) */
        rlk.insync = cmd[4] >= 3;
        {   /* up: keep the whole messages that came in, drop a half one */
            uint32_t r = up_rr, end = up_rr;
            while (r != up_rw) {
                const uint8_t len = up_raw[r % UPB];
                if (up_rw - r < (uint32_t)len + 1) break;
                r += 1u + len; end = r;
            }
            up_rw = end;
        }
        up_exp = 0;
        dn_pend = 0; dn_bit = 0;
        if (dn_left) { dn_r += dn_left; dn_left = 0; }            /* the rest of a half-sent message goes */
        if (rate_answer) {                     /* MDMC_DN_RATE first, ahead of anything queued (the console waits for it) */
            rate_answer = 0;
            if (dn_clear_req) { if ((int32_t)(dn_clear_to - dn_r) > 0) dn_r = dn_clear_to; dn_clear_req = 0; }   /* (a clear can't drop it) */
            dn_insert_rate(rlk.rate);
        }
    } else if (cmd[0] == MDMC_CMD_FRAME && rlk.insync && (cmd[7] != mdmc_check(cmd) || (cmd[3] & 7) > 3)) {
        rlk.bad++;                             /* damaged on the way: nothing in it counts; it comes again */
    } else if (cmd[0] == MDMC_CMD_FRAME) {
        rlk.commands++;
        rlk.last_ms = now_ms;
        rlk.pal = (cmd[3] & MDMC_F_PAL) ? 1 : 0;
        rlk.paused = (cmd[3] & MDMC_F_PAUSE) ? 1 : 0;
        rlk.sms = (cmd[3] & MDMC_F_SMS) ? 1 : 0;
        rlk.volume = cmd[2] > 16 ? 16 : cmd[2];
        /* up-message bytes */
        const uint8_t nu = cmd[3] & 7;
        if (rlk.insync) {
            /* the chunk we sent last time: taken (A = its D) or not */
            if (dn_pend && ((cmd[3] >> 3) & 1) == dn_bit) { dn_commit(dn_pend); dn_pend = 0; dn_bit ^= 1; }
            if (nu && (cmd[3] >> 7) != up_exp) rlk.repeats++;                  /* seen before: ignore */
            else if (nu) {
                if (up_rw - up_rr + nu <= UPB) {
                    for (uint8_t i = 0; i < nu && i < 4; i++) up_raw[(up_rw + i) % UPB] = cmd[4 + i];
                    BARRIER(); up_rw += nu; up_exp ^= 1;
                }                                                      /* (no room: not taken, it comes again) */
            }
        } else {
            for (uint8_t i = 0; i < nu && i < 4; i++) {
                if (up_rw - up_rr < UPB) { up_raw[up_rw % UPB] = cmd[4 + i]; BARRIER(); up_rw++; }
            }
        }
        /* audio */
        uint16_t want = (uint16_t)(rlk.rate && !rlk.sms ? cmd[1] * 4 : cmd[1] * 2);
        if (want > (rlk.rate && !rlk.sms ? MDMC_AUDIO_MAX_HI : MDMC_AUDIO_MAX)) want = rlk.rate && !rlk.sms ? MDMC_AUDIO_MAX_HI : MDMC_AUDIO_MAX;
        if (rlk.state == MDMC_ST_PLAY && !rlk.paused && rlk.sms) {
            /* Master System: two 4-bit samples a byte, the first in the high nibble */
            uint32_t have = pcm_fill() / 2;
            na = (uint16_t)(have < want ? have : want);
            uint32_t r = pcm.r;
            for (uint16_t i = 0; i < na; i++) {
                const uint8_t b = (uint8_t)(((pcm.b[r % PCM_RING] & 15) << 4) | (pcm.b[(r + 1) % PCM_RING] & 15));
                r += 2;
                out[MDMC_HDR_BYTES + i] = b; asum = (uint8_t)(asum + b);
            }
            BARRIER();
            pcm.r = r;
            rlk.audio_bytes += na;
        } else if (rlk.state == MDMC_ST_PLAY && !rlk.paused) {
            uint32_t have = pcm_fill();
            na = (uint16_t)(have < want ? have : want);
            uint32_t r = pcm.r;
            for (uint16_t i = 0; i < na; i++) { const uint8_t b = pcm.b[(r + i) % PCM_RING]; out[MDMC_HDR_BYTES + i] = b; asum = (uint8_t)(asum + b); }
            BARRIER();
            pcm.r = r + na;
            rlk.audio_bytes += na;
        }
    } else {
        rlk.bad++;
    }
    /* messages: whole bytes from the down queue, up to MDMC_MSG_MAX */
    uint8_t bits = 0;
    if (rlk.insync) {
        if (!dn_pend) {                    /* a new chunk (after a clear, from the next message boundary) */
            if (dn_clear_req && !dn_left) { if ((int32_t)(dn_clear_to - dn_r) > 0) dn_r = dn_clear_to; dn_clear_req = 0; }
            const uint32_t have = dn_w - dn_r;
            BARRIER();
            dn_pend = (uint8_t)(have < MDMC_MSG_MAX ? have : MDMC_MSG_MAX);
        } else rlk.resends++;
        nm = dn_pend;
        uint8_t sum = 0;
        for (uint8_t i = 0; i < nm; i++) { const uint8_t c = dn[(dn_r + i) % DNB]; out[MDMC_HDR_BYTES + na + i] = c; sum = (uint8_t)(sum + c); }
        if (nm) { out[MDMC_HDR_BYTES + na + nm] = (uint8_t)(sum ^ 0xA5); nm++; }   /* the chunk's check byte */
        bits = (uint8_t)(((up_exp ^ 1) << 7) | (dn_bit << 6));     /* the last U we took; this chunk's D */
    } else {
        uint32_t r = dn_r, have = dn_w - r;
        BARRIER();
        nm = (uint8_t)(have < MDMC_MSG_MAX ? have : MDMC_MSG_MAX);
        for (uint8_t i = 0; i < nm; i++) out[MDMC_HDR_BYTES + na + i] = dn[(r + i) % DNB];
        dn_r = r + nm;
    }
    hdr(out, na, nm, asum, bits);
    uint16_t len = (uint16_t)(MDMC_HDR_BYTES + na + nm);
    while (len & 3) out[len++] = 0;
    return len;
}
