/* main.c - the Neo-Pool link adapter on a Raspberry Pi Pico 2 W or Pico W (pico-sdk 2.x, PICO_BOARD=pico2_w
 * or pico_w: two builds, npl_adapter.uf2 and npl_adapter_picow.uf2).
 *
 *   core 1: the console's port 2 - bridge.c (the game's own link protocol, the other console's part) and
 *           chan.c (numbered, acknowledged packets to the other adapter), serviced without a pause
 *   core 0: Wi-Fi (CYW43, lwIP polled) and the public message server (MQTT, lwIP's client)
 * Between them two one-way rings of frames, each with one writer and one reader (no locks).
 *
 * The message server (topics under neopoolmd/v1/):
 *   adapter/<id>/status   "1" while we are connected (retained; our last will sets "0")
 *   adapter/<id>/room     the room the browser page has paired us into and its room key, sealed with our
 *                         adapter key (retained, set by the page; ../npl_sec.h). Anything else there is ignored.
 *   adapter/<id>/ack      our answer once we are in that room (retained): the page shows "Pairing secure"
 *   room/<room>/<id>      what we send the other adapter, each message signed with the room key; we listen to
 *                         room/<room>/+, skip our own and drop any message whose signature doesn't check
 *   adapter/<id>/fw       a firmware update from the page, and adapter/<id>/fwst our answers (../npl_ota.h)
 *
 * Firmware updates over Wi-Fi (Pico 2 W): the flash has two slots (A and B, adapter/pico/ab_layout.json). This
 * copy runs from one; an update goes into the other and the Pico restarts into it on trial. A copy on trial
 * approves itself (the boot ROM's "explicit buy") once it is back on the message server; if it isn't within
 * TRIAL_MS, or it hangs (the boot ROM's watchdog, fed while the trial is going well), the Pico goes back to the
 * old copy, which then reports the update as rolled back. Firmware put on over USB isn't on trial.
 *
 * Wiring (adapter/README.md): GP2-GP5 = console pins 1-4 (D0-D3), GP6 = console pin 9 (TR: the console's
 * strobe, read), GP7 = console pin 7 (TH: our strobe), GND = pin 8, all through a bidirectional level
 * shifter. Every line is open drain here: an input, or driven low; never driven high.
 *
 * LED (the Pico's own): off = no Wi-Fi; slow blink = reaching the message server; a blink every 2 s = ready, not
 * paired (pair in the browser page); a blink a second = paired, waiting for the other adapter; double blink =
 * both adapters there, waiting for the consoles; triple blink = both consoles are HOST (or both JOIN): set one
 * to the other; on = linked. Fast flicker: no settings (or settings from before secure pairing).
 * The optional LED on GP8 shows the same states, but the good ones fade in and out instead of blinking (it is
 * on a PWM pin; the Pico's own LED hangs off the Wi-Fi chip and can only be on or off), and it plays three quick
 * fades when the page's secure pairing has reached this adapter. Every stage is also logged on the USB serial port. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stddef.h>
#include "pico/stdlib.h"
#include "pico/multicore.h"
#include "pico/cyw43_arch.h"
#include "hardware/gpio.h"
#include "hardware/sync.h"
#include "hardware/pwm.h"
#include "pico/bootrom.h"
#include "pico/flash.h"
#include "pico/rand.h"
#include "pico/unique_id.h"
#include "hardware/flash.h"
#include "hardware/watchdog.h"
#if PICO_RP2350
#include "boot/picobin.h"                /* the partition table's fields */
#include "boot/picoboot_constants.h"     /* rom_reboot()'s flags */
#endif
#include "lwip/dns.h"
#include "lwip/ip_addr.h"
#include "lwip/apps/mqtt.h"
#include "lwip/apps/mqtt_priv.h"           /* struct mqtt_client_s: its size, for the heap check below */
#include "config.h"
#include "../bridge.h"
#include "../linetest.h"
#include "../chan.h"
#include "../npl_sec.h"
#include "../npl_ota.h"
#include "../radio/radio_pico.h"         /* the Mega Drive Media Centre's radio (MDMC) */
#ifndef NPL_FW_BUILD
#define NPL_FW_BUILD "local"              /* the workflow passes the commit it built */
#endif
/* Force the build name into the binary in a way the linker cannot discard.
 * The page reads this string out of the firmware file it sends over Wi-Fi. */
__attribute__((used, section(".rodata"), aligned(4)))
const char build_tag[32] = "NPL-BUILD:" NPL_FW_BUILD;

#define FW_BUILD (build_tag + 10)

/* Extra insurance – reference it from a real function that is called. */
static volatile const char *keep_build_tag = build_tag;

static void force_keep_build_tag(void) {
    /* Touch both the array and the volatile pointer so nothing can remove it. */
    (void)build_tag[0];
    (void)*keep_build_tag;
}

/* The flash as it is: on the RP2350, XIP_BASE shows the slot this copy runs from (the boot ROM maps it there),
   so the settings and the other slot are read through the alias that isn't moved. */
#if PICO_RP2350
#define FLASH_PHYS XIP_NOCACHE_NOALLOC_NOTRANSLATE_BASE
#else
#define FLASH_PHYS XIP_BASE
#endif

#define PIN_D0     2                     /* GP2-GP5: D0-D3 */
#define PIN_PEER   6                     /* the console's strobe (its TR, pin 9) */
#define PIN_OURS   7                     /* our strobe, to the console's TH (pin 7) */
#define PIN_LED    8                     /* optional external LED (pin 11, through a resistor to GND): fades (PWM) */
#define PREFIX     "neopoolmd/v1/"

/* ---------------- the rings between the cores ---------------- */
#define RING 64
#define FMAX (1 + CH_ID + 8 + LINK_MAX + 8)
typedef struct { uint8_t f[RING][FMAX]; uint8_t n[RING]; volatile uint32_t w, r; } ring_t;
static ring_t to_net, to_link;          /* core 1 -> core 0 (publish to the room), core 0 -> core 1 */

static bool ring_put(ring_t *q, const uint8_t *f, uint16_t n)
{
    if (n > FMAX || q->w - q->r >= RING) return false;
    const uint32_t i = q->w % RING;
    memcpy(q->f[i], f, n); q->n[i] = (uint8_t)n;
    __dmb();
    q->w++;
    return true;
}
static int ring_get(ring_t *q, uint8_t *f)
{
    if (q->w == q->r) return -1;
    __dmb();                                           /* see the frame's bytes only after seeing w move */
    const uint32_t i = q->r % RING;
    const int n = q->n[i];
    memcpy(f, q->f[i], n);
    __dmb();
    q->r++;
    return n;
}

/* ---------------- lockstep games (../lsn.h): datagrams between the cores, sent and received on core 0 ---------------- */
#include "../lsn.h"
#include "lwip/udp.h"
#include "../p2p.h"
#define LQ 16
typedef struct { uint8_t d[LQ][LSN_DGRAM]; bool bc[LQ]; volatile uint32_t w, r; } lq_t;
static lq_t lq_out, lq_in;              /* core 1 -> 0, core 0 -> 1 */
static volatile bool lock_mode;
static struct udp_pcb *lpcb;
static ip_addr_t lpeer; static bool lpeer_has;
static bool __not_in_flash_func(lq_put)(lq_t *q, const uint8_t *d, bool bc)
{
    if (q->w - q->r >= LQ) return false;               /* never waits: the next datagram says it all again */
    const uint32_t i = q->w % LQ;
    for (int k = 0; k < LSN_DGRAM; k++) q->d[i][k] = d[k];
    q->bc[i] = bc; __dmb(); q->w++;
    return true;
}
static bool __not_in_flash_func(lock_send)(const uint8_t *d, uint16_t n, bool bc) { (void)n; return lq_put(&lq_out, d, bc); }
static int lock_recv(uint8_t *d)
{
    if (lq_in.w == lq_in.r) return -1;
    __dmb();
    memcpy(d, lq_in.d[lq_in.r % LQ], LSN_DGRAM);
    __dmb(); lq_in.r++;
    return LSN_DGRAM;
}
/* Two ways to the other adapter: on this network (found by broadcast, as it always was), or, if the page has paired us,
 * straight across the internet (../p2p.h). Core 1 takes the first adapter it hears by either; both ways carry the same
 * datagrams, so it doesn't matter if the two adapters use a different one for a moment. */
