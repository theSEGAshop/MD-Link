/* rss_net.c - RSS feeds for the Mega Drive Media Centre (TSS Studios).
 * Sources: Feedspot (topics -> feeds, from its topic pages), Google News (topics, headline search), BBC (feeds).
 * One HTTP(S) connection at a time through lwIP's altcp (TLS by mbedTLS, no certificate check), redirects
 * followed; the body goes through a small streaming parser: Feedspot pages (data-site="feed" ... alt="name") or
 * RSS / Atom (<item>/<entry>: <title>, <description>/<summary>). Lists go back as MDMC_DN_LIST pages. */
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include "pico/stdlib.h"
#include "lwip/altcp.h"
#include "lwip/altcp_tcp.h"
#include "lwip/altcp_tls.h"
#include "lwip/dns.h"
#include "mbedtls/ssl.h"
#include "radio_link.h"
#include "http_parse.h"
#include "rb_json.h"
#include "rss_net.h"

#define UA "Mozilla/5.0 (MDMC; Mega Drive Media Centre; TSS Studios)"
#define NMAX 60
#define FS_MAX 30                       /* Feedspot: the first 30 feeds of a topic (its pages are ~600 KB: stop early) */
typedef struct { char t[112]; char d[200]; } item_t;   /* items: title, summary; feeds: name, address */
static item_t it[NMAX];
static uint8_t nit, it_is_feeds;
static char cur_feed[200], feed_name[64];
static uint8_t q_kind, q_page, q_src, busy;
static char q_arg[48];

/* ---------------- fixed lists ---------------- */
static const char *const fs_topics[] = { "UK NEWS|uk_news", "WORLD NEWS|world_news", "TECH NEWS|tech_news", "VIDEO GAMES|video_game",
    "RETRO GAMING|retro_gaming", "SEGA|sega", "NINTENDO|nintendo", "PLAYSTATION|playstation", "XBOX|xbox", "SCIENCE|science",
    "SPACE|space", "ASTRONOMY|astronomy", "SOCCER|soccer", "CRICKET|cricket", "RUGBY|rugby", "TENNIS|tennis", "GOLF|golf",
    "BOXING|boxing", "MUSIC|music", "ROCK MUSIC|rock_music", "MOVIES|movie", "TV|tv", "ANIME|anime", "COMICS|comics",
    "PROGRAMMING|programming", "LINUX|linux", "RASPBERRY PI|raspberry_pi", "ELECTRONICS|electronics", "AI|ai", "BUSINESS|business",
    "FINANCE|finance", "POLITICS|political", "CARS|automobile", "HISTORY|history", "PHOTOGRAPHY|photography", "FOOD|food",
    "TRAVEL|travel", "ART|art", "DESIGN|design", "BOOKS|book_review", "WEATHER|weather", "SCOTLAND|scotland", "LONDON|london",
    "WALES|wales", "IRELAND|ireland" };
static const char *const g_topics[][2] = { { "TOP STORIES", "" }, { "WORLD", "WORLD" }, { "UK", "NATION" }, { "BUSINESS", "BUSINESS" },
    { "TECHNOLOGY", "TECHNOLOGY" }, { "ENTERTAINMENT", "ENTERTAINMENT" }, { "SPORT", "SPORTS" }, { "SCIENCE", "SCIENCE" }, { "HEALTH", "HEALTH" } };
static const char *const bbc[][2] = { { "TOP STORIES", "news" }, { "WORLD", "news/world" }, { "UK", "news/uk" }, { "BUSINESS", "news/business" },
    { "POLITICS", "news/politics" }, { "TECHNOLOGY", "news/technology" }, { "SCIENCE", "news/science_and_environment" },
    { "HEALTH", "news/health" }, { "EDUCATION", "news/education" }, { "ENTERTAINMENT", "news/entertainment_and_arts" },
    { "ENGLAND", "news/england" }, { "SCOTLAND", "news/scotland" }, { "WALES", "news/wales" }, { "NORTHERN IRELAND", "news/northern_ireland" },
    { "EUROPE", "news/world/europe" }, { "US AND CANADA", "news/world/us_and_canada" }, { "SPORT", "sport" }, { "FOOTBALL", "sport/football" },
    { "FORMULA 1", "sport/formula1" }, { "CRICKET", "sport/cricket" }, { "RUGBY UNION", "sport/rugby-union" }, { "TENNIS", "sport/tennis" },
    { "GOLF", "sport/golf" }, { "BOXING", "sport/boxing" } };
