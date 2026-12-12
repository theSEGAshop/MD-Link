/* mdmc_proto.h - Mega Drive Media Centre (MDMC) and Master System Media Centre (MSMC) <-> Neo-Pool-MD link
 * adapter (Pico 2 W in port 2).
 * TSS Studios. Shared by the adapter firmware (adapter/radio) and the test bench; the Mega Drive side
 * (md/src/rlink.s, md/inc/rlink.h) uses the same numbers.
 *
 * Wiring and line rules are the Neo-Pool-MD adapter's (adapter/README.md): D0-D3 the data bus, TR the
 * console's strobe (Pico GP6), TH the adapter's strobe (Pico GP7). The Mega Drive is always the master and
 * every move on the bus is clocked by it, exactly as in the Doom demo's link (neo-pool-md-doom):
 *
 *  1. COMMAND  MD -> Pico, 16 nibbles (8 bytes), high nibble first, full handshake per nibble:
 *              MD puts the nibble on D0-D3 (TR high), pulls TR low; the Pico samples and pulls TH low;
 *              MD raises TR; the Pico raises TH.
 *  2. TURN     MD lets go of D0-D3, then pulls TR low. Only then does the Pico drive D0-D3 and pull TH low.
 *  3. STREAM   every TR edge (falling and rising) moves on one nibble, high nibble of each byte first:
 *              MDMC_HDR_BYTES header bytes, then the audio bytes, then the message bytes, then padding up to
 *              a multiple of 4 bytes (the adapter sends whole 32-bit words).
 *  4. END      one more falling TR edge: the Pico lets go of D0-D3 and raises TH; the MD raises TR.
 *
 * Finding each other: the adapter normally runs the Neo-Pool link (bridge.c), which never answers a TR
 * strobe while it isn't linked. MDMC sends MDMC_CMD_HELLO ("MDMC", version, flags) until it gets an answer.
 * The adapter's bridge loop recognises the first 8 nibbles ("MDMC") by itself, switches to radio mode and
 * answers the next HELLO properly. No command from the console for MDMC_IDLE_MS: back to the Neo-Pool link.
 *
 * The Master System (MSMC, the Master System Media Centre; also a Mega Drive running in Master System mode) can't
 * drive D0-D3: on its controller ports only TR and TH can be outputs. So its link differs in the COMMAND only:
 *  1s. COMMAND SMS -> Pico, 64 bits, highest bit of byte 0 first, on TH, clocked by TR. For each bit the console
 *              sets TH to the bit (TR high), then pulls TR low; the Pico samples TH on that falling edge. No
 *              answer per bit (the Pico is far quicker than the Z80). Then TR goes high again.
 *  2s. TURN    as above, except the Pico never drives TH: the console knows the answer has started when D0-D3
 *              read 0xD (the high nibble of MDMC_MAGIC) after it pulled TR low.
 *  3s/4s       STREAM and END exactly as above.
 * In Master System mode the adapter never drives TH (the console does); the console never drives D0-D3.
 * MSMC's HELLO is "MSMC" (cmd 'M' 'S' 'M' 'C' version flags 0 0) with MDMC_F_SMS in the flags. The adapter's
 * bridge loop tells the two apart at the first strobe: from a Master System D0-D3 float high (0xF).
 * Its sound is different too (MDMC_F_SMS): one 4-bit sample a nibble (the 16 levels of msmc_levels.h, played on the
 * PSG's three volume registers), high nibble first, at the Master System's play rate: a sample every other
 * scanline in its 192-line display and vertical blank alike (NTSC: 131 a frame, 7849.9 Hz; PAL: 156 a frame,
 * 7753.4 Hz). "Audio bytes" still counts bytes (two samples each). */
#ifndef MDMC_PROTO_H
#define MDMC_PROTO_H

#define MDMC_VERSION        3       /* 3: keeping in step (below). A console sending 2 gets the old behaviour. */

