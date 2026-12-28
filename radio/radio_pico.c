/* radio_pico.c - the Mega Drive Media Centre's radio on the Neo-Pool-MD adapter: the console side (core 1).
 * TSS Studios.
 *
 *  radio_sniff()  called by core 1's Neo-Pool loop while the bridge isn't linked: recognises the start of
 *                 MDMC's HELLO ("MDMC", 8 nibbles) by hand on the GPIO pins, or MSMC's (a Master System: "MSMC",
 *                 32 bits on TH; at the first strobe nobody drives D0-D3, so they read 0xF).
 *                 MSMC gets msmc_link.pio instead of mdmc_link.pio, and we never drive TH for it.
 *  radio_core1()  then runs the radio until the console has been quiet for MDMC_IDLE_MS: the PIO program
 *                 (mdmc_link.pio) and a DMA channel talk to the console, an interrupt on this core builds each
 *                 answer (radio_link.c), and in between this core decodes the MP3 (radio_dsp.c; Pico 2 W only).
 * Core 0 does the network side (radio_net.c) while radio_mode is set. */
#include <string.h>
#include "pico/stdlib.h"
#include "hardware/pio.h"
#include "hardware/dma.h"
#include "hardware/irq.h"
#include "hardware/gpio.h"
#include "hardware/sync.h"
#include "radio_pico.h"
#include "radio_link.h"
#include "../npsm.h"
#include "../lsn.h"
extern void (*bridge_tap_in)(const uint8_t *f, uint16_t n);   /* bridge.c (its header clashes with our link_start) */
extern void (*bridge_tap_up)(bool up);
#if MDMC_HAS_RADIO
#include "radio_dsp.h"
#endif
#include "mdmc_link.pio.h"
#include "msmc_link.pio.h"
#include "mdls_link.pio.h"

volatile bool radio_mode;
static bool sms;                       /* this session is a Master System's (MSMC) */
volatile bool radio_sniff_lock;        /* ...or a lockstep game (MDLS, ../lsn.h) */
volatile bool radio_sniff_game;        /* the last sniff found Neo-Pool SMS (NPSM), not MSMC */
static uint16_t (*handler)(const uint8_t cmd[8], uint8_t *out, uint32_t now_ms);   /* rlk_command or npsm_command */
volatile uint32_t radio_sessions, radio_link_resets;

static PIO lpio;
static uint lsm, loff;
static int ldma = -1;
static uint32_t words[(RLK_OUT_MAX + 3) / 4 + 1];
static uint8_t outb[RLK_OUT_MAX + 4];
static uint8_t swapnib[256];
static volatile uint32_t last_activity_us;
static uint32_t last_dma_count;

/* ---------------- spotting MDMC while the Neo-Pool link is idle ---------------- */
static inline bool tr_high(void) { return gpio_get(RADIO_PIN_TR); }
static inline uint8_t bus(void) { return (uint8_t)((gpio_get_all() >> RADIO_PIN_D0) & 0x0F); }
static inline void th_low(bool low) { gpio_set_dir(RADIO_PIN_TH, low); }   /* output value is always 0 */

static bool wait_tr(bool high, uint32_t us)
{
    const uint32_t t0 = time_us_32();
    while (tr_high() != high) if (time_us_32() - t0 > us) return false;
    return true;
}

static inline bool th_high(void) { return gpio_get(RADIO_PIN_TH); }