static p2p_t p2p;
static uint8_t p2p_key[SEC_ROOM_KEY];                  /* the pairing it was started for */
static uint32_t now_ms(void) { return to_ms_since_boot(get_absolute_time()); }
static void lock_udp_in(void *arg, struct udp_pcb *pcb, struct pbuf *p, const ip_addr_t *from, u16_t port)
{
    (void)arg; (void)pcb;
    uint8_t d[160], o[P2P_DATA];
    const uint16_t n = p->tot_len;
    if (n <= sizeof d && !ip_addr_cmp(from, netif_ip_addr4(netif_default)) && pbuf_copy_partial(p, d, n, 0) == n) {
        if (n == LSN_DGRAM && !memcmp(d, "MDL1", 4)) {
            /* unsigned: only from this network, and only from the adapter core 1 is playing with (or any, while it looks) */
            const uint32_t id = (uint32_t)d[4] << 24 | (uint32_t)d[5] << 16 | (uint32_t)d[6] << 8 | d[7];
            if (ip4_addr_netcmp(ip_2_ip4(from), netif_ip4_addr(netif_default), netif_ip4_netmask(netif_default)) && id != lsn.id
                && (!lsn.peer || id == lsn.peer_id)) {
                if (!lpeer_has) { lpeer = *from; lpeer_has = true; printf("LOCKSTEP: the other adapter is on this network\n"); }
                if (ip_addr_cmp(from, &lpeer)) lq_put(&lq_in, d, false);
            }
        } else if (p2p_udp_in(&p2p, (p2p_addr_t){ lwip_ntohl(ip4_addr_get_u32(ip_2_ip4(from))), port }, d, n, o, now_ms()) == LSN_DGRAM
                   && !memcmp(o, "MDL1", 4)) lq_put(&lq_in, o, false);
    }
    pbuf_free(p);
}
static void lock_udp_out(const ip_addr_t *to, uint16_t port, const uint8_t *d, uint16_t n)
{
    struct pbuf *p = pbuf_alloc(PBUF_TRANSPORT, n, PBUF_RAM);
    if (!p) return;
    memcpy(p->payload, d, n);
    udp_sendto(lpcb, p, to, port);
    pbuf_free(p);
}

/* the internet way: only for a console that's in a lockstep game and an adapter the page has paired */
static const struct { const char *name; uint16_t port; } stun_srv[P2P_STUN] = { { "stun.l.google.com", 19302 }, { "stun.cloudflare.com", 3478 } };
static uint32_t stun_dns_at; static bool stun_dns_sent;
static bool p2p_room_out(void *ctx, const uint8_t *m, uint16_t n);   /* (needs the message server's things, below) */
static bool p2p_paired(uint8_t key[SEC_ROOM_KEY]);
static const char *own_id(void);
static void p2p_udp_out(void *ctx, p2p_addr_t to, const uint8_t *d, uint16_t n)
{
    (void)ctx;
    ip_addr_t a; ip_addr_set_ip4_u32(&a, lwip_htonl(to.ip));
    if (lpcb) lock_udp_out(&a, to.port, d, n);
}
static void on_stun_dns(const char *name, const ip_addr_t *ip, void *arg)
{
    const int i = (int)(intptr_t)arg;
    (void)name;
    if (ip) p2p.stun[i] = (p2p_addr_t){ lwip_ntohl(ip4_addr_get_u32(ip_2_ip4(ip))), stun_srv[i].port };
}
static void net_way(uint32_t ms)
{
    uint8_t k[SEC_ROOM_KEY];
    if (!p2p_paired(k)) { if (p2p.on) { p2p_stop(&p2p); printf("INTERNET: not paired any more\n"); } return; }
    if (!stun_dns_sent || (ms - stun_dns_at > 5000 && (!p2p.stun[0].ip || !p2p.stun[1].ip))) {
        stun_dns_sent = true; stun_dns_at = ms;
        for (int i = 0; i < P2P_STUN; i++) {
            ip_addr_t a;
            if (!p2p.stun[i].ip && dns_gethostbyname(stun_srv[i].name, &a, on_stun_dns, (void *)(intptr_t)i) == ERR_OK) on_stun_dns("", &a, (void *)(intptr_t)i);
        }
    }
    if (!p2p.on || !sec_equal(k, p2p_key, sizeof k)) {
        uint8_t rnd[32];
        for (int i = 0; i < 32; i += 4) { const uint32_t v = get_rand_32(); memcpy(&rnd[i], &v, 4); }
        memcpy(p2p_key, k, sizeof k);
        p2p.udp = p2p_udp_out; p2p.room = p2p_room_out;
        p2p_start(&p2p, k, own_id(), rnd, (p2p_addr_t){ lwip_ntohl(ip4_addr_get_u32(netif_ip4_addr(netif_default))), LSN_PORT }, ms);
        printf("INTERNET: paired: looking for the other adapter across the internet as well\n");
    }
    p2p_tick(&p2p, ms);
}

static void lock_net(bool wifi)                        /* core 0, every pass of its loop */
{
    static bool was; static uint32_t said, o0, i0;
    if (!lock_mode || !wifi) {
        if (lpcb) { udp_remove(lpcb); lpcb = NULL; }
        if (p2p.on) p2p_stop(&p2p);
        lpeer_has = false; was = false;
        return;
    }
    if (!was) {
        was = true; lpeer_has = false;
        lpcb = udp_new();
        if (lpcb) { ip_set_option(lpcb, SOF_BROADCAST); lpcb->tos = 0xB8; udp_bind(lpcb, IP_ANY_TYPE, LSN_PORT); udp_recv(lpcb, lock_udp_in, NULL); }
        printf("LOCKSTEP: looking for the other adapter on this network (UDP %d)\n", LSN_PORT);
    }
    if (!lpcb) { lq_out.r = lq_out.w; return; }
    while (lq_out.w != lq_out.r) {
        __dmb();
        const uint32_t i = lq_out.r % LQ;
        if (lq_out.bc[i]) lpeer_has = false;           /* core 1 hasn't got it (any more): look everywhere */
        if (lpeer_has) lock_udp_out(&lpeer, LSN_PORT, lq_out.d[i], LSN_DGRAM);
        else {
            const bool sent = p2p_send(&p2p, lq_out.d[i]);
            if (lq_out.bc[i] || !sent) lock_udp_out(IP_ADDR_BROADCAST, LSN_PORT, lq_out.d[i], LSN_DGRAM);
        }
        __dmb(); lq_out.r++;
    }
    const uint32_t ms = now_ms();
    net_way(ms);
    if (ms - said > 2000) {
        said = ms;
        printf("LOCKSTEP: peer %d (%s) console %d  round trip %lu us  out %lu in %lu (2 s)  missed %lu  commands %lu bad %lu cut short %lu  epoch %u  internet %u\n",
               lsn.peer, !lsn.peer ? "-" : lpeer_has ? "this network" : "internet", lsn.pctrl_has, (unsigned long)lsn.rtt_us, (unsigned long)(lsn.out - o0),
               (unsigned long)(lsn.in - i0), (unsigned long)lsn.missed, (unsigned long)lsn.commands, (unsigned long)lsn.bad, (unsigned long)lsn.resyncs,
               lsn.epoch, p2p_state(&p2p, ms));
        o0 = lsn.out; i0 = lsn.in;
    }
}

/* ---------------- core 1: the console and the channel ---------------- */
static bridge_t br;
static chan_t ch;
static volatile uint8_t led_state;      /* bridge_status (4: both consoles the same role), for core 0's LED */
static volatile uint32_t reads_per_ms;  /* how fast core 1 reads the console's lines (for the serial log) */

static uint8_t hw_read(void *ctx)
{
    (void)ctx;
    const uint32_t v = gpio_get_all();
    return (uint8_t)(((v >> PIN_D0) & 0x0F) | (((v >> PIN_PEER) & 1) << 4));
}

static void hw_set(void *ctx, uint8_t low)
{
    (void)ctx;
    /* a line driven low = an output (its output value is always 0); let go = an input */
    uint32_t out = (uint32_t)(low & 0x0F) << PIN_D0;
    if (low & 0x10) out |= 1u << PIN_OURS;
    const uint32_t all = (0x0Fu << PIN_D0) | (1u << PIN_OURS);
    gpio_set_dir_masked(all, out);
}

static bool bridge_out(void *ctx, const uint8_t *f, uint16_t n) { (void)ctx; return chan_from_bridge(&ch, f, n); }
static bool chan_out(void *ctx, const uint8_t *m, uint16_t n) { (void)ctx; return ring_put(&to_net, m, n); }

/* The game's link code waits 12 reads after the other side's strobe moves before it reads the bus, and takes a
 * strobe change after 1 more read agrees: about 130 us and 10 us on a Mega Drive, where a read through the
 * link code takes ~11 us. The Pico reads ~100 times faster, so the same counts were ~1.5 us and ~0.1 us:
 * lines the console has just let go (pulled up through the level shifter and the cable: microseconds) were
 * read while still low, every frame failed its check and the link never got past the start (LED stayed on
 * the double blink). So the Pico waits the same sort of time instead: 60 us, and a strobe change must hold 8 us.
 * (It was 2 us: false flicks of 2-5 us on TR, as the BSS138 boards can make when the D lines move, put the
 * count out of step and a HOST console never got past STARTING. mdmc_link.pio has its own guard for the same
 * noise. The console's real strobe changes are ~100 us or more apart, so 8 us costs little.) */
static void link_timing(void)
{
    uint8_t (*volatile rd)(void *) = hw_read;          /* called the way link.c calls it */
    uint32_t acc = 0;
    const uint32_t t0 = time_us_32();
    for (int i = 0; i < 20000; i++) acc += rd(0);
    const uint32_t us = time_us_32() - t0 + 1;
    (void)acc;
    uint32_t settle = 60u * 20000u / us, edge = 8u * 20000u / us;
    if (settle < 12) settle = 12;
    if (settle > 60000) settle = 60000;
    if (edge < 1) edge = 1;
    if (edge > 255) edge = 255;
    bridge_set_timing(&br, (uint16_t)settle, (uint8_t)edge);
    reads_per_ms = 20000u * 1000u / us;
}

