/* linetest.h - the adapter's half of LINE TEST (Neo-Pool MD: OPTIONS > LINK TEST > START): each of the six wires on
 * its own, so one bad wire can't hide the others. Nothing here needs a strobe, a pairing or Wi-Fi.
 *
 * The console pulls one line low twice (about 35 ms low, 35 ms high, 35 ms low). The adapter answers on the line it
 * saw that on: low for 60 ms x (the line's number + 1), so the console can tell a good wire (its own number comes
 * back), a crossed one (another number) and a dead one (nothing). No game or pad makes that pattern: the link's
 * beacons are low for much longer and its strobes for much less.
 * Lines: 0-3 D0-D3 (GP2-GP5), 4 TR (GP6), 5 TH (GP7). TSS Studios. */
#ifndef LINETEST_H
#define LINETEST_H
#include <stdint.h>
#include <stdbool.h>

#define LNT_LINES 6
#define LNT_SLOT_MS 60
typedef struct {
    uint8_t st[LNT_LINES]; uint32_t at[LNT_LINES];     /* each line's step in the pattern, and since when (us) */
    int8_t line; bool pulling; uint32_t t0;            /* the answer being given (-1 none) */
    bool active; uint32_t last;                        /* a test is going on: seen in the last 4 s */
    uint32_t answers;
} linetest_t;

void linetest_init(linetest_t *t);
/* often: now in us, the lines as read (bit = 1: high). Returns the lines to pull low. */
uint8_t linetest_poll(linetest_t *t, uint32_t now, uint8_t lines);
#endif
