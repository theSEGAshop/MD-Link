/* ota_check.c - the adapter's side of firmware updates over Wi-Fi (adapter/npl_ota.c) on a pretend flash slot.
 *   ota_check selftest                      every case: in order, out of order, tampering, replays, refusals...
 *   ota_check serve <key> <id> <type> <build> [-|busy|nolayout|picow] [last result code]
 *       an adapter for tests/web_ota_test.mjs: lines on stdin, answers on stdout, each ending "ok":
 *         in <hex>      a message on adapter/<id>/fw    -> "out <retain 0/1> <hex>" for each status it publishes
 *         tick <ms>     the clock
 *         flash <size>  -> "flash <sha256 of the slot's first size bytes, trial mark cleared> <trial mark 0/1>"
 *   cc -O2 -Wall -I../adapter -o ota_check ota_check.c ../adapter/npl_ota.c ../adapter/npl_sec.c */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "npl_ota.h"

static uint8_t *slot;                    /* the target slot */
static uint32_t slot_size = OTA_SLOT_SIZE;
static int erases, programs, flash_fail_at = -1, busy;
static uint8_t outs[64][OTA_STATUS_MAX + 16]; static size_t outn[64]; static int outr[64], nout;
static unsigned seed = 1;

static bool p_erase(void *c, uint32_t off)
{
    (void)c;
    if (off & 4095 || off >= slot_size) return false;
    erases++;
    memset(slot + off, 0xFF, 4096);
    return true;
}
static bool p_program(void *c, uint32_t off, const uint8_t *p, uint32_t n)
{
    (void)c;
    if (off & 255 || n & 255 || off + n > slot_size) return false;
    if (flash_fail_at >= 0 && programs == flash_fail_at) { programs++; return false; }
    programs++;
    for (uint32_t i = 0; i < n; i++) {
        if (slot[off + i] != 0xFF) return false;             /* programming flash that wasn't erased */
        slot[off + i] = p[i];
    }
    return true;
}
static void p_publish(void *c, const uint8_t *m, size_t n, bool retain)
{
    (void)c;
    if (nout < 64) { memcpy(outs[nout], m, n); outn[nout] = n; outr[nout] = retain; nout++; }
}
static void p_random(void *c, uint8_t *out, size_t n) { (void)c; for (size_t i = 0; i < n; i++) out[i] = (uint8_t)((seed = seed * 1103515245u + 12345u) >> 16); }
static bool p_busy(void *c) { (void)c; return busy; }
static const ota_port_t port = { 0, p_erase, p_program, p_publish, p_random, p_busy };

static size_t unhex(const char *s, uint8_t *out, size_t max)
{
    size_t n = 0;
    for (; s[0] && s[1] && n < max; s += 2) { unsigned v; if (sscanf(s, "%2x", &v) != 1) break; out[n++] = (uint8_t)v; }
    return n;
}
static void hex(const uint8_t *p, size_t n) { for (size_t i = 0; i < n; i++) printf("%02x", p[i]); }

static int fails;
static void check(int ok, const char *what) { if (!ok) { fails++; printf("FAIL: %s\n", what); } }

/* the last status: its fields */
typedef struct { uint8_t nonce[8], state, code, flags; uint32_t next, size; char build[32]; int retain; bool ok; } st_t;
static const uint8_t KEY[16] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16 };
static const char *ID = "abcd1234";
static st_t last(void)
{
    st_t s; memset(&s, 0, sizeof s);
    if (!nout) return s;
    const uint8_t *m = outs[nout - 1]; size_t n = outn[nout - 1];
    s.ok = ota_status_open(KEY, ID, m, n);
    memcpy(s.nonce, &m[2], 8); s.state = m[10]; s.code = m[11]; s.flags = m[12];
    s.next = (uint32_t)m[13] << 24 | (uint32_t)m[14] << 16 | (uint32_t)m[15] << 8 | m[16];
    s.size = (uint32_t)m[17] << 24 | (uint32_t)m[18] << 16 | (uint32_t)m[19] << 8 | m[20];
    memcpy(s.build, &m[22], m[21]); s.build[m[21]] = 0; s.retain = outr[nout - 1];
    return s;
}

#define TYPE 0x1021                        /* an image type for the tests */
static uint8_t img[60000];
static void make_image(size_t n, bool marked)
{
    for (size_t i = 0; i < n; i++) img[i] = (uint8_t)(i * 31 + (i >> 8));
    if (marked) { const uint8_t mk[8] = { 0xd3, 0xde, 0xff, 0xff, 0x42, 0x01, TYPE & 255, TYPE >> 8 }; memcpy(&img[0x110], mk, 8); }
}
static void sha(const uint8_t *p, size_t n, uint8_t out[32]) { sha256_t s; sha256_init(&s); sha256_update(&s, p, n); sha256_final(&s, out); }

