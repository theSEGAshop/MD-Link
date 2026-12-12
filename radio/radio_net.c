/* radio_net.c - the Mega Drive Media Centre's radio on the Neo-Pool-MD adapter: the network side (core 0).
 * TSS Studios.
 *
 * Plain HTTP over lwIP's raw API (polled, NO_SYS, like the rest of the adapter): one connection for the
 * station's stream (Shoutcast / Icecast, MP3, ICY titles) and one for the station directory
 * (radio-browser.info, a free directory of internet radio stations). The console asks for lists and stations
 * with up-messages (common/mdmc_proto.h); the answers go back as down-messages. */
#include <string.h>
#include <stdio.h>
#include "pico/stdlib.h"
#include "lwip/tcp.h"
#include "lwip/dns.h"
#include "lwip/pbuf.h"
#include "radio_pico.h"
#include "radio_link.h"
#include "http_parse.h"
#include "rb_json.h"
#include "rss_net.h"
#if MDMC_HAS_RADIO
#include "radio_dsp.h"
#endif

extern volatile uint8_t pcm_flush_req;

#define UA "MDMC/1.0 (Mega Drive Media Centre; TSS Studios)"
static const char *const servers[] = { "de1.api.radio-browser.info", "de2.api.radio-browser.info",
                                       "nl1.api.radio-browser.info", "at1.api.radio-browser.info",
                                       "fi1.api.radio-browser.info", "all.api.radio-browser.info" };
#define N_SERVERS (int)(sizeof servers / sizeof servers[0])
static int srv;                                      /* the directory server that answered last */

/* ---------------- what core 0's main loop tells us ---------------- */
static volatile rnet_wifi_t wifi_st = RNET_NOCFG;
static char w_ssid[34], w_ip[20], w_fw[24];

void radio_net_wifi(rnet_wifi_t w, const char *ssid, const char *ip, const char *fw)
{
    wifi_st = w;
    if (ssid) { strncpy(w_ssid, ssid, sizeof w_ssid - 1); }
    if (ip) { strncpy(w_ip, ip, sizeof w_ip - 1); }
    if (fw) { strncpy(w_fw, fw, sizeof w_fw - 1); }
}

bool radio_wifi_up(void) { return wifi_st == RNET_WIFI_UP; }

void radio_state_from_core0(void)
{
#if !MDMC_HAS_RADIO
    rlk.state = MDMC_ST_NORADIO;
#else
    rlk.state = wifi_st == RNET_NOCFG ? MDMC_ST_NOCFG : wifi_st == RNET_WIFI_DOWN ? MDMC_ST_WIFI : MDMC_ST_READY;
#endif
    rlk.detail = 0;
}

/* ---------------- one HTTP connection ---------------- */
enum { HC_IDLE, HC_DNS, HC_CONN, HC_OPEN, HC_DONE, HC_FAIL };
typedef struct {
    struct tcp_pcb *pcb;
    http_parse_t hp;
    char host[64]; uint16_t port; char path[256];
    ip_addr_t ip;
    uint8_t st, which;
    uint16_t gen;
    uint32_t t_start, t_last;                        /* ms */
    struct pbuf *held; uint16_t held_off;            /* stream: what mp3q had no room for yet */
} hconn_t;
static hconn_t sc, dc;                               /* stream, directory */

static void hc_close(hconn_t *c)
{
    if (c->pcb) {
        tcp_arg(c->pcb, NULL); tcp_recv(c->pcb, NULL); tcp_err(c->pcb, NULL); tcp_sent(c->pcb, NULL);
        if (tcp_close(c->pcb) != ERR_OK) tcp_abort(c->pcb);
        c->pcb = NULL;
    }
    if (c->held) { pbuf_free(c->held); c->held = NULL; c->held_off = 0; }
}

static void feed(hconn_t *c, const uint8_t *p, uint32_t n) { c->t_last = to_ms_since_boot(get_absolute_time()); http_parse_feed(&c->hp, p, n); }

/* the stream: what happened to the connection, for the log */
static uint32_t s_raw;                               /* bytes in from the station, headers and all */
static int s_end_err;                                /* lwIP's error if it ended in on_err, 1 = the station closed it */

