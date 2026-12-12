/* npsm.h - the adapter's side of Neo-Pool SMS's game link (npsm.c; the protocol: npsm_proto.h). */
#ifndef NPSM_H
#define NPSM_H
#include <stdint.h>
#include <stdbool.h>
#include "npsm_proto.h"

typedef struct {
    bool   (*relay_send)(void *ctx, const uint8_t *frame, uint16_t n);
    void    *relay_ctx;
    volatile uint32_t last_ms;               /* the console's last good command */
    volatile uint8_t  con_role, con_present, hello_seen;
    volatile uint8_t  state, wifi;
    bool     relay_up, peer_here, present, armed, held;
    uint8_t  peer_role, peer_present, role, sent_role, sent_present, held_n;
    uint16_t status_timer;
    volatile uint32_t hellos, commands, bad, repeats, resends;
    uint32_t to_relay, from_relay, dropped;
} npsm_t;
extern npsm_t npsm;

void npsm_init(bool (*relay_send)(void *, const uint8_t *, uint16_t), void *ctx);
uint16_t npsm_command(const uint8_t cmd[8], uint8_t *out, uint32_t now_ms);   /* the console's command -> answer */
void npsm_frame(uint32_t now_ms);            /* 60 times a second */
void npsm_service(void);                     /* as often as possible */
void npsm_relay_up(bool up);
void npsm_relay_in(const uint8_t *f, uint16_t n);
uint8_t npsm_status(void);                   /* NPSM_ST_* (the LED) */
#endif