#define NA(a) (sizeof a / sizeof a[0])
#define GN "&hl=en-GB&gl=GB&ceid=GB:en"

/* ---------------- text ---------------- */
static void fold(char *d, size_t n, const char *s)        /* UTF-8 to ASCII, tags out, spaces squeezed */
{
    size_t k = 0; int tag = 0;
    const uint8_t *p = (const uint8_t *)s;
    while (*p && k < n - 1) {
        uint32_t cp = *p++;
        if (cp == '<') { tag = 1; continue; }
        if (tag) { if (cp == '>') { tag = 0; cp = ' '; } else continue; }
        if (cp >= 0xC0 && cp < 0xE0 && (*p & 0xC0) == 0x80) cp = ((cp & 0x1F) << 6) | (*p++ & 0x3F);
        else if (cp >= 0xE0 && cp < 0xF0 && (p[0] & 0xC0) == 0x80 && (p[1] & 0xC0) == 0x80) { cp = ((cp & 0x0F) << 12) | ((p[0] & 0x3F) << 6) | (p[1] & 0x3F); p += 2; }
        else if (cp >= 0xF0) { while ((*p & 0xC0) == 0x80) p++; continue; }
        if (cp == 0x2018 || cp == 0x2019) cp = '\''; else if (cp == 0x201C || cp == 0x201D) cp = '"'; else if (cp == 0x2013 || cp == 0x2014) cp = '-';
        else if (cp == '\n' || cp == '\r' || cp == '\t' || cp == 0xA0) cp = ' ';
        char c = cp < 128 ? (char)cp : rb_fold(cp);
        if (c && !(c == ' ' && (k == 0 || d[k - 1] == ' '))) d[k++] = c;
    }
    while (k && d[k - 1] == ' ') k--;
    d[k] = 0;
}

static void entities(char *s)                            /* &amp; &lt; &gt; &quot; &apos; &#n; &#xh; in place */
{
    char *r = s, *w = s;
    while (*r) {
        if (*r == '&') {
            char *e = strchr(r, ';');
            if (e && e - r < 10) {
                uint32_t c = 0; const char *n = r + 1;
                if (!strncmp(n, "amp;", 4)) c = '&'; else if (!strncmp(n, "lt;", 3)) c = '<'; else if (!strncmp(n, "gt;", 3)) c = '>';
                else if (!strncmp(n, "quot;", 5)) c = '"'; else if (!strncmp(n, "apos;", 5)) c = '\''; else if (!strncmp(n, "nbsp;", 5)) c = ' ';
                else if (n[0] == '#') c = (n[1] == 'x' || n[1] == 'X') ? (uint32_t)strtoul(n + 2, 0, 16) : (uint32_t)strtoul(n + 1, 0, 10);
                if (c) {
                    if (c < 0x80) *w++ = (char)c;
                    else if (c < 0x800) { *w++ = (char)(0xC0 | (c >> 6)); *w++ = (char)(0x80 | (c & 63)); }
                    else { *w++ = (char)(0xE0 | (c >> 12)); *w++ = (char)(0x80 | ((c >> 6) & 63)); *w++ = (char)(0x80 | (c & 63)); }
                    r = e + 1; continue;
                }
            }
        }
        *w++ = *r++;
    }
    *w = 0;
}

static void clean(char *d, size_t n, char *raw) { entities(raw); entities(raw); fold(d, n, raw); }   /* (twice: &amp;lt; etc.) */

