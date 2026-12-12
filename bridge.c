/* bridge.c - the link adapter's brain (see bridge.h). */
#include "bridge.h"

#define BUS 0x0F

static void copy(uint8_t *d, const uint8_t *s, uint16_t n) { while (n--) *d++ = *s++; }

void bridge_init(bridge_t *b, uint8_t (*rd)(void *), void (*set)(void *, uint8_t), void *hw,
                 bool (*relay_send)(void *, const uint8_t *, uint16_t), void *relay_ctx)
{
    uint8_t *z = (uint8_t *)b;
    for (unsigned i = 0; i < sizeof *b; i++) z[i] = 0;
    link_init(&b->L, rd, set, hw);
    b->relay_send = relay_send; b->relay_ctx = relay_ctx;
    b->peer_role = b->role = BR_ROLE_NONE;
    b->host_seen = b->join_seen = 0xFFFF;
    b->sent_role = 0xFE;
}

void bridge_set_timing(bridge_t *b, uint16_t settle_reads, uint8_t edge_reads)
{
    b->L.settle_reads = settle_reads ? settle_reads : 1;
    b->L.edge_reads = edge_reads ? edge_reads : 1;
}

static void q_clear(bridge_t *b) { b->qh = b->qn = 0; b->held = false; }

static void disarm(bridge_t *b)
{
    if (!b->armed) return;
    b->armed = false;
    link_stop(&b->L);                                  /* every line let go: the console sees the link drop */
    q_clear(b);
}

/* what we tell the other adapter: our console's role, and whether it is there. "There" only while we hear
 * the other adapter too: if its messages stop reaching us (its internet failed one way), we stop saying
 * our console is there, so the other side lets go of its console as well and both games end. */
static uint8_t shown_present(const bridge_t *b) { return (uint8_t)(b->present && b->peer_here); }

static void send_status(bridge_t *b)
{
    uint8_t f[3] = { 'S', b->role, shown_present(b) };
    if (b->relay_up && b->relay_send(b->relay_ctx, f, 3)) { b->sent_role = b->role; b->sent_present = f[2]; b->status_timer = 0; }
}

void (*bridge_tap_in)(const uint8_t *f, uint16_t n);     /* Neo-Pool SMS mode (npsm.c): the room's frames go there */
void (*bridge_tap_up)(bool up);

void bridge_relay_up(bridge_t *b, bool up)
{
    if (bridge_tap_up) bridge_tap_up(up);
    b->relay_up = up;
    if (!up) { b->peer_here = false; b->peer_role = BR_ROLE_NONE; b->peer_present = 0; disarm(b); }
    else b->sent_role = 0xFE;                          /* say where we are again */
}

void bridge_relay_in(bridge_t *b, const uint8_t *f, uint16_t n)
{
    if (!n) return;
    if (bridge_tap_in) { bridge_tap_in(f, n); if (f[0] == 'D') return; }   /* the SMS game's packets aren't ours */
    switch (f[0]) {
    case 'P': b->peer_here = true; b->sent_role = 0xFE; break;   /* tell the newcomer about us */
    case 'W': case 'G': b->peer_here = false; b->peer_role = BR_ROLE_NONE; b->peer_present = 0; disarm(b); break;
    case 'S': if (n >= 3) { b->peer_here = true; b->peer_role = f[1]; b->peer_present = f[2]; } break;
    case 'D':
        b->from_relay++;
        /* kept even before this side is armed: the other side may connect to its console a moment earlier,
           and its first packets (HELLO, SETUP) must not be lost */
        if (n - 1 <= LINK_MAX && n > 1 && b->qn < BR_QUEUE) {
            const uint8_t i = (uint8_t)((b->qh + b->qn) % BR_QUEUE);
            copy(b->q[i], f + 1, (uint16_t)(n - 1)); b->qlen[i] = (uint8_t)(n - 1); b->qn++;
        } else b->dropped++;
        break;
    default: break;                                    /* 'K' and anything newer */
    }
}

/* the console's lines while we are not pulling them: which beacon line is low tells its role */
static void watch(bridge_t *b)
{
    const uint8_t r = (uint8_t)(b->L.hw_read(b->L.ctx) & BUS);
    const uint8_t mine = b->armed ? b->L.low : 0;      /* our own pulls are not the console's */
    if (b->host_seen < 0xFFFF) b->host_seen++;
    if (b->join_seen < 0xFFFF) b->join_seen++;
    if (b->armed && b->L.state >= LK_QUIET) {         /* quiet, then the lines carry data: no beacons now */
        /* the console was there when we both went quiet; if it goes, our link times out back to BEACON
           (at most QUIET's 3 s + the first frame's 1.5 s) and the beacon lines count again */
        if (b->role == BR_ROLE_HOST) b->host_seen = 0; else if (b->role == BR_ROLE_JOIN) b->join_seen = 0;
        return;
    }
    if (!(r & 0x01) && !(mine & 0x01)) b->host_seen = 0;   /* D0: a HOST console's "here" line */
    if (!(r & 0x02) && !(mine & 0x02)) b->join_seen = 0;   /* D1: a JOIN console's */
}

void bridge_frame(bridge_t *b)
{
    watch(b);
    const bool h = b->host_seen < BR_SEEN, j = b->join_seen < BR_SEEN;
    if (!b->armed) b->role = h && !j ? BR_ROLE_HOST : j && !h ? BR_ROLE_JOIN : BR_ROLE_NONE;
    b->present = b->role == BR_ROLE_HOST ? h : b->role == BR_ROLE_JOIN ? j : false;
    if (b->armed && !b->present) b->role = BR_ROLE_NONE;
    if (b->role != b->sent_role || shown_present(b) != b->sent_present || ++b->status_timer >= 120) send_status(b);

    const bool go = b->relay_up && b->peer_here && b->present && b->peer_present && b->role != BR_ROLE_NONE &&
                    b->peer_role != BR_ROLE_NONE && b->role != b->peer_role;
    if (go && !b->armed) {
        b->armed = true;
        link_start(&b->L, b->role == BR_ROLE_JOIN);    /* the opposite role: HOST to a JOIN console */
    } else if (!go && b->armed) disarm(b);
    if (!go && !b->peer_here) q_clear(b);
    if (b->armed) link_frame(&b->L);
}

void bridge_service(bridge_t *b, uint16_t polls)
{
    if (!b->armed) return;
    link_service(&b->L, polls);
    /* this console's packets to the relay (one held back if the relay had no room) */
    for (int k = 0; k < 4; k++) {
        if (!b->held) {
            const int n = link_recv(&b->L, b->hold + 1);
            if (n < 0) break;
            b->hold[0] = 'D'; b->hold_n = (uint8_t)(n + 1); b->held = true;
        }
        if (!b->relay_send(b->relay_ctx, b->hold, b->hold_n)) break;
        b->held = false; b->to_relay++;
    }
    /* the other console's packets to this one */
    if (b->qn && link_can_send(&b->L) && link_send(&b->L, b->q[b->qh], b->qlen[b->qh])) {
        b->qh = (uint8_t)((b->qh + 1) % BR_QUEUE); b->qn--;
    }
}

uint8_t bridge_status(const bridge_t *b)
{
    if (!b->relay_up) return 0;
    if (!b->peer_here) return 1;
    return b->armed && link_connected(&b->L) ? 3 : 2;
}
