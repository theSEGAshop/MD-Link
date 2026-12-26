/* link.c - two consoles over a Zero Tolerance link cable (see link.h). */
#ifdef NP_LINKDBG                    /* Neo-Pool MD's debug build only: records what the link did */
#include "linkdbg.h"
#define LDBG(x) x
#else
#define LDBG(x)
#endif
#include "link.h"

#define BUS      0x0F
#define STROBE   0x10
#define SETTLE   12                 /* a console's reads after a strobe edge before the bus is read (released lines rise slowly) */

static uint8_t present_bit(bool host) { return host ? 0x01 : 0x02; }
static uint8_t ready_bit(bool host)   { return host ? 0x04 : 0x08; }

uint8_t link_crc8(const uint8_t *p, uint8_t n)          /* CRC-8, polynomial 0x07 */
{
    uint8_t c = 0;
    while (n--) {
        c ^= *p++;
        for (uint8_t k = 0; k < 8; k++) c = (uint8_t)((c & 0x80) ? (c << 1) ^ 0x07 : c << 1);
    }
    return c;
}

static void set_low(link_t *l, uint8_t m) { l->low = m; l->hw_set(l->ctx, m); }
static void toggle(link_t *l) { set_low(l, (uint8_t)(l->low ^ STROBE)); }
static void drive(link_t *l, uint8_t nib) { set_low(l, (uint8_t)((l->low & STROBE) | (~nib & BUS))); }
static void release_bus(link_t *l) { set_low(l, (uint8_t)(l->low & STROBE)); }

void link_init(link_t *l, uint8_t (*rd)(void *), void (*set)(void *, uint8_t), void *ctx)
{
    uint8_t *b = (uint8_t *)l;
    for (unsigned i = 0; i < sizeof *l; i++) b[i] = 0;
    l->hw_read = rd; l->hw_set = set; l->ctx = ctx;
    l->settle_reads = SETTLE; l->edge_reads = 1;
    l->state = LK_OFF;
    l->next_seq = 1;
    set_low(l, 0);
}

static void to_beacon(link_t *l)
{
    l->state = LK_BEACON;
    l->count = 0; l->hold = 0; l->alone = 0;
    set_low(l, 0);
}

void link_start(link_t *l, bool host)
{
    l->host = host;
    l->out_wait = false; l->in_ready = false; l->in_last = 0;   /* a new session starts clean */
    to_beacon(l);
}
void link_stop(link_t *l) { l->state = LK_OFF; set_low(l, 0); }

bool link_connected(const link_t *l) { return l->state == LK_RUN && l->peer_ready_seen; }

static uint8_t tx_nibble(const link_t *l)
{
    const uint8_t b = l->tx[l->tx_nib >> 1];
    return (l->tx_nib & 1) ? (uint8_t)(b & 15) : (uint8_t)(b >> 4);
}

/* our turn: the next frame (the waiting packet, or an empty one) */
static void begin_send(link_t *l)
{
    const uint8_t n = l->out_wait ? l->out_len : 0;
    l->tx[0] = n;
    l->tx[1] = l->out_wait ? l->out_seq : 0;
    l->tx[2] = l->in_last;
    for (uint8_t i = 0; i < n; i++) l->tx[3 + i] = l->out[i];
    l->tx[3 + n] = link_crc8(l->tx, (uint8_t)(3 + n));
    l->tx_bytes = (uint8_t)(n + 4);
    l->tx_nib = 0;
    l->sending = true;
    drive(l, tx_nibble(l));
    toggle(l);
}

static void run_begin(link_t *l)
{
    l->state = LK_RUN;
    l->quiet_frames = 0;
    l->peer_ready_seen = false;                         /* set by the first good frame */
    l->peer_seen = (uint8_t)((l->hw_read(l->ctx) >> 4) & 1);
    l->sending = false; l->rx_done = false; l->rx_nib = 0; l->rx_need = 0xFF;
    /* the packets carry over a reconnect (link_start clears them): the one in flight is sent again and a
       repeat of the last one taken in is recognised by its seq */
    if (l->host) begin_send(l);
}

static void frame_in(link_t *l)
{
    const uint8_t n = l->rx_need;
    if (link_crc8(l->rx, (uint8_t)(n - 1)) != l->rx[n - 1]) { l->frames_bad++; return; }
    l->frames_ok++;
    LDBG(if (!l->peer_ready_seen) ld_up();)
    l->bytes += n;
    l->peer_ready_seen = true;
    const uint8_t len = l->rx[0], seq = l->rx[1], ack = l->rx[2];
    if (l->out_wait && ack == l->out_seq) { l->out_wait = false; l->packets_out++; }
    if (len && seq && seq != l->in_last && !l->in_ready) {   /* new: take it (busy: not acked, so it comes again) */
        for (uint8_t i = 0; i < len; i++) l->in[i] = l->rx[3 + i];
        l->in_len = len; l->in_ready = true; l->in_last = seq; l->packets_in++;
    }
}

static uint8_t settled_bus(link_t *l)
{
    uint8_t v = 0;
    for (uint16_t k = 0; k < l->settle_reads; k++) v = l->hw_read(l->ctx);
    for (uint8_t same = 0, k = 0; same < 3 && k < 64; k++) {
        const uint8_t w = l->hw_read(l->ctx);
        if ((w & BUS) == (v & BUS)) same++; else { same = 0; v = w; LDBG(ld.unsteady++;) }
    }
    return (uint8_t)(v & BUS);
}