/* ---------------- the parser ---------------- */
enum { P_XML, P_FEEDSPOT };
static uint8_t pmode;
static char tag[24]; static uint8_t tl, intag, incdata, inslash;
static char buf[1024]; static uint16_t bl;
static uint8_t cap;                 /* 0 none, 1 title, 2 summary */
static uint8_t initem, got_t, chan_title;
static char raw_t[300], raw_d[600];
static char cdm[3];                 /* the last three characters (for "]]>") */
static uint16_t skip_n;             /* items before the page asked for (headline pages beyond NMAX aren't kept) */

static void item_done(void)
{
    if (nit >= NMAX) return;
    clean(it[nit].t, sizeof it[nit].t, raw_t);
    clean(it[nit].d, sizeof it[nit].d, raw_d);
    if (it[nit].t[0]) nit++;
    raw_t[0] = raw_d[0] = 0;
}

static void cap_add(char c)
{
    char *d = cap == 1 ? raw_t : raw_d; size_t n = cap == 1 ? sizeof raw_t : sizeof raw_d;
    size_t l = strlen(d);
    if (l < n - 1) { d[l] = c; d[l + 1] = 0; }
}

static void xml_tag(void)          /* a whole tag name in tag[] (after '<'; inslash: a closing tag) */
{
    const char *t = tag;
    if (!strcmp(t, "item") || !strcmp(t, "entry")) { if (inslash) { item_done(); initem = 0; } else { initem = 1; raw_t[0] = raw_d[0] = 0; } cap = 0; return; }
    if (!strcmp(t, "title")) {
        if (inslash) { if (!initem && !feed_name[0] && raw_t[0]) { clean(feed_name, sizeof feed_name, raw_t); raw_t[0] = 0; } cap = 0; }
        else { cap = 1; if (!initem) raw_t[0] = 0; }
        return;
    }
    if (initem && (!strcmp(t, "description") || !strcmp(t, "summary") || !strcmp(t, "content"))) { if (inslash) cap = 0; else if (!raw_d[0]) cap = 2; return; }
}

static void xml_feed(const uint8_t *p, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++) {
        const char c = (char)p[i];
        cdm[0] = cdm[1]; cdm[1] = cdm[2]; cdm[2] = c;
        if (incdata) { if (cdm[0] == ']' && cdm[1] == ']' && c == '>') { incdata = 0; if (cap) { char *d = cap == 1 ? raw_t : raw_d; size_t l = strlen(d); if (l >= 2) d[l - 2] = 0; } } else if (cap) cap_add(c); continue; }
        if (intag) {
            if (tl == 0 && c == '/') { inslash = 1; continue; }
            if (tl == 0 && c == '!') { intag = 2; continue; }
            if (intag == 2) { if (tl < 8) tag[tl++] = c; tag[tl] = 0; if (!strncmp(tag, "[CDATA[", 7)) { incdata = 1; intag = 0; } else if (c == '>') intag = 0; continue; }
            if (intag == 1 && (c == ' ' || c == '>' || c == '/' || c == '\t' || c == '\n')) { tag[tl] = 0; xml_tag(); intag = c == '>' ? 0 : 3; continue; }
            if (intag == 3) { if (c == '>') intag = 0; continue; }
            if (tl < sizeof tag - 1) { tag[tl++] = c; } else intag = 3;
            continue;
        }
        if (c == '<') { intag = 1; tl = 0; inslash = 0; tag[0] = 0; continue; }
        if (cap) cap_add(c);
    }
}

