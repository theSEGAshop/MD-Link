/* lsn.c - see lsn.h. lsn_command runs in the link interrupt; the caller keeps the others from being cut into. */
#include "lsn.h"
#if PICO_ON_DEVICE
#include "pico.h"
#define FAST(f) __not_in_flash_func(f)
#else
#define FAST(f) f
#endif
lsn_t lsn;

static uint16_t crct[256];                              /* (RAM: used in the link interrupt) */
uint16_t FAST(lsn_crc)(const uint8_t *p, uint8_t n) { uint16_t c = 0xFFFF; while (n--) c = (uint16_t)(c << 8 ^ crct[(uint8_t)(c >> 8 ^ *p++)]); return c; }
static void FAST(p32)(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }
static uint32_t g32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static uint16_t FAST(g16)(const uint8_t *p) { return (uint16_t)(p[0] << 8 | p[1]); }

void lsn_init(uint32_t id, bool (*send)(const uint8_t *, uint16_t, bool))
{
    uint8_t *z = (uint8_t *)&lsn;
    for (unsigned i = 0; i < sizeof lsn; i++) z[i] = 0;
    for (unsigned i = 0; i < 256; i++) {
        uint16_t c = (uint16_t)(i << 8);
        for (int k = 0; k < 8; k++) c = (uint16_t)((c & 0x8000) ? (c << 1) ^ 0x1021 : c << 1);
        crct[i] = c;
    }
    lsn.id = id; lsn.send = send;
}

/* 0 "MDL1"  4 id  8 seq/2  10 flags  11 epoch  12 time/4  16 echo/4  20 held/4  24 ctrl/6  30 0 0  32 ack/2
   34 first/2  36 count  37 inputs/32  69 0  70 crc */
static void FAST(dgram)(uint32_t now)
{
    uint8_t d[LSN_DGRAM];
    for (unsigned i = 0; i < sizeof d; i++) d[i] = 0;
    d[0] = 'M'; d[1] = 'D'; d[2] = 'L'; d[3] = '1';
    p32(&d[4], lsn.id);
    lsn.seq++; d[8] = (uint8_t)(lsn.seq >> 8); d[9] = (uint8_t)lsn.seq;
    d[10] = (uint8_t)((lsn.ctrl_has ? 1 : 0) | (lsn.p_t_has ? 2 : 0));
    d[11] = lsn.epoch;
    p32(&d[12], now); p32(&d[16], lsn.p_t); p32(&d[20], now - lsn.p_at);
    for (int i = 0; i < 6; i++) d[24 + i] = lsn.ctrl[i];
    d[32] = (uint8_t)(lsn.theirs_next >> 8); d[33] = (uint8_t)lsn.theirs_next;
    d[34] = (uint8_t)(lsn.mine_ack >> 8); d[35] = (uint8_t)lsn.mine_ack;
    uint16_t n = (uint16_t)(lsn.mine_next - lsn.mine_ack);
    if (n > 32) n = 32;
    d[36] = (uint8_t)n;
    for (uint16_t i = 0; i < n; i++) d[37 + i] = lsn.mine[(uint8_t)(lsn.mine_ack + i)];
    const uint16_t crc = lsn_crc(d, 70);
    d[70] = (uint8_t)(crc >> 8); d[71] = (uint8_t)crc;
    if (lsn.send && lsn.send(d, sizeof d, !lsn.peer)) lsn.out++;
    lsn.sent_us = now;
}

