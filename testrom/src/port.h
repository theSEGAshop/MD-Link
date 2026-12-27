/* port.h - controller port 2: the link (link.h) on it, the six wires by themselves, and what the oscilloscope records. */
#ifndef PORT_H
#define PORT_H
#include <genesis.h>
#include "link.h"
extern link_t lk;
void port_open(void);                 /* takes port 2 from the pad code, every line let go, the link stopped */
void port_vblank(void);               /* the end of every frame: the link gets the time left, then the vblank's work */
bool port_device(void);               /* a pad (or mouse, multitap) is in port 2 */
u8   port_six(void);                  /* bits 0-3 D0-D3, 4 TR, 5 TH; 1 = high */
void port_pull(u8 low);               /* the lines to pull low; every other let go */

#define CAP_N 816
extern u8 cap[CAP_N];                  /* a burst's looks at the wires, as port_six */
u16  port_burst(u8 mask, u16 before);  /* waits up to 13 ms for a wire in mask to go low, then CAP_N - before looks. 0: nothing came */
#define BURST_NS 1565                  /* one look: a 12-cycle move at 7.67 MHz */

/* the link view: every change the link sees, and when (sub-ticks after the first: 76800 a second, 13 us each) */
#define EV_N 250
#define EV_SPAN 4096                   /* sub-ticks recorded: 53 ms */
extern u16 ev_t[EV_N]; extern u8 ev_v[EV_N], ev_own[EV_N], ev_n;   /* the wires; the ones we pulled ourselves. ev 0: before the trigger */
extern u8 log_state; enum { LOG_OFF, LOG_ARMED, LOG_ON, LOG_DONE };
void log_arm(u8 mask);                 /* record from the next change of a wire in mask */
#endif
