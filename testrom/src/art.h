/* made by tools/gen_art.py: do not edit */
#ifndef ART_H
#define ART_H
#include <genesis.h>
typedef struct { const u32 *tiles; u16 n; const u16 *map; } screen_art_t;
extern const screen_art_t art_title;
extern const screen_art_t art_line;
extern const screen_art_t art_diagram;
extern const screen_art_t art_one;
extern const screen_art_t art_link;
extern const screen_art_t art_stress;
extern const screen_art_t art_report;
extern const screen_art_t art_droplog;
extern const screen_art_t art_scope;
extern const u16 art_pal[48];
extern const u32 art_font[768];
extern const u32 art_spr[];
#define ART_SPR_TILES 54
extern const s16 art_hole_a[6][4];   /* the box and the name tag: x, y, x, y */
extern const s16 art_hole_b[6][4];   /* the box and the name tag: x, y, x, y */
#endif