/* Feedspot's topic page: each feed has data-site="<address, %-encoded>" and then its picture's alt="<name>" */
static uint8_t fs_st; static char fs_url[200]; static uint16_t fs_n;
static void fs_feed(const uint8_t *p, uint32_t n)
{
    static const char k1[] = "data-site=\"", k2[] = "alt=\"";
    static uint8_t m;
    for (uint32_t i = 0; i < n; i++) {
        const char c = (char)p[i];
        if (fs_st == 0 || fs_st == 2) {
            const char *k = fs_st == 0 ? k1 : k2;
            if (c == k[m]) { if (!k[++m]) { m = 0; fs_st++; fs_n = 0; } } else m = c == k[0] ? 1 : 0;
        } else if (c == '"') {
            if (fs_st == 1) { fs_url[fs_n < sizeof fs_url ? fs_n : sizeof fs_url - 1] = 0; fs_st = 2; }
            else {
                buf[fs_n < sizeof buf ? fs_n : sizeof buf - 1] = 0; fs_st = 0;
                if (nit < FS_MAX) {    /* %-decode the address */
                    char *w = it[nit].d; const char *r = fs_url; size_t k = 0;
                    while (*r && k < sizeof it[nit].d - 1) { if (*r == '%' && r[1] && r[2]) { char h[3] = { r[1], r[2], 0 }; w[k++] = (char)strtoul(h, 0, 16); r += 3; } else w[k++] = *r++; }
                    w[k] = 0;
                    clean(it[nit].t, sizeof it[nit].t, buf);
                    if (it[nit].t[0] && it[nit].d[0]) nit++;
                }
            }
        } else if (fs_st == 1) { if (fs_n < sizeof fs_url - 1) fs_url[fs_n++] = c; }
        else if (fs_n < sizeof buf - 1) buf[fs_n++] = c;
    }
}

/* ---------------- the connection ---------------- */
static struct altcp_pcb *pcb;
static struct altcp_tls_config *tls_cfg;
static http_parse_t hp;
static char c_host[80], c_path[300], c_url[300];
static uint16_t c_port; static uint8_t c_tls, c_st, c_redir;   /* c_st: 0 idle, 1 dns, 2 conn, 3 open, 4 done, 5 fail */
static uint32_t c_t, c_bytes;
static ip_addr_t c_ip; static uint16_t c_gen;

static void body(void *ctx, const uint8_t *p, uint32_t n) { (void)ctx; if (hp.status != 200) return; c_bytes += n; if (pmode == P_FEEDSPOT) fs_feed(p, n); else xml_feed(p, n); }