/* command byte 0 */
#define MDMC_CMD_HELLO      0x4D    /* 'M' 'D' 'M' 'C' version flags 0 0 */
#define MDMC_CMD_FRAME      0xA5    /* A5 want/2 volume flags|n up0 up1 up2 up3 */
/* FRAME byte 1: audio bytes wanted / 2 (0..255); byte 2: volume 0..16; byte 3: bits 0-2 up-message bytes in
   bytes 4-7 (0..4), bit 4 PAL (50 Hz: 312 samples a frame), bit 5 paused (send no audio) */
#define MDMC_F_PAL          0x10
#define MDMC_F_PAUSE        0x20
#define MDMC_F_SMS          0x40    /* the console is a Master System (MSMC): 4-bit samples at its own rate */
#define MDMC_F_ACK          0x08    /* (version 3) A: the D bit of the last message chunk the console took */
#define MDMC_F_UP           0x80    /* (version 3) U: this FRAME's up-bytes' bit */
/* HELLO byte 5 flags: bit 4 PAL, bit 6 SMS, as above */
#define MSMC_HZ_NTSC        7849.9f /* 131 samples a frame x 59.922 Hz */
#define MSMC_HZ_PAL         7753.4f /* 156 samples a frame x 49.701 Hz */

/* stream header */
#define MDMC_HDR_BYTES      8
#define MDMC_MAGIC          0xD1
/* [0] MDMC_MAGIC [1] state (MDMC_ST_*) [2] audio bytes lo [3] audio bytes hi [4] message bytes
   [5] the adapter's audio buffer, 0..255 (full) [6] sum of the audio bytes (mod 256)
   [7] check: sum of [0..6] ^ 0x5A */
#define MDMC_AUDIO_MAX      510
#define MDMC_MSG_MAX        60
#define MDMC_H4_UPACK       0x80    /* (version 3) header byte 4 bit 7: the U bit of the last up-bytes taken */
#define MDMC_H4_DBIT        0x40    /* (version 3) header byte 4 bit 6: this answer's message chunk's D bit */
#define MDMC_H4_COUNT       0x3F    /* header byte 4: message bytes (0..60) */
/* Keeping in step (MDMC_VERSION 3, the console says so in its HELLO). A transaction can fail part-way (a damaged
 * header, no answer, a reset); before version 3 the message bytes it carried were lost, and both sides went on
 * reading the next ones from the middle of a message (lists half-drawn, stray letters, requests ignored).
 *  - up: the console only drops its up-bytes once the header's UPACK bit equals the U bit it sent them with;
 *    until then each FRAME sends the same bytes with the same U. The adapter takes bytes whose U is the one
 *    it expects (then expects the other) and ignores a repeat.
 *  - down: the adapter repeats the same chunk of message bytes (same D bit) in every answer until a FRAME's
 *    ACK bit equals that D bit; the console takes a chunk once (D differs from the last it took), only from a
 *    transaction that went through to the end, and ignores a repeat.
 *  - checks: a version-3 FRAME carries at most 3 up-bytes and byte 7 = mdmc_check(cmd) (a damaged FRAME counts for
 *    nothing: no volume, no audio, no bytes taken, no chunk acknowledged); a chunk of message bytes is followed
 *    by one check byte, (sum of the chunk) ^ 0xA5, counted in header byte 4 (so 2..61): a damaged chunk isn't
 *    taken, and comes again.
 *  - HELLO starts both afresh at a message boundary: the adapter drops a half-received up-message and the rest
 *    of a half-sent down-message, U = 0, D = 0; the console goes back to the start of the message it was sending,
 *    U = 0, "last D taken" = 1. A version-3 adapter answers a version-3 HELLO with UPACK set (an older one:
 *    clear), so the console knows whether to keep in step or work the old way. */

