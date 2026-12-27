/* chan.c - numbered, acknowledged link packets between the two adapters (see chan.h). */
#include "chan.h"

static void put16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
static uint16_t get16(const uint8_t *p) { return (uint16_t)(p[0] << 8 | p[1]); }
static void copy(uint8_t *d, const uint8_t *s, uint16_t n) { while (n--) *d++ = *s++; }

void chan_init(chan_t *c, bridge_t *b, bool (*out)(void *, const uint8_t *, uint16_t), void *ctx)
{
    uint8_t *z = (uint8_t *)c;
    for (unsigned i = 0; i < sizeof *c; i++) z[i] = 0;
    c->b = b; c->out = out; c->ctx = ctx;
}

static void session_reset(chan_t *c)
{
    c->tx_base = c->tx_next = 0;
    c->rx_next = 0;
    for (int i = 0; i < CH_WIN; i++) c->ooo_has[i] = false;
    c->ack_due = false;
}

static void hdr(const chan_t *c, uint8_t *m, uint8_t kind) { m[0] = 1; put16(&m[1], c->epoch); m[3] = kind; }

static void send_r(chan_t *c, uint16_t seq)
{
    uint8_t m[8 + LINK_MAX];
    const uint8_t i = (uint8_t)(seq % CH_WIN);
    hdr(c, m, 'R'); put16(&m[4], seq); put16(&m[6], c->rx_next);
    copy(&m[8], c->tx[i], c->tx_n[i]);
    c->out(c->ctx, m, (uint16_t)(8 + c->tx_n[i]));     /* lost or refused: sent again later */
    c->ack_due = false;
}

static void send_ack(chan_t *c)
{
    uint8_t m[6];
    hdr(c, m, 'A'); put16(&m[4], c->rx_next);
    if (c->out(c->ctx, m, 6)) c->ack_due = false;
}

void chan_up(chan_t *c, bool up, uint16_t epoch, uint32_t now)
{
    c->up = up; c->epoch = epoch; c->now = now;
    c->peer = false;
    session_reset(c);
    bridge_relay_up(c->b, up);
}

bool chan_from_bridge(chan_t *c, const uint8_t *f, uint16_t n)
{
    if (!c->up || !n) return true;                     /* no room: nobody to send it to */
    if (f[0] == 'S' && n >= 3) {
        uint8_t m[6];
        hdr(c, m, 'S'); m[4] = f[1]; m[5] = f[2];
        return c->out(c->ctx, m, 6);
    }
    if (f[0] != 'D' || n < 2 || n - 1 > LINK_MAX) return true;
    if (!c->peer) return true;                         /* the bridge only sends these with a peer */
    if ((uint16_t)(c->tx_next - c->tx_base) >= CH_WIN) return false;   /* the window is full: later */
    const uint8_t i = (uint8_t)(c->tx_next % CH_WIN);
    copy(c->tx[i], f + 1, (uint16_t)(n - 1)); c->tx_n[i] = (uint8_t)(n - 1);
    if (c->tx_next == c->tx_base) c->tx_progress = c->now;
    send_r(c, c->tx_next);
    c->tx_next++; c->tx_sent++;
    return true;
}

static void acked(chan_t *c, uint16_t a)               /* the other expects `a` next: everything before is in */
{
    const uint16_t ahead = (uint16_t)(a - c->tx_base), out = (uint16_t)(c->tx_next - c->tx_base);
    if (ahead && ahead <= out) { c->tx_base = a; c->tx_progress = c->now; }
}

static bool deliver(chan_t *c, const uint8_t *p, uint16_t n)
{
    if (c->b->qn >= BR_QUEUE) return false;            /* the bridge is full: not taken, so not acked */
    uint8_t f[1 + LINK_MAX];
    f[0] = 'D'; copy(&f[1], p, n);
    bridge_relay_in(c->b, f, (uint16_t)(n + 1));
    return true;
}

static void received(chan_t *c, uint16_t seq, const uint8_t *p, uint16_t n)
{
    const uint16_t d = (uint16_t)(seq - c->rx_next);
    if (!c->ack_due) c->ack_since = c->now;
    c->ack_due = true;                                 /* every packet is answered (an old one: our ack was lost) */
    if (d == 0) {
        if (!deliver(c, p, n)) return;
        /* it may also be waiting among the early ones (the bridge was full when its turn came): left there, it would be
           handed over again in place of the packet CH_WIN later */
        c->ooo_has[seq % CH_WIN] = false;
        c->rx_next++;
        for (;;) {                                     /* anything that came early and is next now */
            const uint8_t i = (uint8_t)(c->rx_next % CH_WIN);
            if (!c->ooo_has[i]) break;
            if (!deliver(c, c->ooo[i], c->ooo_n[i])) break;
            c->ooo_has[i] = false; c->rx_next++;
        }
    } else if (d < CH_WIN) {                           /* early: kept until the ones before arrive */
        const uint8_t i = (uint8_t)(seq % CH_WIN);
        if (!c->ooo_has[i]) { copy(c->ooo[i], p, n); c->ooo_n[i] = (uint8_t)n; c->ooo_has[i] = true; }
        else c->dups++;
    } else c->dups++;                                  /* already taken (or too far ahead to keep) */
}

static bool same_id(const char *a, const char *b)
{
    for (int i = 0; i < CH_ID; i++) { if (a[i] != b[i]) return false; if (!a[i]) return true; }
    return true;
}

void chan_in(chan_t *c, const char *sender, const uint8_t *m, uint16_t n)
{
    if (!c->up || n < 4 || m[0] != 1) return;
    const uint16_t ep = get16(&m[1]);
    if (c->peer && !same_id(sender, c->peer_id)) { c->stale++; return; }   /* a third adapter: not ours */
    if (!c->peer) {
        c->peer = true;
        for (int i = 0; i <= CH_ID; i++) c->peer_id[i] = 0;
        for (int i = 0; i < CH_ID && sender[i]; i++) c->peer_id[i] = sender[i];
        c->peer_epoch = ep;
        session_reset(c);
        bridge_relay_in(c->b, (const uint8_t *)"P", 1);
    } else if (ep != c->peer_epoch) {                  /* it started again: so do we */
        bridge_relay_in(c->b, (const uint8_t *)"G", 1);
        c->peer_epoch = ep;
        session_reset(c);
        bridge_relay_in(c->b, (const uint8_t *)"P", 1);
    }
    c->peer_heard = c->now;
    switch (m[3]) {
    case 'S': if (n >= 6) bridge_relay_in(c->b, &m[3], 3); break;
    case 'A': if (n >= 6) acked(c, get16(&m[4])); break;
    case 'R':
        if (n >= 8 && n - 8 <= LINK_MAX) { acked(c, get16(&m[6])); received(c, get16(&m[4]), &m[8], (uint16_t)(n - 8)); }
        break;
    default: break;
    }
}

void chan_tick(chan_t *c, uint32_t now)
{
    c->now = now;
    if (!c->up) return;
    if (c->peer && now - c->peer_heard > CH_PEER_MS) {     /* the other adapter has gone quiet */
        c->peer = false;
        session_reset(c);
        bridge_relay_in(c->b, (const uint8_t *)"G", 1);
        return;
    }
    if (c->tx_base != c->tx_next && now - c->tx_progress > CH_RESEND_MS) {
        for (uint16_t s = c->tx_base; s != c->tx_next; s++) { send_r(c, s); c->resent++; }
        c->tx_progress = now;
    }
    if (c->ack_due && now - c->ack_since >= CH_ACK_MS) send_ack(c);
}
