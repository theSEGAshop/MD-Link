/* npl_ota.h - firmware updates over Wi-Fi: the adapter's side (platform independent: the Pico 2 W firmware, and
 * the tests through tests/ota_check.c; the browser page has the sending side, NPL.Updater in
 * adapter/web/neopool_link.html, and tests/web_ota_test.mjs runs the two against each other).
 *
 * The Pico 2 W's flash (adapter/pico/ab_layout.json, put there by the adapter file from the page):
 *   0 - 8 KB          the partition table (and an empty second slot for it)
 *   8 KB + 1.5 MB     slot A: a copy of the firmware
 *   then 1.5 MB       slot B: another copy
 *   last 4 KB         the settings (config.h), as before
 * The adapter runs from one slot and an update goes into the other. The RP2350's boot ROM starts the new copy on
 * trial ("try before you buy"): if it doesn't approve itself, the next restart goes back to the old copy. The
 * firmware approves a new copy only once it's back on Wi-Fi and the message server (adapter/pico/main.c), so an
 * update that would leave the adapter unreachable undoes itself.
 *
 * Messages (topics under neopoolmd/v1/adapter/<id>/; every number big-endian):
 *   fw    page -> adapter, not retained
 *     'H' 1                                   hello: answer with a status
 *     'B' 1 nonce(8) size(4) sha256(32) blen(1) build tag(16)     begin: an image of size bytes, its SHA-256
 *     'C' 1 nonce(8) offset(4) data tag(12)   a piece: OTA_CHUNK bytes (fewer only for the last), in order
 *     'X' 1 nonce(8) tag(16)                  cancel
 *   fwst  adapter -> page, retained (except the answers to pieces)
 *     'S' 1 nonce(8) state(1) code(1) flags(1) next(4) size(4) blen(1) build tag(12)
 *        nonce: the adapter's current one (random, new after every update session): a begin, a piece and a cancel
 *               must carry it, so nothing recorded from an earlier session can be played back
 *        build: the firmware it runs, or (receiving and after) the build it's taking
 *   tags: HMAC-SHA256(adapter key, "NPLB" / "NPLC" / "NPLX" / "NPLS" | id | everything before the tag), cut short.
 *   Only the page that made the adapter's file knows its key (config.h), so only that page can update it, and the
 *   page knows a status is really from its adapter.
 *
 * The first 4 KB of the image (where the boot ROM finds it) is kept in RAM and written last, after the whole
 * image has arrived and its SHA-256 checks: a copy cut off half way never looks like firmware. That sector also
 * gets its "on trial" mark (the IMAGE_TYPE item's TBYB bit) here, so the same file serves USB (no trial: the
 * person is there) and Wi-Fi. */
#ifndef NPL_OTA_H
#define NPL_OTA_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "npl_sec.h"

#define OTA_CHUNK        1024             /* image bytes in a piece */
#define OTA_HEAD         4096             /* kept in RAM, written last */
#define OTA_BUILD_MAX    23
#define OTA_TIMEOUT_MS   30000            /* receiving: no piece for this long and it gives up */
#define OTA_MSG_MAX      (1 + 1 + 8 + 4 + OTA_CHUNK + 12)
#define OTA_STATUS_MAX   (1 + 1 + 8 + 1 + 1 + 1 + 4 + 4 + 1 + OTA_BUILD_MAX + 12)

/* the A/B layout: adapter/pico/ab_layout.json (the CMake build checks the two agree) */
#define OTA_SLOT_A       0x2000u
#define OTA_SLOT_SIZE    (1536u * 1024)

/* the IMAGE_TYPE item (pico-sdk boot/picobin.h): the block's start marker, then 0x42 0x01 and the type's 16 bits */
#define OTA_BLOCK_MARKER 0xffffded3u
#define OTA_TBYB_BIT     0x8000u