bool radio_sniff(void)
{
    static const uint8_t want[8] = { 0x4, 0xD, 0x4, 0x4, 0x4, 0xD, 0x4, 0x3 };   /* "MDMC", high nibble first */
    static const uint8_t lock[8] = { 0x4, 0xD, 0x4, 0x4, 0x4, 0xC, 0x5, 0x3 };   /* "MDLS" */
    bool ls = false;
    if (tr_high()) return false;
    radio_sniff_lock = false;
    busy_wait_us(2);                                   /* a real strobe stays low */
    if (tr_high()) goto fail;
    busy_wait_us(1);
    if (bus() == 0x0F) {
        /* a Master System: D0-D3 float high; its HELLO's bits come on TH (set before each strobe) */
        uint32_t got = th_high() ? 1u : 0u;
        if (!wait_tr(true, 5000)) goto fail;
        for (int i = 1; i < 32; i++) {
            if (!wait_tr(false, 5000)) goto fail;
            busy_wait_us(2);
            if (tr_high()) goto fail;
            got = (got << 1) | (th_high() ? 1u : 0u);
            if (!wait_tr(true, 5000)) goto fail;
        }
        if (got != 0x4D534D43u && got != 0x4E50534Du) goto fail;   /* "MSMC", or "NPSM": Neo-Pool SMS's game link */
        radio_sniff_game = got == 0x4E50534Du;
        sms = true;
        return true;                                   /* the console will give up on this HELLO and send another */
    }
    for (int i = 0; i < 8; i++) {
        if (i) {
            if (!wait_tr(false, 5000)) goto fail;
            busy_wait_us(2);
            if (tr_high()) goto fail;
            busy_wait_us(1);
        }
        if (i == 5 && bus() == lock[5]) ls = true;
        if (bus() != (ls ? lock : want)[i]) goto fail;
        th_low(true);
        if (!wait_tr(true, 5000)) goto fail;
        th_low(false);
    }
    sms = false; radio_sniff_game = false; radio_sniff_lock = ls;
    return true;
fail:
    th_low(false);
    wait_tr(true, 20000);
    return false;
}

/* ---------------- the link (PIO + DMA + an interrupt on this core) ---------------- */
static void __not_in_flash_func(link_irq)(void)
{
    pio_interrupt_clear(lpio, lsm);
    if (pio_sm_get_rx_fifo_level(lpio, lsm) < 2) { pio_sm_clear_fifos(lpio, lsm); return; }
    const uint32_t w0 = pio_sm_get(lpio, lsm), w1 = pio_sm_get(lpio, lsm);
    const uint8_t cmd[8] = { (uint8_t)(w0 >> 24), (uint8_t)(w0 >> 16), (uint8_t)(w0 >> 8), (uint8_t)w0,
                             (uint8_t)(w1 >> 24), (uint8_t)(w1 >> 16), (uint8_t)(w1 >> 8), (uint8_t)w1 };
    const uint16_t n = handler(cmd, outb, to_ms_since_boot(get_absolute_time()));
    const uint16_t nw = (uint16_t)(n / 4);
    for (uint16_t i = 0; i < nw; i++) {
        const uint8_t *b = &outb[i * 4];
        words[i] = (uint32_t)swapnib[b[0]] | ((uint32_t)swapnib[b[1]] << 8) | ((uint32_t)swapnib[b[2]] << 16) | ((uint32_t)swapnib[b[3]] << 24);
    }
    pio_sm_put(lpio, lsm, (uint32_t)(nw - 1));
    dma_channel_set_read_addr((uint)ldma, words, false);
    dma_channel_set_trans_count((uint)ldma, nw, true);
    last_activity_us = time_us_32();
}

static void sm_restart(void)
{
    pio_sm_set_enabled(lpio, lsm, false);
    pio_sm_clear_fifos(lpio, lsm);
    pio_sm_restart(lpio, lsm);
    if (sms) pio_sm_set_pindirs_with_mask(lpio, lsm, 0, 0xFu << RADIO_PIN_D0);          /* TH stays the console's */
    else {
        pio_sm_set_pins_with_mask(lpio, lsm, 1u << RADIO_PIN_TH, 1u << RADIO_PIN_TH);
        pio_sm_set_pindirs_with_mask(lpio, lsm, 1u << RADIO_PIN_TH, (1u << RADIO_PIN_TH) | (0xFu << RADIO_PIN_D0));
    }
    pio_sm_exec(lpio, lsm, pio_encode_jmp(loff));
    pio_interrupt_clear(lpio, lsm);
    pio_sm_set_enabled(lpio, lsm, true);
}

