/* npl_sec.h - the link's message security (platform independent: the Pico firmware and the tests; the browser
 * page has the same functions in JavaScript, adapter/web/neopool_link.html, and tests/web_test.mjs checks the
 * two against each other through tests/sec_check.c).
 *
 * Three keys:
 *   the adapter key   16 bytes, random, made by the page with the adapter file and written into its settings
 *                     (config.h). Only that page (browser storage) and that Pico know it.
 *   the room key      32 bytes, one per pairing. The two players' pages agree on it with an ECDH key exchange
 *                     (P-256, in the page) that the message server can't read, then each page hands it to its
 *                     own adapter in a "control" message sealed with that adapter's key.
 *   (the pages' ECDH keys never leave the browser.)
 *
 * The control message (page -> adapter, retained on neopoolmd/v1/adapter/<id>/room):
 *   'K' 1 | ctr (4, big-endian) | nonce (8) | sealed plaintext | tag (16)
 *   plaintext: room length (0-16) | room | room key (32, only with a room)
 *   sealed: XORed with HMAC-SHA256(adapter key, "NPLE" 1 ctr nonce block) blocks; the tag is
 *   HMAC-SHA256(adapter key, "NPLT" id | everything before the tag), cut to 16 bytes.
 *   ctr: the page's clock in seconds: the adapter ignores one older than the newest it has taken since power-on.
 *
 * The adapter's answer (adapter -> page, retained on neopoolmd/v1/adapter/<id>/ack):
 *   'A' 1 | ctr (4) | HMAC-SHA256(adapter key, "NPLA" id ctr room), cut to 16 bytes
 *   Sent once the adapter is in the room (or out of it, for an empty room): the page then knows its own adapter
 *   took the key ("Pairing secure").
 *
 * Every message in a room (both directions, adapters and the page's rewards):
 *   the channel's message (chan.h) | HMAC-SHA256(room key, "NPLR" sender id | message), cut to 12 bytes.
 *   A message whose tag doesn't check is dropped as if the server had lost it. */
#ifndef NPL_SEC_H
#define NPL_SEC_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#define SEC_DEV_KEY    16                 /* the adapter key */
#define SEC_ROOM_KEY   32                 /* a pairing's room key */
#define SEC_TAG        12                 /* on every room message */
#define SEC_CTL_TAG    16
#define SEC_ID         8                  /* adapter ids: 8 hex digits */
#define SEC_ROOM_MAX   16
#define SEC_CTL_HEAD   14                 /* 'K' 1 ctr nonce */
#define SEC_CTL_MAX    (SEC_CTL_HEAD + 1 + SEC_ROOM_MAX + SEC_ROOM_KEY + SEC_CTL_TAG)   /* 79 */
#define SEC_ACK_LEN    (6 + 16)

typedef struct { uint32_t h[8]; uint64_t len; uint8_t buf[64]; uint8_t n; } sha256_t;
void sha256_init(sha256_t *s);
void sha256_update(sha256_t *s, const void *p, size_t n);
void sha256_final(sha256_t *s, uint8_t out[32]);

typedef struct { sha256_t in; uint8_t okey[64]; } hmac_t;
void hmac_init(hmac_t *h, const uint8_t *key, size_t kn);
void hmac_update(hmac_t *h, const void *p, size_t n);
void hmac_final(hmac_t *h, uint8_t out[32]);

bool sec_equal(const uint8_t *a, const uint8_t *b, size_t n);   /* takes the same time whatever differs */

/* control messages. open: true and room/room key filled in (room "" = unpaired) if the tag checks */
bool sec_ctl_open(const uint8_t key[SEC_DEV_KEY], const char *id, const uint8_t *m, size_t n,
                  uint32_t *ctr, char room[SEC_ROOM_MAX + 1], uint8_t room_key[SEC_ROOM_KEY]);
size_t sec_ctl_seal(const uint8_t key[SEC_DEV_KEY], const char *id, uint32_t ctr, const uint8_t nonce[8],
                    const char *room, const uint8_t room_key[SEC_ROOM_KEY], uint8_t out[SEC_CTL_MAX]);   /* tests */
void sec_ack(const uint8_t key[SEC_DEV_KEY], const char *id, uint32_t ctr, const char *room, uint8_t out[SEC_ACK_LEN]);

/* room messages: sign appends nothing, it fills tag; verify checks the last SEC_TAG bytes of m (n includes them) */
void sec_room_tag(const uint8_t key[SEC_ROOM_KEY], const char *sender, const uint8_t *m, size_t n, uint8_t tag[SEC_TAG]);
bool sec_room_verify(const uint8_t key[SEC_ROOM_KEY], const char *sender, const uint8_t *m, size_t n);

#endif
