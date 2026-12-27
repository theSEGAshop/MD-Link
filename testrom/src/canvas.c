/* canvas.c - see canvas.h. Tiles are given out as cells are first drawn on. */
#include "canvas.h"
#include "art.h"

static u16 map[28][40]; static u32 tl[CV_MAX + 1][8]; static u8 dirty[CV_MAX + 1]; static u16 used, first;
static u16 at[CV_MAX + 1]; static u8 fresh[CV_MAX + 1], queued[40]; static u16 qn[40]; static u16 qs;     /* a cell shows once its tile is in the VDP */
u16 cv_full;
#define MEMO 72
static struct { u16 key, sum; } memo[MEMO]; static u16 memos;

void cv_reset(void)
{
    VDP_clearPlane(BG_A, TRUE);
    memset(map, 0, sizeof map); memset(dirty, 0, sizeof dirty); used = 0; memos = 0; first = 1; qs = 0;
}
static u32 *cell(u16 cx, u16 cy)
{
    u16 n = map[cy][cx];
    if (!n) {
        if (used >= CV_MAX) { cv_full++; return tl[0]; }
        n = map[cy][cx] = ++used;
        for (u16 i = 0; i < 8; i++) tl[n][i] = 0;
        at[n] = cy << 8 | cx; fresh[n] = 1;
    }
    dirty[n] = 1;
    return tl[n];
}
static u32 paint(u32 g, u16 colour)                    /* a font row (C = letter, F = shadow) in a colour */
{
    const u32 f = g & 0x11111111, c = ((g >> 3) & 0x11111111) & ~f;
    u32 l = colour; l |= l << 4; l |= l << 8; l |= l << 16;
    return (((c << 4) - c) & l) | ((f << 4) - f);
}
static bool same(u16 key, const char *s, u16 colour)
{
    u16 h = colour;
    while (*s) h = (u16)((h << 5) - h + (u8)*s++);
    for (u16 i = 0; i < memos; i++) if (memo[i].key == key) { if (memo[i].sum == h) return TRUE; memo[i].sum = h; return FALSE; }
    if (memos < MEMO) { memo[memos].key = key; memo[memos++].sum = h; }
    return FALSE;
}
void cv_text(u16 col, s16 y, const char *s, u16 width, u16 colour)
{
    if (same((u16)(y << 6 | col), s, colour)) return;
    for (u16 i = 0; i < width && col + i < 40; i++) {
        const u8 ch = *s ? (u8)*s++ : ' ';
        if (ch == ' ' && !map[y >> 3][col + i] && (!(y & 7) || !map[(y >> 3) + 1][col + i])) continue;     /* blank on blank */
        const u32 *g = &art_font[(u16)(ch - 32) << 3];
        u32 *a = cell(col + i, y >> 3), *b = (y & 7) ? cell(col + i, (y >> 3) + 1) : a;
        for (u16 r = 0, k = y & 7; r < 8; r++, k++) { if (k < 8) a[k] = paint(g[r], colour); else b[k - 8] = paint(g[r], colour); }
    }
}
void cv_right(u16 end, s16 y, const char *s, u16 width, u16 colour)
{
    char b[42]; const u16 n = strlen(s); u16 i = 0;
    while (i + n < width) b[i++] = ' ';
    strcpy(b + i, s);
    cv_text(end - width, y, b, width, colour);
}
void cv_centre(s16 y, const char *s, u16 width, u16 colour)
{
    char b[42]; const u16 n = strlen(s), pad = n < width ? (width - n) / 2 : 0; u16 i = 0;
    while (i < pad) b[i++] = ' ';
    strcpy(b + i, s);
    cv_text(20 - width / 2, y, b, width, colour);
}
void cv_big(u16 col, s16 y, const char *s, u16 chars, u16 colour)
{
    if (same((u16)(0x8000 | y << 6 | col), s, colour)) return;
    for (u16 i = 0; i < chars; i++) {
        const u8 ch = *s ? (u8)*s++ : ' ';
        const u32 *g = &art_font[(u16)(ch - 32) << 3];
        for (u16 h = 0; h < 2; h++) for (u16 r = 0; r < 8; r++) {
            const u16 w = h ? (u16)g[r] : (u16)(g[r] >> 16); u32 e = 0;
            for (u16 k = 0; k < 4; k++) { const u32 n = (w >> (12 - 4 * k)) & 15; e = e << 8 | n << 4 | n; }
            e = paint(e, colour);
            for (u16 z = 0; z < 2; z++) { const u16 yy = y + r * 2 + z; cell(col + i * 2 + h, yy >> 3)[yy & 7] = e; }
        }
    }
}
void cv_fill(s16 x, s16 y, s16 w, s16 h, u16 colour)
{
    u32 l = colour; l |= l << 4; l |= l << 8; l |= l << 16;
    for (s16 cx = x >> 3; cx <= (x + w - 1) >> 3; cx++) {
        u32 m = 0xFFFFFFFF;
        if (x > cx * 8) m &= 0xFFFFFFFF >> ((x - cx * 8) * 4);
        if (x + w < cx * 8 + 8) m &= 0xFFFFFFFF << ((cx * 8 + 8 - x - w) * 4);
        for (s16 yy = y; yy < y + h; yy++) { u32 *p = &cell(cx, yy >> 3)[yy & 7]; *p = (*p & ~m) | (l & m); }
    }
}
void cv_flush(void)                                    /* the changed tiles, in runs, up to 3 KB a frame */
{
    for (u16 q = 0; q < qs; q++) for (u16 n = qn[q], e = n + queued[q]; n < e; n++) if (fresh[n]) {
        fresh[n] = 0; VDP_setTileMapXY(BG_A, TILE_ATTR_FULL(PAL0, 1, 0, 0, VR_CV + n - 1), at[n] & 0xFF, at[n] >> 8);
    }
    qs = 0;
    u16 budget = 96, i = first, runs = 0;
    for (u16 seen = 0; seen < used && budget && runs < 40; ) {
        if (i > used) i = 1;
        if (!dirty[i]) { i++; seen++; continue; }
        u16 n = 0;
        while (i + n <= used && dirty[i + n] && n < budget) { dirty[i + n] = 0; n++; }
        VDP_loadTileData(tl[i], VR_CV + i - 1, n, DMA_QUEUE); qn[qs] = i; queued[qs++] = n;
        i += n; seen += n; budget -= n; runs++;
    }
    first = i > used ? 1 : i;
}
