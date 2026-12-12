/* rb_json.c - see rb_json.h. TSS Studios. */
#include <string.h>
#include "rb_json.h"

static const char latin1[64] = "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYTsaaaaaaaceeeeiiiidnooooo/ouuuuyty";

char rb_fold(uint32_t cp)
{
    if (cp < 0x20) return 0;
    if (cp >= 0xD800 && cp <= 0xDFFF) return 0;   /* half of a \\u surrogate pair (emoji): dropped */
    if (cp < 0x7F) return (char)cp;
    if (cp >= 0xC0 && cp <= 0xFF) return latin1[cp - 0xC0];
    if (cp >= 0x100 && cp <= 0x17F) {             /* Latin Extended-A: pairs of upper/lower case */
        static const char ext[] = "AaAaAaCcCcCcCcDdDdEeEeEeEeEeGgGgGgGgHhHhIiIiIiIiIiJjJjKkkLlLlLlLlLlNnNnNnnNnOoOoOoOoRrRrRrSsSsSsSsTtTtTtUuUuUuUuUuUuWwYyYZzZzZzs";
        const uint32_t i = cp - 0x100;
        return i < sizeof ext - 1 ? ext[i] : '?';
    }
    switch (cp) {
    case 0x2018: case 0x2019: case 0x201B: case 0x2032: return '\'';
    case 0x201C: case 0x201D: case 0x201E: case 0x2033: return '"';
    case 0x2013: case 0x2014: case 0x2015: case 0x2212: return '-';
    case 0x2026: return '.';
    case 0x00A0: case 0x2009: case 0x200A: case 0x202F: return ' ';
    case 0x00B4: case 0x0060: return '\'';
    case 0x00AB: case 0x00BB: return '"';
    case 0x00B7: case 0x2022: return '.';
    case 0x00AE: case 0x00A9: case 0x2122: return 0;
    case 0xFE0F: case 0x200B: case 0x200D: case 0xFEFF: return 0;
    default: return cp >= 0x1F000 ? 0 : '?';      /* emoji: drop */
    }
}

void rb_json_init(rb_json_t *j, void (*on_obj)(void *, const rb_obj_t *), void *ctx)
{
    memset(j, 0, sizeof *j);
    j->on_obj = on_obj;
    j->ctx = ctx;
}

static void put_char(rb_json_t *j, char c)
{
    if (!c) return;
    if (j->is_key) { if (j->klen < sizeof j->key - 1) j->key[j->klen++] = c; }
    else if (j->vlen < sizeof j->val - 1) j->val[j->vlen++] = c;
}

static void put_cp(rb_json_t *j, uint32_t cp) { put_char(j, rb_fold(cp)); }

static void copy(char *d, size_t n, const char *s) { size_t i = 0; for (; s[i] && i < n - 1; i++) d[i] = s[i]; d[i] = 0; }
static int32_t num(const char *s) { int32_t v = 0; bool neg = *s == '-'; if (neg) s++; while (*s >= '0' && *s <= '9') v = v * 10 + (*s++ - '0'); return neg ? -v : v; }
static bool truthy(const char *s) { return s[0] == 't' || (s[0] >= '1' && s[0] <= '9'); }

static void field(rb_json_t *j)
{
    j->val[j->vlen] = 0;
    j->key[j->klen] = 0;
    if (j->depth != j->base) return;
    const char *k = j->key, *v = j->val;
    rb_obj_t *o = &j->o;
    if (!strcmp(k, "name")) copy(o->name, sizeof o->name, v);
    else if (!strcmp(k, "url_resolved")) copy(o->url, sizeof o->url, v);
    else if (!strcmp(k, "url")) copy(o->url2, sizeof o->url2, v);
    else if (!strcmp(k, "stationuuid")) copy(o->uuid, sizeof o->uuid, v);
    else if (!strcmp(k, "codec")) copy(o->codec, sizeof o->codec, v);
    else if (!strcmp(k, "countrycode") || !strcmp(k, "iso_3166_1")) copy(o->cc, sizeof o->cc, v);
    else if (!strcmp(k, "bitrate")) o->bitrate = num(v);
    else if (!strcmp(k, "stationcount")) o->count = num(v);
    else if (!strcmp(k, "hls")) o->hls = truthy(v);
    else if (!strcmp(k, "is_https")) o->https = truthy(v);
    else if (!strcmp(k, "ok")) o->ok = truthy(v);
}