/* the stream: pass on what has arrived, as far as mp3q has room, and tell lwIP at once so the station can send more */
static void stream_drain(void)
{
    if (!sc.held) return;
    uint32_t room = 1u << 20;
#if MDMC_HAS_RADIO
    room = mp3q_room();
#endif
    static uint8_t tmp[512];
    uint32_t used = 0;
    while (sc.held && room) {
        uint16_t k = (uint16_t)(sc.held->tot_len - sc.held_off);
        if (k > sizeof tmp) k = sizeof tmp;
        if (k > room) k = (uint16_t)room;
        k = pbuf_copy_partial(sc.held, tmp, k, sc.held_off);
        if (!k) { pbuf_free(sc.held); sc.held = NULL; sc.held_off = 0; break; }
        feed(&sc, tmp, k);
        sc.held_off = (uint16_t)(sc.held_off + k); used += k; room -= k;
        if (sc.held_off >= sc.held->tot_len) { pbuf_free(sc.held); sc.held = NULL; sc.held_off = 0; }
        if (sc.st == HC_IDLE) break;
    }
    if (used && sc.pcb) tcp_recved(sc.pcb, (u16_t)used);
}

static err_t on_recv(void *arg, struct tcp_pcb *pcb, struct pbuf *p, err_t err)
{
    hconn_t *c = (hconn_t *)arg;
    if (!c) { if (p) pbuf_free(p); return ERR_OK; }
    if (!p || err != ERR_OK) {                       /* the other end has finished */
        if (p) pbuf_free(p);
        if (c->which == 0) { s_end_err = 1; printf("MDMC: the station closed the connection after %lu bytes, %lu ms\n", (unsigned long)s_raw, (unsigned long)(to_ms_since_boot(get_absolute_time()) - c->t_start)); }
        c->st = HC_DONE;
        tcp_arg(pcb, NULL); tcp_recv(pcb, NULL); tcp_err(pcb, NULL);
        if (tcp_close(pcb) != ERR_OK) tcp_abort(pcb);
        c->pcb = NULL;
        return ERR_OK;
    }
    if (c->which == 0) {                             /* stream: straight on to mp3q; what has no room yet waits */
        s_raw += p->tot_len;
        if (c->held) pbuf_cat(c->held, p); else { c->held = p; c->held_off = 0; }
        stream_drain();
        return ERR_OK;
    }
    static uint8_t tmp[256];
    for (uint16_t off = 0; off < p->tot_len;) {
        const uint16_t k = pbuf_copy_partial(p, tmp, sizeof tmp, off);
        if (!k) break;
        feed(c, tmp, k);
        off = (uint16_t)(off + k);
    }
    tcp_recved(pcb, p->tot_len);
    pbuf_free(p);
    return ERR_OK;
}

static void on_err(void *arg, err_t err)
{
    hconn_t *c = (hconn_t *)arg;
    if (!c) return;
    if (c->which == 0) { s_end_err = err; printf("MDMC: the stream connection failed, lwIP error %d, after %lu bytes, %lu ms\n", (int)err, (unsigned long)s_raw, (unsigned long)(to_ms_since_boot(get_absolute_time()) - c->t_start)); }
    c->pcb = NULL;                                   /* lwIP has freed it already */
    c->st = c->hp.headers_done ? HC_DONE : HC_FAIL;
}

static err_t on_connected(void *arg, struct tcp_pcb *pcb, err_t err)
{
    hconn_t *c = (hconn_t *)arg;
    if (!c || err != ERR_OK) { if (c) c->st = HC_FAIL; return ERR_OK; }
    static char req[480];
    const int n = snprintf(req, sizeof req,
        "GET %s HTTP/1.0\r\nHost: %s\r\nUser-Agent: " UA "\r\n%sAccept: */*\r\nConnection: close\r\n\r\n",
        c->path, c->host, c->which == 0 ? "Icy-MetaData: 1\r\n" : "");
    if (n <= 0 || n >= (int)sizeof req || tcp_write(pcb, req, (u16_t)n, TCP_WRITE_FLAG_COPY) != ERR_OK) { c->st = HC_FAIL; return ERR_OK; }
    tcp_output(pcb);
    c->st = HC_OPEN;
    c->t_last = to_ms_since_boot(get_absolute_time());
    return ERR_OK;
}

static void hc_connect_ip(hconn_t *c)
{
    c->pcb = tcp_new_ip_type(IPADDR_TYPE_ANY);
    if (!c->pcb) { c->st = HC_FAIL; return; }
    tcp_arg(c->pcb, c);
    tcp_recv(c->pcb, on_recv);
    tcp_err(c->pcb, on_err);
    c->st = HC_CONN;
    if (tcp_connect(c->pcb, &c->ip, c->port, on_connected) != ERR_OK) { hc_close(c); c->st = HC_FAIL; }
}

