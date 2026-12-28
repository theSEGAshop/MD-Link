/* p2p.c - see p2p.h */
#include <string.h>
#include "p2p.h"
#include "npl_sec.h"

static void p32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }
static uint32_t g32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static uint16_t g16(const uint8_t *p) { return (uint16_t)(p[0] << 8 | p[1]); }
static void putaddr(uint8_t *p, p2p_addr_t a) { p32(p, a.ip); p[4] = (uint8_t)(a.port >> 8); p[5] = (uint8_t)a.port; }
static bool eq(p2p_addr_t a, p2p_addr_t b) { return a.ip == b.ip && a.port == b.port; }
static bool usable(p2p_addr_t a)
{
    const uint8_t t = (uint8_t)(a.ip >> 24);
    return a.port && t && t != 127 && t < 224;
}

void p2p_start(p2p_t *p, const uint8_t key[32], const char *id, const uint8_t rnd[32], p2p_addr_t home, uint32_t now)
{
    p2p_t k;
    memset(&k, 0, sizeof k);
    k.udp = p->udp; k.room = p->room; k.ctx = p->ctx;
    memcpy(k.stun, p->stun, sizeof k.stun);
    *p = k;
    memcpy(p->key, key, 32); strncpy(p->id, id, P2P_ID);
    memcpy(p->ses, rnd, 8);
    memcpy(p->txid[0], &rnd[8], 12); memcpy(p->txid[1], &rnd[20], 12);
    p->home = home; p->t0 = now; p->on = true;
}
void p2p_stop(p2p_t *p) { p->on = p->open = p->open2 = false; }

static bool hard(const p2p_t *p) { return p->seen[0].port && p->seen[1].port && !eq(p->seen[0], p->seen[1]); }
static p2p_addr_t ext(const p2p_t *p) { return p->seen[0].port ? p->seen[0] : p->seen[1]; }

/* ---- STUN (RFC 8489): a 20-byte question; the answer says which address it came from ---- */
static void ask(p2p_t *p, int i, uint32_t now)
{
    uint8_t q[20] = { 0, 1, 0, 0, 0x21, 0x12, 0xA4, 0x42 };
    memcpy(&q[8], p->txid[i], 12);
    p->stun_sent[i] = true; p->stun_at[i] = now;
    p->udp(p->ctx, p->stun[i], q, sizeof q);
}
static bool answer(p2p_t *p, p2p_addr_t from, const uint8_t *d, uint16_t n)
{
    if (n < 20 || d[0] != 1 || d[1] != 1 || g32(&d[4]) != 0x2112A442u) return false;
    for (int i = 0; i < P2P_STUN; i++) {
        if (!p->stun_sent[i] || !eq(from, p->stun[i]) || memcmp(&d[8], p->txid[i], 12)) continue;
        uint32_t end = 20u + g16(&d[2]), at = 20;
        if (end > n) return true;
        p2p_addr_t a = { 0, 0 };
        while (at + 4 <= end) {
            const uint16_t type = g16(&d[at]), len = g16(&d[at + 2]);
            if (at + 4 + len > end) break;
            if ((type == 0x0020 || (type == 0x0001 && !a.port)) && len >= 8 && d[at + 5] == 1) {
                a.port = g16(&d[at + 6]); a.ip = g32(&d[at + 8]);
                if (type == 0x0020) { a.port ^= 0x2112; a.ip ^= 0x2112A442u; }
            }
            at += 4 + ((len + 3u) & ~3u);
        }
        if (usable(a) && !eq(a, p->seen[i])) { p->seen[i] = a; p->sig_now = true; }
        return true;
    }
    return true;
}

/* ---- the room message ---- */
static void seal(const p2p_t *p, const char *sender, uint8_t *m)
{
    uint8_t ks[32]; hmac_t h;
    hmac_init(&h, p->key, 32); hmac_update(&h, "NPLQ", 4); hmac_update(&h, sender, P2P_ID); hmac_update(&h, m, 15); hmac_final(&h, ks);
    for (int i = 0; i < 12; i++) m[15 + i] ^= ks[i];
}
static void tell(p2p_t *p, uint32_t now)
{
    uint8_t m[P2P_SIG];
    const p2p_addr_t e = ext(p);
    m[0] = 'P'; m[1] = 1;
    m[2] = (uint8_t)((e.port ? P2P_S_EXT : 0) | (hard(p) ? P2P_S_HARD : 0) | (p->pses_has ? P2P_S_GOT : 0));
    p32(&m[3], ++p->sig_ctr); memcpy(&m[7], p->ses, 8);
    putaddr(&m[15], e); putaddr(&m[21], p->home);
    seal(p, p->id, m);
    if (p->room(p->ctx, m, sizeof m)) p->sig_now = false;
    p->sig_sent = true; p->sig_at = now;
}
void p2p_room_in(p2p_t *p, const char *sender, const uint8_t *in, uint16_t n, uint32_t now)
{
    if (!p->on || n != P2P_SIG || in[0] != 'P' || in[1] != 1 || strlen(sender) != P2P_ID || !strcmp(sender, p->id)) return;
    if (p->pses_has && strcmp(sender, p->peer_id)) return;         /* a third adapter */
    uint8_t m[P2P_SIG];
    memcpy(m, in, sizeof m);
    const uint32_t c = g32(&m[3]);
    const bool fresh = !p->pses_has || memcmp(p->pses, &m[7], 8);
    if (!fresh && c <= p->psig_ctr) return;
    seal(p, sender, m);
    if (fresh) {                                                  /* it has started a game (again) */
        strcpy(p->peer_id, sender);
        memcpy(p->pses, &m[7], 8); p->pses_has = true;
        p->open = p->open2 = false; p->rx = 0; p->both_at = now;
        p->sig_now = true;
    }
    p->psig_ctr = c; p->pflags = m[2];
    if (!(m[2] & P2P_S_GOT)) p->sig_now = true;                   /* it hasn't got ours */
    p->pext = (p2p_addr_t){ g32(&m[15]), g16(&m[19]) };
    p->phome = (p2p_addr_t){ g32(&m[21]), g16(&m[25]) };
    p->probed = false;                                            /* knock at once */
}

