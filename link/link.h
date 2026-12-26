/* link.h - two consoles joined by a Zero Tolerance link cable on controller port 2 (platform independent).
 *
 * The cable: pins 1-4 (D0-D3) and 8 (GND) straight through, 7 (TH) and 9 (TR) crossed, 5 and 6 unused.
 * So the four data lines are one shared bus, and each console's TR line arrives at the other's TH.
 * Nothing here ever drives a line high: a line is either left as an input (pulled up, reads 1) or driven
 * low ("open drain"), so the two consoles can never fight each other on a line.
 *
 *   D0-D3  shared 4-bit bus, wired-AND
 *   TR     our strobe out (open drain), arrives at the other console's TH
 *   TH     the other console's strobe, read as an input
 *
 * Connecting (a few frames each, both consoles on the link screen, one HOST and one JOIN):
 *   BEACON  the host pulls D0 low, the joiner D1 ("I'm here"); seeing the other there for 4 frames, each also
 *           pulls its "ready" line (host D2, joiner D3) and holds it at least 16 frames
 *   QUIET   seeing the other ready, each lets go of every line; once the bus has been all high for 8 frames
 *           (joiner) / 24 frames (host) the joiner listens and the host starts
 *   RUN     strict ping-pong: every move is one toggle of our strobe, answered by one toggle of the other's.
 *           The sender puts a nibble on the bus and toggles; the receiver reads it and toggles back (ack).
 *           After a whole frame the sender lets go of the bus and toggles once more ("your turn"), and the
 *           other console sends its frame. Frames go back and forth all the time (empty ones keep the link
 *           alive); no move from the other side for LINK_TIMEOUT frames = disconnected, back to BEACON.
 * A frame: [len][seq][ack][len bytes of payload][crc8]. One packet at a time each way, resent until acked
 * (stop and wait), so packets arrive once each and in order.
 *
 * The same protocol suits a Pico/ESP adapter on port 2 later: the adapter plays the other console's part. */
#ifndef LINK_H
#define LINK_H

#include <stdint.h>
#include <stdbool.h>

#define LINK_MAX      48           /* payload bytes per packet */
#define LINK_TIMEOUT  30           /* frames without a move from the other console: disconnected */
#define LINK_START_TIMEOUT 90      /* the same, before the first good frame (the other may start later) */

enum { LK_OFF, LK_BEACON, LK_READY, LK_QUIET, LK_RUN };

typedef struct {
    /* hardware: read = bit 0-3 the bus, bit 4 the other console's strobe (our TH); set = lines to pull low,
       bit 0-3 the bus, bit 4 our strobe (TR); every other line an input */
    uint8_t (*hw_read)(void *ctx);
    void    (*hw_set)(void *ctx, uint8_t low);
    void    *ctx;

    uint8_t  state, host;
    uint8_t  low;                  /* lines we pull low now */
    uint8_t  peer_seen;            /* the other strobe as last seen (1 = high) */
    uint16_t count, hold;          /* frames in the current connect step */
    uint8_t  alone;                /* QUIET: frames the other console has been back at BEACON */
    uint16_t quiet_frames;         /* frames since the other console last moved (RUN) */
    bool     peer_ready_seen;

    /* RUN: the frame being sent / received */
    bool     sending;              /* our turn: we are sending a frame */
    bool     rx_done;              /* a whole frame received; the next move of theirs hands us the turn */
    uint8_t  tx[LINK_MAX + 4], tx_bytes, tx_nib;
    uint8_t  rx[LINK_MAX + 4], rx_nib, rx_need;

    /* packets */
    uint8_t  out[LINK_MAX], out_len, out_seq;  bool out_wait;    /* waiting for its ack */
    uint8_t  in[LINK_MAX], in_len;  bool in_ready;
    uint8_t  in_last;              /* seq of the last packet taken in */
    uint8_t  next_seq;

    /* statistics */
    uint32_t moves, frames_ok, frames_bad, packets_in, packets_out, resyncs;
    uint32_t bytes;                /* frame bytes received */

    /* reading the lines (link_init sets a console's: 12 and 1). A link adapter reads its pins far faster than
       a Mega Drive (a Pico 2 W ~100 times), so it sets these to the same time, not the same count. */
    uint16_t settle_reads;         /* reads after the other's strobe moved before the bus is read */
    uint8_t  edge_reads;           /* further reads that must agree before a strobe change counts (not a glitch) */
} link_t;

void link_init(link_t *l, uint8_t (*rd)(void *), void (*set)(void *, uint8_t), void *ctx);
void link_start(link_t *l, bool host);     /* starts connecting (BEACON) */
void link_stop(link_t *l);                 /* lets go of every line */
void link_frame(link_t *l);                /* once a video frame: the connect steps and the timeout */
void link_service(link_t *l, uint16_t polls);   /* moves the exchange on, polling the lines at most `polls` times */
bool link_connected(const link_t *l);

bool link_can_send(const link_t *l);       /* the last packet has been acked */
bool link_send(link_t *l, const uint8_t *p, uint8_t n);   /* false: still waiting for the last one's ack */
int  link_recv(link_t *l, uint8_t *p);     /* a received packet's length, -1 for none */

uint8_t link_crc8(const uint8_t *p, uint8_t n);

#endif