static void on_dns(const char *name, const ip_addr_t *ip, void *arg)
{
    (void)name;
    const uint32_t a = (uint32_t)(uintptr_t)arg;
    hconn_t *c = (a & 1) ? &dc : &sc;
    if (c->st != HC_DNS || c->gen != (uint16_t)(a >> 1)) return;    /* an old request */
    if (!ip) { c->st = HC_FAIL; return; }
    c->ip = *ip;
    hc_connect_ip(c);
}

static void hc_start(hconn_t *c, uint8_t which, const char *host, uint16_t port, const char *path,
                     void (*body)(void *, const uint8_t *, uint32_t), void (*title)(void *, const char *))
{
    hc_close(c);
    c->which = which;
    c->gen++;
    strncpy(c->host, host, sizeof c->host - 1); c->host[sizeof c->host - 1] = 0;
    strncpy(c->path, path, sizeof c->path - 1); c->path[sizeof c->path - 1] = 0;
    c->port = port;
    http_parse_init(&c->hp, body, title, c);
    c->t_start = c->t_last = to_ms_since_boot(get_absolute_time());
    c->st = HC_DNS;
    const err_t e = dns_gethostbyname(c->host, &c->ip, on_dns, (void *)(uintptr_t)(((uint32_t)c->gen << 1) | which));
    if (e == ERR_OK) hc_connect_ip(c);
    else if (e != ERR_INPROGRESS) c->st = HC_FAIL;
}

/* ---------------- text for the console ---------------- */
static void fold_text(char *d, size_t n, const char *s)       /* UTF-8 (or Latin-1) to plain ASCII */
{
    size_t k = 0;
    const uint8_t *p = (const uint8_t *)s;
    while (*p && k < n - 1) {
        uint32_t cp = *p++;
        if (cp >= 0xC0 && cp < 0xE0 && (*p & 0xC0) == 0x80) cp = ((cp & 0x1F) << 6) | (*p++ & 0x3F);
        else if (cp >= 0xE0 && cp < 0xF0 && (p[0] & 0xC0) == 0x80 && (p[1] & 0xC0) == 0x80) { cp = ((cp & 0x0F) << 12) | ((p[0] & 0x3F) << 6) | (p[1] & 0x3F); p += 2; }
        else if (cp >= 0xF0 && (p[0] & 0xC0) == 0x80) { while ((*p & 0xC0) == 0x80) p++; continue; }
        const char c = rb_fold(cp);
        if (c && !(c == ' ' && (k == 0 || d[k - 1] == ' '))) d[k++] = c;
    }
    while (k && d[k - 1] == ' ') k--;
    d[k] = 0;
}

static void say_error(uint8_t code, const char *text)
{
    const uint8_t pre[1] = { code };
    rlk_down_text(MDMC_DN_ERROR, pre, 1, text);
}

/* ---------------- the station list (the last page asked for) ---------------- */
typedef struct { char name[RB_NAME]; char url[RB_URL]; char uuid[RB_UUID]; char cc[4]; int32_t kbps, count; } entry_t;
static entry_t list[MDMC_PAGE];
static uint8_t list_n, list_kind, list_page, q_kind, q_page;
static char q_arg[48];
static uint8_t dir_try;
static rb_json_t js;
enum { DQ_NONE, DQ_LIST, DQ_URL };
static uint8_t dq;                                   /* what the directory connection is doing */
static char url_uuid[RB_UUID], url_fallback[RB_URL], url_name[RB_NAME];
static bool url_found;

static bool station_ok(const rb_obj_t *o)
{
    if (o->hls || o->https || strncmp(o->url, "http://", 7) != 0) return false;
    if (o->codec[0] && !strstr(o->codec, "MP3") && !strstr(o->codec, "mp3")) return false;
    return true;
}

static void start_stream(const char *url, const char *name);