/* ---- the packets ---- */
static void tag(const p2p_t *p, bool ours, const uint8_t *d, uint16_t n, uint8_t out[P2P_TAG])
{
    uint8_t t[32]; hmac_t h;
    hmac_init(&h, p->key, 32); hmac_update(&h, "NPLU", 4);
    hmac_update(&h, ours ? p->id : p->peer_id, P2P_ID);
    hmac_update(&h, ours ? p->ses : p->pses, 8); hmac_update(&h, ours ? p->pses : p->ses, 8);
    hmac_update(&h, d, n); hmac_final(&h, t);
    memcpy(out, t, P2P_TAG);
}
static uint16_t wrap(p2p_t *p, uint8_t *d, uint8_t kind, const uint8_t *data, uint16_t n)
{
    memcpy(d, "MDLP", 4); d[4] = kind; p32(&d[5], ++p->tx);
    if (n) memcpy(&d[P2P_HEAD], data, n);
    tag(p, true, d, (uint16_t)(P2P_HEAD + n), &d[P2P_HEAD + n]);
    return (uint16_t)(P2P_HEAD + n + P2P_TAG);
}
bool p2p_send(p2p_t *p, const uint8_t data[P2P_DATA])
{
    if (!p->on || !p->open) return false;
    uint8_t d[P2P_UDP];
    p->udp(p->ctx, p->to, d, wrap(p, d, 2, data, P2P_DATA));
    return true;
}
static void probe(p2p_t *p, uint32_t now)
{
    uint8_t d[P2P_UDP];
    p->probed = true; p->probe_at = now;
    const uint16_t n = wrap(p, d, p->open ? 1 : 0, NULL, 0);
    if (p->open) { p->udp(p->ctx, p->to, d, n); return; }
    if (usable(p->pext)) p->udp(p->ctx, p->pext, d, n);
    if (usable(p->phome) && !eq(p->phome, p->pext)) p->udp(p->ctx, p->phome, d, n);
}
int p2p_udp_in(p2p_t *p, p2p_addr_t from, const uint8_t *d, uint16_t n, uint8_t out[P2P_DATA], uint32_t now)
{
    if (!p->on || answer(p, from, d, n)) return 0;
    if (!p->pses_has || (n != P2P_HEAD + P2P_TAG && n != P2P_UDP) || memcmp(d, "MDLP", 4) || d[4] > 2 || (d[4] == 2) != (n == P2P_UDP)) return 0;
    uint8_t t[P2P_TAG];
    tag(p, false, d, (uint16_t)(n - P2P_TAG), t);
    if (!sec_equal(t, &d[n - P2P_TAG], P2P_TAG)) { p->bad++; return 0; }
    const uint32_t c = g32(&d[5]);
    if (c + 64 < p->rx) return 0;                                 /* long out of date, or sent again by someone */
    p->heard = now;
    if (c > p->rx) { p->rx = c; p->to = from; }
    if (!p->open) { p->open = true; p->opened++; p->probed = false; }     /* and tell it that we hear it */
    if (d[4]) p->open2 = true;
    if (d[4] != 2) return 0;
    memcpy(out, &d[P2P_HEAD], P2P_DATA);
    return P2P_DATA;
}

void p2p_tick(p2p_t *p, uint32_t now)
{
    if (!p->on) return;
    if (p->open && now - p->heard > P2P_LOST_MS) {                /* gone: look for a way through again */
        p->open = p->open2 = false; p->both_at = now; p->sig_now = true;
        for (int i = 0; i < P2P_STUN; i++) p->stun_sent[i] = false;
    }
    if (!p->open)
        for (int i = 0; i < P2P_STUN; i++)
            if (p->stun[i].ip && (!p->stun_sent[i] || now - p->stun_at[i] > (p->seen[i].port ? 10000u : 500u))) ask(p, i, now);
    /* the room: soon while there's news (at once when it's our address, or it asks), else now and then until we're through */
    const uint32_t gap = p->sig_now ? 300 : p->open ? 10000 : 2000;
    if ((ext(p).port || now - p->t0 > 1500) && (!p->sig_sent || now - p->sig_at > gap)) tell(p, now);
    if (p->pses_has && (!p->probed || now - p->probe_at > (p->open2 ? 1000u : 60u))) probe(p, now);
}

uint8_t p2p_state(const p2p_t *p, uint32_t now)
{
    if (!p->on) return P2P_OFF;
    if (p->open) return P2P_OPEN;
    if (!ext(p).port && now - p->t0 > 6000) return P2P_NOSTUN;    /* no answer from outside: UDP is blocked here */
    if (!p->pses_has) return P2P_ALONE;
    return now - p->both_at > P2P_BLOCK_MS ? P2P_BLOCKED : P2P_TRYING;
}
