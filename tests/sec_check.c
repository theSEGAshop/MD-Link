/* sec_check.c - the link's message security (adapter/npl_sec.c) on the command line.
 *   sec_check selftest                                  known answers (FIPS 180 / RFC 4231), seal/open, tampering
 *   sec_check ctl  <key> <id> <ctr> <nonce> <room> <roomkey>   a sealed control message, hex
 *   sec_check open <key> <id> <message>                 {"ok":..,"ctr":..,"room":"..","rk":".."}
 *   sec_check ack  <key> <id> <ctr> <room>              an adapter's answer, hex
 *   sec_check tag  <roomkey> <sender> <message>         a room message's tag, hex
 * (all keys and messages in hex; room "-" = no room). tests/web_test.mjs checks the page's JavaScript against it.
 *   cc -O2 -I../adapter -o sec_check sec_check.c ../adapter/npl_sec.c */
#define _GNU_SOURCE                  /* memmem */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "npl_sec.h"

static size_t unhex(const char *s, uint8_t *out, size_t max)
{
    size_t n = 0;
    for (; s[0] && s[1] && n < max; s += 2) { unsigned v; sscanf(s, "%2x", &v); out[n++] = (uint8_t)v; }
    return n;
}
static void hex(const uint8_t *p, size_t n) { for (size_t i = 0; i < n; i++) printf("%02x", p[i]); printf("\n"); }

static int fails;
static void check(int ok, const char *what) { if (!ok) { fails++; printf("FAIL: %s\n", what); } }
static int is_hex(const uint8_t *p, const char *want) { uint8_t w[64]; size_t n = unhex(want, w, sizeof w); return memcmp(p, w, n) == 0; }

