/* radio_pico.h - the Mega Drive Media Centre's radio on the Neo-Pool-MD adapter (TSS Studios).
 * Core 1: radio_sniff() / radio_core1() (radio_pico.c). Core 0: radio_net_*() (radio_net.c). */
#ifndef RADIO_PICO_H
#define RADIO_PICO_H

#include <stdint.h>
#include <stdbool.h>

#define RADIO_PIN_D0 2                   /* GP2-GP5: D0-D3 */
#define RADIO_PIN_TR 6                   /* the console's strobe (its TR) */
#define RADIO_PIN_TH 7                   /* ours, to the console's TH */

#if PICO_RP2350
#define MDMC_HAS_RADIO 1                 /* Pico 2 W: MP3 decoding */
#else
#define MDMC_HAS_RADIO 0                 /* Pico W: answers MDMC with "no radio on this Pico" */
#endif

extern volatile bool radio_mode;         /* core 1 is running the radio */
extern volatile uint32_t radio_sessions, radio_link_resets;

/* core 1 */
bool radio_sniff(void);                  /* call while the Neo-Pool bridge isn't linked; true: MDMC is there */
void radio_core1(void (*idle)(void));    /* runs the radio until the console has been quiet for MDMC_IDLE_MS;
                                            idle() is called every pass (the Neo-Pool side's housekeeping) */

/* Neo-Pool SMS (NPSM): the Master System's game link, found by the same sniff (radio_sniff_game set) */
extern volatile bool radio_sniff_game;
void npsm_core1(void (*idle)(void), bool (*relay_send)(void *, const uint8_t *, uint16_t), bool relay_up, volatile uint8_t *led);

/* core 0 (radio_net.c) */
typedef enum { RNET_NOCFG, RNET_WIFI_DOWN, RNET_WIFI_UP } rnet_wifi_t;
void radio_net_wifi(rnet_wifi_t w, const char *ssid, const char *ip, const char *fw);   /* keep it told */
void radio_net_poll(uint32_t now_ms);    /* every pass of core 0's loop */
bool radio_wifi_up(void);                /* core 0 has the Wi-Fi (radio_net.c) */
void radio_state_from_core0(void);       /* sets rlk.state from what radio_net_wifi said (core 1 calls it) */

extern volatile bool radio_sniff_lock;
void lsn_core1(void (*idle)(void), uint32_t id, bool (*send)(const uint8_t *, uint16_t, bool), int (*recv)(uint8_t *), volatile uint8_t *led);
#endif