static bool lock;                                      /* a lockstep game: mdls_link, with its longer noise guard */
static const pio_program_t *link_prog(void) { return sms ? &msmc_link_program : lock ? &mdls_link_program : &mdmc_link_program; }

static bool link_start(void)
{
    for (int i = 0; i < 256; i++) swapnib[i] = (uint8_t)((i >> 4) | ((i & 15) << 4));
    if (!pio_claim_free_sm_and_add_program_for_gpio_range(link_prog(), &lpio, &lsm, &loff, RADIO_PIN_D0, 6, true))
        return false;
    for (int i = 0; i < 4; i++) { gpio_set_pulls(RADIO_PIN_D0 + i, false, false); pio_gpio_init(lpio, RADIO_PIN_D0 + i); }
    gpio_set_dir(RADIO_PIN_TR, GPIO_IN);
    pio_sm_config c;
    if (sms) {                                         /* TH: a plain input, the console drives it */
        gpio_init(RADIO_PIN_TH); gpio_set_dir(RADIO_PIN_TH, GPIO_IN); gpio_disable_pulls(RADIO_PIN_TH);
        c = msmc_link_config(loff, RADIO_PIN_D0, RADIO_PIN_TH);
    } else {
        pio_gpio_init(lpio, RADIO_PIN_TH);
        c = lock ? mdls_link_config(loff, RADIO_PIN_D0, RADIO_PIN_TR, RADIO_PIN_TH) : mdmc_link_config(loff, RADIO_PIN_D0, RADIO_PIN_TH);
    }
    pio_sm_init(lpio, lsm, loff, &c);
    ldma = dma_claim_unused_channel(true);
    dma_channel_config dc = dma_channel_get_default_config((uint)ldma);
    channel_config_set_transfer_data_size(&dc, DMA_SIZE_32);
    channel_config_set_read_increment(&dc, true);
    channel_config_set_write_increment(&dc, false);
    channel_config_set_dreq(&dc, pio_get_dreq(lpio, lsm, true));
    dma_channel_configure((uint)ldma, &dc, &lpio->txf[lsm], NULL, 0, false);
    const uint irq = pio_get_irq_num(lpio, 0);
    pio_set_irqn_source_enabled(lpio, 0, (enum pio_interrupt_source)(pis_interrupt0 + lsm), true);
    irq_set_exclusive_handler(irq, link_irq);
    irq_set_priority(irq, PICO_HIGHEST_IRQ_PRIORITY);
    irq_set_enabled(irq, true);
    last_activity_us = time_us_32();
    sm_restart();
    return true;
}

static void link_stop(void)
{
    const uint irq = pio_get_irq_num(lpio, 0);
    irq_set_enabled(irq, false);
    pio_set_irqn_source_enabled(lpio, 0, (enum pio_interrupt_source)(pis_interrupt0 + lsm), false);
    irq_remove_handler(irq, link_irq);
    dma_channel_abort((uint)ldma);
    dma_channel_unclaim((uint)ldma);
    pio_sm_set_enabled(lpio, lsm, false);
    pio_remove_program_and_unclaim_sm(link_prog(), lpio, lsm, loff);
    /* the pins back to plain inputs, output value 0 (the Neo-Pool link drives a line low by making it an output) */
    for (uint p = RADIO_PIN_D0; p <= RADIO_PIN_TH; p++) {
        gpio_init(p);
        gpio_set_dir(p, GPIO_IN);
        gpio_put(p, 0);
        gpio_disable_pulls(p);
    }
}

/* Keeping in step with the console. The console sends a command every frame and holds TR high between them; after
 * any error it holds TR high for 2 frames (33-40 ms) before trying again. So TR high for 20 ms means the console is waiting for
 * us to be at the start of a command: restart the state machine then (once per quiet spell). That also mends the
 * state machine counting nibbles out of step with the console (if it started part-way through a command, as it
 * can when radio mode begins in the middle of the console's HELLO). And if a transaction stalls part-way for 150 ms
 * (the console reset or was switched off), restart it too. */