/* the channel's housekeeping: core 0's frames for core 1, and the channel's timers (also while the radio runs,
   so core 0 never waits on a full ring and the other adapter isn't left hanging) */
static void core1_chan(void)
{
    uint8_t f[FMAX];
    const uint32_t now = (uint32_t)(time_us_64() / 1000);
    int n;
    while ((n = ring_get(&to_link, f)) >= 0) {
        if (f[0] == 'U' && n >= 3) chan_up(&ch, true, (uint16_t)(f[1] << 8 | f[2]), now);   /* in a room */
        else if (f[0] == 'X') { if (ch.up) chan_up(&ch, false, 0, now); }                   /* out of it */
        else if (f[0] == 'M' && n > 1 + CH_ID) {                                             /* from the room */
            char id[CH_ID + 1];
            memcpy(id, &f[1], CH_ID); id[CH_ID] = 0;
            chan_in(&ch, id, &f[1 + CH_ID], (uint16_t)(n - 1 - CH_ID));
        }
    }
    chan_tick(&ch, now);
}

/* LINE TEST: the console tries the six wires one at a time (linetest.h). Looked for only while the link isn't past its
 * beacon. While a test is on, the bridge and the radio leave the lines alone. */
static linetest_t lnt;
static volatile uint32_t lnt_answers;                  /* for core 0's log */
static bool line_test(void)
{
    if (br.armed && br.L.state != LK_BEACON) return false;
    const uint32_t v = gpio_get_all(), pins = 0x3Fu << PIN_D0;
    static uint8_t low;
    uint8_t lines = (uint8_t)((v & pins) >> PIN_D0);
    if (br.armed) lines |= (uint8_t)(br.L.low & 0x0F); /* our own beacon isn't the console's */
    const bool was = lnt.active;
    const uint8_t l = linetest_poll(&lnt, time_us_32(), lines);
    if (lnt.active && !was && br.armed) { br.armed = false; link_stop(&br.L); }
    if (lnt.active && l != low) { low = l; gpio_set_dir_masked(pins, (uint32_t)l << PIN_D0); }
    if (was && !lnt.active) { low = 0; gpio_set_dir_masked(pins, 0); }
    lnt_answers = lnt.answers;
    return lnt.active;
}

static uint32_t lock_id(void);          /* this adapter's id as a number (the settings are further down) */
static void core1_main(void)
{
    flash_safe_execute_core_init();                    /* core 0 may pause this core for a moment to write the flash */
    bridge_init(&br, hw_read, hw_set, 0, bridge_out, 0);
    link_timing();
    chan_init(&ch, &br, chan_out, 0);
    linetest_init(&lnt);
    uint64_t next = time_us_64();
    for (;;) {
        core1_chan();
        if (line_test()) { next = time_us_64(); continue; }
        bridge_service(&br, 64);
        /* the Mega Drive Media Centre says hello on the same lines while the Neo-Pool link isn't in use */
        if (!br.armed && radio_sniff()) {
            if (radio_sniff_lock) {
                printf("LOCKSTEP: a lockstep game is on the console (build %s)\n", FW_BUILD);
                lq_in.r = lq_in.w; lock_mode = true;
                lsn_core1(core1_chan, lock_id(), lock_send, lock_recv, &led_state);
                lock_mode = false;
                printf("LOCKSTEP: the console has gone quiet: back to the Neo-Pool link\n");
            } else if (radio_sniff_game) {
                printf("NPSM: Neo-Pool SMS (Master System) is on the console: its game link (build %s)\n", FW_BUILD);
                npsm_core1(core1_chan, bridge_out, br.relay_up, &led_state);
                printf("NPSM: the console has gone quiet: back to the Neo-Pool link\n");
            } else {
                printf("MDMC: the Mega Drive Media Centre is on the console: radio mode (build %s)\n", FW_BUILD);
                radio_core1(core1_chan);
                printf("MDMC: the console has gone quiet: back to the Neo-Pool link\n");
            }
            next = time_us_64();
        }
        if (time_us_64() >= next) {                    /* 60 Hz, like the console's frames */
            next += 16667;
            bridge_frame(&br);
            const uint8_t st = bridge_status(&br);
            led_state = st == 2 && br.role != BR_ROLE_NONE && br.role == br.peer_role ? 4 : st;
        }
    }
}

/* ---------------- core 0: Wi-Fi and the message server ---------------- */
static npl_config_t cfg_ram;           /* read out of the flash's last sector at power-on */
static const npl_config_t *cfg = &cfg_ram;

static const char *own_id(void) { return cfg->id; }
/* Which adapter a lockstep datagram is from: the Pico's own chip number, not the page's adapter id. (With the page's id, two
 * Picos given the same file each took the other for itself, and never met.) */
static uint32_t lock_id(void)
{
    pico_unique_board_id_t b;
    uint32_t v = 2166136261u;
    pico_get_unique_board_id(&b);
    for (int i = 0; i < PICO_UNIQUE_BOARD_ID_SIZE_BYTES; i++) v = (v ^ b.id[i]) * 16777619u;
    return v ? v : 1;
}

static bool config_ok(void)
{
    if (cfg->magic == CONFIG_MAGIC && cfg->version < CONFIG_VERSION)
        printf("SETTINGS FROM AN OLDER PAGE (version %u, no adapter key): make the adapter file again in the browser page\n", cfg->version);
    if (cfg->magic != CONFIG_MAGIC || cfg->version != CONFIG_VERSION) return false;
    const uint8_t *p = (const uint8_t *)cfg;
    uint32_t s = 0;
    for (size_t i = 0; i < offsetof(npl_config_t, sum); i++) s += p[i];
    return s == cfg->sum && cfg->ssid[0] && cfg->broker[0] && strlen(cfg->id) == CH_ID;
}

/* mqtt_client_new() takes one client (4.5 KB here) from lwIP's heap, which also carries outgoing TCP data and
   DNS/DHCP work: keep room for at least 3 more of them, or it returns NULL and the LED shows error code 2. */
_Static_assert(MEM_SIZE >= 4 * sizeof(struct mqtt_client_s), "lwipopts.h MEM_SIZE too small for the MQTT client");

static mqtt_client_t *mq;
static enum { MQ_IDLE, MQ_RESOLVING, MQ_CONNECTING, MQ_UP } mq_st;
static int dbg_err = 0;
static ip_addr_t broker_ip;
static uint64_t retry_at_us;
static uint8_t mq_fails;                /* drops and failed tries since the server last let us in */
static uint64_t mq_started_us;
static uint64_t mq_up_us;               /* when the server last let us in */
static char client_id[24], t_status[64], t_ctl[64], t_ack[64], t_fw[64], t_fwst[64], t_net[64];
static char room[17], t_pub[64], t_sub[64];
static uint8_t room_key[SEC_ROOM_KEY];  /* this pairing's key: signs and checks every room message */
static uint32_t ctl_ctr;                /* the newest control message taken since power-on (its page clock) */
static bool ctl_seen;
static uint32_t dropped;                /* room messages whose signature didn't check */
static volatile uint32_t flourish_at;   /* ms: the "secured" fades start (0 none) */
static bool room_live;                  /* subscribed to the room and told core 1 */
static bool room_sub_pending;           /* SUBSCRIBE sent, SUBACK not yet back */
#define IN_MAX (1 + CH_ID + SEC_CTL_MAX + 16)   /* 'M' sender message: a room message and its tag, or a control message */
static char in_topic[96]; static uint8_t in_buf[IN_MAX]; static uint16_t in_n; static bool in_skip;

static void post(const uint8_t *f, uint16_t n) { while (!ring_put(&to_link, f, n)) tight_loop_contents(); }

/* ---------------- firmware updates over Wi-Fi (../npl_ota.h) ---------------- */
#define TRIAL_MS 120000                 /* a copy on trial must reach the message server within this */
static ota_t ota;
static uint32_t slot_phys;              /* the other slot, from the start of flash: an update goes there */
static bool trial;                      /* this copy is on trial (it came over Wi-Fi and hasn't approved itself) */
static uint8_t fw_in[OTA_MSG_MAX];      /* a message on adapter/<id>/fw, as it arrives */
static uint16_t fw_n;
static bool in_fw;

/* How far a copy on trial got, in two of the watchdog's scratch registers (they survive the restart; the boot ROM
   uses 2-7). If the old copy comes back, it reports this with the rollback so the page can say why, no USB log
   needed: [0] = TRIAL_MARK | stage, [1] = a detail (a Wi-Fi or boot ROM error). */
#define TRIAL_MARK 0x4E504C00u          /* "NPL" */
enum { TS_SENT = 1, TS_STARTED = 2, TS_WIFI = 3, TS_SERVER = 4, TS_BUY_FAILED = 5 };
static void trial_mark(uint32_t stage, uint32_t detail)
{
#if PICO_RP2350
    watchdog_hw->scratch[1] = detail;
    watchdog_hw->scratch[0] = TRIAL_MARK | stage;
#else
    (void)stage; (void)detail;
#endif
}