static void c_close(void)
{
    if (pcb) { altcp_arg(pcb, 0); altcp_recv(pcb, 0); altcp_err(pcb, 0); if (altcp_close(pcb) != ERR_OK) altcp_abort(pcb); pcb = 0; }
}
static err_t on_recv(void *a, struct altcp_pcb *pc, struct pbuf *p, err_t e)
{
    (void)a;
    if (!p || e != ERR_OK) { if (p) pbuf_free(p); c_st = 4; altcp_arg(pc, 0); altcp_recv(pc, 0); altcp_err(pc, 0); if (altcp_close(pc) != ERR_OK) altcp_abort(pc); pcb = 0; return ERR_OK; }
    static uint8_t tmp[512];
    for (uint16_t off = 0; off < p->tot_len;) { const uint16_t k = pbuf_copy_partial(p, tmp, sizeof tmp, off); if (!k) break; http_parse_feed(&hp, tmp, k); off = (uint16_t)(off + k); }
    altcp_recved(pc, p->tot_len); pbuf_free(p);
    c_t = to_ms_since_boot(get_absolute_time());
    if (nit >= (pmode == P_FEEDSPOT ? FS_MAX : NMAX) || c_bytes > 900000) c_st = 4;         /* enough */
    return ERR_OK;
}
static void on_err(void *a, err_t e) { (void)a; (void)e; pcb = 0; c_st = hp.headers_done ? 4 : 5; }
static err_t on_conn(void *a, struct altcp_pcb *pc, err_t e)
{
    (void)a;
    if (e != ERR_OK) { c_st = 5; return ERR_OK; }
    static char req[600];
    const int n = snprintf(req, sizeof req, "GET %s HTTP/1.0\r\nHost: %s\r\nUser-Agent: " UA "\r\nAccept: */*\r\nConnection: close\r\n\r\n", c_path, c_host);
    if (n <= 0 || n >= (int)sizeof req || altcp_write(pc, req, (u16_t)n, TCP_WRITE_FLAG_COPY) != ERR_OK) { c_st = 5; return ERR_OK; }
    altcp_output(pc); c_st = 3; c_t = to_ms_since_boot(get_absolute_time());
    return ERR_OK;
}
static void c_connect(void)
{
    if (c_tls) { if (!tls_cfg) tls_cfg = altcp_tls_create_config_client(NULL, 0); pcb = tls_cfg ? altcp_tls_new(tls_cfg, IPADDR_TYPE_ANY) : 0; }
    else pcb = altcp_tcp_new_ip_type(IPADDR_TYPE_ANY);
    if (!pcb) { c_st = 5; return; }
    if (c_tls) mbedtls_ssl_set_hostname((mbedtls_ssl_context *)altcp_tls_context(pcb), c_host);    /* (SNI) */
    altcp_recv(pcb, on_recv); altcp_err(pcb, on_err);
    c_st = 2;
    if (altcp_connect(pcb, &c_ip, c_port, on_conn) != ERR_OK) { c_close(); c_st = 5; }
}
static void on_dns(const char *nm, const ip_addr_t *ip, void *arg)
{
    (void)nm;
    if (c_st != 1 || (uint16_t)(uintptr_t)arg != c_gen) return;
    if (!ip) { c_st = 5; return; }
    c_ip = *ip; c_connect();
}
static bool c_start(const char *url)               /* http:// or https:// */
{
    c_close();
    strncpy(c_url, url, sizeof c_url - 1); c_url[sizeof c_url - 1] = 0;
    const char *h = url;
    if (!strncmp(h, "https://", 8)) { c_tls = 1; c_port = 443; h += 8; }
    else if (!strncmp(h, "http://", 7)) { c_tls = 0; c_port = 80; h += 7; }
    else return false;
    size_t k = 0;
    while (*h && *h != '/' && *h != ':' && k < sizeof c_host - 1) c_host[k++] = *h++;
    c_host[k] = 0;
    if (*h == ':') { c_port = (uint16_t)strtoul(h + 1, (char **)&h, 10); }
    snprintf(c_path, sizeof c_path, "%s", *h ? h : "/");
    http_parse_init(&hp, body, NULL, NULL);
    c_bytes = 0; c_gen++; c_st = 1; c_t = to_ms_since_boot(get_absolute_time());
    const err_t e = dns_gethostbyname(c_host, &c_ip, on_dns, (void *)(uintptr_t)c_gen);
    if (e == ERR_OK) c_connect(); else if (e != ERR_INPROGRESS) c_st = 5;
    return true;
}

/* ---------------- answers ---------------- */
static void say(const char *t) { const uint8_t pre[1] = { MDMC_ERR_DIR }; rlk_down_text(MDMC_DN_ERROR, pre, 1, t); }

static uint8_t shown_page;
static void send_page(void)
{
    rlk_down_clear();
    shown_page = q_page;
    const unsigned first = (unsigned)q_page * MDMC_PAGE;
    unsigned total = nit, n = 0;
    if (q_kind == MDMC_LIST_RSS_CATS) total = q_src == 0 ? NA(fs_topics) : q_src == 1 ? NA(g_topics) : NA(bbc);
    n = total > first ? total - first : 0; if (n > MDMC_PAGE) n = MDMC_PAGE;
    const uint8_t h[4] = { q_kind, q_page, (uint8_t)n, (uint8_t)(total > first + MDMC_PAGE) };
    rlk_down_put(MDMC_DN_LIST, h, 4);
    for (unsigned i = 0; i < n; i++) {
        char t[128]; uint8_t opens = 0;
        const unsigned k = first + i;
        if (q_kind == MDMC_LIST_RSS_CATS) { opens = MDMC_RSS_OPENS; snprintf(t, sizeof t, "%s", q_src == 0 ? fs_topics[k] : q_src == 1 ? g_topics[k][0] : bbc[k][0]); }
        else { snprintf(t, sizeof t, "%s", it[k].t); opens = it_is_feeds ? MDMC_RSS_OPENS : 0; }
        const uint8_t pre[4] = { (uint8_t)i, opens, ' ', ' ' };
        rlk_down_text(MDMC_DN_ENTRY, pre, 4, t);
    }
    if (!it_is_feeds && q_kind != MDMC_LIST_RSS_CATS && feed_name[0]) rlk_down_text(MDMC_DN_RSSFEED, 0, 0, feed_name);
}