static void obj_end(rb_json_t *j)
{
    rb_obj_t *o = &j->o;
    if (!o->url[0] && o->url2[0]) copy(o->url, sizeof o->url, o->url2);
    if (!strncmp(o->url, "https:", 6)) o->https = true;
    j->objects++;
    if (j->on_obj) j->on_obj(j->ctx, o);
    memset(o, 0, sizeof *o);
}

static void scalar_end(rb_json_t *j)
{
    if (j->in_val_scalar) { field(j); j->in_val_scalar = false; }
    j->after_colon = false;
}

void rb_json_feed(rb_json_t *j, const uint8_t *p, uint32_t n)
{
    while (n--) {
        const uint8_t c = *p++;
        if (j->in_str) {
            if (j->uni) {
                const uint8_t d = (uint8_t)(c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : 0);
                j->uni_val = (uint16_t)(j->uni_val << 4 | d);
                if (--j->uni == 0) put_cp(j, j->uni_val);
                continue;
            }
            if (j->esc) {
                j->esc = false;
                switch (c) {
                case 'u': j->uni = 4; j->uni_val = 0; break;
                case 'n': case 't': case 'r': put_char(j, ' '); break;
                case 'b': case 'f': break;
                default: put_char(j, (char)c); break;
                }
                continue;
            }
            if (j->utf8_left) {
                j->utf8_val = (j->utf8_val << 6) | (c & 0x3Fu);
                if (--j->utf8_left == 0) put_cp(j, j->utf8_val);
                continue;
            }
            if (c == '\\') { j->esc = true; continue; }
            if (c == '"') {
                j->in_str = false;
                if (j->is_key) { j->is_key = false; }
                else { field(j); j->after_colon = false; }
                continue;
            }
            if (c >= 0xF0) { j->utf8_left = 3; j->utf8_val = c & 0x07u; continue; }
            if (c >= 0xE0) { j->utf8_left = 2; j->utf8_val = c & 0x0F; continue; }
            if (c >= 0xC0) { j->utf8_left = 1; j->utf8_val = c & 0x1F; continue; }
            if (c >= 0x80) continue;
            put_char(j, (char)c);
            continue;
        }
        switch (c) {
        case '"':
            j->in_str = true;
            if (j->after_colon) { j->is_key = false; j->vlen = 0; }
            else { j->is_key = true; j->klen = 0; }
            break;
        case ':': j->after_colon = true; j->vlen = 0; break;
        case '{':
            if (!j->base) j->base = 1;
            j->depth++;
            if (j->depth == j->base) memset(&j->o, 0, sizeof j->o);
            j->after_colon = false;
            break;
        case '[':
            if (!j->base) j->base = 2;
            j->depth++;
            j->after_colon = false;
            break;
        case '}':
            scalar_end(j);
            if (j->depth == j->base) obj_end(j);
            if (j->depth) j->depth--;
            break;
        case ']':
            scalar_end(j);
            if (j->depth) j->depth--;
            break;
        case ',':
            scalar_end(j);
            break;
        case ' ': case '\t': case '\r': case '\n':
            if (j->in_val_scalar) scalar_end(j);
            break;
        default:
            if (j->after_colon) {
                if (!j->in_val_scalar) { j->in_val_scalar = true; j->vlen = 0; }
                if (j->vlen < sizeof j->val - 1) j->val[j->vlen++] = (char)c;
            }
            break;
        }
    }
}