/* adapter states (header byte 1, low nibble; high nibble: detail, e.g. the error code) */
#define MDMC_ST_BOOT        0       /* starting up */
#define MDMC_ST_NOCFG       1       /* no Wi-Fi settings on the adapter */
#define MDMC_ST_WIFI        2       /* joining the Wi-Fi */
#define MDMC_ST_READY       3       /* Wi-Fi up, nothing playing */
#define MDMC_ST_CONNECT     4       /* connecting to a station */
#define MDMC_ST_BUFFER      5       /* connected, filling the buffer */
#define MDMC_ST_PLAY        6       /* playing */
#define MDMC_ST_ERROR       7       /* the station failed (detail: MDMC_ERR_*); a message 'R' says more */
#define MDMC_ST_NORADIO     8       /* this adapter can't play radio (original Pico W) */

#define MDMC_ERR_DNS        1
#define MDMC_ERR_CONNECT    2
#define MDMC_ERR_HTTP       3       /* not 200, or too many redirects */
#define MDMC_ERR_HTTPS      4       /* the station only offers https */
#define MDMC_ERR_FORMAT     5       /* not MP3 (AAC, Ogg, HLS ...) */
#define MDMC_ERR_LOST       6       /* the stream stopped */
#define MDMC_ERR_DIR        7       /* the station directory didn't answer */

/* messages, both ways: [length (type + payload bytes)] [type] [payload]. Up = MD -> adapter (4 bytes a frame),
   down = adapter -> MD (up to MDMC_MSG_MAX bytes a frame). Text is plain ASCII (the adapter folds accents). */
/* up */
#define MDMC_UP_QUERY       'Q'     /* kind page [arg text]: ask for a list page (MDMC_LIST_*) */
#define MDMC_UP_PLAY        'P'     /* index: play entry `index` of the last list of stations */
#define MDMC_UP_PLAYUUID    'U'     /* uuid text (36): play a station by its directory id (favourites) */
#define MDMC_UP_STOP        'X'
#define MDMC_UP_GETUUID     'G'     /* index: the directory id of entry `index` of the last list (for favourites) */
#define MDMC_UP_INFO        'I'     /* send 'W' (Wi-Fi name, address, firmware) */
#define MDMC_UP_STATS       'S'     /* 9 x u16 (high byte first): V-Ints, link calls, good transfers, underruns,
                                       link errors (no answer, no data, no end, bad header), lowest ring fill,
                                       audio lots dropped (bad sum) */
/* down */
#define MDMC_DN_LIST        'L'     /* kind page count more: a list page begins (count entries 'E' follow) */
#define MDMC_DN_ENTRY       'E'     /* index kbps/8 cc0 cc1 text: one entry (stations: name; tags/countries: name,
                                       cc0/cc1 the country code, kbps/8 = 0, the station count in text after a '|') */
#define MDMC_DN_TITLE       'N'     /* now playing text (the stream's StreamTitle) */
#define MDMC_DN_STATION     'O'     /* the station's name */
#define MDMC_DN_ERROR       'R'     /* error code, text */
#define MDMC_DN_UUID        'u'     /* index uuid text */
#define MDMC_DN_INFO        'W'     /* text: "SSID|IP|FIRMWARE" */

/* ---- the sound rate (ROM 17 / firmware 16 on) ----
 * HELLO byte 6: the rate the console wants (MDMC_RATE_*). 0 (all older ROMs send 0) = one sample a scanline, as
 * before. Higher rates are played by a Z80 program on the console, timed by the YM2612's timer A, which counts
 * the YM2612's own sample clock (53,267 Hz NTSC, 52,781 Hz PAL): a sample every 3, 2.5 (2 and 3 in turn) or 2
 * of its ticks. That clock also caps the DAC: it can't change faster than once a tick, and the Z80 and the link
 * can't keep up with every tick, so 2 ticks (26.6 kHz) is the most.
 * An adapter that knows about rates answers a HELLO with byte 6 != 0 with a message MDMC_DN_RATE [rate it will
 * use]; the console asks for no audio until it has that answer (an older adapter never sends it: the console
 * stays at rate 0). While the rate isn't 0, FRAME byte 1 is the audio bytes wanted / 4 (up to
 * MDMC_AUDIO_MAX_HI), not / 2. */
