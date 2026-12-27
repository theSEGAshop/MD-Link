/* linkdbg.h - what the link did, and how busy the console was then (NP_LINKDBG, always on in this ROM). */
#ifndef LINKDBG_H
#define LINKDBG_H
#include "version.h"
#ifdef NP_LINKDBG
#include <genesis.h>
#include "link.h"

#define LD_LOG 7
typedef struct {
    u32 vt;                        /* vblanks since the recorder was cleared */
    u8  cause;                     /* 'T' the other went silent, 'L' a nonsense length: a step was lost */
    u8  role;                      /* 'S' we were sending, 'R' receiving, 'W' waiting for our turn */
    u8  nib, need;                 /* how far through the frame, of how many nibbles */
    u8  low;                       /* the lines we meant to hold low */
    u8  ctrl, data;                /* what the port's registers really said */
    u8  seen;                      /* the other's strobe as we last took it */
    u8  tag;                       /* what the game was doing (dbg_tag) */
    u8  stage;
    u16 load;                      /* work in the frame before, percent of a frame */
    u16 back;                      /* vblanks from the last move to talking again, 0 not yet */
} ld_drop_t;

typedef struct {
    u32 t0, last_vt;
    u32 glitch;                    /* a strobe change that was gone on the next read */
    u32 unsteady;                  /* a data line that changed while being read */
    u32 stomp;                     /* the port's direction register wasn't what we had set */
    u16 gap; u8 gap_tag;           /* longest silence, vblanks */
    u16 back;                      /* longest time to talk again after a drop */
    u16 ndrop; bool down, off;
    u32 work_sum, frames; u16 work, work_max;    /* sub-ticks (76800 a second) */
    u32 f0;
    u8  tag, stage, host;
    u32 t1; u16 bad, desyncs;      /* at the end of a link game (ld_keep) */
    ld_drop_t log[LD_LOG];
} ld_t;
extern ld_t ld, ld_last;             /* now; the last link game */

void ld_clear(void);               /* everything */
void ld_keep(u32 desyncs, const link_t *l);   /* the link game is over: keep its readings, count nothing more */
void ld_stage(u8 n);               /* the counters, not the drop log */
void ld_move(link_t *l);
void ld_drop(link_t *l, u8 cause);
void ld_up(void);                  /* the first good frame after a (re)connect */
void ld_frame_end(void);           /* the frame's work is done */
void ld_frame_start(void);
u16  ld_pct(u32 ticks);            /* sub-ticks as percent of a frame */
#endif
#endif
