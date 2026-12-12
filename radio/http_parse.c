/* http_parse.c - see http_parse.h. TSS Studios. */
#include <string.h>
#include "http_parse.h"

void http_parse_init(http_parse_t *h, void (*on_body)(void *, const uint8_t *, uint32_t),
                     void (*on_title)(void *, const char *), void *ctx)
{
    memset(h, 0, sizeof *h);
    h->on_body = on_body; h->on_title = on_title; h->ctx = ctx;
    h->clen = -1;
}

static char lc(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }

static bool key_is(const char *line, const char *key, const char **val)
{
    size_t i = 0;
    for (; key[i]; i++) if (lc(line[i]) != key[i]) return false;
    if (line[i] != ':') return false;
    i++;
    while (line[i] == ' ' || line[i] == '\t') i++;
    *val = &line[i];
    return true;
}

static void copy(char *d, size_t n, const char *s, bool lower)
{
    size_t i = 0;
    for (; s[i] && i < n - 1; i++) d[i] = lower ? lc(s[i]) : s[i];
    d[i] = 0;
}

static uint32_t num(const char *s) { uint32_t v = 0; while (*s >= '0' && *s <= '9') v = v * 10 + (uint32_t)(*s++ - '0'); return v; }

static void header_line(http_parse_t *h)
{
    h->line[h->llen] = 0;
    const char *v;
    if (!h->status) {
        /* "HTTP/1.1 200 OK" or "ICY 200 OK" */
        const char *s = strchr(h->line, ' ');
        h->status = s ? (int)num(s + 1) : 0;
        if (!h->status) { h->failed = true; h->status = -1; }
        return;
    }
    if (key_is(h->line, "location", &v)) copy(h->location, sizeof h->location, v, false);
    else if (key_is(h->line, "content-type", &v)) copy(h->ctype, sizeof h->ctype, v, true);
    else if (key_is(h->line, "icy-name", &v)) copy(h->icy_name, sizeof h->icy_name, v, false);
    else if (key_is(h->line, "icy-metaint", &v)) h->metaint = num(v);
    else if (key_is(h->line, "content-length", &v)) h->clen = (int32_t)num(v);
    else if (key_is(h->line, "transfer-encoding", &v)) { if (lc(v[0]) == 'c') h->chunked = true; }
}

/* the metadata block: StreamTitle='Artist - Title';StreamUrl='...'; */
static void meta_done(http_parse_t *h)
{
    h->meta[h->mlen] = 0;
    const char *p = strstr(h->meta, "StreamTitle='");
    if (!p || !h->on_title) return;
    p += 13;
    char t[128];
    size_t n = 0;
    while (*p && n < sizeof t - 1) {
        if (p[0] == '\'' && (p[1] == ';' || p[1] == 0)) break;
        t[n++] = *p++;
    }
    t[n] = 0;
    h->on_title(h->ctx, t);
}

/* body bytes after any chunking is undone: audio and metadata */
static void body(http_parse_t *h, const uint8_t *p, uint32_t n)
{
    h->body_bytes += n;
    if (!h->metaint) { if (h->on_body) h->on_body(h->ctx, p, n); return; }
    while (n) {
        if (h->meta_len_next) {
            h->meta_len_next = false;
            h->meta_left = (uint16_t)(*p * 16);
            h->mlen = 0;
            p++; n--;
            if (!h->meta_left) h->until_meta = h->metaint;
            continue;
        }
        if (h->meta_left) {
            const uint32_t k = n < h->meta_left ? n : h->meta_left;
            for (uint32_t i = 0; i < k; i++) if (h->mlen < sizeof h->meta - 1) h->meta[h->mlen++] = (char)p[i];
            h->meta_left = (uint16_t)(h->meta_left - k); p += k; n -= k;
            if (!h->meta_left) { meta_done(h); h->until_meta = h->metaint; }
            continue;
        }
        const uint32_t k = n < h->until_meta ? n : h->until_meta;
        if (k && h->on_body) h->on_body(h->ctx, p, k);
        h->until_meta -= k; p += k; n -= k;
        if (!h->until_meta) h->meta_len_next = true;
    }
}

static void chunked(http_parse_t *h, const uint8_t *p, uint32_t n)
{
    while (n) {
        switch (h->chunk_state) {
        case 0: {                           /* "1a2b\r\n" */
            const uint8_t c = *p++; n--;
            if (c == '\n') {
                h->line[h->llen] = 0;
                uint32_t v = 0;
                for (const char *s = h->line; *s; s++) {
                    const char d = lc(*s);
                    if (d >= '0' && d <= '9') v = v * 16 + (uint32_t)(d - '0');
                    else if (d >= 'a' && d <= 'f') v = v * 16 + (uint32_t)(d - 'a' + 10);
                    else break;
                }
                h->llen = 0;
                h->chunk_left = v;
                h->chunk_state = v ? 1 : 3;
            } else if (c != '\r' && h->llen < sizeof h->line - 1) h->line[h->llen++] = (char)c;
            break;
        }
        case 1: {
            const uint32_t k = n < h->chunk_left ? n : h->chunk_left;
            body(h, p, k);
            p += k; n -= k; h->chunk_left -= k;
            if (!h->chunk_left) h->chunk_state = 2;
            break;
        }
        case 2:                              /* the CRLF after a chunk */
            if (*p == '\n') h->chunk_state = 0;
            p++; n--;
            break;
        default: return;                     /* trailer: ignored */
        }
    }
}

void http_parse_feed(http_parse_t *h, const uint8_t *p, uint32_t n)
{
    if (h->failed) return;
    while (n && !h->headers_done) {
        const uint8_t c = *p++; n--;
        if (c == '\n') {
            if (h->llen == 0) {                     /* blank line: the body follows */
                h->headers_done = true;
                h->until_meta = h->metaint;
                break;
            }
            header_line(h);
            h->llen = 0;
        } else if (c != '\r') {
            if (h->llen < sizeof h->line - 1) h->line[h->llen++] = (char)c;
        }
    }
    if (!n || !h->headers_done) return;
    if (h->chunked) chunked(h, p, n); else body(h, p, n);
}

bool http_split_url(const char *url, char *host, uint16_t hostn, uint16_t *port, char *path, uint16_t pathn)
{
    if (strncmp(url, "http://", 7) != 0) return false;
    const char *s = url + 7;
    uint16_t i = 0;
    while (*s && *s != '/' && *s != ':' && *s != '?' && i < hostn - 1) host[i++] = *s++;
    host[i] = 0;
    if (!i) return false;
    *port = 80;
    if (*s == ':') { s++; *port = (uint16_t)num(s); while (*s >= '0' && *s <= '9') s++; if (!*port) return false; }
    i = 0;
    if (*s != '/') { path[i++] = '/'; }
    while (*s && i < pathn - 1) {
        if (*s == ' ') { if (i + 3 < pathn - 1) { path[i++] = '%'; path[i++] = '2'; path[i++] = '0'; } s++; continue; }
        path[i++] = *s++;
    }
    path[i] = 0;
    return true;
}
