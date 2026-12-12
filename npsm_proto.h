/* npsm_proto.h - Neo-Pool SMS (NPSM) <-> Neo-Pool-MD adapter: the Master System's game link. TSS Studios.
 * Shared by the adapter firmware (adapter/npsm.c on the Pico), the emulator's virtual adapter (tools/smsnet.c)
 * and the Master System side (sms/smslink.s, sms/net_sms.c).
 *
 * Lines: exactly the Master System Media Centre's (adapter/radio/mdmc_proto.h, "1s"-"4s", msmc_link.pio): a
 * Master System can only drive TR and TH, so every transaction is
 *   1. COMMAND  console -> adapter, 64 bits, highest bit of byte 0 first, on TH, clocked by TR (TH set while TR
 *               is high, then TR pulled low: the adapter samples TH on that falling edge)
 *   2. TURN     the console pulls TR low; the adapter then drives D0-D3, and the first nibble is 0xD
 *   3. STREAM   every TR edge moves on one nibble, high nibble of each byte first, in whole 32-bit words
 *   4. END      one more falling TR edge after the last nibble: the adapter lets go of D0-D3
 * The adapter spots NPSM's HELLO ("NPSM", 32 bits on TH, D0-D3 floating high) while its own link is idle,
 * as it spots MSMC's, and from then on runs this mode until the console has been quiet for NPSM_IDLE_MS.
 *
 * What the transactions carry: two byte streams, kept in step the way MDMC version 3 does it, and in them the
 * game's link packets ([length][payload], payload at most NPSM_PKT_MAX = LINK_MAX bytes) - the packets the
 * Mega Drive game sends over its cable link, which the adapter passes to the other adapter through the
 * room exactly as it does for the Mega Drive ('D' frames, bridge.h). Both ends of an online game are Master
 * Systems: the game's HELLO carries a build id, so a Mega Drive never joins one.
 *
 * Command (8 bytes):
 *   HELLO  'N' 'P' 'S' 'M' version flags 0 0
 *   FRAME  0xB5  role  n  b0 b1 b2 b3  check
 *          role: bits 0-1 0 none / 1 HOST / 2 JOIN, bit 2 on the online screen ("present"),
 *                bit 3 ACK (the D bit of the last down-chunk the console took), bit 7 U (these up-bytes' bit)
 *          n: up-bytes in b0..b3 (0..4); check = (sum of bytes 0..6) ^ 0x5A
 * Answer: header (4 bytes), then n down-bytes and their check byte, then padding to a whole word:
 *   [0] 0xD1  [1] state: bits 0-1 the link (NPSM_ST_*), bit 2 Wi-Fi up, bit 6 D (this chunk's bit),
 *                        bit 7 UPACK (the U bit of the last up-bytes the adapter took)
 *   [2] n down-bytes (0..NPSM_DOWN_MAX)   [3] (sum of [0..2]) ^ 0x5A
 *   then n bytes, then (sum of those n bytes) ^ 0xA5 (only when n > 0)
 * Keeping in step: the console drops its up-bytes only when UPACK equals the U it sent them with, and sends the
 * same bytes with the same U until then; the adapter takes up-bytes whose U is the one it expects (then expects
 * the other) and ignores a repeat. The adapter repeats a chunk (same D) until a FRAME's ACK equals that D; the
 * console takes a chunk once (D differs from the last it took), only from a transaction whose checks passed.
 * HELLO starts both streams afresh at a packet boundary (U = 0, D = 0; the console's "last D taken" = 1). */
#ifndef NPSM_PROTO_H
#define NPSM_PROTO_H

#define NPSM_VERSION     1
#define NPSM_CMD_FRAME   0xB5
#define NPSM_MAGIC       0xD1
#define NPSM_HDR         4
#define NPSM_DOWN_MAX    24
#define NPSM_UP_MAX      4
#define NPSM_PKT_MAX     48            /* LINK_MAX */
#define NPSM_IDLE_MS     3000
#define NPSM_ANSWER_MAX  (NPSM_HDR + NPSM_DOWN_MAX + 1 + 3)

#define NPSM_R_HOST      1
#define NPSM_R_JOIN      2
#define NPSM_R_PRESENT   4
#define NPSM_R_ACK       8
#define NPSM_R_U         0x80

#define NPSM_ST_NONET    0             /* not on the room server (Wi-Fi or server down) */
#define NPSM_ST_ALONE    1             /* in the room, no other adapter */
#define NPSM_ST_PEER     2             /* the other adapter is here: waiting for both consoles */
#define NPSM_ST_LINKED   3             /* both consoles are here, one HOST and one JOIN: packets flow */
#define NPSM_S_WIFI      4
#define NPSM_S_D         0x40
#define NPSM_S_UPACK     0x80

static inline unsigned char npsm_sum(const unsigned char *p, unsigned char n)
{
    unsigned char s = 0;
    while (n--) s = (unsigned char)(s + *p++);
    return s;
}

#endif