static ota_t O;
static uint8_t msg[OTA_MSG_MAX + 64];
static void send(size_t n, uint32_t now) { ota_in(&O, msg, n, now); }
static void hello(void) { msg[0] = 'H'; msg[1] = 1; send(2, 0); }
static void start(uint8_t flags, uint32_t size) { nout = 0; ota_init(&O, &port, KEY, ID, "old1234", flags, size, TYPE, 0); }
static bool send_all(size_t n, const uint8_t *nonce, uint32_t now)   /* every piece in order: true if each was taken */
{
    for (uint32_t off = 0; off < n; off += OTA_CHUNK) {
        const size_t k = n - off < OTA_CHUNK ? n - off : OTA_CHUNK;
        send(ota_seal_chunk(KEY, ID, nonce, off, &img[off], k, msg), now);
        st_t s = last();
        if (s.next != off + k && s.state == OTA_RECEIVING) return false;
    }
    return true;
}

static int selftest(void)
{
    slot = malloc(slot_size); memset(slot, 0xA5, slot_size);
    const uint8_t FL = OTA_F_LAYOUT | OTA_F_PICO2W;
    uint8_t want[32], got[32], wrongkey[16];
    memcpy(wrongkey, KEY, 16); wrongkey[0] ^= 1;

    /* hello: a signed status with the build, retained */
    start(FL, slot_size); hello();
    st_t s = last();
    check(nout == 1 && s.ok && s.state == OTA_READY && !strcmp(s.build, "old1234") && s.flags == FL && s.retain, "hello: a signed, retained status");
    uint8_t n1[8]; memcpy(n1, s.nonce, 8);
    { uint8_t t[OTA_STATUS_MAX + 16]; memcpy(t, outs[0], outn[0]); t[10] ^= 1; check(!ota_status_open(KEY, ID, t, outn[0]), "a changed status fails its tag");
      check(!ota_status_open(KEY, "abcd1235", outs[0], outn[0]), "another adapter's status fails"); }

    /* a whole update, in order */
    const size_t N = 50000; make_image(N, true); sha(img, N, want);
    send(ota_seal_begin(wrongkey, ID, n1, N, want, "new5678", msg), 0);
    s = last(); check(s.state == OTA_REFUSED && s.code == OTA_BAD_TAG, "a begin with another key: refused (bad tag)");
    uint8_t stale[8] = { 0 };
    send(ota_seal_begin(KEY, ID, stale, N, want, "new5678", msg), 0);
    s = last(); check(s.state != OTA_RECEIVING && !memcmp(s.nonce, n1, 8), "a begin with an old nonce: just the current status");
    const int e0 = erases;
    send(ota_seal_begin(KEY, ID, n1, N, want, "new5678", msg), 10);
    s = last(); check(s.state == OTA_RECEIVING && s.size == N && s.next == 0 && !strcmp(s.build, "new5678") && erases == e0 + 1, "begin: receiving, the slot's first sector erased");
    check(slot[0] == 0xFF && slot[4095] == 0xFF, "the first sector is empty while the image arrives");
    /* a piece out of order: not taken, the adapter says where it is */
    send(ota_seal_chunk(KEY, ID, n1, OTA_CHUNK, &img[OTA_CHUNK], OTA_CHUNK, msg), 20);
    s = last(); check(s.state == OTA_RECEIVING && s.next == 0 && !s.retain, "a piece out of order: not taken");
    /* a tampered piece: ignored */
    size_t k = ota_seal_chunk(KEY, ID, n1, 0, img, OTA_CHUNK, msg); msg[100] ^= 1;
    int before = nout; send(k, 20);
    check(nout == before && O.next == 0, "a changed piece: ignored as if lost");
    /* the right pieces */
    for (uint32_t off = 0; off < N; off += OTA_CHUNK) {
        const size_t kk = N - off < OTA_CHUNK ? N - off : OTA_CHUNK;
        send(ota_seal_chunk(KEY, ID, n1, off, &img[off], kk, msg), 30);
        if (off == 20 * OTA_CHUNK) check(slot[0] == 0xFF && !memcmp(&slot[OTA_HEAD], &img[OTA_HEAD], 4096), "half way: later sectors written, the first still empty");
    }
    s = last();
    check(s.state == OTA_RESTARTING && s.retain && s.ok, "all there: restarting into it");
    const int t = ota_find_image_type(slot, 4096);
    check(t == 0x116 && (slot[t + 1] & 0x80), "the new copy's first sector carries the trial mark");
    slot[t + 1] &= 0x7F; sha(slot, N, got); slot[t + 1] |= 0x80;
    check(!memcmp(got, want, 32), "the slot holds the image exactly (apart from the trial mark)");
    before = nout; hello(); check(nout == before, "restarting: nothing more is taken");

    /* replays: an earlier session's messages don't work in the next one */
    start(FL, slot_size); hello(); uint8_t n2[8]; memcpy(n2, last().nonce, 8);
    check(memcmp(n1, n2, 8) != 0, "each start has a new nonce");
    send(ota_seal_begin(KEY, ID, n1, N, want, "new5678", msg), 0);
    check(last().state != OTA_RECEIVING, "an old session's begin, played back: refused");
    send(ota_seal_begin(KEY, ID, n2, N, want, "new5678", msg), 0);
    check(last().state == OTA_RECEIVING, "the current nonce: receiving");
    send(ota_seal_chunk(KEY, ID, n1, 0, img, OTA_CHUNK, msg), 0);
    check(O.next == 0, "a piece with an old nonce: ignored");
    /* cancel */
    send(ota_seal_cancel(KEY, ID, n2, msg), 0);
    s = last(); check(s.state == OTA_READY && s.code == OTA_CANCELLED && memcmp(s.nonce, n2, 8) != 0, "cancelled: ready, new nonce");
    send(ota_seal_chunk(KEY, ID, n2, 0, img, OTA_CHUNK, msg), 0);
    check(O.next == 0 && O.state == OTA_READY, "pieces after a cancel: ignored");

    /* a wrong image: SHA-256 doesn't match */
    start(FL, slot_size); hello(); memcpy(n2, last().nonce, 8);
    uint8_t bad[32]; memcpy(bad, want, 32); bad[5] ^= 1;
    send(ota_seal_begin(KEY, ID, n2, N, bad, "new5678", msg), 0);
    send_all(N, n2, 0);
    s = last(); check(s.state == OTA_REFUSED && s.code == OTA_HASH && slot[0] == 0xFF, "an image that isn't the signed one: refused, nothing bootable left");
    check(memcmp(s.nonce, n2, 8) != 0, "and the session's nonce is gone");

    /* not firmware: no image type */
    start(FL, slot_size); hello(); memcpy(n2, last().nonce, 8);
    make_image(N, false); sha(img, N, want);
    send(ota_seal_begin(KEY, ID, n2, N, want, "x", msg), 0); send_all(N, n2, 0);
    s = last(); check(s.state == OTA_REFUSED && s.code == OTA_NOT_IMAGE && slot[0] == 0xFF, "not firmware: refused");
    /* firmware for another board (another image type) */
    start(FL, slot_size); hello(); memcpy(n2, last().nonce, 8);
    make_image(N, true); img[0x116] ^= 0x10; sha(img, N, want);
    send(ota_seal_begin(KEY, ID, n2, N, want, "x", msg), 0); send_all(N, n2, 0);
    check(last().code == OTA_NOT_IMAGE, "firmware for another chip: refused");
    make_image(N, true); sha(img, N, want);

    /* refusals before anything is written */
    start(FL, slot_size); hello(); memcpy(n2, last().nonce, 8); busy = 1; int e1 = erases;
    send(ota_seal_begin(KEY, ID, n2, N, want, "x", msg), 0);
    s = last(); check(s.state == OTA_REFUSED && s.code == OTA_BUSY && erases == e1 && !memcmp(s.nonce, n2, 8), "paired or linked: refused, nothing touched");
    busy = 0;
    send(ota_seal_begin(KEY, ID, n2, N, want, "x", msg), 0);
    check(last().state == OTA_RECEIVING, "and allowed once free (same nonce)");
    start(OTA_F_PICO2W, 0); hello(); memcpy(n2, last().nonce, 8);
    send(ota_seal_begin(KEY, ID, n2, N, want, "x", msg), 0);
    check(last().code == OTA_NO_LAYOUT, "a Pico 2 W without the A/B slots: one more USB update");
    start(0, 0); hello(); memcpy(n2, last().nonce, 8);
    send(ota_seal_begin(KEY, ID, n2, N, want, "x", msg), 0);
    check(last().code == OTA_BOARD && !(last().flags & OTA_F_PICO2W), "an original Pico W: USB only");
    start(FL, slot_size); hello(); memcpy(n2, last().nonce, 8);
    send(ota_seal_begin(KEY, ID, n2, slot_size + 1, want, "x", msg), 0);
    check(last().code == OTA_TOO_BIG, "bigger than a slot: refused");

    /* stalls, flash failures */
    start(FL, slot_size); hello(); memcpy(n2, last().nonce, 8);
    send(ota_seal_begin(KEY, ID, n2, N, want, "x", msg), 1000);
    send(ota_seal_chunk(KEY, ID, n2, 0, img, OTA_CHUNK, msg), 2000);
    ota_tick(&O, 2000 + OTA_TIMEOUT_MS); check(O.state == OTA_RECEIVING, "not timed out yet");
    ota_tick(&O, 2001 + OTA_TIMEOUT_MS); check(last().code == OTA_TIMEOUT && O.state == OTA_REFUSED, "no piece for 30 s: gives up");
    start(FL, slot_size); hello(); memcpy(n2, last().nonce, 8); flash_fail_at = programs + 3;
    send(ota_seal_begin(KEY, ID, n2, N, want, "x", msg), 0); send_all(N, n2, 0);
    check(last().code == OTA_FLASH && slot[0] == 0xFF, "a flash write that fails: refused");
    flash_fail_at = -1;

    /* the last result is reported */
    nout = 0; ota_init(&O, &port, KEY, ID, "b", FL, slot_size, TYPE, OTA_ROLLED_BACK); hello();
    check(last().code == OTA_ROLLED_BACK && last().state == OTA_READY, "a rolled-back update is reported after the restart");

    /* a short image (one piece, smaller than the RAM-held first sector) */
    start(FL, slot_size); hello(); memcpy(n2, last().nonce, 8);
    make_image(700, true); sha(img, 700, want);
    send(ota_seal_begin(KEY, ID, n2, 700, want, "tiny", msg), 0); send_all(700, n2, 0);
    check(last().state == OTA_RESTARTING && slot[700] == 0xFF && slot[699] == img[699], "a one-piece image");

    printf(fails ? "ota_check selftest: %d failed\n" : "ota_check selftest: ok\n", fails);
    return fails != 0;
}