#define MDMC_RATE_LINE      0       /* a sample a scanline: 15,700 Hz NTSC, 15,557 Hz PAL (68000, H-Int) */
#define MDMC_RATE_17K       1       /* every 3 ticks:   17,756 Hz NTSC, 17,594 Hz PAL (Z80) */
#define MDMC_RATE_21K       2       /* every 2.5 ticks: 21,307 Hz NTSC, 21,112 Hz PAL (Z80) */
#define MDMC_RATE_26K       3       /* every 2 ticks:   26,634 Hz NTSC, 26,391 Hz PAL (Z80): the most */
#define MDMC_RATES          4
#define MDMC_FM_HZ_NTSC     53267.04f   /* 53.693175 MHz / 7 / 144 */
#define MDMC_FM_HZ_PAL      52781.17f   /* 53.203424 MHz / 7 / 144 */
#define MDMC_AUDIO_MAX_HI   640
#define MDMC_DN_RATE        'A'     /* rate: the adapter now sends audio at this rate (answer to the HELLO) */

/* ---- RSS feeds (ROM 17 / firmware 16 on) ----
 * The same list pages as the stations (MDMC_UP_QUERY, MDMC_DN_LIST, MDMC_DN_ENTRY). An entry's byte 1 (kbps/8 for
 * a station) is MDMC_RSS_OPENS for an entry that opens another list (a category or a feed), 0 for a headline;
 * bytes 2-3 are spaces. A category's text is "NAME|key" (the key goes back as the arg of MDMC_LIST_RSS_FEEDS). */
#define MDMC_LIST_RSS_CATS   16     /* arg: the source (MDMC_RSS_SRC_*, one digit): its categories or feeds */
#define MDMC_LIST_RSS_FEEDS  17     /* arg: a category's key: its feeds */
#define MDMC_LIST_RSS_ITEMS  18     /* arg "#n": open entry n of the list shown last (a feed); "" the feed open now */
#define MDMC_LIST_RSS_SEARCH 19     /* arg: the source digit, then the words */
#define MDMC_RSS_OPENS       1
#define MDMC_RSS_SRC_FEEDSPOT 0     /* rss.feedspot.com: feeds by topic */
#define MDMC_RSS_SRC_GOOGLE   1     /* Google News: topics, and headline search */
#define MDMC_RSS_SRC_BBC      2     /* BBC News and Sport feeds */
#define MDMC_RSS_SOURCES      3
#define MDMC_UP_RSSDESC     'D'     /* index: the summary of headline `index` of the list shown last */
#define MDMC_DN_RSSDESC     'd'     /* index text: a headline's summary */
#define MDMC_DN_RSSFEED     'F'     /* text: the name of the feed the headlines came from */

/* list kinds */
#define MDMC_LIST_TOP       0       /* most listened stations */
#define MDMC_LIST_TAGS      1       /* genres */
#define MDMC_LIST_COUNTRIES 2
#define MDMC_LIST_BYTAG     3       /* stations with arg as a genre */
#define MDMC_LIST_BYCOUNTRY 4       /* stations with arg as the country code */
#define MDMC_LIST_SEARCH    5       /* stations whose name has arg in it */
#define MDMC_PAGE           10      /* entries a page */

#define MDMC_IDLE_MS        3000    /* no command for this long: the adapter goes back to the Neo-Pool link */

static inline unsigned char mdmc_check(const unsigned char *h)
{
    unsigned s = 0;
    for (int i = 0; i < 7; i++) s += h[i];
    return (unsigned char)((s ^ 0x5A) & 0xFF);
}

#endif
