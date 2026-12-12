/* npl_sec.c - SHA-256, HMAC-SHA256 and the link's sealed control messages and signed room messages (npl_sec.h).
 * Plain C, no library: the same file builds for the Pico 2 W (RP2350), the Pico W (RP2040) and the tests. */
#include <string.h>
#include "npl_sec.h"

static const uint32_t K[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2
};
#define ROR(x, n) (((x) >> (n)) | ((x) << (32 - (n))))

static void block(sha256_t *s, const uint8_t *p)
{
    uint32_t w[64], a, b, c, d, e, f, g, h;
    for (int i = 0; i < 16; i++) w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 | (uint32_t)p[4 * i + 2] << 8 | p[4 * i + 3];
    for (int i = 16; i < 64; i++) {
        const uint32_t s0 = ROR(w[i - 15], 7) ^ ROR(w[i - 15], 18) ^ (w[i - 15] >> 3);
        const uint32_t s1 = ROR(w[i - 2], 17) ^ ROR(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    a = s->h[0]; b = s->h[1]; c = s->h[2]; d = s->h[3]; e = s->h[4]; f = s->h[5]; g = s->h[6]; h = s->h[7];
    for (int i = 0; i < 64; i++) {
        const uint32_t t1 = h + (ROR(e, 6) ^ ROR(e, 11) ^ ROR(e, 25)) + ((e & f) ^ (~e & g)) + K[i] + w[i];
        const uint32_t t2 = (ROR(a, 2) ^ ROR(a, 13) ^ ROR(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
        h = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
    }
    s->h[0] += a; s->h[1] += b; s->h[2] += c; s->h[3] += d; s->h[4] += e; s->h[5] += f; s->h[6] += g; s->h[7] += h;
}

void sha256_init(sha256_t *s)
{
    static const uint32_t H0[8] = { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 };
    memcpy(s->h, H0, sizeof H0); s->len = 0; s->n = 0;
}

void sha256_update(sha256_t *s, const void *data, size_t n)
{
    const uint8_t *p = (const uint8_t *)data;
    s->len += n;
    while (n) {
        size_t k = 64 - s->n; if (k > n) k = n;
        memcpy(&s->buf[s->n], p, k); s->n = (uint8_t)(s->n + k); p += k; n -= k;
        if (s->n == 64) { block(s, s->buf); s->n = 0; }
    }
}

void sha256_final(sha256_t *s, uint8_t out[32])
{
    const uint64_t bits = s->len * 8;
    uint8_t pad = 0x80, z = 0, len[8];
    sha256_update(s, &pad, 1);
    while (s->n != 56) sha256_update(s, &z, 1);
    for (int i = 0; i < 8; i++) len[i] = (uint8_t)(bits >> (56 - 8 * i));
    sha256_update(s, len, 8);
    for (int i = 0; i < 8; i++) { out[4 * i] = (uint8_t)(s->h[i] >> 24); out[4 * i + 1] = (uint8_t)(s->h[i] >> 16); out[4 * i + 2] = (uint8_t)(s->h[i] >> 8); out[4 * i + 3] = (uint8_t)s->h[i]; }
}

void hmac_init(hmac_t *h, const uint8_t *key, size_t kn)
{
    uint8_t k[64] = { 0 }, ip[64];
    if (kn > 64) { sha256_t t; sha256_init(&t); sha256_update(&t, key, kn); sha256_final(&t, k); }
    else memcpy(k, key, kn);
    for (int i = 0; i < 64; i++) { ip[i] = k[i] ^ 0x36; h->okey[i] = k[i] ^ 0x5c; }
    sha256_init(&h->in); sha256_update(&h->in, ip, 64);
}
void hmac_update(hmac_t *h, const void *p, size_t n) { sha256_update(&h->in, p, n); }
void hmac_final(hmac_t *h, uint8_t out[32])
{
    uint8_t inner[32]; sha256_t o;
    sha256_final(&h->in, inner);
    sha256_init(&o); sha256_update(&o, h->okey, 64); sha256_update(&o, inner, 32); sha256_final(&o, out);
}

bool sec_equal(const uint8_t *a, const uint8_t *b, size_t n)
{
    uint8_t d = 0;
    for (size_t i = 0; i < n; i++) d |= (uint8_t)(a[i] ^ b[i]);
    return d == 0;
}

static void ctl_tag(const uint8_t key[SEC_DEV_KEY], const char *id, const uint8_t *m, size_t n, uint8_t t[32])
{
    hmac_t h; hmac_init(&h, key, SEC_DEV_KEY);
    hmac_update(&h, "NPLT", 4); hmac_update(&h, id, SEC_ID); hmac_update(&h, m, n);
    hmac_final(&h, t);
}

/* XOR p (n bytes, from offset 0 of the plaintext) with the keystream of (ctr, nonce) */
static void ctl_stream(const uint8_t key[SEC_DEV_KEY], const uint8_t head[SEC_CTL_HEAD], uint8_t *p, size_t n)
{
    for (size_t off = 0, blk = 0; off < n; off += 32, blk++) {
        uint8_t ks[32], b = (uint8_t)blk; hmac_t h;
        hmac_init(&h, key, SEC_DEV_KEY);
        hmac_update(&h, "NPLE", 4); hmac_update(&h, &head[1], SEC_CTL_HEAD - 1); hmac_update(&h, &b, 1);
        hmac_final(&h, ks);
        for (size_t i = 0; i < 32 && off + i < n; i++) p[off + i] ^= ks[i];
    }
}

bool sec_ctl_open(const uint8_t key[SEC_DEV_KEY], const char *id, const uint8_t *m, size_t n,
                  uint32_t *ctr, char room[SEC_ROOM_MAX + 1], uint8_t room_key[SEC_ROOM_KEY])
{
    uint8_t t[32], p[1 + SEC_ROOM_MAX + SEC_ROOM_KEY];
    if (n < SEC_CTL_HEAD + 1 + SEC_CTL_TAG || n > SEC_CTL_MAX || m[0] != 'K' || m[1] != 1) return false;
    const size_t pn = n - SEC_CTL_HEAD - SEC_CTL_TAG;
    ctl_tag(key, id, m, n - SEC_CTL_TAG, t);
    if (!sec_equal(t, &m[n - SEC_CTL_TAG], SEC_CTL_TAG)) return false;
    memcpy(p, &m[SEC_CTL_HEAD], pn);
    ctl_stream(key, m, p, pn);
    const size_t rn = p[0];
    if (rn > SEC_ROOM_MAX || pn != 1 + rn + (rn ? SEC_ROOM_KEY : 0)) return false;
    for (size_t i = 0; i < rn; i++) {
        const char c = (char)p[1 + i];
        if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))) return false;
    }
    memcpy(room, &p[1], rn); room[rn] = 0;
    if (rn) memcpy(room_key, &p[1 + rn], SEC_ROOM_KEY); else memset(room_key, 0, SEC_ROOM_KEY);
    *ctr = (uint32_t)m[2] << 24 | (uint32_t)m[3] << 16 | (uint32_t)m[4] << 8 | m[5];
    return true;
}

size_t sec_ctl_seal(const uint8_t key[SEC_DEV_KEY], const char *id, uint32_t ctr, const uint8_t nonce[8],
                    const char *room, const uint8_t room_key[SEC_ROOM_KEY], uint8_t out[SEC_CTL_MAX])
{
    size_t rn = strlen(room); if (rn > SEC_ROOM_MAX) rn = SEC_ROOM_MAX;
    out[0] = 'K'; out[1] = 1;
    out[2] = (uint8_t)(ctr >> 24); out[3] = (uint8_t)(ctr >> 16); out[4] = (uint8_t)(ctr >> 8); out[5] = (uint8_t)ctr;
    memcpy(&out[6], nonce, 8);
    uint8_t *p = &out[SEC_CTL_HEAD];
    p[0] = (uint8_t)rn; memcpy(&p[1], room, rn);
    const size_t pn = 1 + rn + (rn ? SEC_ROOM_KEY : 0);
    if (rn) memcpy(&p[1 + rn], room_key, SEC_ROOM_KEY);
    ctl_stream(key, out, p, pn);
    uint8_t t[32];
    ctl_tag(key, id, out, SEC_CTL_HEAD + pn, t);
    memcpy(&out[SEC_CTL_HEAD + pn], t, SEC_CTL_TAG);
    return SEC_CTL_HEAD + pn + SEC_CTL_TAG;
}

void sec_ack(const uint8_t key[SEC_DEV_KEY], const char *id, uint32_t ctr, const char *room, uint8_t out[SEC_ACK_LEN])
{
    uint8_t t[32]; hmac_t h;
    out[0] = 'A'; out[1] = 1;
    out[2] = (uint8_t)(ctr >> 24); out[3] = (uint8_t)(ctr >> 16); out[4] = (uint8_t)(ctr >> 8); out[5] = (uint8_t)ctr;
    hmac_init(&h, key, SEC_DEV_KEY);
    hmac_update(&h, "NPLA", 4); hmac_update(&h, id, SEC_ID); hmac_update(&h, &out[2], 4); hmac_update(&h, room, strlen(room));
    hmac_final(&h, t);
    memcpy(&out[6], t, 16);
}

void sec_room_tag(const uint8_t key[SEC_ROOM_KEY], const char *sender, const uint8_t *m, size_t n, uint8_t tag[SEC_TAG])
{
    uint8_t t[32]; hmac_t h;
    hmac_init(&h, key, SEC_ROOM_KEY);
    hmac_update(&h, "NPLR", 4); hmac_update(&h, sender, SEC_ID); hmac_update(&h, m, n);
    hmac_final(&h, t);
    memcpy(tag, t, SEC_TAG);
}

bool sec_room_verify(const uint8_t key[SEC_ROOM_KEY], const char *sender, const uint8_t *m, size_t n)
{
    uint8_t t[SEC_TAG];
    if (n < SEC_TAG + 1) return false;
    sec_room_tag(key, sender, m, n - SEC_TAG, t);
    return sec_equal(t, &m[n - SEC_TAG], SEC_TAG);
}
