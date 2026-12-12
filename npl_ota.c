/* npl_ota.c - firmware updates over Wi-Fi, the adapter's side (npl_ota.h). Plain C: the Pico firmware and the tests. */
#include <string.h>
#include "npl_ota.h"

static uint32_t rd32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static void wr32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }

/* HMAC-SHA256(key, label | id | body) */
static void tag(const uint8_t key[SEC_DEV_KEY], const char *label, const char *id, const uint8_t *body, size_t n, uint8_t out[32])
{
    hmac_t h;
    hmac_init(&h, key, SEC_DEV_KEY);
    hmac_update(&h, label, 4);
    hmac_update(&h, id, strlen(id));
    hmac_update(&h, body, n);
    hmac_final(&h, out);
}
static bool tag_ok(const uint8_t key[SEC_DEV_KEY], const char *label, const char *id, const uint8_t *m, size_t n, size_t tn)
{
    uint8_t t[32];
    if (n < tn) return false;
    tag(key, label, id, m, n - tn, t);
    return sec_equal(t, m + n - tn, tn);
}

int ota_find_image_type(const uint8_t *p, size_t n)
{
    for (size_t i = 0; i + 8 <= n; i += 4)
        if (p[i] == 0xd3 && p[i + 1] == 0xde && p[i + 2] == 0xff && p[i + 3] == 0xff && p[i + 4] == 0x42 && p[i + 5] == 0x01)
            return (int)(i + 6);
    return -1;
}

static void new_nonce(ota_t *o) { o->io.random(o->io.ctx, o->nonce, sizeof o->nonce); }

void ota_status(ota_t *o, bool retain)
{
    uint8_t m[OTA_STATUS_MAX + 20];
    const char *b = o->state == OTA_RECEIVING || o->state == OTA_RESTARTING ? o->nbuild : o->build;
    const size_t bl = strlen(b);
    size_t n = 0;
    m[n++] = 'S'; m[n++] = 1;
    memcpy(&m[n], o->nonce, 8); n += 8;
    m[n++] = o->state; m[n++] = o->code; m[n++] = o->flags;
    wr32(&m[n], o->next); n += 4;
    wr32(&m[n], o->size); n += 4;
    m[n++] = (uint8_t)bl; memcpy(&m[n], b, bl); n += bl;
    uint8_t t[32];
    tag(o->key, "NPLS", o->id, m, n, t);
    memcpy(&m[n], t, 12); n += 12;
    o->io.publish(o->io.ctx, m, n, retain);
}

void ota_init(ota_t *o, const ota_port_t *io, const uint8_t key[SEC_DEV_KEY], const char *id, const char *build,
              uint8_t flags, uint32_t slot_size, uint16_t img_type, uint8_t last)
{
    memset(o, 0, sizeof *o);
    o->io = *io;
    memcpy(o->key, key, SEC_DEV_KEY);
    strncpy(o->id, id, SEC_ID); o->id[SEC_ID] = 0;
    strncpy(o->build, build, OTA_BUILD_MAX); o->build[OTA_BUILD_MAX] = 0;
    o->flags = flags; o->slot_size = slot_size; o->img_type = img_type;
    o->state = OTA_READY; o->code = last;
    new_nonce(o);
}

/* the session ends without an update: the slot's first sector stays empty (it never held a whole image) */
static void fail(ota_t *o, uint8_t code)
{
    if (o->state == OTA_RECEIVING) o->io.erase(o->io.ctx, 0);
    o->state = OTA_REFUSED; o->code = code; o->next = 0;
    new_nonce(o);
    ota_status(o, true);
}

static void refuse(ota_t *o, uint8_t code)      /* a begin that can't start: no session, same nonce */
{
    o->state = OTA_REFUSED; o->code = code;
    ota_status(o, true);
}

static void finish(ota_t *o)
{
    uint8_t got[32];
    sha256_final(&o->sha, got);
    if (!sec_equal(got, o->want, 32)) { fail(o, OTA_HASH); return; }
    const uint32_t hn = o->size < OTA_HEAD ? o->size : OTA_HEAD;
    const int t = ota_find_image_type(o->head, hn);
    if (t < 0 || (((uint16_t)(o->head[t] | o->head[t + 1] << 8)) & ~OTA_TBYB_BIT) != o->img_type) { fail(o, OTA_NOT_IMAGE); return; }
    o->head[t + 1] |= (uint8_t)(OTA_TBYB_BIT >> 8);            /* on trial: the old copy comes back unless it approves itself */
    if (!o->io.program(o->io.ctx, 0, o->head, (hn + 255) & ~255u)) { fail(o, OTA_FLASH); return; }
    o->state = OTA_RESTARTING; o->code = OTA_NONE;
    ota_status(o, true);
}

static void begin(ota_t *o, const uint8_t *m, size_t n, uint32_t now)
{
    if (n < 2 + 8 + 4 + 32 + 1 + 16) return;
    const size_t bl = m[46];
    if (bl > OTA_BUILD_MAX || n != 47 + bl + 16) return;
    if (!tag_ok(o->key, "NPLB", o->id, m, n, 16)) {
        if (o->state != OTA_RECEIVING) refuse(o, OTA_BAD_TAG);
        return;
    }
    if (memcmp(&m[2], o->nonce, 8)) { ota_status(o, o->state != OTA_RECEIVING); return; }   /* an old one: here's the current nonce */
    if (!o->slot_size) { refuse(o, (o->flags & OTA_F_PICO2W) ? OTA_NO_LAYOUT : OTA_BOARD); return; }
    if (o->state != OTA_RECEIVING && o->io.busy(o->io.ctx)) { refuse(o, OTA_BUSY); return; }
    const uint32_t size = rd32(&m[10]);
    if (size > o->slot_size) { refuse(o, OTA_TOO_BIG); return; }
    if (size < 256) { refuse(o, OTA_NOT_IMAGE); return; }
    o->state = OTA_RECEIVING; o->code = OTA_NONE;
    o->size = size; o->next = 0; o->heard_ms = now;
    memcpy(o->want, &m[14], 32);
    memcpy(o->nbuild, &m[47], bl); o->nbuild[bl] = 0;
    sha256_init(&o->sha);
    memset(o->head, 0xFF, sizeof o->head);
    if (!o->io.erase(o->io.ctx, 0)) { fail(o, OTA_FLASH); return; }   /* whatever was there stops being an image */
    ota_status(o, true);
}

