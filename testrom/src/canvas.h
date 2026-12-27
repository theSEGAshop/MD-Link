/* canvas.h - what changes on a screen: letters at any height, big letters and bars, over the fixed picture. */
#ifndef CANVAS_H
#define CANVAS_H
#include <genesis.h>
enum { C_DIM = 4, C_OK = 6, C_LITE = 7, C_MENU = 11, C_WHITE = 12, C_BAD = 13, C_AMB = 14, C_GRID = 2 };   /* art_pal, the first palette */
#define VR_BG   TILE_USER_INDEX
#define VR_CV   (VR_BG + 410)
#define CV_MAX  480
#define VR_SPR  (VR_CV + CV_MAX)
#define VR_TR   (VR_SPR + 60)
void cv_reset(void);
void cv_text(u16 col, s16 y, const char *s, u16 width, u16 colour);      /* padded with blanks to width; drawn only when it changes */
void cv_right(u16 col_end, s16 y, const char *s, u16 width, u16 colour);
void cv_centre(s16 y, const char *s, u16 width, u16 colour);
void cv_big(u16 col, s16 y, const char *s, u16 chars, u16 colour);        /* 16 x 16 */
void cv_fill(s16 x, s16 y, s16 w, s16 h, u16 colour);                     /* 0: clear */
void cv_flush(void);
extern u16 cv_full;                   /* cells that didn't fit (a check: must stay 0) */
#endif
