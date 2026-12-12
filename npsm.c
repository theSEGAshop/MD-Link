/* npsm.c - the Neo-Pool-MD adapter's side of Neo-Pool SMS's game link (see npsm_proto.h). TSS Studios.
 * Platform independent: the Pico (adapter/radio/radio_pico.c, npsm mode) and the emulator's virtual adapter
 * (tools/smsnet.c) both run it.
 *
 * Threads on the Pico: npsm_command runs in core 1's link interrupt; npsm_frame / npsm_service / npsm_relay_*
 * on core 1's loop. They share two rings, each with one writer and one reader:
 *   up    bytes from the console (written by npsm_command, read by npsm_service)
 *   down  bytes for the console  (written by npsm_relay_in, read by npsm_command)
 * plus a few single-byte flags. */
#include "npsm.h"

#ifndef NPSM_BARRIER
#define NPSM_BARRIER() __asm__ volatile("" ::: "memory")
#endif

npsm_t npsm;

#define UPR 256
#define DNR 2048
static uint8_t up_ring[UPR];
static volatile uint32_t up_w, up_r;
static uint8_t dn_ring[DNR];
static volatile uint32_t dn_w, dn_r;
static volatile uint8_t up_exp;            /* the U bit expected next */
static volatile uint8_t up_last;           /* the U bit of the last up-bytes taken (UPACK) */
static volatile uint8_t dn_pend, dn_bit;   /* bytes in the chunk on offer, its D bit */
static volatile uint8_t clear_req;         /* the loop asks the interrupt to drop the down ring */

/* the packet being put together from the up ring (loop side) */
static uint8_t pk[NPSM_PKT_MAX + 1];
static uint8_t pk_need, pk_got;            /* need 0: waiting for a length byte */

static void zero(void *p, unsigned n) { uint8_t *z = (uint8_t *)p; while (n--) *z++ = 0; }

void npsm_init(bool (*relay_send)(void *, const uint8_t *, uint16_t), void *ctx)
{
    zero(&npsm, sizeof npsm);
    npsm.relay_send = relay_send; npsm.relay_ctx = ctx;
    npsm.peer_role = npsm.role = 0xFF;
    npsm.sent_role = 0xFE;
    up_w = up_r = dn_w = dn_r = 0;
    up_exp = 0; up_last = 1; dn_pend = 0; dn_bit = 0; clear_req = 0;
    pk_need = pk_got = 0;
}

/* ---------------------------------------------------------------- the console (interrupt side) */
uint16_t npsm_command(const uint8_t cmd[8], uint8_t *out, uint32_t now_ms)
{
    uint8_t n = 0;
    if (clear_req) { dn_r = dn_w; dn_pend = 0; clear_req = 0; }
    if (cmd[0] == 'N' && cmd[1] == 'P' && cmd[2] == 'S' && cmd[3] == 'M') {
        /* HELLO: both streams afresh. A half packet up is dropped by the loop (npsm.hello_seen); a half sent
           packet down can't be cut cleanly, so the down ring is emptied */
        npsm.hellos++;
        npsm.last_ms = now_ms;
        up_exp = 0; up_last = 1;         /* "the last taken had U = 1": the first, U = 0, is new */
        dn_r = dn_w; dn_pend = 0; dn_bit = 0;
        npsm.hello_seen = 1;
    } else if (cmd[0] == NPSM_CMD_FRAME && (uint8_t)(npsm_sum(cmd, 7) ^ 0x5A) == cmd[7] && cmd[2] <= NPSM_UP_MAX) {
        npsm.commands++;
        npsm.last_ms = now_ms;
        const uint8_t r = cmd[1];
        npsm.con_role = r & 3;
        npsm.con_present = (r & NPSM_R_PRESENT) ? 1 : 0;
        /* the chunk we offered: taken? */
        if (dn_pend && ((r & NPSM_R_ACK) ? 1 : 0) == dn_bit) { dn_r += dn_pend; dn_pend = 0; dn_bit ^= 1; }
        /* up-bytes */
        const uint8_t nu = cmd[2], u = (r & NPSM_R_U) ? 1 : 0;
        if (nu) {
            if (u != up_exp) npsm.repeats++;
            else if (UPR - (up_w - up_r) >= nu) {
                for (uint8_t i = 0; i < nu; i++) up_ring[(up_w + i) % UPR] = cmd[3 + i];
                NPSM_BARRIER();
                up_w += nu; up_last = u; up_exp ^= 1;
            }                                                   /* (no room: not taken; it comes again) */
        }
    } else {
        npsm.bad++;
    }
    /* the chunk on offer: the one already offered, or a new one from the down ring */
    if (!dn_pend) {
        uint32_t have = dn_w - dn_r;
        dn_pend = (uint8_t)(have > NPSM_DOWN_MAX ? NPSM_DOWN_MAX : have);
    } else npsm.resends++;
    n = dn_pend;
    out[0] = NPSM_MAGIC;
    out[1] = (uint8_t)(npsm.state | (npsm.wifi ? NPSM_S_WIFI : 0) | (dn_bit ? NPSM_S_D : 0) | (up_last ? NPSM_S_UPACK : 0));
    out[2] = n;
    out[3] = (uint8_t)(npsm_sum(out, 3) ^ 0x5A);
    uint16_t len = NPSM_HDR;
    if (n) {
        uint8_t s = 0;
        for (uint8_t i = 0; i < n; i++) { const uint8_t b = dn_ring[(dn_r + i) % DNR]; out[len++] = b; s = (uint8_t)(s + b); }
        out[len++] = (uint8_t)(s ^ 0xA5);
    }
    while (len & 3) out[len++] = 0;
    return len;
}