static int selftest(void)
{
    uint8_t d[32]; sha256_t s; hmac_t h;
    sha256_init(&s); sha256_update(&s, "abc", 3); sha256_final(&s, d);
    check(is_hex(d, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"), "SHA-256 of abc");
    sha256_init(&s); sha256_final(&s, d);
    check(is_hex(d, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"), "SHA-256 of nothing");
    sha256_init(&s);
    const char *m = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    for (size_t i = 0; i < strlen(m); i++) sha256_update(&s, &m[i], 1);       /* one byte at a time */
    sha256_final(&s, d);
    check(is_hex(d, "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1"), "SHA-256 of the 448-bit message");
    uint8_t k1[20]; memset(k1, 0x0b, 20);
    hmac_init(&h, k1, 20); hmac_update(&h, "Hi There", 8); hmac_final(&h, d);
    check(is_hex(d, "b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7"), "HMAC-SHA256 RFC 4231 case 1");
    hmac_init(&h, (const uint8_t *)"Jefe", 4); hmac_update(&h, "what do ya want for nothing?", 28); hmac_final(&h, d);
    check(is_hex(d, "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843"), "HMAC-SHA256 RFC 4231 case 2");
    uint8_t k6[131]; memset(k6, 0xaa, sizeof k6);
    hmac_init(&h, k6, sizeof k6); hmac_update(&h, "Test Using Larger Than Block-Size Key - Hash Key First", 54); hmac_final(&h, d);
    check(is_hex(d, "60e431591ee0b67f0d8a26aacbf5b77f8e0bc6213728c5140546040f0ee37f54"), "HMAC-SHA256 RFC 4231 case 6 (long key)");

    /* control messages */
    uint8_t key[16], rk[32], nonce[8], msg[SEC_CTL_MAX], rk2[32];
    for (int i = 0; i < 16; i++) key[i] = (uint8_t)(i * 7 + 1);
    for (int i = 0; i < 32; i++) rk[i] = (uint8_t)(255 - i);
    for (int i = 0; i < 8; i++) nonce[i] = (uint8_t)(i + 100);
    char room[17]; uint32_t ctr = 0;
    size_t n = sec_ctl_seal(key, "abcd1234", 123456, nonce, "ROOMAB1234", rk, msg);
    check(n == 14 + 1 + 10 + 32 + 16, "control message length");
    check(sec_ctl_open(key, "abcd1234", msg, n, &ctr, room, rk2) && ctr == 123456 && !strcmp(room, "ROOMAB1234") && !memcmp(rk, rk2, 32),
          "a sealed control message opens");
    check(memmem(msg, n, "ROOMAB1234", 10) == NULL && memmem(msg, n, rk, 8) == NULL, "the room and its key aren't readable in the message");
    check(!sec_ctl_open(key, "abcd1235", msg, n, &ctr, room, rk2), "a control message for another adapter is refused");
    for (size_t i = 0; i < n; i++) {
        msg[i] ^= 0x01;
        if (sec_ctl_open(key, "abcd1234", msg, n, &ctr, room, rk2)) { check(0, "a changed control message is refused"); msg[i] ^= 0x01; break; }
        msg[i] ^= 0x01;
    }
    uint8_t other[16]; memcpy(other, key, 16); other[3] ^= 0x80;
    check(!sec_ctl_open(other, "abcd1234", msg, n, &ctr, room, rk2), "the wrong adapter key can't open it");
    check(!sec_ctl_open(key, "abcd1234", msg, n - 1, &ctr, room, rk2), "a cut control message is refused");
    n = sec_ctl_seal(key, "abcd1234", 9, nonce, "", rk, msg);
    check(n == 14 + 1 + 16 && sec_ctl_open(key, "abcd1234", msg, n, &ctr, room, rk2) && room[0] == 0 && ctr == 9, "an unpairing control message");

    /* room messages */
    uint8_t rm[64] = { 1, 0x12, 0x34, 'S', 1, 1 };
    sec_room_tag(rk, "abcd1234", rm, 6, &rm[6]);
    check(sec_room_verify(rk, "abcd1234", rm, 6 + SEC_TAG), "a signed room message checks");
    check(!sec_room_verify(rk, "abcd1235", rm, 6 + SEC_TAG), "the same message from another sender doesn't");
    rm[4] ^= 1; check(!sec_room_verify(rk, "abcd1234", rm, 6 + SEC_TAG), "a changed room message doesn't"); rm[4] ^= 1;
    check(!sec_room_verify(rk2, "abcd1234", rm, 6 + SEC_TAG) || !memcmp(rk, rk2, 32), "another room key doesn't");
    check(!sec_room_verify(rk, "abcd1234", rm, SEC_TAG), "a tag alone is refused");
    printf("sec_check selftest: %s\n", fails ? "FAILED" : "ok");
    return fails ? 1 : 0;
}

int main(int argc, char **argv)
{
    uint8_t a[64], b[32], m[256];
    if (argc >= 2 && !strcmp(argv[1], "selftest")) return selftest();
    if (argc == 8 && !strcmp(argv[1], "ctl")) {
        uint8_t nonce[8], out[SEC_CTL_MAX];
        unhex(argv[2], a, 16); unhex(argv[5], nonce, 8); unhex(argv[7], b, 32);
        hex(out, sec_ctl_seal(a, argv[3], (uint32_t)strtoul(argv[4], 0, 10), nonce, strcmp(argv[6], "-") ? argv[6] : "", b, out));
        return 0;
    }
    if (argc == 5 && !strcmp(argv[1], "open")) {
        char room[17] = ""; uint32_t ctr = 0;
        unhex(argv[2], a, 16); const size_t n = unhex(argv[4], m, sizeof m);
        const bool ok = sec_ctl_open(a, argv[3], m, n, &ctr, room, b);
        printf("{\"ok\":%s,\"ctr\":%u,\"room\":\"%s\",\"rk\":\"", ok ? "true" : "false", (unsigned)ctr, room);
        for (int i = 0; i < 32; i++) printf("%02x", ok ? b[i] : 0);
        printf("\"}\n");
        return 0;
    }
    if (argc == 6 && !strcmp(argv[1], "ack")) {
        uint8_t out[SEC_ACK_LEN];
        unhex(argv[2], a, 16); sec_ack(a, argv[3], (uint32_t)strtoul(argv[4], 0, 10), strcmp(argv[5], "-") ? argv[5] : "", out);
        hex(out, sizeof out);
        return 0;
    }
    if (argc == 5 && !strcmp(argv[1], "tag")) {
        uint8_t t[SEC_TAG];
        unhex(argv[2], b, 32); const size_t n = unhex(argv[4], m, sizeof m);
        sec_room_tag(b, argv[3], m, n, t); hex(t, sizeof t);
        return 0;
    }
    fprintf(stderr, "usage: see the top of sec_check.c\n");
    return 2;
}