static void on_obj(void *ctx, const rb_obj_t *o)
{
    (void)ctx;
    if (dq == DQ_URL) {
        if (o->url[0] && !url_found) {
            url_found = true;
            if (o->name[0]) { strncpy(url_name, o->name, sizeof url_name - 1); }
            strncpy(url_fallback, o->url, sizeof url_fallback - 1);       /* url_resolved (https ones are refused by stream_open) */
        }
        return;
    }
    if (list_n >= MDMC_PAGE) return;
    entry_t *e = &list[list_n];
    memset(e, 0, sizeof *e);
    if (q_kind == MDMC_LIST_TAGS || q_kind == MDMC_LIST_COUNTRIES) {
        if (!o->name[0] || (q_kind == MDMC_LIST_COUNTRIES && !o->cc[0])) return;
    } else if (!station_ok(o)) return;
    strncpy(e->name, o->name, sizeof e->name - 1);
    strncpy(e->url, o->url, sizeof e->url - 1);
    strncpy(e->uuid, o->uuid, sizeof e->uuid - 1);
    strncpy(e->cc, o->cc, sizeof e->cc - 1);
    e->kbps = o->bitrate; e->count = o->count;
    list_n++;
}

static void dir_body(void *ctx, const uint8_t *p, uint32_t n) { (void)ctx; if (((hconn_t *)ctx)->hp.status == 200) rb_json_feed(&js, p, n); }

static void urlenc(char *d, size_t n, const char *s)
{
    static const char hex[] = "0123456789ABCDEF";
    size_t k = 0;
    for (; *s && k + 4 < n; s++) {
        const uint8_t c = (uint8_t)*s;
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.') d[k++] = (char)c;
        else { d[k++] = '%'; d[k++] = hex[c >> 4]; d[k++] = hex[c & 15]; }
    }
    d[k] = 0;
}

static void dir_request(void)
{
    char path[256], a[100];
    const unsigned off = (unsigned)q_page * MDMC_PAGE;
    urlenc(a, sizeof a, q_arg);
    const char *flt = "codec=MP3&is_https=false&hidebroken=true&order=clickcount&reverse=true";
    switch (q_kind) {
    case MDMC_LIST_TAGS: snprintf(path, sizeof path, "/json/tags?order=stationcount&reverse=true&hidebroken=true&limit=%d&offset=%u", MDMC_PAGE, off); break;
    case MDMC_LIST_COUNTRIES: snprintf(path, sizeof path, "/json/countries?order=stationcount&reverse=true&hidebroken=true&limit=%d&offset=%u", MDMC_PAGE, off); break;
    case MDMC_LIST_BYTAG: snprintf(path, sizeof path, "/json/stations/search?tag=%s&tagExact=true&%s&limit=%d&offset=%u", a, flt, MDMC_PAGE, off); break;
    case MDMC_LIST_BYCOUNTRY: snprintf(path, sizeof path, "/json/stations/search?countrycode=%s&%s&limit=%d&offset=%u", a, flt, MDMC_PAGE, off); break;
    case MDMC_LIST_SEARCH: snprintf(path, sizeof path, "/json/stations/search?name=%s&%s&limit=%d&offset=%u", a, flt, MDMC_PAGE, off); break;
    default: snprintf(path, sizeof path, "/json/stations/search?%s&limit=%d&offset=%u", flt, MDMC_PAGE, off); break;
    }
    if (dq == DQ_URL) snprintf(path, sizeof path, "/json/stations/byuuid?uuids=%s", url_uuid);
    rb_json_init(&js, on_obj, NULL);
    list_n = 0;
    hc_start(&dc, 1, servers[(srv + dir_try) % N_SERVERS], 80, path, dir_body, NULL);
}

static void send_list(void)
{
    rlk_down_clear();
    const uint8_t h[4] = { q_kind, q_page, list_n, (uint8_t)(list_n == MDMC_PAGE) };
    rlk_down_put(MDMC_DN_LIST, h, 4);
    for (uint8_t i = 0; i < list_n; i++) {
        const entry_t *e = &list[i];
        char t[96], nm[RB_NAME];
        fold_text(nm, sizeof nm, e->name);
        if (q_kind == MDMC_LIST_TAGS || q_kind == MDMC_LIST_COUNTRIES) snprintf(t, sizeof t, "%s|%ld", nm, (long)e->count);
        else snprintf(t, sizeof t, "%s", nm);
        const int32_t kb = e->kbps / 8;
        const uint8_t pre[4] = { i, (uint8_t)(kb > 255 ? 255 : kb < 0 ? 0 : kb), (uint8_t)(e->cc[0] ? e->cc[0] : ' '), (uint8_t)(e->cc[1] ? e->cc[1] : ' ') };
        rlk_down_text(MDMC_DN_ENTRY, pre, 4, t);     /* a page is ~600 bytes: the 2 KB queue has room once cleared */
    }
    list_kind = q_kind; list_page = q_page;
}