enum { OTA_READY = 0, OTA_RECEIVING = 1, OTA_RESTARTING = 2, OTA_REFUSED = 3 };
enum {
    OTA_NONE = 0,
    OTA_BUSY = 1,            /* paired, or a console on LINK PLAY: not now */
    OTA_NO_LAYOUT = 2,       /* the adapter has no A/B slots yet: one more USB update from the page */
    OTA_BOARD = 3,           /* an original Pico W: USB updates only */
    OTA_BAD_TAG = 4,         /* not signed with this adapter's key (the page has another adapter code?) */
    OTA_TOO_BIG = 5,
    OTA_FLASH = 6,           /* writing the flash failed */
    OTA_HASH = 7,            /* the image that arrived isn't the one the page signed */
    OTA_NOT_IMAGE = 8,       /* not firmware for this board */
    OTA_TIMEOUT = 9,
    OTA_UPDATED = 10,        /* (ready) this firmware came over Wi-Fi and has approved itself */
    OTA_ROLLED_BACK = 11,    /* (ready) a new copy was tried and didn't approve itself: this is the old one */
    OTA_CANCELLED = 12
};
#define OTA_F_LAYOUT 1                    /* status flags: has the A/B slots */
#define OTA_F_SLOT_B 2                    /* running from slot B */
#define OTA_F_PICO2W 4                    /* a Pico 2 W (can take updates over Wi-Fi) */

typedef struct {
    void *ctx;
    /* the target slot, offsets from its start. erase: one 4 KB sector. program: n bytes (a multiple of 256) at a
       256-byte boundary, then read back and compare. Both false on failure. */
    bool (*erase)(void *ctx, uint32_t off);
    bool (*program)(void *ctx, uint32_t off, const uint8_t *p, uint32_t n);
    void (*publish)(void *ctx, const uint8_t *m, size_t n, bool retain);   /* on fwst */
    void (*random)(void *ctx, uint8_t *out, size_t n);
    bool (*busy)(void *ctx);              /* paired or linked: refuse to begin */
} ota_port_t;

typedef struct {
    ota_port_t io;
    uint8_t key[SEC_DEV_KEY];
    char id[SEC_ID + 1];
    uint8_t flags;                        /* OTA_F_* */
    uint32_t slot_size;                   /* 0: can't take updates (no layout, or a Pico W) */
    uint16_t img_type;                    /* the IMAGE_TYPE an image for this board must have (without TBYB) */
    char build[OTA_BUILD_MAX + 1];        /* the firmware this is */

    uint8_t state, code;
    uint8_t nonce[8];
    uint32_t size, next, heard_ms;
    uint8_t want[32];
    char nbuild[OTA_BUILD_MAX + 1];
    sha256_t sha;
    uint8_t head[OTA_HEAD];
} ota_t;

void ota_init(ota_t *o, const ota_port_t *io, const uint8_t key[SEC_DEV_KEY], const char *id, const char *build,
              uint8_t flags, uint32_t slot_size, uint16_t img_type, uint8_t last);
void ota_in(ota_t *o, const uint8_t *m, size_t n, uint32_t now_ms);   /* a message on fw */
void ota_tick(ota_t *o, uint32_t now_ms);                             /* gives up a stalled session */
void ota_status(ota_t *o, bool retain);                               /* publish where we are */
static inline bool ota_restart_due(const ota_t *o) { return o->state == OTA_RESTARTING; }

/* the page's side, in C (the tests; the page has the same in JavaScript) */
size_t ota_seal_begin(const uint8_t key[SEC_DEV_KEY], const char *id, const uint8_t nonce[8], uint32_t size,
                      const uint8_t sha[32], const char *build, uint8_t *out);
size_t ota_seal_chunk(const uint8_t key[SEC_DEV_KEY], const char *id, const uint8_t nonce[8], uint32_t off,
                      const uint8_t *data, size_t n, uint8_t *out);
size_t ota_seal_cancel(const uint8_t key[SEC_DEV_KEY], const char *id, const uint8_t nonce[8], uint8_t *out);
bool ota_status_open(const uint8_t key[SEC_DEV_KEY], const char *id, const uint8_t *m, size_t n);   /* tag checks */

/* finds the IMAGE_TYPE item in an image's first bytes: its offset (of the 16-bit type), or -1 */
int ota_find_image_type(const uint8_t *p, size_t n);

#endif