/* while on trial the boot ROM's watchdog runs (16.7 s): kept fed until TRIAL_MS, then let go */
static void trial_feed(void)
{
#if PICO_RP2350
    if (trial && to_ms_since_boot(get_absolute_time()) < TRIAL_MS) watchdog_hw->load = WATCHDOG_LOAD_BITS;
#endif
}

#if PICO_RP2350
static uint8_t rom_work[4096] __attribute__((aligned(16)));   /* the boot ROM's work area (partition table, buying) */
typedef struct { uint32_t off; const uint8_t *p; uint32_t n; } flash_op_t;
static void do_erase(void *a) { const flash_op_t *f = (const flash_op_t *)a; flash_range_erase(f->off, 4096); }
static void do_program(void *a) { const flash_op_t *f = (const flash_op_t *)a; flash_range_program(f->off, f->p, f->n); }
/* only ever the other slot (slot_phys + off, inside the slot): this copy and the settings are never written here */
static bool slot_erase(void *c, uint32_t off)
{
    (void)c;
    if (!slot_phys || off >= OTA_SLOT_SIZE) return false;
    flash_op_t f = { slot_phys + off, 0, 0 };
    if (flash_safe_execute(do_erase, &f, 500) != PICO_OK) return false;
    const uint32_t *q = (const uint32_t *)(FLASH_PHYS + f.off);
    for (int i = 0; i < 1024; i++) if (q[i] != 0xFFFFFFFFu) return false;
    return true;
}
static bool slot_program(void *c, uint32_t off, const uint8_t *p, uint32_t n)
{
    (void)c;
    if (!slot_phys || off + n > OTA_SLOT_SIZE) return false;
    flash_op_t f = { slot_phys + off, p, n };
    if (flash_safe_execute(do_program, &f, 500) != PICO_OK) return false;
    if (memcmp((const void *)(FLASH_PHYS + f.off), p, n)) return false;   /* read back */
    if ((off & 0xFFFF) == 0) printf("UPDATE: %lu KB written\n", (unsigned long)(off / 1024));
    return true;
}
#else
static bool slot_erase(void *c, uint32_t off) { (void)c; (void)off; return false; }
static bool slot_program(void *c, uint32_t off, const uint8_t *p, uint32_t n) { (void)c; (void)off; (void)p; (void)n; return false; }
#endif
static void ota_publish(void *c, const uint8_t *m, size_t n, bool retain)
{
    (void)c;
    if (mq && mq_st == MQ_UP) mqtt_publish(mq, t_fwst, m, (u16_t)n, 0, retain, NULL, NULL);
}
static void ota_random(void *c, uint8_t *out, size_t n)
{
    (void)c;
    for (size_t i = 0; i < n; i += 8) { const uint64_t r = get_rand_64(); for (size_t k = 0; k < 8 && i + k < n; k++) out[i + k] = (uint8_t)(r >> (8 * k)); }
}
static bool ota_busy(void *c) { (void)c; return room[0] || br.role != BR_ROLE_NONE; }   /* paired, or a console on LINK PLAY */

/* Where this copy runs from and what it can do. Pico 2 W only: an original Pico W keeps USB updates. */
static void ota_setup(void)
{
    uint8_t flags = 0, last = OTA_NONE;
    uint32_t stage = 0, detail = 0;
    uint32_t size = 0;
    uint16_t type = 0;
#if PICO_RP2350
    flags = OTA_F_PICO2W;
    const int t = ota_find_image_type((const uint8_t *)XIP_BASE, 4096);     /* this copy's own type: a new one must match */
    if (t >= 0) type = (uint16_t)((((const uint8_t *)XIP_BASE)[t] | ((const uint8_t *)XIP_BASE)[t + 1] << 8) & ~OTA_TBYB_BIT);
    boot_info_t bi;
    memset(&bi, 0, sizeof bi);
    if (!rom_get_boot_info(&bi)) printf("UPDATE: the boot ROM gave no boot information\n");
    trial = (bi.tbyb_and_update_info & BOOT_TBYB_AND_UPDATE_FLAG_BUY_PENDING) != 0;
    uint32_t loc[2] = { 0, 0 };
    bool ok = (bi.partition == 0 || bi.partition == 1) && rom_load_partition_table(rom_work, sizeof rom_work, false) == BOOTROM_OK;
    for (int p = 0; ok && p < 2; p++) {
        uint32_t buf[3];
        const uint32_t want = PT_INFO_PARTITION_LOCATION_AND_FLAGS | PT_INFO_SINGLE_PARTITION;
        ok = rom_get_partition_table_info(buf, 3, want | ((uint32_t)p << 24)) == 3 && buf[0] == want;
        loc[p] = buf[1];
    }
    uint32_t first[2], count[2];
    for (int p = 0; p < 2; p++) {
        first[p] = (loc[p] & PICOBIN_PARTITION_LOCATION_FIRST_SECTOR_BITS) >> PICOBIN_PARTITION_LOCATION_FIRST_SECTOR_LSB;
        count[p] = ((loc[p] & PICOBIN_PARTITION_LOCATION_LAST_SECTOR_BITS) >> PICOBIN_PARTITION_LOCATION_LAST_SECTOR_LSB) + 1 - first[p];
    }
    ok = ok && first[0] * 4096 == OTA_SLOT_A && count[0] * 4096 == OTA_SLOT_SIZE && first[1] == first[0] + count[0] && count[1] == count[0];
    if (!ok) printf("UPDATE: no A/B slots on this adapter yet: put the adapter file from the page on it once over USB (then updates can come over Wi-Fi)\n");
    else {
        slot_phys = first[1 - bi.partition] * 4096;
        size = OTA_SLOT_SIZE;
        flags |= OTA_F_LAYOUT | (bi.partition == 1 ? OTA_F_SLOT_B : 0);
        if (trial) trial_mark(TS_STARTED, 0);
        printf("UPDATE: running from slot %c%s; updates over Wi-Fi go into slot %c\n", 'A' + bi.partition,
               trial ? " ON TRIAL (it came over Wi-Fi: approved once on the message server)" : "", 'B' - bi.partition);
        /* the other slot holding a copy still marked "on trial": it was tried and didn't approve itself */
        const uint8_t *other = (const uint8_t *)(FLASH_PHYS + slot_phys);
        const int k = trial ? -1 : ota_find_image_type(other, 4096);
        if (k >= 0 && (other[k + 1] & (OTA_TBYB_BIT >> 8))) {
            last = OTA_ROLLED_BACK;
            const uint32_t m = watchdog_hw->scratch[0];
            if ((m & 0xFFFFFF00u) == TRIAL_MARK) { stage = m & 0xFF; detail = watchdog_hw->scratch[1]; }
            static const char *const how[] = { "?", "it never started (the chip wouldn't run it)", "it started but didn't join the Wi-Fi",
                                               "it joined the Wi-Fi but didn't reach the message server",
                                               "it reached the message server", "approving itself failed" };
            printf("UPDATE: the last update didn't approve itself, so the adapter went back to this copy (rolled back): %s (detail %ld)\n",
                   stage <= TS_BUY_FAILED ? how[stage] : "?", (long)(int32_t)detail);
            slot_erase(0, 0);                          /* and it's gone: reported once */
        }
        if (!trial) watchdog_hw->scratch[0] = 0;
    }
#endif
    static const ota_port_t port = { 0, slot_erase, slot_program, ota_publish, ota_random, ota_busy };
    ota_init(&ota, &port, cfg->key, cfg->id, FW_BUILD, flags, size, type, last);
    if (last == OTA_ROLLED_BACK) ota.next = stage << 24 | (detail & 0xFFFFFF);   /* how far the new copy got, for the page */
}

#if PICO_RP2350
/* Runs inside our own flash_safe_execute(), so the boot ROM's function is called directly: the SDK's
   rom_explicit_buy() wraps it in another flash_safe_execute(), which waits forever for the other core, already
   held by the first one (the trial copy hung there and the watchdog rolled it back). */
static void do_buy(void *a)
{
    watchdog_hw->scratch[1] = 1;                       /* (for a rollback report: got as far as the buy) */
    const rom_helper_explicit_buy_params_t p = { rom_work, sizeof rom_work, (int *)a };
    rom_helper_explicit_buy((void *)&p);
    /* the boot ROM leaves the flash in its slow, generic read mode after writing: any SDK flash command puts the
       fast mode back (here: read the status register, which changes nothing) */
    uint8_t tx[2] = { 0x05, 0 }, rx[2];
    flash_do_cmd(tx, rx, 2);
}
#endif
/* a copy on trial that has reached the message server approves itself: from now on it's the one that starts */
static void trial_approve(void)
{
#if PICO_RP2350
    if (!trial) return;
    trial_mark(TS_SERVER, 0);
    int rc = BOOTROM_ERROR_NOT_PERMITTED;              /* it rewrites this copy's first sector: core 1 held still meanwhile */
    if (flash_safe_execute(do_buy, &rc, 500) != PICO_OK) rc = BOOTROM_ERROR_NOT_PERMITTED;
    trial = false;
    if (rc == BOOTROM_OK) { watchdog_hw->scratch[0] = 0; ota.code = OTA_UPDATED; printf("TRIAL: on the message server: approved, this copy (build %s) stays\n", FW_BUILD); }
    else {
        trial_mark(TS_BUY_FAILED, (uint32_t)rc);
        printf("TRIAL: approving failed (boot ROM %d): going back to the old copy\n", rc);
        sleep_ms(50);
        rom_reboot(REBOOT2_FLAG_REBOOT_TYPE_NORMAL, 100, 0, 0);   /* the old copy reports it */
        for (;;) tight_loop_contents();
    }
#endif
}