static void dir_poll(uint32_t now)
{
    if (dq == DQ_NONE) return;
    const bool timeout = (dc.st == HC_DNS || dc.st == HC_CONN || dc.st == HC_OPEN) && now - dc.t_last > 8000;
    const bool failed = dc.st == HC_FAIL || timeout || (dc.hp.headers_done && dc.hp.status != 200) || dc.hp.failed;
    if (failed) {
        hc_close(&dc);
        if (++dir_try < N_SERVERS) { dir_request(); return; }
        if (dq == DQ_URL) {                         /* no directory: play the address we had anyway */
            dq = DQ_NONE;
            if (url_fallback[0]) start_stream(url_fallback, url_name);
            else { rlk.state = MDMC_ST_ERROR; rlk.detail = MDMC_ERR_DIR; say_error(MDMC_ERR_DIR, "STATION DIRECTORY NOT ANSWERING"); }
            return;
        }
        dq = DQ_NONE;
        list_n = 0;
        say_error(MDMC_ERR_DIR, "STATION DIRECTORY NOT ANSWERING");
        send_list();
        return;
    }
    if (dc.st == HC_DONE) {
        hc_close(&dc);
        srv = (srv + dir_try) % N_SERVERS;           /* remember the one that worked */
        const uint8_t was = dq;
        dq = DQ_NONE;
        if (was == DQ_URL) {
            if (url_fallback[0]) start_stream(url_fallback, url_name);
            else { rlk.state = MDMC_ST_ERROR; rlk.detail = MDMC_ERR_HTTPS; say_error(MDMC_ERR_HTTPS, "THIS STATION ONLY OFFERS HTTPS"); }
        } else send_list();
    }
}

static void query(uint8_t kind, uint8_t page, const char *arg)
{
    q_kind = kind; q_page = page;
    strncpy(q_arg, arg ? arg : "", sizeof q_arg - 1); q_arg[sizeof q_arg - 1] = 0;
    dq = DQ_LIST;
    dir_try = 0;
    dir_request();
}

/* ---------------- the stream ---------------- */
enum { SS_IDLE, SS_RESET, SS_OPEN, SS_RETRY };
static uint8_t ss, redirects, retries;
static char s_url[RB_URL], s_name[RB_NAME];
static uint32_t s_retry_at, s_bytes;
static bool s_checked, s_playlist;
static char pl_buf[1024]; static uint16_t pl_n;

static void stream_title(void *ctx, const char *t)
{
    (void)ctx;
    char f[100];
    fold_text(f, sizeof f, t);
    rlk_down_text(MDMC_DN_TITLE, 0, 0, f);
}

static void stream_body(void *ctx, const uint8_t *p, uint32_t n)
{
    (void)ctx;
    if (!s_bytes && !s_playlist && n >= 4 && (!memcmp(p, "[pla", 4) || !memcmp(p, "#EXT", 4) || !memcmp(p, "http", 4) || !memcmp(p, "[Pla", 4) || !memcmp(p, "<?xm", 4))) {
        s_playlist = true;
        printf("MDMC: the stream is a playlist (by its contents)\n");
    }
    if (s_playlist) { while (n-- && pl_n < sizeof pl_buf - 1) pl_buf[pl_n++] = (char)*p++; return; }
#if MDMC_HAS_RADIO
    mp3q_put(p, n);
#endif
    s_bytes += n;
}

static void stream_open(void)
{
    char host[64], path[256];
    uint16_t port;
    if (!http_split_url(s_url, host, sizeof host, &port, path, sizeof path)) {
        rlk.state = MDMC_ST_ERROR;
        rlk.detail = strncmp(s_url, "https:", 6) == 0 ? MDMC_ERR_HTTPS : MDMC_ERR_HTTP;
        say_error(rlk.detail, rlk.detail == MDMC_ERR_HTTPS ? "THIS STATION ONLY OFFERS HTTPS" : "BAD STATION ADDRESS");
        ss = SS_IDLE;
        return;
    }
    s_checked = false; s_playlist = false; pl_n = 0; s_bytes = 0; s_raw = 0; s_end_err = 0;
    hc_start(&sc, 0, host, port, path, stream_body, stream_title);
    rlk.state = MDMC_ST_CONNECT; rlk.detail = 0;
    ss = SS_OPEN;
}

