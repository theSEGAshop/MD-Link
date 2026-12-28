/* lsn.h - MD-Link lockstep mode ("MDLS"): two games in step, adapter to adapter by UDP (platform independent).
 *
 * The console's side of the wire is MDMC's (radio/mdmc_link.pio, radio/mdmc_proto.h): an 8-byte command up, an
 * answer down, all clocked by the console, with a longer noise guard (radio/mdls_link.pio) and at least 10 scanlines
 * between exchanges, in which the adapter starts afresh. Every answer is LSN_OUT bytes. Nothing is ever queued: the
 * adapter keeps the newest state and the inputs, and each datagram repeats every input the other side hasn't
 * confirmed, so a lost one costs nothing and a hiccup leaves no backlog.
 *
 * Commands (bytes 6-7: CRC-16 of 0-5; a garbled input that got through would put the games out of step for good):
 *   'M' 'D' 'L' 'S' version 0 0 0          hello
 *   C1 c0..c4 crc crc                      CTRL: this console's 5 bytes of shared state (newest wins)
 *   C2 epoch tick input want ~input crc crc  PLAY: the input for `tick` (low byte; taken once, in order) and the first
 *                                          far tick wanted
 * Answer:
 *   0 D2   1 flags (LSN_F_*), version in the high nibble   2 next tick wanted from this console   3 inputs that follow (0-8)
 *   4 the first one's tick   5 round trip between the adapters, 1/2 ms (255: more)   6 datagrams missed (low byte)
 *   7 0-6 added up, + 5A   8-12 the other console's CTRL   13-15 0   16-23 inputs   24 bad commands seen (low byte)
 *   25 exchanges cut short (low byte)   26-27 CRC-16 of 0-25 */
#ifndef LSN_H
#define LSN_H
#include <stdint.h>
#include <stdbool.h>

#define LSN_VERSION 2
#define LSN_PORT    27916
#define LSN_OUT     28
#define LSN_DGRAM   72
#define LSN_IDLE_MS 3000             /* no good command for this long: the console has gone */
#define LSN_PEER_US 2000000u         /* nothing from the other adapter for this long: it has gone */
#define LSN_F_WIFI  1
#define LSN_F_PEER  2                /* the other adapter is heard */
#define LSN_F_CTRL  4                /* ...and its console's CTRL is current */
#define LSN_F_EPOCH 8                /* ...and it is playing the same epoch */

typedef struct {
    bool   (*send)(const uint8_t *d, uint16_t n, bool broadcast);
    uint32_t id, last_cmd_us;
    bool     wifi;
    /* this console */
    uint8_t  ctrl[6]; bool ctrl_has;
    uint8_t  epoch; uint16_t mine_next, mine_ack; uint8_t mine[256];
    /* the other */
    bool     peer; uint32_t peer_id, peer_us;
    uint8_t  pctrl[6]; bool pctrl_has;
    uint8_t  pepoch; uint16_t theirs_next; uint8_t theirs[256];
    /* datagrams */
    uint16_t seq, pseq; bool pseq_has; uint32_t sent_us, p_t, p_at; bool p_t_has;
    uint32_t rtt_us;
    uint32_t commands, bad, out, in, missed, resyncs;
} lsn_t;
extern lsn_t lsn;

void     lsn_init(uint32_t id, bool (*send)(const uint8_t *, uint16_t, bool));
uint16_t lsn_command(const uint8_t cmd[8], uint8_t *out, uint32_t now_us);
void     lsn_in(const uint8_t *d, uint16_t n, uint32_t now_us);
void     lsn_tick(uint32_t now_us);            /* often: finds the other adapter, keeps it informed */
uint16_t lsn_crc(const uint8_t *p, uint8_t n);   /* CRC-16/CCITT, starting at FFFF */
#endif