/* the update has arrived and checks out: restart into it, on trial */
static void ota_restart(void)
{
#if PICO_RP2350
    printf("UPDATE: build %s is in the other slot: restarting into it on trial\n", ota.nbuild);
    const uint32_t t0 = to_ms_since_boot(get_absolute_time());
    while (to_ms_since_boot(get_absolute_time()) - t0 < 500) { cyw43_arch_poll(); sleep_ms(1); }   /* let the status go out */
    if (mq && mq_st == MQ_UP) mqtt_disconnect(mq);
    sleep_ms(50);
    trial_mark(TS_SENT, 0);                            /* the new copy moves this on as it goes */
    rom_reboot(REBOOT2_FLAG_REBOOT_TYPE_FLASH_UPDATE | REBOOT2_FLAG_REBOOT_TO_ARM, 100, XIP_BASE + slot_phys, 0);
    for (;;) tight_loop_contents();
#endif
}

static void room_left(void)
{
    if (room_live) { const uint8_t x = 'X'; post(&x, 1); room_live = false; }
}

/* tell the page we took its control message (it checks this with our adapter key: "Pairing secure") */
static void send_ack(void)
{
    if (!mq || mq_st != MQ_UP || !ctl_seen) return;
    uint8_t a[SEC_ACK_LEN];
    sec_ack(cfg->key, cfg->id, ctl_ctr, room, a);
    mqtt_publish(mq, t_ack, a, sizeof a, 0, 1, NULL, NULL);
}

static void on_room_sub(void *arg, err_t err)
{
    (void)arg;
    room_sub_pending = false;
    if (err != ERR_OK) printf("ROOM: subscribe to %s failed (err %d)\n", t_sub, (int)err);
    if (err != ERR_OK || !room[0] || room_live) return;
    const uint16_t ep = (uint16_t)(time_us_32() ^ (time_us_32() >> 16));
    const uint8_t u[3] = { 'U', (uint8_t)(ep >> 8), (uint8_t)ep };
    post(u, 3);                                        /* core 1: in the room, a new epoch */
    room_live = true;
    printf("ROOM: in %s (listening on %s, sending on %s), messages signed\n", room, t_sub, t_pub);
    send_ack();
    flourish_at = to_ms_since_boot(get_absolute_time()) | 1;   /* the LED's "secured" fades */
}

/* the page has (un)paired us: a control message, sealed with our adapter key (../npl_sec.h) */
static void ctl_in(const uint8_t *p, uint16_t n)
{
    char r[SEC_ROOM_MAX + 1]; uint8_t k[SEC_ROOM_KEY]; uint32_t ctr;
    if (!n) return;                                    /* cleared */
    if (!sec_ctl_open(cfg->key, cfg->id, p, n, &ctr, r, k)) {
        printf("ROOM: a control message that isn't from this adapter's page (or from an old page): ignored. "
               "Make the adapter file again if the page was updated.\n");
        return;
    }
    if (ctl_seen && ctr < ctl_ctr) { printf("ROOM: an older control message (replayed?): ignored\n"); return; }
    const bool same = ctl_seen && !strcmp(r, room) && sec_equal(k, room_key, SEC_ROOM_KEY);
    ctl_seen = true; ctl_ctr = ctr;
    if (same && (room_live || room_sub_pending || !room[0])) { if (!room[0] || room_live) send_ack(); return; }
    if (room[0] && mq && mq_st == MQ_UP) mqtt_unsubscribe(mq, t_sub, NULL, NULL);
    room_left();
    strcpy(room, r); memcpy(room_key, k, SEC_ROOM_KEY);
    if (!room[0]) { printf("ROOM: unpaired\n"); send_ack(); return; }
    snprintf(t_pub, sizeof t_pub, PREFIX "room/%s/%s", room, cfg->id);
    snprintf(t_sub, sizeof t_sub, PREFIX "room/%s/+", room);
    if (mq && mq_st == MQ_UP && mqtt_subscribe(mq, t_sub, 0, on_room_sub, NULL) == ERR_OK) room_sub_pending = true;
}

/* ---- the internet way's side of the message server ---- */
static bool p2p_paired(uint8_t key[SEC_ROOM_KEY]) { memcpy(key, room_key, SEC_ROOM_KEY); return ctl_seen && room[0]; }
static bool p2p_room_out(void *ctx, const uint8_t *m, uint16_t n)
{
    (void)ctx;
    uint8_t w[P2P_SIG + SEC_TAG];
    if (!mq || mq_st != MQ_UP || !room_live || n > P2P_SIG) return false;
    memcpy(w, m, n); sec_room_tag(room_key, cfg->id, w, n, &w[n]);
    return mqtt_publish(mq, t_pub, w, (u16_t)(n + SEC_TAG), 0, 0, NULL, NULL) == ERR_OK;
}
/* how it's going, for our own page: 'N' 1 | state (P2P_*) | way (0 none, 1 this network, 2 internet) | round trip ms (2) |
   HMAC-SHA256(adapter key, "NPLN" id | the 6 bytes), cut to 12. When it changes, and now and then while we're paired. */
static void net_report(uint32_t ms)
{
    static uint32_t at; static uint8_t last[2] = { 0xFF, 0xFF };
    if (!mq || mq_st != MQ_UP) { last[0] = 0xFF; return; }
    if (!room[0]) { last[0] = 0xFF; return; }
    const uint32_t rtt = lock_mode && lsn.peer ? lsn.rtt_us / 1000 : 0;
    uint8_t m[18], t[32]; hmac_t h;
    m[0] = 'N'; m[1] = 1; m[2] = p2p_state(&p2p, ms);
    m[3] = (uint8_t)(!lock_mode || !lsn.peer ? 0 : lpeer_has ? 1 : 2);
    m[4] = (uint8_t)(rtt > 0xFFFF ? 0xFF : rtt >> 8); m[5] = (uint8_t)rtt;
    if (ms - at < ((m[2] != last[0] || m[3] != last[1]) ? 300u : 10000u)) return;
    hmac_init(&h, cfg->key, SEC_DEV_KEY); hmac_update(&h, "NPLN", 4); hmac_update(&h, cfg->id, SEC_ID); hmac_update(&h, m, 6); hmac_final(&h, t);
    memcpy(&m[6], t, 12);
    at = ms;
    if (mqtt_publish(mq, t_net, m, sizeof m, 0, 0, NULL, NULL) == ERR_OK) { last[0] = m[2]; last[1] = m[3]; }
}

static void on_pub_start(void *arg, const char *topic, u32_t tot_len)
{
    (void)arg;
    strncpy(in_topic, topic, sizeof in_topic - 1); in_topic[sizeof in_topic - 1] = 0;
    in_n = 0; fw_n = 0;
    in_fw = !strcmp(in_topic, t_fw);
    in_skip = tot_len > (in_fw ? sizeof fw_in : sizeof in_buf - 1 - CH_ID);   /* not one of ours */
}

static void on_pub_data(void *arg, const u8_t *data, u16_t len, u8_t flags)
{
    (void)arg;
    if (in_fw) {                                       /* a firmware update message */
        if (!in_skip) {
            if (fw_n + len > sizeof fw_in) in_skip = true;
            else { memcpy(&fw_in[fw_n], data, len); fw_n = (uint16_t)(fw_n + len); }
        }
        if ((flags & MQTT_DATA_FLAG_LAST) && !in_skip) ota_in(&ota, fw_in, fw_n, to_ms_since_boot(get_absolute_time()));
        return;
    }
    if (!in_skip) {
        if (in_n + len > sizeof in_buf - 1 - CH_ID) in_skip = true;
        else { memcpy(&in_buf[1 + CH_ID + in_n], data, len); in_n = (uint16_t)(in_n + len); }
    }
    if (!(flags & MQTT_DATA_FLAG_LAST) || in_skip) return;
    if (!strcmp(in_topic, t_ctl)) { ctl_in(&in_buf[1 + CH_ID], in_n); return; }
    if (room[0] && !strncmp(in_topic, t_sub, strlen(t_sub) - 1)) {   /* room/<room>/<sender> */
        const char *sender = in_topic + strlen(t_sub) - 1;
        if (strlen(sender) != CH_ID || !strcmp(sender, cfg->id) || !room_live) return;   /* ours, or not in yet */
        if (!sec_room_verify(room_key, sender, &in_buf[1 + CH_ID], in_n)) {             /* not signed with our room key */
            if ((dropped++ & 63) == 0) printf("ROOM: dropped a message from %s that isn't signed with this pairing's key (%lu so far)\n",
                                              sender, (unsigned long)dropped);
            return;
        }
        const uint16_t n = (uint16_t)(1 + CH_ID + in_n - SEC_TAG);
        if (in_buf[1 + CH_ID] == 'P') {                /* where the other adapter is on the internet (../p2p.h) */
            p2p_room_in(&p2p, sender, &in_buf[1 + CH_ID], (uint16_t)(in_n - SEC_TAG), now_ms());
            return;
        }
        if (n > FMAX) return;
        in_buf[0] = 'M';
        memcpy(&in_buf[1], sender, CH_ID);
        post(in_buf, n);
    }
}

