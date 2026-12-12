/* chan.h - the adapters' channel to each other through the public message server (platform independent).
 *
 * The two adapters of a game meet on a room topic of the MQTT server (the browser page sets the room).
 * The server passes messages on but may lose one now and then, or (rarely) repeat or reorder one, so the
 * link packets go numbered and acknowledged: kept until the other adapter confirms them, sent again if it
 * doesn't, taken in order and only once. The bridge's status frames ('S', sent every 2 s) go as they are
 * and double as the heartbeat: nothing from the other adapter for CH_PEER_MS = it has gone.
 *
 * Each adapter's messages carry its epoch (a new number every time it joins a room), so a restarted
 * adapter is recognised and both ends start their numbering again (the consoles lose the link then).
 *
 *   [1][epoch 2]['S'][role][present]
 *   [1][epoch 2]['R'][seq 2][ack 2][link packet...]     ack = the next seq expected from the other
 *   [1][epoch 2]['A'][ack 2]
 * Only messages from one other adapter are taken (the first one heard in the room). */
#ifndef CHAN_H
#define CHAN_H

#include "bridge.h"

#define CH_WIN       16              /* packets in flight */
#define CH_RESEND_MS 700             /* no progress for this long: everything unacknowledged again */
#define CH_ACK_MS    60              /* an acknowledgement waits at most this long for a packet to ride on */
#define CH_PEER_MS   9000            /* nothing from the other adapter for this long: it has gone */
#define CH_ID        8               /* adapter id length (hex) */

typedef struct {
    bridge_t *b;
    bool    (*out)(void *ctx, const uint8_t *m, uint16_t n);   /* publish to the room; false: no room now */
    void     *ctx;
    bool      up;                    /* in a room */
    uint16_t  epoch;
    uint32_t  now;

    bool      peer;                  /* another adapter heard */
    char      peer_id[CH_ID + 1];
    uint16_t  peer_epoch;
    uint32_t  peer_heard;

    uint16_t  tx_base, tx_next;      /* oldest unacknowledged, next new */
    uint8_t   tx[CH_WIN][LINK_MAX];  uint8_t tx_n[CH_WIN];
    uint32_t  tx_progress, tx_sent;

    uint16_t  rx_next;
    uint8_t   ooo[CH_WIN][LINK_MAX]; uint8_t ooo_n[CH_WIN]; bool ooo_has[CH_WIN];
    bool      ack_due; uint32_t ack_since;

    uint32_t  resent, dups, stale;
} chan_t;

void chan_init(chan_t *c, bridge_t *b, bool (*out)(void *, const uint8_t *, uint16_t), void *ctx);
void chan_up(chan_t *c, bool up, uint16_t epoch, uint32_t now);   /* joined / left the room (epoch: new each join) */
bool chan_from_bridge(chan_t *c, const uint8_t *f, uint16_t n);   /* the bridge's relay_send */
void chan_in(chan_t *c, const char *sender, const uint8_t *m, uint16_t n);   /* a message from the room */
void chan_tick(chan_t *c, uint32_t now_ms);                        /* often (resends, acks, the peer's timeout) */

#endif
