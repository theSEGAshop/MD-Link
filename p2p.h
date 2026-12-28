/* p2p.h - two adapters straight to each other across the internet, for lockstep games (platform independent).
 *
 * The browser page has paired them: they share a room on the message server and its key (npl_sec.h). Each one
 *   1. asks two public STUN servers, from the port it plays on, what address and port it has from outside;
 *   2. gives that (and its address at home) to the other in a room message, encrypted with the room key;
 *   3. sends small signed probes to the other's addresses until one arrives. Both routers then let the traffic through,
 *      because each has just seen its own adapter send to the other one ("hole punching").
 * After that the message server isn't needed. The address used is always the one the other's newest signed packet came
 * from, so a router that changes the port is followed.
 *
 * Room message (a tag from sec_room_tag goes after it):
 *   'P' 1 | flags (P2P_S_*) | counter 4 | session 8 | sealed: outside address 4 port 2, home address 4 port 2
 *   sealed: XORed with HMAC-SHA256(room key, "NPLQ" sender | the 15 bytes before)
 * UDP: "MDLP" | kind (0 probe, 1 probe: I hear you, 2 data) | counter 4 | data (0 or 72 bytes) | tag 12
 *   tag: HMAC-SHA256(room key, "NPLU" sender | sender's session | receiver's session | everything before it), cut to 12
 *   The sessions are random, new for every game, so packets kept from another game are worth nothing. */
#ifndef P2P_H
#define P2P_H
#include <stdint.h>
#include <stdbool.h>

#define P2P_ID     8
#define P2P_DATA   72
#define P2P_HEAD   9
#define P2P_TAG    12
#define P2P_UDP    (P2P_HEAD + P2P_DATA + P2P_TAG)
#define P2P_SIG    27
#define P2P_STUN   2
#define P2P_S_EXT  1                 /* the outside address is known */
#define P2P_S_HARD 2                 /* the router gives every destination another port */
#define P2P_S_GOT  4                 /* I have your room message of this session */
#define P2P_LOST_MS   3000
#define P2P_BLOCK_MS 20000           /* both know the other's address, and still nothing: say so (and keep trying) */

/* what the page shows */
enum { P2P_OFF, P2P_NOSTUN, P2P_ALONE, P2P_TRYING, P2P_BLOCKED, P2P_OPEN };

typedef struct { uint32_t ip; uint16_t port; } p2p_addr_t;       /* host order; ip 0: none */
typedef struct {
    void (*udp)(void *ctx, p2p_addr_t to, const uint8_t *d, uint16_t n);
    bool (*room)(void *ctx, const uint8_t *m, uint16_t n);        /* sign it and publish it; false: not now */
    void *ctx;
    bool     on;
    uint8_t  key[32];
    char     id[P2P_ID + 1], peer_id[P2P_ID + 1];
    uint8_t  ses[8], pses[8]; bool pses_has;
    uint32_t t0;
    /* us */
    p2p_addr_t stun[P2P_STUN], seen[P2P_STUN], home;              /* stun[] filled in by the caller when known */
    uint8_t  txid[P2P_STUN][12];
    uint32_t stun_at[P2P_STUN]; bool stun_sent[P2P_STUN];
    uint32_t sig_ctr, sig_at; bool sig_sent, sig_now;
    /* the other */
    uint8_t  pflags; p2p_addr_t pext, phome;
    uint32_t psig_ctr, both_at;
    /* the way through */
    bool     open, open2;                                         /* we hear it; it says it hears us */
    p2p_addr_t to;
    uint32_t tx, rx, heard, probe_at; bool probed;
    uint32_t bad, opened;
} p2p_t;

void p2p_start(p2p_t *p, const uint8_t key[32], const char *id, const uint8_t rnd[32], p2p_addr_t home, uint32_t now_ms);
void p2p_stop(p2p_t *p);
void p2p_tick(p2p_t *p, uint32_t now_ms);                         /* often */
void p2p_room_in(p2p_t *p, const char *sender, const uint8_t *m, uint16_t n, uint32_t now_ms);   /* its tag checked and cut off */
int  p2p_udp_in(p2p_t *p, p2p_addr_t from, const uint8_t *d, uint16_t n, uint8_t out[P2P_DATA], uint32_t now_ms);   /* data bytes, or 0 */
bool p2p_send(p2p_t *p, const uint8_t d[P2P_DATA]);               /* false: no way through (yet) */
uint8_t p2p_state(const p2p_t *p, uint32_t now_ms);
#endif