/* the other console just moved: our move */
static void on_move(link_t *l)
{
    l->moves++;
    LDBG(ld_move(l);)
    l->quiet_frames = 0;
    if (l->sending) {                                   /* the receiver took our last nibble */
        l->tx_nib++;
        if (l->tx_nib < (uint8_t)(l->tx_bytes * 2)) { drive(l, tx_nibble(l)); toggle(l); }
        else {                                          /* whole frame sent: let go of the bus, their turn */
            release_bus(l); toggle(l);
            l->sending = false; l->rx_done = false; l->rx_nib = 0; l->rx_need = 0xFF;
        }
    } else if (!l->rx_done) {                           /* a nibble for us */
        const uint8_t nib = settled_bus(l);
        uint8_t *b = &l->rx[l->rx_nib >> 1];
        *b = (l->rx_nib & 1) ? (uint8_t)((*b & 0xF0) | nib) : (uint8_t)(nib << 4);
        l->rx_nib++;
        if (l->rx_nib == 2) {                           /* the length byte */
            if (l->rx[0] > LINK_MAX) { LDBG(ld_drop(l, 'L');) l->frames_bad++; l->resyncs++; to_beacon(l); return; }   /* lost step */
            l->rx_need = (uint8_t)(l->rx[0] + 4);
        }
        if (l->rx_need != 0xFF && l->rx_nib == (uint8_t)(l->rx_need * 2)) { frame_in(l); l->rx_done = true; }
        toggle(l);                                      /* ack */
    } else begin_send(l);                               /* they let go of the bus: our turn */
}

void link_service(link_t *l, uint16_t polls)
{
    if (l->state != LK_RUN) return;
    while (polls--) {
        const uint8_t s = (uint8_t)((l->hw_read(l->ctx) >> 4) & 1);
        if (s == l->peer_seen) continue;
        bool glitch = false;                           /* a glitch, not an edge */
        for (uint8_t k = 0; k < l->edge_reads && !glitch; k++) glitch = (uint8_t)((l->hw_read(l->ctx) >> 4) & 1) != s;
        if (glitch) { LDBG(ld.glitch++;) continue; }
        l->peer_seen = s;
        on_move(l);
        if (l->state != LK_RUN) return;
    }
}

void link_frame(link_t *l)
{
    const uint8_t r = l->hw_read(l->ctx), bus = (uint8_t)(r & BUS), strobe = (uint8_t)((r >> 4) & 1);
    const bool h = l->host;
    const uint8_t peer_present = present_bit(!h), peer_ready = ready_bit(!h);
    switch (l->state) {
    case LK_BEACON:
        set_low(l, present_bit(h));
        /* exactly the two "I'm here" lines (and perhaps the other's "ready"): after a hiccup the other console may
           still be stuck part-way through a frame, holding any old nibble on the bus, and that is not a hello */
        if (strobe && (uint8_t)(bus | peer_ready) == (uint8_t)(BUS & ~(present_bit(h) | peer_present))) l->count++; else l->count = 0;
        if (l->count >= 4) { l->state = LK_READY; l->count = 0; l->hold = 0; }
        break;
    case LK_READY:
        set_low(l, (uint8_t)(present_bit(h) | ready_bit(h)));
        l->hold++;
        if (!(bus & peer_ready)) l->count++;            /* frames the other has been ready (not in a row) */
        {
            const bool gone = (bus & peer_present) && (bus & peer_ready);
            /* leave once we've both been ready long enough, or as soon as the other has left after seeing
               us ready (it only leaves once it has); a console that vanishes sends us back to the start */
            if ((l->hold >= 16 && l->count >= 4) || (gone && l->count)) {
                l->state = LK_QUIET; l->count = 0; l->hold = 0; set_low(l, 0);
            } else if (gone && l->hold > 120) to_beacon(l);
        }
        break;
    case LK_QUIET:
        if (bus == BUS && strobe) l->count++; else l->count = 0;
        /* only the other's "I'm here": it is starting from the top (it dropped later than we did), so we must too.
           Waiting for a quiet bus here used to cost 3 seconds, most of what the game allows before LINK LOST. */
        if (strobe && bus == (uint8_t)(BUS & ~peer_present)) { if (++l->alone >= 6) { to_beacon(l); break; } } else l->alone = 0;
        if (++l->hold > 180) { l->resyncs++; to_beacon(l); break; }   /* never went quiet: start again */
        if (l->count >= (h ? 24 : 8)) run_begin(l);
        break;
    case LK_RUN:
        /* until the first good frame, the other side may still be counting its quiet frames: a console
           whose main loop runs slower than 60 Hz (a busy screen) counts them more slowly than a link
           adapter does, so the start gets longer */
        if (++l->quiet_frames > (l->peer_ready_seen ? LINK_TIMEOUT : LINK_START_TIMEOUT)) { LDBG(ld_drop(l, 'T');) l->resyncs++; to_beacon(l); }
        break;
    default: break;
    }
}

bool link_can_send(const link_t *l) { return link_connected(l) && !l->out_wait; }

bool link_send(link_t *l, const uint8_t *p, uint8_t n)
{
    if (!link_can_send(l) || n == 0 || n > LINK_MAX) return false;
    for (uint8_t i = 0; i < n; i++) l->out[i] = p[i];
    l->out_len = n;
    l->out_seq = l->next_seq;
    l->next_seq = (uint8_t)(l->next_seq == 255 ? 1 : l->next_seq + 1);
    l->out_wait = true;
    return true;
}

int link_recv(link_t *l, uint8_t *p)
{
    if (!l->in_ready) return -1;
    for (uint8_t i = 0; i < l->in_len; i++) p[i] = l->in[i];
    l->in_ready = false;
    return l->in_len;
}