uint16_t FAST(lsn_command)(const uint8_t c[8], uint8_t *o, uint32_t now)
{
    uint8_t want = 0, n = 0;
    const bool hello = c[0] == 'M' && c[1] == 'D' && c[2] == 'L' && c[3] == 'S';
    if (!hello && ((c[0] != 0xC1 && c[0] != 0xC2) || g16(&c[6]) != lsn_crc(c, 6) || (c[0] == 0xC2 && (c[3] ^ c[5]) != 0xFF))) lsn.bad++;
    else {
        lsn.commands++; lsn.last_cmd_us = now;
        if (c[0] == 0xC1) {
            for (int i = 0; i < 5; i++) lsn.ctrl[i] = c[1 + i];
            lsn.ctrl_has = true;
            dgram(now);
        } else if (c[0] == 0xC2) {
            if (c[1] != lsn.epoch) {                    /* a new run: both sides' first real tick is the delay */
                lsn.epoch = c[1];
                lsn.mine_next = lsn.mine_ack = lsn.theirs_next = c[2];
            }
            const bool more = c[2] == (uint8_t)lsn.mine_next && (uint16_t)(lsn.mine_next - lsn.mine_ack) < 32;
            if (more) { lsn.mine[(uint8_t)lsn.mine_next] = c[3]; lsn.mine_next++; dgram(now); }
            want = c[4];
            n = (uint8_t)(lsn.theirs_next - want);
            if (n > 128) n = 0;
            if (n > 8) n = 8;
        }
    }
    const bool same = lsn.peer && lsn.pepoch == lsn.epoch;
    const uint32_t r = lsn.rtt_us / 500;
    for (int i = 0; i < LSN_OUT; i++) o[i] = 0;
    o[0] = 0xD2;
    o[1] = (uint8_t)((lsn.wifi ? LSN_F_WIFI : 0) | (lsn.peer ? LSN_F_PEER : 0) | (lsn.peer && lsn.pctrl_has ? LSN_F_CTRL : 0) | (same ? LSN_F_EPOCH : 0) | LSN_VERSION << 4);
    o[2] = (uint8_t)lsn.mine_next; o[3] = n; o[4] = want;
    o[5] = (uint8_t)(r > 255 ? 255 : r); o[6] = (uint8_t)lsn.missed;
    uint8_t sum = 0x5A;
    for (int i = 0; i < 7; i++) sum = (uint8_t)(sum + o[i]);
    o[7] = sum;
    for (int i = 0; i < 5; i++) o[8 + i] = lsn.pctrl[i];
    for (int i = 0; i < n; i++) o[16 + i] = lsn.theirs[(uint8_t)(want + i)];
    o[24] = (uint8_t)lsn.bad; o[25] = (uint8_t)lsn.resyncs;
    const uint16_t crc = lsn_crc(o, 26);
    o[26] = (uint8_t)(crc >> 8); o[27] = (uint8_t)crc;
    return LSN_OUT;
}

void lsn_in(const uint8_t *d, uint16_t n, uint32_t now)
{
    if (n != LSN_DGRAM || d[0] != 'M' || d[1] != 'D' || d[2] != 'L' || d[3] != '1' || g16(&d[70]) != lsn_crc(d, 70)) return;
    const uint32_t id = g32(&d[4]);
    if (id == lsn.id) return;                           /* our own broadcast */
    if (lsn.peer && id != lsn.peer_id) return;          /* a third adapter */
    const uint16_t seq = g16(&d[8]);
    if (!lsn.peer) { lsn.peer = true; lsn.peer_id = id; lsn.pseq_has = false; }
    if (lsn.pseq_has) {
        const int16_t ahead = (int16_t)(seq - lsn.pseq);
        if (ahead <= 0 && ahead > -200) return;         /* late or repeated: a newer one said more */
        if (ahead > 1 && ahead < 200) lsn.missed += (uint32_t)(ahead - 1);
    }
    lsn.pseq = seq; lsn.pseq_has = true;
    lsn.in++; lsn.peer_us = now;
    lsn.p_t = g32(&d[12]); lsn.p_at = now; lsn.p_t_has = true;
    if (d[10] & 2) {
        const uint32_t r = now - g32(&d[16]) - g32(&d[20]);
        if (r < 5000000u) lsn.rtt_us = r;
    }
    lsn.pctrl_has = (d[10] & 1) != 0;
    for (int i = 0; i < 6; i++) lsn.pctrl[i] = d[24 + i];
    lsn.pepoch = d[11];
    if (d[11] != lsn.epoch || !lsn.epoch) return;       /* not the run we're in: not taken, so it comes again */
    const uint16_t ack = g16(&d[32]), first = g16(&d[34]);
    if ((uint16_t)(ack - lsn.mine_ack) <= (uint16_t)(lsn.mine_next - lsn.mine_ack)) lsn.mine_ack = ack;
    const uint8_t c = d[36] > 32 ? 32 : d[36];
    const uint16_t skip = (uint16_t)(lsn.theirs_next - first);
    for (uint16_t i = skip; i < c; i++) { lsn.theirs[(uint8_t)lsn.theirs_next] = d[37 + i]; lsn.theirs_next++; }
}

void lsn_tick(uint32_t now)
{
    if (lsn.peer && now - lsn.peer_us > LSN_PEER_US) { lsn.peer = lsn.pctrl_has = lsn.p_t_has = lsn.pseq_has = false; lsn.rtt_us = 0; }
    if (now - lsn.sent_us > (lsn.peer ? 20000u : 200000u)) dgram(now);
}