static uint32_t tr_low_us;
static bool resynced;
static void link_watch(void)
{
    const uint32_t now = time_us_32();
    if (!gpio_get(RADIO_PIN_TR)) { tr_low_us = now; resynced = false; }
    else if (!resynced && now - tr_low_us > 20000) {
        const uint32_t save = save_and_disable_interrupts();
        dma_channel_abort((uint)ldma);
        sm_restart();
        restore_interrupts(save);
        resynced = true;
        last_activity_us = now;
        radio_link_resets++;
        return;
    }
    const uint32_t count = dma_channel_hw_addr((uint)ldma)->transfer_count;
    if (count != last_dma_count) { last_dma_count = count; last_activity_us = now; }
    /* waiting for a command's first strobe (mdmc_link: idle .. cmd_nibble's wait, msmc_link: idle .. cmd_bit's) */
    const bool at_idle = pio_sm_get_pc(lpio, lsm) <= loff + (sms ? 5 : 4) && pio_sm_get_rx_fifo_level(lpio, lsm) == 0;
    if (at_idle) { last_activity_us = now; return; }    /* waiting for a command: nothing is stuck */
    if (now - last_activity_us > 150000) {
        const uint32_t save = save_and_disable_interrupts();
        dma_channel_abort((uint)ldma);
        sm_restart();
        restore_interrupts(save);
        last_activity_us = now;
        radio_link_resets++;
    }
}

void radio_core1(void (*idle)(void))
{
    handler = rlk_command;
    rlk_init();
    rlk.sms = sms ? 1 : 0;                             /* (the HELLO says so too) */
    radio_state_from_core0();                          /* what core 0 knows: settings, Wi-Fi */
    /* the console is part-way through its HELLO, waiting for an answer that won't come: let it give up and go
       quiet (TR high for 20 ms) before the state machine starts, so it starts at the start of a command */
    for (uint32_t t0 = time_us_32(), hi = time_us_32(); time_us_32() - t0 < 1000000;) {
        if (!gpio_get(RADIO_PIN_TR)) hi = time_us_32();
        else if (time_us_32() - hi > 20000) break;
    }
    if (!link_start()) return;
    tr_low_us = time_us_32(); resynced = false;
    radio_sessions++;
    radio_mode = true;
    const uint32_t t0 = to_ms_since_boot(get_absolute_time());
    rlk.last_ms = t0;
#if MDMC_HAS_RADIO
    dsp_init();
#endif
    for (;;) {
#if MDMC_HAS_RADIO
        dsp_poll(rlk.pal != 0);
#endif
        link_watch();
        if (idle) idle();
        const uint32_t last = rlk.last_ms;             /* (read before the clock: the interrupt may move it on) */
        const uint32_t now = to_ms_since_boot(get_absolute_time());
        if (now - last > MDMC_IDLE_MS) break;          /* the console has gone back to something else */
        tight_loop_contents();
    }
    radio_mode = false;
    link_stop();
}

/* ---------------------------------------------------------------- Neo-Pool SMS's game link (npsm.c) */
static void tap_in(const uint8_t *f, uint16_t n) { npsm_relay_in(f, n); }
static void tap_up(bool up) { npsm_relay_up(up); }