static int serve(int argc, char **argv)
{
    if (argc < 6) return 2;
    uint8_t key[16]; unhex(argv[2], key, 16);
    const uint16_t type = (uint16_t)strtoul(argv[4], 0, 0);
    uint8_t flags = OTA_F_LAYOUT | OTA_F_PICO2W; uint32_t size = slot_size;
    if (argc > 6 && !strcmp(argv[6], "busy")) busy = 1;
    if (argc > 6 && !strcmp(argv[6], "nolayout")) { flags = OTA_F_PICO2W; size = 0; }
    if (argc > 6 && !strcmp(argv[6], "picow")) { flags = 0; size = 0; }
    slot = malloc(slot_size); memset(slot, 0xA5, slot_size);
    static ota_t o;
    ota_init(&o, &port, key, argv[3], argv[5], flags, size, type, argc > 7 ? (uint8_t)atoi(argv[7]) : 0);
    static char line[2 * (OTA_MSG_MAX + 64) + 32];
    static uint8_t m[OTA_MSG_MAX + 64];
    uint32_t now = 0;
    while (fgets(line, sizeof line, stdin)) {
        nout = 0;
        if (!strncmp(line, "in ", 3)) {
            char *e = line + strlen(line); while (e > line && (e[-1] == '\n' || e[-1] == '\r')) *--e = 0;
            ota_in(&o, m, unhex(line + 3, m, sizeof m), now);
        } else if (!strncmp(line, "tick ", 5)) { now = (uint32_t)strtoul(line + 5, 0, 10); ota_tick(&o, now); }
        else if (!strncmp(line, "flash ", 6)) {
            const uint32_t n = (uint32_t)strtoul(line + 6, 0, 10);
            const int t = ota_find_image_type(slot, n < 4096 ? n : 4096);
            const int mark = t >= 0 && (slot[t + 1] & 0x80);
            if (mark) slot[t + 1] &= 0x7F;
            uint8_t d[32]; sha(slot, n, d);
            if (mark) slot[t + 1] |= 0x80;
            printf("flash "); hex(d, 32); printf(" %d\n", mark);
        }
        for (int i = 0; i < nout; i++) { printf("out %d ", outr[i]); hex(outs[i], outn[i]); printf("\n"); }
        printf("ok\n"); fflush(stdout);
    }
    return 0;
}

int main(int argc, char **argv)
{
    if (argc > 1 && !strcmp(argv[1], "selftest")) return selftest();
    if (argc > 1 && !strcmp(argv[1], "serve")) return serve(argc, argv);
    fprintf(stderr, "usage: ota_check selftest | serve <key> <id> <type> <build> [-|busy|nolayout|picow] [last]\n");
    return 2;
}
