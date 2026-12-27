/* linetest.h - LINE TEST: the link adapter's six wires, one at a time (LINE TEST). The console pulls
 * one line in a pattern the adapter knows and the adapter answers on that same line, for a time that says which line it
 * heard; no other wire is needed. The adapter's half and the pattern: MD-Link's linetest.h (firmware test 10 or later).
 * No hardware here: time in ms and the lines go in, the lines to pull come out. Lines: 0-3 D0-D3, 4 TR, 5 TH. */
#ifndef LINETEST_H
#define LINETEST_H
#include <stdint.h>
#include <stdbool.h>

#define LT6 6
enum { LR_NONE, LR_OK, LR_DEAD, LR_LOOSE, LR_CROSSED, LR_JOINED, LR_STUCK };
typedef struct {
    uint8_t line, step, joined, idle;
    uint32_t at, fell, let_go;
    struct { uint8_t res, other, cross_n; uint16_t ok, tries; } r[LT6];
    uint16_t rounds;
    uint8_t only;                                      /* 0: all six in turn; 1-6: just line only-1, over and over (finding a break) */
    uint8_t news;                                      /* that line's last try, for the caller to clear: 1 contact, 2 none */
    uint32_t hist; uint8_t hist_n;                     /* its last 24 tries, bit 0 the newest (1 = contact) */
} lines_t;

void lines_init(lines_t *t);
void lines_only(lines_t *t, uint8_t only);             /* starts again, on one line (1-6) or all (0) */
uint8_t lines_frame(lines_t *t, uint32_t now_ms, uint8_t high);   /* once a frame; high: bit = 1 the line reads high. Returns the lines to pull low */
#endif