static void stream_stop(void)
{
    hc_close(&sc);
    sc.st = HC_IDLE;
#if MDMC_HAS_RADIO
    dsp.reset_req = 1;
#endif
    pcm_flush_req = 1;
    ss = SS_IDLE;
}

static void start_stream(const char *url, const char *name)
{
    stream_stop();
    strncpy(s_url, url, sizeof s_url - 1); s_url[sizeof s_url - 1] = 0;
    strncpy(s_name, name ? name : "", sizeof s_name - 1); s_name[sizeof s_name - 1] = 0;
    char f[RB_NAME];
    fold_text(f, sizeof f, s_name);
    if (f[0]) rlk_down_text(MDMC_DN_STATION, 0, 0, f);
    redirects = 0; retries = 0;
    rlk.state = MDMC_ST_CONNECT; rlk.detail = 0;
    ss = SS_RESET;
}

static void play_entry(uint8_t i)
{
    if (i >= list_n || list_kind == MDMC_LIST_TAGS || list_kind == MDMC_LIST_COUNTRIES) return;
    const entry_t *e = &list[i];
    printf("MDMC: play \"%s\" %s\n", e->name, e->url);
    start_stream(e->url, e->name);                   /* url_resolved: the stream itself */
}

static void stream_fail(uint8_t code, const char *text)
{
    printf("MDMC: station error %u \"%s\" (status %d, type \"%s\", %lu raw / %lu audio bytes, end %d, %lu frames decoded, retry %u)\n", code, text, sc.hp.status, sc.hp.ctype,
           (unsigned long)s_raw, (unsigned long)s_bytes, s_end_err,
#if MDMC_HAS_RADIO
           (unsigned long)dsp.frames,
#else
           0ul,
#endif
           retries);
    hc_close(&sc);
    sc.st = HC_IDLE;
    if ((code == MDMC_ERR_LOST || code == MDMC_ERR_CONNECT || code == MDMC_ERR_DNS) && retries < 3) {
        retries++;
        rlk.state = MDMC_ST_CONNECT;
        s_retry_at = to_ms_since_boot(get_absolute_time()) + 2000u * retries;
        ss = SS_RETRY;
        return;
    }
    rlk.state = MDMC_ST_ERROR; rlk.detail = code;
    /* the reason, then what had happened so far: KB in from the station / MP3 frames decoded */
    char t[48];
    if (!s_bytes) snprintf(t, sizeof t, "%s", text);
    else
#if MDMC_HAS_RADIO
        snprintf(t, sizeof t, "%.24s %luK/%luF", text, (unsigned long)(s_bytes >> 10), (unsigned long)dsp.frames);
#else
        snprintf(t, sizeof t, "%.24s %luK", text, (unsigned long)(s_bytes >> 10));
#endif
    say_error(code, t);
    ss = SS_IDLE;
}

static void stream_log(uint32_t now)
{
    static uint32_t next;
    if ((int32_t)(now - next) < 0) return;
    next = now + 2000;
#if MDMC_HAS_RADIO
    static uint32_t last_audio, last_cmds;
    const uint32_t a = rlk.audio_bytes, c = rlk.commands;
    printf("MDMC: st %u ss %u hc %u in %luK mp3q %lu pcm %lu frames %lu err %lu starved %lu ready %u | console took %lu B/s in %lu frames/s, link: hellos %lu bad %lu resets %lu | adj %ld\n",
           rlk.state, ss, sc.st, (unsigned long)(s_bytes >> 10), (unsigned long)mp3q_fill(), (unsigned long)pcm_fill(),
           (unsigned long)dsp.frames, (unsigned long)dsp.errors, (unsigned long)dsp.starved, dsp.ready,
           (unsigned long)((a - last_audio) / 2), (unsigned long)((c - last_cmds) / 2),
           (unsigned long)rlk.hellos, (unsigned long)rlk.bad, (unsigned long)radio_link_resets, (long)dsp.adj_ppm);
    last_audio = a; last_cmds = c;
#endif
}

