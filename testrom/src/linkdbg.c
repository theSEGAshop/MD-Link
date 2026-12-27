/* linkdbg.c - see linkdbg.h */
#include "linkdbg.h"
#ifdef NP_LINKDBG
ld_t ld, ld_last;

static u16 frame_ticks(void) { return SYS_isPAL() ? 1536 : 1280; }
u16 ld_pct(u32 t) { u32 p = t * 100 / frame_ticks(); return p > 999 ? 999 : (u16)p; }

void ld_stage(u8 n)
{
    ld.glitch = ld.unsteady = ld.stomp = 0; ld.gap = 0; ld.gap_tag = ' '; ld.back = 0;
    ld.work_sum = ld.frames = 0; ld.work_max = 0; ld.stage = n;
    ld.last_vt = vtimer;
}
void ld_keep(u32 desyncs, const link_t *l)
{
    ld.t1 = vtimer; ld.host = l->host; ld.bad = (u16)l->frames_bad; ld.desyncs = (u16)desyncs; ld.off = TRUE;
    ld_last = ld;
}
void ld_clear(void)
{
    memset(&ld, 0, sizeof ld);
    ld.t0 = vtimer; ld.tag = ' ';
    ld_stage(0);
    ld_frame_start();
}
void ld_move(link_t *l)
{
    const u32 v = vtimer;
    if (link_connected(l) && v - ld.last_vt > ld.gap) { ld.gap = (u16)(v - ld.last_vt); ld.gap_tag = ld.tag; }
    ld.last_vt = v;
}
void ld_drop(link_t *l, u8 cause)
{
    if (ld.off || !l->peer_ready_seen) return;               /* it never got going: a failed start, not a drop */
    const u16 i = ld.ndrop < LD_LOG ? ld.ndrop : LD_LOG - 1;      /* the first six and the latest */
    ld_drop_t *d = &ld.log[i];
    d->vt = ld.last_vt - ld.t0; d->cause = cause;
    d->role = l->sending ? 'S' : l->rx_done ? 'W' : 'R';
    d->nib = l->sending ? l->tx_nib : l->rx_nib; d->need = (u8)((l->sending ? l->tx_bytes : l->rx_need == 0xFF ? 0 : l->rx_need) * 2);
    d->low = l->low; d->ctrl = *(volatile u8 *)0xA1000B; d->data = *(volatile u8 *)0xA10005; d->seen = l->peer_seen;
    d->tag = ld.tag; d->stage = ld.stage; d->load = ld_pct(ld.work); d->back = 0;
    ld.ndrop++; ld.down = TRUE;
}
void ld_up(void)
{
    const u32 v = vtimer;
    if (ld.down) {
        const u16 i = ld.ndrop <= LD_LOG ? ld.ndrop - 1 : LD_LOG - 1, b = (u16)(v - ld.t0 - ld.log[i].vt);
        ld.log[i].back = b; if (b > ld.back) ld.back = b;
        ld.down = FALSE;
    }
    ld.last_vt = v;
}
void ld_frame_start(void) { ld.f0 = getSubTick(); }
void ld_frame_end(void)
{
    const u32 w = getSubTick() - ld.f0;
    ld.work = w > 0xFFFF ? 0xFFFF : (u16)w;
    ld.work_sum += ld.work; ld.frames++;
    if (ld.work > ld.work_max) ld.work_max = ld.work;
}
#endif
