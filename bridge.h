/* bridge.h - the link adapter's brain (platform independent; the Pico 2 W glue is pico/main.c).
 *
 * The adapter sits in the console's port 2 where the link cable would go and plays the other console's
 * part, using the game's own link protocol (link/link.c) in the opposite role: if this console is
 * HOST the adapter is JOIN, and the other way round. The packets it gets from its console go over the
 * internet (through the relay server) to the other adapter, which hands them to its console. Each
 * console thinks it has a cable to the other; the game is unchanged.
 *
 * The two adapters mirror their consoles: an adapter only connects to its console ("armed") while the
 * other adapter is in the same room on the relay, both consoles are on their link screen, and one is
 * HOST and the other JOIN. When either console goes away (left the screen, switched off) or the internet
 * connection drops, both adapters let go of their consoles, which then see the link lost (in a game:
 * not counted, after 5 seconds; in the lobby: back to waiting).
 *
 * The adapter never drives a line high and does not answer the TH select line, so the console's
 * pad check sees it as a link partner, and the console's pad code sees an empty port.
 *
 * Frames between the adapters (passed on by the relay as they are):
 *   'S' role present   this console's role (0 HOST, 1 JOIN, 0xFF not seen) and whether it is there
 *   'D' payload...     one link packet
 * From the relay: 'W' alone in the room, 'P' the other adapter is here, 'G' it has gone, 'K' keepalive. */
#ifndef BRIDGE_H
#define BRIDGE_H

#include "link/link.h"                   /* the game's link protocol (link/link.c, as in each Mega Drive game) */

#define BR_QUEUE   64                /* link packets waiting for this console */
#define BR_SEEN    90                /* frames a console's beacon line counts as "seen" (1.5 s) */
#define BR_ROLE_HOST 0
#define BR_ROLE_JOIN 1
#define BR_ROLE_NONE 0xFF

typedef struct {
    link_t   L;                      /* the link to this console, played in the opposite role */
    bool   (*relay_send)(void *ctx, const uint8_t *frame, uint16_t n);   /* false: no room now, try later */
    void    *relay_ctx;

    bool     relay_up;               /* connected to the relay server */
    bool     peer_here;              /* the other adapter is in the room */
    uint8_t  peer_role, peer_present;
    uint8_t  role;                   /* this console's role as seen on its lines */
    bool     present;
    uint16_t host_seen, join_seen;   /* frames since the console's HOST / JOIN beacon line was low */
    bool     armed;
    uint16_t status_timer;
    uint8_t  sent_role, sent_present;

    uint8_t  q[BR_QUEUE][LINK_MAX];  /* packets from the other console, for this one */
    uint8_t  qlen[BR_QUEUE], qh, qn;
    bool     held;  uint8_t hold[LINK_MAX + 1]; uint8_t hold_n;   /* a packet for the relay that didn't fit yet */

    uint32_t to_relay, from_relay, dropped;
} bridge_t;

void bridge_init(bridge_t *b, uint8_t (*rd)(void *), void (*set)(void *, uint8_t), void *hw,
                 bool (*relay_send)(void *, const uint8_t *, uint16_t), void *relay_ctx);
/* how many of this adapter's reads make the console's settling times (link_t settle_reads, edge_reads): a fast
 * adapter must wait as long as a console does after the strobe moves, or it reads lines still rising */
void bridge_set_timing(bridge_t *b, uint16_t settle_reads, uint8_t edge_reads);
void bridge_frame(bridge_t *b);                       /* every 1/60 s */
void bridge_service(bridge_t *b, uint16_t polls);     /* as often as possible: the console's link */
void bridge_relay_up(bridge_t *b, bool up);           /* the connection to the relay came up / went down */
void bridge_relay_in(bridge_t *b, const uint8_t *f, uint16_t n);   /* a frame from the relay */

/* what the LED shows: 0 no relay, 1 waiting for the other adapter, 2 both adapters, waiting for the
 * consoles, 3 linked */
uint8_t bridge_status(const bridge_t *b);

/* while set (Neo-Pool SMS mode, npsm.c), the room's frames and its up/down go to these too ("D" frames only there) */
extern void (*bridge_tap_in)(const uint8_t *f, uint16_t n);
extern void (*bridge_tap_up)(bool up);

#endif