static void mq_drop(void)
{
    if (!dbg_err) dbg_err = 4;
    printf("MQTT DROP (was state %d)\n", mq_st);
    if (mq_st == MQ_UP && time_us_64() - mq_up_us > 10000000) mq_fails = 0;   /* it had been working: a fresh start */
    room_left();
    mq_st = MQ_IDLE;                                   /* first: mqtt_disconnect() calls on_connect() again */
    if (mq) mqtt_disconnect(mq);
    /* the first try again is at once: a game gives the link a few seconds, and a dropped connection is usually
       back straight away. After that 1 s, then every 3 s, so a server that's really down isn't hammered. */
    retry_at_us = time_us_64() + (mq_fails == 0 ? 100000u : mq_fails == 1 ? 1000000u : 3000000u);
    if (mq_fails < 255) mq_fails++;
}

static void on_connect(mqtt_client_t *client, void *arg, mqtt_connection_status_t status)
{
    (void)arg;
    printf("MQTT CONNECT STATUS: %d\n", status);
    if (status != MQTT_CONNECT_ACCEPTED) {
        if (mq_st == MQ_IDLE) return;                  /* our own mq_drop() closing it */
        dbg_err = (status >= MQTT_CONNECT_REFUSED_PROTOCOL_VERSION && status <= MQTT_CONNECT_REFUSED_NOT_AUTHORIZED_) ? 3 : 4;
        if (trial) watchdog_hw->scratch[1] = 0x100u | (uint32_t)status;   /* for the rollback report */
        mq_drop(); return;
    }
    dbg_err = 0;
    mq_up_us = time_us_64();
    mq_st = MQ_UP;
    mqtt_set_inpub_callback(client, on_pub_start, on_pub_data, NULL);
    mqtt_subscribe(client, t_ctl, 0, NULL, NULL);      /* the room the page gives us (retained, sealed) */
    mqtt_subscribe(client, t_fw, 0, NULL, NULL);       /* firmware updates from the page */
    mqtt_publish(client, t_status, "1", 1, 0, 1, NULL, NULL);
    trial_approve();                                   /* a copy on trial has made it: it stays */
    ota_status(&ota, true);                            /* the build we run (and how the last update went) */
    room_sub_pending = false;
    if (room[0] && mqtt_subscribe(client, t_sub, 0, on_room_sub, NULL) == ERR_OK) room_sub_pending = true;   /* back in after a drop */
    else if (ctl_seen && !room[0]) send_ack();
}

/* lwip_strerr() is empty unless LWIP_DEBUG is on, so name the codes mqtt_client_connect() can return. */
static const char *err_name(err_t e)
{
    switch (e) {
    case ERR_MEM:    return "ERR_MEM: out of memory (output ring or TCP PCB)";
    case ERR_VAL:    return "ERR_VAL: illegal value (id/will length)";
    case ERR_ISCONN: return "ERR_ISCONN: client still connected";
    case ERR_RTE:    return "ERR_RTE: no route";
    case ERR_USE:    return "ERR_USE: port in use";
    case ERR_ARG:    return "ERR_ARG: illegal argument";
    default:         return "see lwip/err.h";
    }
}

static void connect_now(void)
{
    if (!mq) mq = mqtt_client_new();
    if (!mq) {
        printf("MQTT NEW FAIL: mqtt_client_new() returned NULL (lwIP heap %u bytes, client needs %u)\n",
               (unsigned)MEM_SIZE, (unsigned)sizeof(struct mqtt_client_s));
        dbg_err = 2; mq_drop(); return;
    }
    struct mqtt_connect_client_info_t ci;
    memset(&ci, 0, sizeof ci);
    ci.client_id = client_id;
    ci.keep_alive = 30;
    ci.will_topic = t_status; ci.will_msg = "0"; ci.will_qos = 0; ci.will_retain = 1;
    mq_st = MQ_CONNECTING;
    const u16_t port = cfg->port ? cfg->port : 1883;
    printf("MQTT CONNECT: %s port %u id %s\n", ipaddr_ntoa(&broker_ip), (unsigned)port, client_id);
    const err_t e = mqtt_client_connect(mq, &broker_ip, port, on_connect, NULL, &ci);
    if (e != ERR_OK) {
        printf("MQTT CONNECT CALL FAIL: err %d (%s)\n", (int)e, err_name(e));
        dbg_err = 2; mq_drop();
    }
}

static void on_dns(const char *name, const ip_addr_t *ip, void *arg)
{
    (void)name; (void)arg;
    if (mq_st != MQ_RESOLVING) return;
    if (!ip) { dbg_err = 1; printf("DNS FAIL: %s\n", name); mq_drop(); return; }
    printf("DNS OK: %s -> %s\n", name, ipaddr_ntoa(ip));
    broker_ip = *ip;
    connect_now();
}
static void mq_start(void)
{
    mq_started_us = time_us_64();
    if (ipaddr_aton(cfg->broker, &broker_ip)) { connect_now(); return; }
    mq_st = MQ_RESOLVING;
    const err_t e = dns_gethostbyname(cfg->broker, &broker_ip, on_dns, NULL);
    if (e == ERR_OK) connect_now();
    else if (e != ERR_INPROGRESS) mq_drop();
}

/* The Pico's own LED (on the Wi-Fi chip: on or off only, each change an SPI command, so only changes are sent) */
static void led_onboard(bool on)
{
    static int last = -1;
    if (last == (int)on) return;
    last = on;
    cyw43_arch_gpio_put(CYW43_WL_GPIO_LED_PIN, on);
}

/* The optional LED on GP8: hardware PWM, 0-1000 (perceived brightness; squared for the eye) */
static uint led_slice;
static void led_ext_init(void)
{
    gpio_set_function(PIN_LED, GPIO_FUNC_PWM);
    led_slice = pwm_gpio_to_slice_num(PIN_LED);
    pwm_config c = pwm_get_default_config();             /* wrap 65535: ~2 kHz at 125-150 MHz, no flicker */
    pwm_init(led_slice, &c, true);
    pwm_set_gpio_level(PIN_LED, 0);
}
static void led_ext(uint32_t b)
{
    static uint32_t last = ~0u;
    if (b > 1000) b = 1000;
    if (b == last) return;
    last = b;
    pwm_set_gpio_level(PIN_LED, (uint16_t)((uint64_t)b * b * 65535u / 1000000u));   /* 64-bit: b*b*65535 is past 32 bits */
}
static void led(bool on) { led_onboard(on); led_ext(on ? 1000 : 0); }   /* hard: both LEDs the same */

/* a smooth rise and fall over one period: 0 -> 1000 -> 0 (cosine-like: a table, joined up in straight lines
   between its points, worked out every millisecond so there are no visible steps) */
static uint32_t breath(uint32_t ms, uint32_t period)
{
    static const uint16_t q[17] = { 0, 10, 38, 84, 146, 222, 309, 402, 500, 598, 691, 778, 854, 916, 962, 990, 1000 };
    const uint32_t t = (uint32_t)((uint64_t)(ms % period) * 2048 / period);   /* 0-2047 */
    const uint32_t u = t < 1024 ? t : 2047 - t;        /* 0-1023-0 */
    const uint32_t i = u >> 6, f = u & 63;             /* table point, and how far on to the next (of 64) */
    return q[i] + ((uint32_t)(q[i + 1] - q[i]) * f >> 6);
}
/* soft pulses: n fades of len ms each, then the rest of the period dark */
static uint32_t pulses(uint32_t ms, uint32_t period, uint32_t n, uint32_t len)
{
    const uint32_t t = ms % period;
    return t < n * len ? breath(t % len, len) : 0;
}

static void led_frame(bool wifi)
{
    const uint32_t ms = to_ms_since_boot(get_absolute_time());
    bool on; int soft = -1;                            /* soft >= 0: the external LED fades at this level instead */
    if (!wifi) on = false;
    else if (mq_st != MQ_UP) on = dbg_err ? (((ms % 2000) / 250 < (uint32_t)dbg_err) && (((ms % 2000) % 250) < 120)) : ((ms / 500) & 1);
    else if (ota.state == OTA_RECEIVING) { on = (ms / 100) & 1; soft = (int)breath(ms, 500); }      /* taking a firmware update */
    else if (!room[0]) { on = (ms % 2000) < 80; soft = (int)breath(ms, 4000); }                  /* ready: pair in the page */
    else switch (led_state) {
        case 3:  on = true; soft = 150 + (int)breath(ms, 3000) * 85 / 100; break;                 /* linked: a steady breath */
        case 2:  { const uint32_t t = ms % 1000; on = t < 80 || (t >= 200 && t < 280);            /* both adapters there */
                   soft = (int)pulses(ms, 1600, 2, 400); break; }
        case 4:  { const uint32_t t = ms % 1000; on = t < 80 || (t >= 200 && t < 280) || (t >= 400 && t < 480); break; }   /* both HOST / JOIN: a problem, hard */
        default: on = (ms % 1000) < 80; soft = (int)breath(ms, 2000); break;                     /* waiting for the other adapter */
    }
    led_onboard(on);
    const uint32_t f = flourish_at;
    if (f && ms - f < 900) { led_ext(pulses(ms - f, 900, 3, 300)); return; }   /* "secured": three quick fades */
    if (f) flourish_at = 0;
    led_ext(soft >= 0 ? (uint32_t)soft : on ? 1000 : 0);
}