static void fetch(const char *url, uint8_t mode, bool feeds)
{
    nit = 0; it_is_feeds = feeds ? 1 : 0; pmode = mode; feed_name[0] = 0;
    intag = incdata = initem = cap = 0; raw_t[0] = raw_d[0] = 0; fs_st = 0; c_redir = 0;
    if (!feeds) strncpy(cur_feed, url, sizeof cur_feed - 1);
    busy = c_start(url) ? 1 : 0;
    if (!busy) { say("BAD FEED ADDRESS"); send_page(); }
}

static void urlenc(char *d, size_t n, const char *s, char space)
{
    static const char hex[] = "0123456789ABCDEF"; size_t k = 0;
    for (; *s && k + 4 < n; s++) { const uint8_t c = (uint8_t)*s;
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '.') d[k++] = (char)c;
        else if (c == ' ') d[k++] = space; else { d[k++] = '%'; d[k++] = hex[c >> 4]; d[k++] = hex[c & 15]; } }
    d[k] = 0;
}

static uint8_t last_cats_src;          /* the source of the last topics page (for "#n") */
void rss_query(uint8_t kind, uint8_t page, const char *arg, bool wifi_up)
{
    q_kind = kind; q_page = page;
    strncpy(q_arg, arg ? arg : "", sizeof q_arg - 1); q_arg[sizeof q_arg - 1] = 0;
    char url[300], a[100];
    if (kind == MDMC_LIST_RSS_CATS) { q_src = (uint8_t)(q_arg[0] >= '0' && q_arg[0] <= '2' ? q_arg[0] - '0' : 0); last_cats_src = q_src; it_is_feeds = 0; send_page(); return; }
    if (!wifi_up) { say("NO WI-FI YET"); nit = 0; send_page(); return; }
    if (kind == MDMC_LIST_RSS_ITEMS && q_arg[0] != '#') {          /* the feed open now: another page of it */
        if (page && nit && !it_is_feeds) { send_page(); return; }
        fetch(cur_feed, P_XML, false); return;
    }
    if (kind == MDMC_LIST_RSS_ITEMS) {                              /* "#n": entry n of the last page shown */
        const unsigned k = (unsigned)atoi(q_arg + 1) + (unsigned)shown_page * MDMC_PAGE;
        if (it_is_feeds) { if (k < nit) { char u[200]; strcpy(u, it[k].d); q_page = 0; fetch(u, P_XML, false); return; } }
        else if (last_cats_src == 1 && k < NA(g_topics)) {
            if (!g_topics[k][1][0]) snprintf(url, sizeof url, "https://news.google.com/rss?x=1" GN);
            else snprintf(url, sizeof url, "https://news.google.com/rss/headlines/section/topic/%s?x=1" GN, g_topics[k][1]);
            q_page = 0; fetch(url, P_XML, false); return;
        } else if (last_cats_src == 2 && k < NA(bbc)) { snprintf(url, sizeof url, "https://feeds.bbci.co.uk/%s/rss.xml", bbc[k][1]); q_page = 0; fetch(url, P_XML, false); return; }
        say("NOTHING TO OPEN"); nit = 0; send_page(); return;
    }
    if (kind == MDMC_LIST_RSS_FEEDS) {
        if (page && nit && it_is_feeds && !strcmp(cur_feed, q_arg)) { send_page(); return; }
        strcpy(cur_feed, q_arg);
        urlenc(a, sizeof a, q_arg, '_');
        snprintf(url, sizeof url, "https://rss.feedspot.com/%s_rss_feeds/", a);
        fetch(url, P_FEEDSPOT, true); strcpy(cur_feed, q_arg); return;
    }
    if (kind == MDMC_LIST_RSS_SEARCH) {
        static char last_search[48];
        if (page && nit && !strcmp(last_search, q_arg)) { send_page(); return; }
        strcpy(last_search, q_arg);
        const uint8_t src = (uint8_t)(q_arg[0] - '0');
        const char *w = q_arg + 1;
        if (src == 0) { urlenc(a, sizeof a, w, '_'); snprintf(url, sizeof url, "https://rss.feedspot.com/%s_rss_feeds/", a); fetch(url, P_FEEDSPOT, true); return; }
        urlenc(a, sizeof a, w, '+');
        snprintf(url, sizeof url, "https://news.google.com/rss/search?q=%s%s" GN, a, src == 2 ? "+site:bbc.co.uk" : "");
        fetch(url, P_XML, false); return;
    }
}