/* ---------------------------------------------------------------- the room (loop side) */
static uint8_t shown_present(void) { return (uint8_t)(npsm.present && npsm.peer_here); }

static void send_status(void)
{
    uint8_t f[3] = { 'S', npsm.role, shown_present() };
    if (npsm.relay_up && npsm.relay_send(npsm.relay_ctx, f, 3)) { npsm.sent_role = npsm.role; npsm.sent_present = f[2]; npsm.status_timer = 0; }
}

static void drop_streams(void)
{
    clear_req = 1;                      /* the interrupt empties the down ring at its next command */
    pk_need = pk_got = 0;
    up_r = up_w;
    npsm.held = false;
}

static void disarm(void)
{
    if (!npsm.armed) return;
    npsm.armed = false;
    drop_streams();
}

void npsm_relay_up(bool up)
{
    npsm.relay_up = up;
    if (!up) { npsm.peer_here = false; npsm.peer_role = 0xFF; npsm.peer_present = 0; disarm(); }
    else npsm.sent_role = 0xFE;
}

void npsm_relay_in(const uint8_t *f, uint16_t n)
{
    if (!n) return;
    switch (f[0]) {
    case 'P': npsm.peer_here = true; npsm.sent_role = 0xFE; break;
    case 'W': case 'G': npsm.peer_here = false; npsm.peer_role = 0xFF; npsm.peer_present = 0; disarm(); break;
    case 'S': if (n >= 3) { npsm.peer_here = true; npsm.peer_role = f[1]; npsm.peer_present = f[2]; } break;
    case 'D':
        npsm.from_relay++;
        if (n > 1 && n - 1 <= NPSM_PKT_MAX && DNR - (dn_w - dn_r) >= (uint32_t)n) {
            dn_ring[dn_w % DNR] = (uint8_t)(n - 1);
            for (uint16_t i = 1; i < n; i++) dn_ring[(dn_w + i) % DNR] = f[i];
            NPSM_BARRIER();
            dn_w += n;
        } else npsm.dropped++;
        break;
    default: break;
    }
}

void npsm_frame(uint32_t now_ms)
{
    const bool here = now_ms - npsm.last_ms < 2500;     /* the console is talking to us (it can be busy for a while: a CPU thinking, a slow shot) */
    npsm.role = here && npsm.con_role == NPSM_R_HOST ? 0 : here && npsm.con_role == NPSM_R_JOIN ? 1 : 0xFF;
    npsm.present = here && npsm.con_present && npsm.role != 0xFF;
    if (npsm.role != npsm.sent_role || shown_present() != npsm.sent_present || ++npsm.status_timer >= 120) send_status();
    const bool go = npsm.relay_up && npsm.peer_here && npsm.present && npsm.peer_present && npsm.role != 0xFF &&
                    npsm.peer_role != 0xFF && npsm.role != npsm.peer_role;
    if (go && !npsm.armed) { npsm.armed = true; }
    else if (!go && npsm.armed) disarm();
    if (!go && !npsm.peer_here && !npsm.armed && (dn_w != dn_r)) clear_req = 1;   /* nobody to talk to: old packets go */
    npsm.state = !npsm.relay_up ? NPSM_ST_NONET : !npsm.peer_here ? NPSM_ST_ALONE : npsm.armed ? NPSM_ST_LINKED : NPSM_ST_PEER;
}

void npsm_service(void)
{
    if (npsm.hello_seen) { npsm.hello_seen = 0; pk_need = pk_got = 0; }
    /* bytes from the console -> whole packets -> the room (only while linked; otherwise they are dropped) */
    while (up_r != up_w) {
        if (npsm.held) break;
        const uint8_t b = up_ring[up_r % UPR];
        NPSM_BARRIER();
        up_r++;
        if (!pk_need) {
            if (b == 0 || b > NPSM_PKT_MAX) continue;          /* not a length: skip (keeps us at a boundary) */
            pk_need = b; pk_got = 0; pk[0] = 'D';
            continue;
        }
        pk[1 + pk_got++] = b;
        if (pk_got == pk_need) {
            pk_need = 0;
            if (npsm.armed) {
                npsm.held = true; npsm.held_n = (uint8_t)(pk_got + 1);
            }
        }
        if (npsm.held) break;
    }
    if (npsm.held) {
        if (!npsm.armed) npsm.held = false;
        else if (npsm.relay_send(npsm.relay_ctx, pk, npsm.held_n)) { npsm.held = false; npsm.to_relay++; }
    }
}

uint8_t npsm_status(void) { return npsm.state; }