/* The console side, once a second on the USB serial port when something changed (core 1's state, read as it is:
 * a log, not a decision). Each stage of "both adapters there" -> "linked", and what to check when it stops. */
static const char *role_name(uint8_t r) { return r == BR_ROLE_HOST ? "HOST" : r == BR_ROLE_JOIN ? "JOIN" : "none"; }
static void link_log(void)
{
    static uint32_t lnt_said;
    if (lnt_answers != lnt_said) { lnt_said = lnt_answers; printf("LINE TEST: answered the console %lu times\n", (unsigned long)lnt_said); }
    static const char *const lk[] = { "off", "BEACON", "READY", "QUIET", "RUN" };
    static char last[200];
    static uint32_t last_ms;
    const uint32_t ms = to_ms_since_boot(get_absolute_time());
    if (ms - last_ms < 1000) return;
    last_ms = ms;
    const uint8_t ln = hw_read(0);
    const link_t *L = &br.L;
    char s[200];
    snprintf(s, sizeof s, "CONSOLE lines D0-3 %d%d%d%d TR %d: %s%s | OTHER %s%s%s | adapter %s, link %s, frames ok %lu bad %lu, restarts %lu | packets to %lu from %lu",
             ln & 1, (ln >> 1) & 1, (ln >> 2) & 1, (ln >> 3) & 1, (ln >> 4) & 1,
             role_name(br.role), br.role == BR_ROLE_NONE ? "" : br.present ? " there" : " gone",
             br.peer_here ? "adapter here, console " : "adapter not heard",
             br.peer_here ? role_name(br.peer_role) : "", br.peer_here && br.peer_present ? " there" : "",
             br.armed ? "armed" : "idle", lk[L->state < 5 ? L->state : 0],
             (unsigned long)L->frames_ok, (unsigned long)L->frames_bad, (unsigned long)L->resyncs,
             (unsigned long)br.to_relay, (unsigned long)br.from_relay);
    if (!strcmp(s, last) && (ms / 1000) % 10) return;  /* the same: every 10 s only */
    strcpy(last, s);
    printf("%s\n", s);
    if (!br.relay_up) return;
    if (br.role == BR_ROLE_NONE) printf("  HINT: no console seen: OPTIONS > LINK PLAY (or LINK TEST) on this console? It pulls D0 (HOST) or D1 (JOIN) low.\n");
    else if (br.peer_here && br.peer_role == br.role) printf("  HINT: both consoles are %s: set one to %s (LEFT/RIGHT on the LINK PLAY screen)\n", role_name(br.role), br.role == BR_ROLE_HOST ? "JOIN" : "HOST");
    else if (br.peer_here && br.peer_role == BR_ROLE_NONE) printf("  HINT: the other adapter sees no console yet (its console not on LINK PLAY, or its wiring)\n");
    else if (br.armed && L->frames_bad && !L->frames_ok) printf("  HINT: every frame from the console fails its check: wiring / level shifter (D0-D3, TR, TH)\n");
    else if (br.armed && L->state == LK_READY && L->hold > 120)
        printf("  HINT: we are READY (pulling %s low) but the console never gets ready: it isn't seeing our lines and stays in BEACON. "
               "Its LINK TEST should read LINES %s like ours; if it reads %s, the Pico's lows don't reach console pins %s: "
               "check those wires DB9 -> HV -> LV -> GP%s, and that the shifter's LV pin has 3.3 V\n",
               L->host ? "D0+D2" : "D1+D3", L->host ? "0001" : "0010", L->host ? "1011" : "0111",
               L->host ? "1 and 3" : "2 and 4", L->host ? "2 / GP4" : "3 / GP5");
    else if (br.armed && L->state == LK_BEACON)
        printf("  HINT: armed, pulling %s low, but the console doesn't answer: its LINK TEST should now show LINES %s. If it still shows %s, "
               "the Pico's lows don't reach the console: the shifter's LV pin on 3V3 OUT, GND shared, the D lines' wiring\n",
               L->host ? "D0" : "D1", "0011", br.role == BR_ROLE_HOST ? "0111" : "1011");
}

/* At power-on, before the console lines are used: each line should be held up by the level shifter's 3.3 V side
 * (its 10k pull-ups, powered from the Pico's 3V3 OUT). The Pico's own weak pull-down (~50k) is switched on for a
 * moment: a line with its pull-up still reads 1, a line whose LV side is unpowered or unconnected falls to 0.
 * Unpowered LV (gates of the shifter's MOSFETs at 0 V) is the classic half-working shifter: the console's lows
 * still reach the Pico through the MOSFETs' diodes (so the adapter sees the console's role), but the Pico's lows
 * never reach the console. Nothing is driven: only the weak pull-down, for 200 us per line. */
static void shifter_check(void)
{
    static const char *const nm[6] = { "GP2 (D0, pin 1)", "GP3 (D1, pin 2)", "GP4 (D2, pin 3)", "GP5 (D3, pin 4)", "GP6 (TR, pin 9)", "GP7 (TH, pin 7)" };
    unsigned bad = 0;
    for (int i = 0; i < 6; i++) {
        const uint p = (uint)(PIN_D0 + i);
        const bool idle = gpio_get(p);
        gpio_pull_down(p);
        busy_wait_us(200);
        const bool held = gpio_get(p);
        gpio_disable_pulls(p);
        if (!held) { bad++; printf("SHIFTER CHECK: %s not pulled up (read %d, %d with the Pico's pull-down)%s\n", nm[i], idle, held,
                                   idle ? "" : " - or the console is pulling it low right now"); }
    }
    if (bad) printf("SHIFTER CHECK: %u line(s) without a pull-up: is the shifter's LV pin on the Pico's 3V3 OUT (pin 36), its GND on the Pico's GND?\n", bad);
    else printf("SHIFTER CHECK: all 6 lines pulled up on the 3.3 V side (this can't test the wires to the console: LINK TEST's LINES does)\n");
}

/* Wi-Fi security (the page's More settings). Automatic asks for WPA2 or WPA3, whichever the router offers; if
 * that join fails it tries WPA2 only next time (some routers are fussy about the mixed request), and so on. */
#ifndef CYW43_AUTH_WPA3_WPA2_AES_PSK
#warning "this Pico SDK's Wi-Fi driver has no WPA3: the adapter will use WPA2 only"
#define CYW43_AUTH_WPA3_WPA2_AES_PSK CYW43_AUTH_WPA2_MIXED_PSK   /* an SDK without WPA3: WPA2 */
#endif
#ifndef CYW43_AUTH_WPA3_SAE_AES_PSK
#define CYW43_AUTH_WPA3_SAE_AES_PSK CYW43_AUTH_WPA3_WPA2_AES_PSK
#endif
static uint32_t wifi_auth(uint8_t wsec, uint32_t tries)
{
    if (wsec == WSEC_WPA2) return CYW43_AUTH_WPA2_MIXED_PSK;
    if (wsec == WSEC_WPA3) return CYW43_AUTH_WPA3_SAE_AES_PSK;
    return (tries & 1) ? CYW43_AUTH_WPA2_MIXED_PSK : CYW43_AUTH_WPA3_WPA2_AES_PSK;
}
static const char *auth_name(uint32_t a)
{
    return a == CYW43_AUTH_WPA2_MIXED_PSK ? "WPA2" : a == CYW43_AUTH_WPA3_SAE_AES_PSK ? "WPA3" : "WPA2 or WPA3";
}

/* Typed on the USB serial port: "BOOTSEL" + Enter restarts the Pico as its USB drive, to put a new file on it
   without holding the button (as do opening the port at 1200 baud, and picotool reboot -u). Anything else
   typed is ignored. Checked between everything else, so it works in every stage. */
static void usb_command(void)
{
    static char line[16]; static uint8_t n;
    for (int k = 0; k < 16; k++) {
        const int c = getchar_timeout_us(0);
        if (c == PICO_ERROR_TIMEOUT) return;
        if (c == '\r' || c == '\n') {
            line[n] = 0; n = 0;
            if (!strcmp(line, "BOOTSEL") || !strcmp(line, "bootsel")) {
                printf("USB: restarting as the USB drive for an update (BOOTSEL)...\n");
                sleep_ms(100);                         /* let that line reach the PC */
                reset_usb_boot(0, 0);
            }
        } else if (n < sizeof line - 1) line[n++] = (char)c;
        else n = 0;                                    /* too long: not a command */
    }
}

/* Joins the Wi-Fi like cyw43_arch_wifi_connect_timeout_ms(), but keeps the rest going while it waits (a copy on
   trial must keep feeding the watchdog through a 20-second join; typed BOOTSEL still works). */
