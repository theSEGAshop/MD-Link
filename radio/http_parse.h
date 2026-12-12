/* http_parse.h - reads an HTTP/1.0 (or Shoutcast "ICY 200 OK") answer as it arrives, platform independent.
 * Splits it into the status, the headers MDMC cares about and the body; undoes chunked transfer; for an
 * audio stream with icy-metaint, takes the metadata blocks out of the audio and reports StreamTitle.
 * TSS Studios. */
#ifndef HTTP_PARSE_H
#define HTTP_PARSE_H

#include <stdint.h>
#include <stdbool.h>

typedef struct {
    /* callbacks */
    void (*on_body)(void *ctx, const uint8_t *p, uint32_t n);
    void (*on_title)(void *ctx, const char *title);      /* StreamTitle from the ICY metadata */
    void *ctx;
    /* what the headers said */
    int status;                       /* 200, 301 ...; 0 until the status line is in */
    char location[200];               /* a redirect */
    char ctype[48];                   /* content-type, lower case */
    char icy_name[64];
    uint32_t metaint;                 /* 0: no metadata in the stream */
    int32_t clen;                     /* content-length, -1 none */
    bool chunked, headers_done, failed;
    /* state */
    char line[256]; uint16_t llen;
    uint32_t until_meta;              /* audio bytes before the next metadata block */
    uint16_t meta_left;               /* metadata bytes still to come (0: in audio) */
    bool meta_len_next;
    char meta[256]; uint16_t mlen;
    uint8_t chunk_state;              /* 0 size line, 1 data, 2 CRLF after data, 3 done */
    uint32_t chunk_left;
    uint32_t body_bytes;
} http_parse_t;

void http_parse_init(http_parse_t *h, void (*on_body)(void *, const uint8_t *, uint32_t),
                     void (*on_title)(void *, const char *), void *ctx);
void http_parse_feed(http_parse_t *h, const uint8_t *p, uint32_t n);

/* splits http://host[:port]/path; false for anything else (https:// included) */
bool http_split_url(const char *url, char *host, uint16_t hostn, uint16_t *port, char *path, uint16_t pathn);

#endif