static void chunk(ota_t *o, const uint8_t *m, size_t n, uint32_t now)
{
    if (o->state != OTA_RECEIVING || n < 2 + 8 + 4 + 1 + 12 || memcmp(&m[2], o->nonce, 8)) return;
    if (!tag_ok(o->key, "NPLC", o->id, m, n, 12)) return;      /* someone else's: as if lost */
    const uint32_t off = rd32(&m[10]), len = (uint32_t)(n - 14 - 12);
    const uint32_t want = o->size - o->next < OTA_CHUNK ? o->size - o->next : OTA_CHUNK;
    if (off != o->next || len != want) { ota_status(o, false); return; }   /* out of order: say where we are */
    const uint8_t *d = &m[14];
    sha256_update(&o->sha, d, len);
    if (off < OTA_HEAD) memcpy(&o->head[off], d, len);         /* OTA_HEAD is a multiple of OTA_CHUNK */
    else {
        static uint8_t page[OTA_CHUNK];                         /* static: the Pico's stacks are small */
        const uint32_t pn = (len + 255) & ~255u;
        memcpy(page, d, len); memset(page + len, 0xFF, pn - len);
        if ((off & 4095) == 0 && !o->io.erase(o->io.ctx, off)) { fail(o, OTA_FLASH); return; }
        if (!o->io.program(o->io.ctx, off, page, pn)) { fail(o, OTA_FLASH); return; }
    }
    o->next += len; o->heard_ms = now;
    if (o->next == o->size) finish(o);
    else ota_status(o, false);
}

static void cancel(ota_t *o, const uint8_t *m, size_t n)
{
    if (n != 2 + 8 + 16 || memcmp(&m[2], o->nonce, 8) || !tag_ok(o->key, "NPLX", o->id, m, n, 16)) return;
    if (o->state == OTA_RECEIVING) o->io.erase(o->io.ctx, 0);
    o->state = OTA_READY; o->code = OTA_CANCELLED; o->next = 0;
    new_nonce(o);
    ota_status(o, true);
}

void ota_in(ota_t *o, const uint8_t *m, size_t n, uint32_t now_ms)
{
    if (n < 2 || m[1] != 1 || o->state == OTA_RESTARTING) return;
    switch (m[0]) {
    case 'H': ota_status(o, o->state != OTA_RECEIVING); break;
    case 'B': begin(o, m, n, now_ms); break;
    case 'C': chunk(o, m, n, now_ms); break;
    case 'X': cancel(o, m, n); break;
    default: break;
    }
}

void ota_tick(ota_t *o, uint32_t now_ms)
{
    if (o->state == OTA_RECEIVING && now_ms - o->heard_ms > OTA_TIMEOUT_MS) fail(o, OTA_TIMEOUT);
}

/* ---- the page's side, for the tests ---- */
size_t ota_seal_begin(const uint8_t key[SEC_DEV_KEY], const char *id, const uint8_t nonce[8], uint32_t size,
                      const uint8_t sha[32], const char *build, uint8_t *out)
{
    size_t n = 0, bl = strlen(build);
    if (bl > OTA_BUILD_MAX) bl = OTA_BUILD_MAX;
    out[n++] = 'B'; out[n++] = 1;
    memcpy(&out[n], nonce, 8); n += 8;
    wr32(&out[n], size); n += 4;
    memcpy(&out[n], sha, 32); n += 32;
    out[n++] = (uint8_t)bl; memcpy(&out[n], build, bl); n += bl;
    uint8_t t[32]; tag(key, "NPLB", id, out, n, t); memcpy(&out[n], t, 16);
    return n + 16;
}
size_t ota_seal_chunk(const uint8_t key[SEC_DEV_KEY], const char *id, const uint8_t nonce[8], uint32_t off,
                      const uint8_t *data, size_t len, uint8_t *out)
{
    size_t n = 0;
    out[n++] = 'C'; out[n++] = 1;
    memcpy(&out[n], nonce, 8); n += 8;
    wr32(&out[n], off); n += 4;
    memcpy(&out[n], data, len); n += len;
    uint8_t t[32]; tag(key, "NPLC", id, out, n, t); memcpy(&out[n], t, 12);
    return n + 12;
}
size_t ota_seal_cancel(const uint8_t key[SEC_DEV_KEY], const char *id, const uint8_t nonce[8], uint8_t *out)
{
    out[0] = 'X'; out[1] = 1; memcpy(&out[2], nonce, 8);
    uint8_t t[32]; tag(key, "NPLX", id, out, 10, t); memcpy(&out[10], t, 16);
    return 26;
}
bool ota_status_open(const uint8_t key[SEC_DEV_KEY], const char *id, const uint8_t *m, size_t n)
{
    return n >= 22 + 12 && m[0] == 'S' && m[1] == 1 && n == 22 + (size_t)m[21] + 12 && tag_ok(key, "NPLS", id, m, n, 12);
}