static int wifi_join(const char *ssid, const char *pass, uint32_t auth, uint32_t ms)
{
    int err = cyw43_arch_wifi_connect_async(ssid, pass, auth);
    const uint32_t t0 = to_ms_since_boot(get_absolute_time());
    while (!err) {
        const int st = cyw43_tcpip_link_status(&cyw43_state, CYW43_ITF_STA);
        if (st == CYW43_LINK_UP) return 0;
        if (st == CYW43_LINK_BADAUTH) return PICO_ERROR_BADAUTH;
        if (st == CYW43_LINK_FAIL) return PICO_ERROR_CONNECT_FAILED;
        if (st == CYW43_LINK_NONET) err = cyw43_arch_wifi_connect_async(ssid, pass, auth);   /* no network yet: again */
        if (to_ms_since_boot(get_absolute_time()) - t0 > ms) return PICO_ERROR_TIMEOUT;
        cyw43_arch_poll();
        trial_feed();
        usb_command();
        sleep_ms(1);
    }
    return err;
}

int main(void)
{
    force_keep_build_tag();   /* ensure NPL-BUILD: stays in the image */

    stdio_init_all();
    sleep_ms(1500);   /* gives Windows 1.5s to enumerate USB Serial (COMx) before Wi-Fi starts */
#if PICO_RP2350
    printf("FIRMWARE: Neo-Pool link adapter, build %s (Pico 2 W). To update: the page's \"Update over Wi-Fi\", or type BOOTSEL and Enter here.\n", FW_BUILD);
#else
    printf("FIRMWARE: Neo-Pool link adapter, build %s (Pico W). To update: type BOOTSEL and Enter here.\n", FW_BUILD);
#endif
    /* the console lines first: inputs, output value 0, no pulls (the level shifter pulls them up) */
    const uint32_t all = (0x0Fu << PIN_D0) | (1u << PIN_PEER) | (1u << PIN_OURS);
    gpio_init_mask(all);
    gpio_set_dir_in_masked(all);
    gpio_put_masked(all, 0);
    for (int p = PIN_D0; p <= PIN_OURS; p++) gpio_disable_pulls(p);
    shifter_check();
    led_ext_init();                                    /* the external LED: PWM, off (fine with nothing fitted) */
    static uint32_t core1_stack[8192];                 /* 32 KB: the radio's MP3 decoder runs on core 1 */
    multicore_launch_core1_with_stack(core1_main, core1_stack, sizeof core1_stack);   /* the console is looked after from now on */
    sleep_ms(20);
    printf("NEO-POOL ADAPTER: core 1 reads the console's lines %lu times/ms; settle %u reads, strobe %u reads\n",
           (unsigned long)reads_per_ms, (unsigned)br.L.settle_reads, (unsigned)br.L.edge_reads);

    /* the Wi-Fi country comes from the settings ("" / unknown: worldwide); read it before init, which needs it */
    memcpy(&cfg_ram, (const void *)(FLASH_PHYS + CONFIG_OFFSET), sizeof cfg_ram);
    const bool have_cfg = config_ok();
    const uint32_t country = npl_country_value(have_cfg ? cfg->country : "");
    printf("Wi-Fi country %c%c\n", (char)(country & 0xFF), (char)(country >> 8));
    if (cyw43_arch_init_with_country(country)) { printf("CYW43 INIT FAILED\n"); for (;;) tight_loop_contents(); }
    if (!have_cfg) {                                /* no settings: fast flicker, the console side still idles */
        printf("NO SETTINGS at flash+0x%x (magic %08lx): make the .uf2 with the browser page\n", CONFIG_OFFSET, (unsigned long)cfg->magic);
        radio_net_wifi(RNET_NOCFG, "", "", FW_BUILD);  /* MDMC shows "no Wi-Fi settings" */
        for (;;) { led((to_ms_since_boot(get_absolute_time()) / 60) & 1); usb_command(); radio_net_poll(to_ms_since_boot(get_absolute_time())); sleep_ms(10); }
    }
    snprintf(client_id, sizeof client_id, "npl-%s-%04x", cfg->id, (unsigned)(time_us_32() & 0xFFFF));
    snprintf(t_status, sizeof t_status, PREFIX "adapter/%s/status", cfg->id);
    snprintf(t_ctl, sizeof t_ctl, PREFIX "adapter/%s/room", cfg->id);
    snprintf(t_ack, sizeof t_ack, PREFIX "adapter/%s/ack", cfg->id);
    snprintf(t_fw, sizeof t_fw, PREFIX "adapter/%s/fw", cfg->id);
    snprintf(t_fwst, sizeof t_fwst, PREFIX "adapter/%s/fwst", cfg->id);
    snprintf(t_net, sizeof t_net, PREFIX "adapter/%s/net", cfg->id);
    ota_setup();
    cyw43_arch_enable_sta_mode();
    bool wifi = false;
    uint32_t tries = 0;                                /* failed joins in a row (Automatic security alternates) */
    uint8_t f[FMAX];
    static uint8_t pend[FMAX + SEC_TAG]; static int pend_n = -1;
    for (;;) {
        if (!wifi) {
            radio_net_wifi(RNET_WIFI_DOWN, cfg->ssid, "", FW_BUILD);
            led(false);
            cyw43_wifi_leave(&cyw43_state, CYW43_ITF_STA);     /* start clean after a drop */
            printf("WIFI: joining \"%s\"...\n", cfg->ssid);
            const bool open = cfg->pass[0] == 0;           /* pass is an array: test its first char, not the pointer */
            const uint32_t auth = open ? CYW43_AUTH_OPEN : wifi_auth(cfg->wsec, tries);
            printf("WIFI: security %s\n", open ? "none (open network)" : auth_name(auth));
            const int rc = wifi_join(cfg->ssid, open ? NULL : cfg->pass, auth, 20000);
            wifi = rc == 0;
            if (trial) trial_mark(wifi ? TS_WIFI : TS_STARTED, wifi ? 0 : (uint32_t)rc);
            if (!wifi) {
                printf("WIFI FAIL: rc=%d link=%d\n", rc, cyw43_wifi_link_status(&cyw43_state, CYW43_ITF_STA));
                tries++;
                sleep_ms(2000); continue;
            }
            /* Wi-Fi power saving off (set after every join): steadier ping, less jitter between the consoles.
               The same setting as MicroPython's wlan.config(pm=0xa11140). */
            cyw43_wifi_pm(&cyw43_state, cyw43_pm_value(CYW43_NO_POWERSAVE_MODE, 200, 1, 1, 10));
            printf("WIFI UP! IP: %s\n", ip4addr_ntoa(netif_ip4_addr(netif_default)));
            radio_net_wifi(RNET_WIFI_UP, cfg->ssid, ip4addr_ntoa(netif_ip4_addr(netif_default)), FW_BUILD);
            if (!open && cfg->wsec == WSEC_AUTO) tries &= 1;   /* keep using what worked */
            retry_at_us = 0;
        }
        cyw43_arch_poll();
        const uint64_t now = time_us_64();
        if (cyw43_tcpip_link_status(&cyw43_state, CYW43_ITF_STA) != CYW43_LINK_UP) {   /* Wi-Fi lost */
            mq_drop(); wifi = false; continue;
        }
        if (mq_st == MQ_UP && mq && !mqtt_client_is_connected(mq)) mq_drop();   /* the server went away */
        if ((mq_st == MQ_RESOLVING || mq_st == MQ_CONNECTING) && now - mq_started_us > 10000000) mq_drop();
        if (mq_st == MQ_IDLE && now >= retry_at_us && netif_default && !ip4_addr_isany_val(*netif_ip4_addr(netif_default))) mq_start();
        if (mq_st == MQ_UP && room_live) {
            /* core 1's messages to the room, while the client has room for them */
            for (int k = 0; k < 8; k++) {
                if (pend_n < 0) {
                    pend_n = ring_get(&to_net, pend);
                    if (pend_n >= 0) { sec_room_tag(room_key, cfg->id, pend, (size_t)pend_n, &pend[pend_n]); pend_n += SEC_TAG; }   /* signed */
                }
                if (pend_n < 0 || mqtt_publish(mq, t_pub, pend, (u16_t)pend_n, 0, 0, NULL, NULL) != ERR_OK) break;
                pend_n = -1;
            }
        } else {
            pend_n = -1;
            while (ring_get(&to_net, f) >= 0) {}       /* nowhere to send them */
        }
        lock_net(wifi);
        net_report(now_ms());
        led_frame(wifi);
        radio_net_poll(to_ms_since_boot(get_absolute_time()));
        usb_command();
        if (mq_st == MQ_UP && room_live) link_log();
        const uint32_t ms = to_ms_since_boot(get_absolute_time());
        ota_tick(&ota, ms);
        if (ota_restart_due(&ota)) ota_restart();
        trial_feed();
#if PICO_RP2350
        if (trial && ms >= TRIAL_MS) {                 /* never reached the message server: the old copy comes back */
            printf("TRIAL: not on the message server after %d s: going back to the old copy\n", TRIAL_MS / 1000);
            sleep_ms(50);
            rom_reboot(REBOOT2_FLAG_REBOOT_TYPE_NORMAL, 100, 0, 0);
            for (;;) tight_loop_contents();
        }
#endif
        if (!lock_mode) sleep_ms(1);                   /* lockstep: straight round again, every fraction of a ms counts */
    }
}