void npsm_core1(void (*idle)(void), bool (*relay_send)(void *, const uint8_t *, uint16_t), bool relay_up, volatile uint8_t *led)
{
    handler = npsm_command;
    npsm_init(relay_send, 0);
    npsm_relay_up(relay_up);
    npsm.wifi = relay_up || radio_wifi_up();
    bridge_tap_in = tap_in; bridge_tap_up = tap_up;
    for (uint32_t t0 = time_us_32(), hi = time_us_32(); time_us_32() - t0 < 1000000;) {   /* as radio_core1 */
        if (!gpio_get(RADIO_PIN_TR)) hi = time_us_32();
        else if (time_us_32() - hi > 20000) break;
    }
    if (!link_start()) { bridge_tap_in = 0; bridge_tap_up = 0; return; }
    tr_low_us = time_us_32(); resynced = false;
    radio_sessions++;
    npsm.last_ms = to_ms_since_boot(get_absolute_time());
    uint64_t next = time_us_64();
    for (;;) {
        link_watch();
        if (idle) idle();
        npsm_service();
        if (time_us_64() >= next) {
            next += 16667;
            /* the Wi-Fi as core 0 has it, not only "in a room": the game says "Wi-Fi OK: pair on the page" before pairing */
            npsm.wifi = npsm.relay_up || radio_wifi_up();
            npsm_frame(to_ms_since_boot(get_absolute_time()));
            if (led) *led = npsm_status();
        }
        const uint32_t last = npsm.last_ms;
        if (to_ms_since_boot(get_absolute_time()) - last > NPSM_IDLE_MS) break;   /* the console has gone */
        tight_loop_contents();
    }
    bridge_tap_in = 0; bridge_tap_up = 0;
    link_stop();
}

/* ---------------------------------------------------------------- lockstep games (../lsn.c) */
static uint16_t __not_in_flash_func(lock_command)(const uint8_t cmd[8], uint8_t *out, uint32_t now_ms)
{
    (void)now_ms;
    return lsn_command(cmd, out, time_us_32());
}

/* Back in step fast: the console never holds TR high for more than ~100 us inside an exchange, and leaves 10
 * lines (~640 us) or more between exchanges, so TR high for 300 us means the next edge starts a command. Restarting the
 * state machine in every such gap means a miscounted exchange can't spoil the next one. */
#define LOCK_GAP_US 300
static void __not_in_flash_func(lock_watch)(void)
{
    if (!gpio_get(RADIO_PIN_TR)) { tr_low_us = time_us_32(); resynced = false; return; }
    if (resynced || time_us_32() - tr_low_us < LOCK_GAP_US) return;
    const uint32_t save = save_and_disable_interrupts();
    if (gpio_get(RADIO_PIN_TR)) {
        if (dma_channel_hw_addr((uint)ldma)->transfer_count || pio_sm_get_pc(lpio, lsm) > loff + 3) lsn.resyncs++;
        dma_channel_abort((uint)ldma);
        sm_restart();
        resynced = true;
    }
    restore_interrupts(save);
}

void lsn_core1(void (*idle)(void), uint32_t id, bool (*send)(const uint8_t *, uint16_t, bool), int (*recv)(uint8_t *), volatile uint8_t *led)
{
    handler = lock_command;
    lsn_init(id, send);
    lsn.wifi = radio_wifi_up();
    for (uint32_t t0 = time_us_32(), hi = time_us_32(); time_us_32() - t0 < 1000000;) {   /* as radio_core1 */
        if (!gpio_get(RADIO_PIN_TR)) hi = time_us_32();
        else if (time_us_32() - hi > 20000) break;
    }
    lock = true;
    if (!link_start()) { lock = false; return; }
    tr_low_us = time_us_32(); resynced = false;
    lsn.last_cmd_us = time_us_32();
    for (;;) {
        uint8_t d[LSN_DGRAM];
        lock_watch();
        if (idle) idle();
        for (int n; (n = recv(d)) >= 0;) {
            const uint32_t save = save_and_disable_interrupts();   /* the link interrupt uses the same state */
            lsn_in(d, (uint16_t)n, time_us_32());
            restore_interrupts(save);
        }
        lock_watch();
        const uint32_t save = save_and_disable_interrupts();
        lsn.wifi = radio_wifi_up();
        lsn_tick(time_us_32());
        const uint32_t quiet = time_us_32() - lsn.last_cmd_us;
        restore_interrupts(save);
        if (led) *led = !lsn.peer ? 1 : lsn.pctrl_has ? 3 : 2;
        if (quiet > LSN_IDLE_MS * 1000u) break;
        tight_loop_contents();
    }
    link_stop();
    lock = false;
}
