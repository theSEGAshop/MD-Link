/* rb_json.h - a small streaming JSON reader for the radio-browser.info directory's answers (TSS Studios).
 * Feed it the body a piece at a time; it calls back once for every object at the top level of the answer (or
 * inside the top-level array) with the fields MDMC uses. No memory beyond the struct. Text is folded to plain
 * ASCII (accents dropped, anything else becomes '?'). */
#ifndef RB_JSON_H
#define RB_JSON_H

#include <stdint.h>
#include <stdbool.h>

#define RB_NAME  64
#define RB_URL   200
#define RB_UUID  40

typedef struct {
    char name[RB_NAME];
    char url[RB_URL];          /* url_resolved (stations), url (the /json/url answer) */
    char url2[RB_URL];         /* url (stations: the one before resolving) */
    char uuid[RB_UUID];        /* stationuuid */
    char codec[16];
    char cc[4];                /* countrycode / iso_3166_1 */
    int32_t bitrate, count;    /* bitrate (kbps), stationcount */
    bool hls, https, ok;       /* hls, is_https (or the url starts https), ok (the /json/url answer) */
} rb_obj_t;

typedef struct {
    void (*on_obj)(void *ctx, const rb_obj_t *o);
    void *ctx;
    /* state */
    uint8_t depth, base;       /* objects at depth `base` are the ones reported */
    bool in_str, esc, is_key, after_colon;
    uint8_t uni;               /* \u digits still to read */
    uint16_t uni_val;
    uint8_t utf8_left; uint32_t utf8_val;
    char key[24]; uint8_t klen;
    char val[RB_URL]; uint16_t vlen;
    bool in_val_scalar;
    rb_obj_t o;
    uint32_t objects;
} rb_json_t;

void rb_json_init(rb_json_t *j, void (*on_obj)(void *, const rb_obj_t *), void *ctx);
void rb_json_feed(rb_json_t *j, const uint8_t *p, uint32_t n);

/* folds one Unicode code point to ASCII: 0 = drop it */
char rb_fold(uint32_t cp);

#endif