static void stream_poll(uint32_t now)
{
    if (ss != SS_IDLE) stream_log(now);
    switch (ss) {
    case SS_IDLE: return;
    case SS_RESET:
#if MDMC_HAS_RADIO
        if (dsp.reset_req) return;                    /* core 1 hasn't cleared the old station yet */
#endif
        stream_open();
        return;
    case SS_RETRY:
        if ((int32_t)(now - s_retry_at) >= 0) {
#if MDMC_HAS_RADIO
            dsp.reset_req = 1;
#endif
            pcm_flush_req = 1;
            ss = SS_RESET;
        }
        return;
    default: break;
    }
    stream_drain();                                  /* (what waited for room in mp3q) */
    http_parse_t *h = &sc.hp;
    if (h->headers_done && !s_checked) {
        s_checked = true;
        if ((h->status == 301 || h->status == 302 || h->status == 303 || h->status == 307 || h->status == 308) && h->location[0]) {
            if (strncmp(h->location, "https:", 6) == 0) { stream_fail(MDMC_ERR_HTTPS, "THIS STATION ONLY OFFERS HTTPS"); return; }
            if (++redirects > 4) { stream_fail(MDMC_ERR_HTTP, "TOO MANY REDIRECTS"); return; }
            strncpy(s_url, h->location, sizeof s_url - 1);
            hc_close(&sc);
            stream_open();
            return;
        }
        if (h->status != 200) { char t[40]; snprintf(t, sizeof t, "STATION SAID %d", h->status); stream_fail(MDMC_ERR_HTTP, t); return; }
        const char *ct = h->ctype;
        if (strstr(ct, "mpegurl") || strstr(ct, "scpls") || strstr(ct, "x-pls")) s_playlist = true;
        else if (ct[0] && !strstr(ct, "mpeg") && !strstr(ct, "mp3") && !strstr(ct, "octet")) {
            char t[64]; snprintf(t, sizeof t, "NOT MP3 (%s)", ct);
            for (char *q = t; *q; q++) if (*q >= 'a' && *q <= 'z') *q = (char)(*q - 32);
            stream_fail(MDMC_ERR_FORMAT, t); return;
        }
        if (!s_name[0] && h->icy_name[0]) { char f[RB_NAME]; fold_text(f, sizeof f, h->icy_name); rlk_down_text(MDMC_DN_STATION, 0, 0, f); strncpy(s_name, h->icy_name, sizeof s_name - 1); }
        if (!s_playlist) rlk.state = MDMC_ST_BUFFER;
        printf("MDMC: %s:%u%s -> HTTP %d, type \"%s\", metaint %lu%s\n", sc.host, sc.port, sc.path, h->status, h->ctype, (unsigned long)h->metaint, s_playlist ? " (playlist)" : "");
    }
    if (s_playlist && (sc.st == HC_DONE || sc.st == HC_FAIL || pl_n >= sizeof pl_buf - 1)) {
        pl_buf[pl_n] = 0;
        char *u = strstr(pl_buf, "http://");
        if (!u) { stream_fail(strstr(pl_buf, "https://") ? MDMC_ERR_HTTPS : MDMC_ERR_FORMAT, "NO PLAYABLE ADDRESS IN THE PLAYLIST"); return; }
        size_t k = 0;
        while (u[k] && u[k] != '\r' && u[k] != '\n' && u[k] != ' ' && k < sizeof s_url - 1) k++;
        u[k] = 0;
        if (++redirects > 4) { stream_fail(MDMC_ERR_HTTP, "TOO MANY REDIRECTS"); return; }
        strncpy(s_url, u, sizeof s_url - 1);
        hc_close(&sc);
        stream_open();
        return;
    }
#if MDMC_HAS_RADIO
    if (dsp.bad_format) { stream_fail(MDMC_ERR_FORMAT, "NOT AN MP3 STREAM"); return; }
    if (rlk.state == MDMC_ST_BUFFER && dsp.ready) {
        rlk.state = MDMC_ST_PLAY; retries = 0;
        printf("MDMC: playing: %lu Hz, %lu channel(s), %lu kbps, to the console at %lu Hz\n", (unsigned long)dsp.hz, (unsigned long)dsp.channels, (unsigned long)dsp.kbps, (unsigned long)dsp.out_hz);
    }
#endif
    if (sc.st == HC_FAIL) { stream_fail(sc.hp.headers_done ? MDMC_ERR_LOST : MDMC_ERR_CONNECT, "CAN'T REACH THE STATION"); return; }
    if (sc.st == HC_DONE && !sc.held) { stream_fail(MDMC_ERR_LOST, "STATION STOPPED SENDING"); return; }
    if ((sc.st == HC_DNS || sc.st == HC_CONN || sc.st == HC_OPEN) && !sc.held && now - sc.t_last > 12000) {
        stream_fail(sc.hp.headers_done ? MDMC_ERR_LOST : MDMC_ERR_CONNECT, "STATION STOPPED SENDING");
    }
}