void rss_desc(uint8_t index)
{
    const unsigned k = (unsigned)shown_page * MDMC_PAGE + index;
    const uint8_t pre[1] = { index };
    if (k < nit && !it_is_feeds) rlk_down_text(MDMC_DN_RSSDESC, pre, 1, it[k].d[0] ? it[k].d : "(NO SUMMARY)");
}

void rss_poll(uint32_t now)
{
    if (!busy) return;
    if (hp.headers_done && (hp.status == 301 || hp.status == 302 || hp.status == 303 || hp.status == 307 || hp.status == 308) && hp.location[0]) {
        char u[300];
        if (hp.location[0] == '/') snprintf(u, sizeof u, "%s://%s%s", c_tls ? "https" : "http", c_host, hp.location);
        else snprintf(u, sizeof u, "%s", hp.location);
        if (++c_redir > 4 || !c_start(u)) { busy = 0; c_close(); say("TOO MANY REDIRECTS"); nit = 0; send_page(); }
        return;
    }
    const bool to = c_st != 4 && c_st != 5 && now - c_t > 15000;
    if (c_st == 5 || to || (hp.headers_done && hp.status != 200 && c_st >= 3) || c_st == 4) {
        c_close(); busy = 0;
        if (pmode == P_XML && initem) item_done();
        if (!nit) {
            if (q_kind == MDMC_LIST_RSS_SEARCH && pmode == P_FEEDSPOT) {   /* no Feedspot topic by that name: headlines instead */
                char url[300], a[100]; urlenc(a, sizeof a, q_arg + 1, '+');
                snprintf(url, sizeof url, "https://news.google.com/rss/search?q=%s" GN, a);
                fetch(url, P_XML, false); return;
            }
            char t[48];
            if (hp.status && hp.status != 200) snprintf(t, sizeof t, "FEED SAID %d", hp.status);
            else snprintf(t, sizeof t, c_st == 5 || to ? "CAN'T REACH %.30s" : "NOTHING IN THAT FEED", c_host);
            for (char *q = t; *q; q++) if (*q >= 'a' && *q <= 'z') *q = (char)(*q - 32);
            say(t);
        }
        send_page();
    }
}

/* mbedTLS asks for a millisecond clock (session times): the time since power-on will do */
#include "mbedtls/version.h"
#if MBEDTLS_VERSION_NUMBER >= 0x03050000          /* mbedTLS 3.5 on (Pico SDK 2.2); 2.1.1's 2.28 has no such hook */
#include "mbedtls/platform_time.h"
mbedtls_ms_time_t mbedtls_ms_time(void) { return (mbedtls_ms_time_t)to_ms_since_boot(get_absolute_time()); }
#endif
