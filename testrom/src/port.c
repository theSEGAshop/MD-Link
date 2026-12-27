/* port.c - see port.h. Port 2: data 0xA10005, control 0xA1000B (a set bit = an output). The output bits of the data
 * register stay 0: a line is an input (pulled up) or driven low, never driven high. */
#include "port.h"
#include "linkdbg.h"

#define P2_DATA (*(volatile u8 *)0xA10005)
#define P2_CTRL (*(volatile u8 *)0xA1000B)
#define VDP_STATUS (*(volatile u16 *)0xC00004)
#define VDP_VCOUNT (*(volatile u8 *)0xC00008)

link_t lk;
u8 cap[CAP_N];
u16 ev_t[EV_N]; u8 ev_v[EV_N], ev_own[EV_N], ev_n, log_state;
static u8 log_mask, log_v, log_low; static u32 log_t0;

static u8 six(u8 v) { return (u8)((v & 0x0F) | ((v & 0x60) >> 1)); }

void log_arm(u8 mask) { log_mask = mask; ev_n = 0; log_v = port_six(); log_low = lk.low; log_state = LOG_ARMED; }
static void log_change(u8 v, u8 low)                   /* out of the way of the usual look: only when something changed */
{
    if (log_state == LOG_ARMED) {
        if (!((v ^ log_v) & log_mask)) { log_v = v; log_low = low; return; }
        ev_t[0] = 0; ev_v[0] = log_v; ev_own[0] = log_low & 0x1F; ev_n = 1;
        log_t0 = getSubTick(); log_state = LOG_ON;
    }
    log_v = v; log_low = low;
    u32 t = getSubTick() - log_t0;
    if (t > 0x7FFFFFFF) t = 0;
    if (t < ev_t[ev_n - 1]) t = ev_t[ev_n - 1];
    if (t > EV_SPAN) { log_state = LOG_DONE; return; }
    ev_t[ev_n] = (u16)t; ev_v[ev_n] = v; ev_own[ev_n] = low & 0x1F;
    if (++ev_n >= EV_N) log_state = LOG_DONE;
}
static uint8_t md_read(void *ctx)
{
    (void)ctx;
    const u8 v = P2_DATA;
    if (log_state == LOG_ARMED || log_state == LOG_ON) { const u8 x = six(v); if (x != log_v || lk.low != log_low) log_change(x, lk.low); }
    return (uint8_t)((v & 0x0F) | ((v & 0x40) ? 0x10 : 0));
}
static void md_set(void *ctx, uint8_t low) { (void)ctx; P2_CTRL = (u8)((low & 0x0F) | ((low & 0x10) ? 0x20 : 0)); }

void port_open(void)
{
    JOY_setSupport(PORT_2, JOY_SUPPORT_OFF);
    P2_DATA = 0; P2_CTRL = 0;
    link_init(&lk, md_read, md_set, 0);
}
u8 port_six(void) { return six(P2_DATA); }
void port_pull(u8 low) { P2_DATA = 0; P2_CTRL = (u8)((low & 0x0F) | ((low & 0x30) << 1)); }

/* as Neo-Pool MD's link_md.c (the same timing, so what holds here holds in the games) */
#define LINK_LAST_LINE 208
#define LINK_MIN_POLLS 64
void port_vblank(void)
{
    static u8 thin;
    ld_frame_end();
    if (lk.state == LK_OFF) { thin = 0; SYS_doVBlankProcess(); ld_frame_start(); return; }
    if ((P2_CTRL & 0x7F) != ((lk.low & 0x0F) | ((lk.low & 0x10) ? 0x20 : 0))) ld.stomp++;
    u16 polls = 0;
    for (;;) {
        while (VDP_STATUS & 8) { link_service(&lk, 4); polls += 4; }
        while (!(VDP_STATUS & 8)) if (VDP_VCOUNT < LINK_LAST_LINE) { link_service(&lk, 4); polls += 4; }
        if (polls >= LINK_MIN_POLLS) { thin = 0; break; }
        if (++thin < 3) break;
    }
    if (log_state == LOG_ON && getSubTick() - log_t0 > EV_SPAN) log_state = LOG_DONE;
    SYS_doVBlankProcessEx(ON_VBLANK);
    ld_frame_start();
}

bool port_device(void)                                 /* as Neo-Pool MD's link_md_device */
{
    u8 answers = 0;
    for (u8 k = 0; k < 2; k++) {
        P2_DATA = 0x40; P2_CTRL = 0x40;
        for (volatile u8 w = 0; w < 4; w++) ;
        const u8 hi = (u8)(P2_DATA & 0x0F);
        P2_DATA = 0x00;
        for (volatile u8 w = 0; w < 4; w++) ;
        const u8 lo = (u8)(P2_DATA & 0x0F);
        P2_CTRL = 0x00;
        if (hi != lo) answers++;
    }
    md_set(0, lk.low);
    return answers == 2;
}

/* raw looks, as fast as the 68000 can: one move.b (a0),(a1)+ each */
u16 port_burst(u8 mask, u16 before)
{
    const u8 raw = (u8)((mask & 0x0F) | ((mask & 0x30) << 1));
    volatile u8 *p = &P2_DATA; u8 *d = cap + before; u16 left = 3800; u16 blocks = (u16)((CAP_N - before) / 16 - 1);
    const u8 base = (u8)(*p & raw);
    if (base != raw) return 0;
    SYS_disableInts();
    u8 v;
    __asm__ volatile ("1: move.b (%2),%0\n and.b %3,%0\n cmp.b %3,%0\n dbne %1,1b" : "=&d"(v), "+d"(left) : "a"(p), "d"(raw) : "cc");
    if (v != raw)
        __asm__ volatile ("2:\n .rept 16\n move.b (%2),(%0)+\n .endr\n dbra %1,2b" : "+a"(d), "+d"(blocks) : "a"(p) : "cc", "memory");
    SYS_enableInts();
    if (v == raw) return 0;
    for (u16 i = 0; i < before; i++) cap[i] = 0x3F;
    for (u16 i = before; i < CAP_N; i++) cap[i] = six(cap[i]);
    return CAP_N;
}