/* ---------------- each pass of core 0's loop ---------------- */
static bool active;

void radio_net_poll(uint32_t now)
{
    if (!radio_mode) {
        if (active) { hc_close(&sc); hc_close(&dc); sc.st = dc.st = HC_IDLE; ss = SS_IDLE; dq = DQ_NONE; active = false; }
        return;
    }
    if (!active) { active = true; ss = SS_IDLE; dq = DQ_NONE; list_n = 0; }
#if !MDMC_HAS_RADIO
    uint8_t t0, p0[256];
    while (rlk_up_get(&t0, p0) >= 0) { if (t0 != MDMC_UP_INFO) say_error(0, "THIS ADAPTER IS A PICO W: RADIO NEEDS A PICO 2 W"); }
    rlk.state = MDMC_ST_NORADIO;
    return;
#else
    /* the Wi-Fi as the console should see it, while nothing else is going on */
    if (ss == SS_IDLE && (rlk.state <= MDMC_ST_READY)) radio_state_from_core0();
    uint8_t type, p[256];
    int n;
    while ((n = rlk_up_get(&type, p)) >= 0) {
        p[n] = 0;
        switch (type) {
        case MDMC_UP_RSSDESC:
            if (n >= 1) rss_desc(p[0]);
            break;
        case MDMC_UP_QUERY:
            if (n >= 2 && p[0] >= MDMC_LIST_RSS_CATS) { rss_query(p[0], p[1], (const char *)&p[2], wifi_st == RNET_WIFI_UP); break; }
            if (n >= 2) { if (wifi_st == RNET_WIFI_UP) query(p[0], p[1], (const char *)&p[2]); else { list_n = 0; q_kind = p[0]; q_page = p[1]; send_list(); } }
            break;
        case MDMC_UP_PLAY:
            if (n >= 1 && wifi_st == RNET_WIFI_UP) play_entry(p[0]);
            break;
        case MDMC_UP_PLAYUUID:
            if (n >= 8 && wifi_st == RNET_WIFI_UP) {
                strncpy(url_uuid, (const char *)p, sizeof url_uuid - 1); url_uuid[sizeof url_uuid - 1] = 0;
                url_fallback[0] = 0; url_name[0] = 0; url_found = false;
                stream_stop(); rlk.state = MDMC_ST_CONNECT;
                dq = DQ_URL; dir_try = 0; dir_request();
            }
            break;
        case MDMC_UP_STOP:
            stream_stop();
            if (dq == DQ_URL) { hc_close(&dc); dq = DQ_NONE; }
            radio_state_from_core0();
            break;
        case MDMC_UP_GETUUID:
            if (n >= 1 && p[0] < list_n) { const uint8_t pre[1] = { p[0] }; rlk_down_text(MDMC_DN_UUID, pre, 1, list[p[0]].uuid); }
            break;
        case MDMC_UP_STATS:
            if (n >= 18) {
                uint16_t w[10] = { 0 };
                for (int i = 0; i < 10 && 2 * i + 1 < n; i++) w[i] = (uint16_t)(p[2 * i] << 8 | p[2 * i + 1]);
                printf("MDMC: console: %u frames, link tried %u, good %u | underruns %u (all time) | link errors: no answer %u, no data %u, no end %u, bad header %u | lowest buffer %u | damaged audio dropped %u (all time)\n",
                       w[0], w[1], w[2], w[3], w[4], w[5], w[6], w[7], w[8] == 0xFFFF ? 0 : w[8], w[9]);
            }
            break;
        case MDMC_UP_INFO: {
            char t[96];
            snprintf(t, sizeof t, "%s|%s|%s", w_ssid, wifi_st == RNET_WIFI_UP ? w_ip : "-", w_fw);
            rlk_down_text(MDMC_DN_INFO, 0, 0, t);
            break;
        }
        default: break;
        }
    }
    if (wifi_st != RNET_WIFI_UP && ss != SS_IDLE) { stream_stop(); radio_state_from_core0(); }
    dir_poll(now);
    stream_poll(now);
    rss_poll(now);
#endif
}
