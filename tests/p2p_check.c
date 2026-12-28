/* p2p_check.c - two adapters (p2p.c, with lsn.c's datagrams as cargo) behind simulated routers.
 *   gcc -O2 -Wall -Wextra -I.. -o /tmp/p2p_check p2p_check.c ../p2p.c ../npl_sec.c && /tmp/p2p_check */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "p2p.h"
#include "npl_sec.h"
enum { CONE, REST, SYM, NOUDP };   /* any sender may answer; only addresses+ports it sent to; ...and a new port for each destination */
static const char *nm[] = { "open", "ordinary", "hard", "no UDP" };
typedef struct { int type; uint32_t pub; struct { p2p_addr_t in, to; uint16_t port; } m[64]; int n; uint16_t next; } nat_t;
typedef struct { bool live; uint32_t at; int kind; p2p_addr_t from, to; uint8_t d[128]; uint16_t n; int who; } pkt_t;
static pkt_t q[4096]; static nat_t nat[2]; static p2p_t P[2]; static uint32_t now, lat = 25, jit = 8; static int loss; static bool samelan, broker = true;
static uint32_t got[2], lastseq[2]; static const char *ids[2] = { "aaaa0001", "bbbb0002" }; static uint8_t key[32];
static uint8_t log_room[4096][64]; static int nlog;
static p2p_addr_t STUN[2] = { { 0x08080808, 19302 }, { 0x01010101, 3478 } };
static void add(pkt_t k) { for (int i = 0; i < 4096; i++) if (!q[i].live) { q[i] = k; q[i].live = true; return; } abort(); }
static p2p_addr_t home(int i) { return (p2p_addr_t){ 0xC0A80100u + (samelan ? 0 : (uint32_t)i << 8) + 10 + i, 27916 }; }
static nat_t *N(int i) { return &nat[samelan ? 0 : i]; }
static void udp(void *c, p2p_addr_t to, const uint8_t *d, uint16_t n)
{
    const int i = (int)(intptr_t)c;
    if (rand() % 100 < loss) return;
    pkt_t k = { .at = now + lat + rand() % (jit + 1), .to = to, .n = n }; memcpy(k.d, d, n);
    if ((to.ip >> 16) == 0xC0A8) { if (!samelan) return; k.from = home(i); k.kind = 0; k.at = now + 1; add(k); return; }
    nat_t *t = N(i);
    if (t->type == NOUDP) return;
    int f = -1;
    for (int j = 0; j < t->n; j++) if (t->m[j].in.ip == home(i).ip && t->m[j].to.ip == to.ip && t->m[j].to.port == to.port) f = j;
    if (f < 0) {
        uint16_t port = 0;
        if (t->type != SYM) for (int j = 0; j < t->n; j++) if (t->m[j].in.ip == home(i).ip) port = t->m[j].port;
        if (!port) port = t->next += 7;
        f = t->n++; if (f >= 64) abort();
        t->m[f].in = home(i); t->m[f].to = to; t->m[f].port = port;
    }
    k.from = (p2p_addr_t){ t->pub, t->m[f].port }; k.kind = 1; add(k);
}
static bool room(void *c, const uint8_t *m, uint16_t n)
{
    const int i = (int)(intptr_t)c;
    if (!broker) return false;
    memcpy(log_room[nlog++ % 4096], m, n);
    pkt_t k = { .at = now + 40 + rand() % 60, .kind = 2, .who = 1 - i, .n = n }; memcpy(k.d, m, n); add(k); return true;
}
static void toadapter(int i, p2p_addr_t from, const uint8_t *d, uint16_t n)
{
    uint8_t o[72];
    if (p2p_udp_in(&P[i], from, d, n, o, now) == 72) { uint32_t s; memcpy(&s, o, 4); if (o[70] != 0x5A) abort(); if (s > lastseq[i]) lastseq[i] = s; got[i]++; }
}
static void deliver(pkt_t *k)
{
    if (k->kind == 2) { p2p_room_in(&P[k->who], ids[1 - k->who], k->d, k->n, now); return; }
    if (k->kind == 0) { for (int i = 0; i < 2; i++) if (home(i).ip == k->to.ip) toadapter(i, k->from, k->d, k->n); return; }
    for (int s = 0; s < 2; s++) if (k->to.ip == STUN[s].ip) {
        pkt_t r = { .at = now + 10, .kind = 1, .from = STUN[s], .to = k->from, .n = 32 };
        memcpy(r.d, k->d, 20); r.d[0] = 1; r.d[1] = 1; r.d[3] = 12;
        const uint16_t po = k->from.port ^ 0x2112; const uint32_t ip = k->from.ip ^ 0x2112A442u;
        uint8_t a[12] = { 0, 0x20, 0, 8, 0, 1, po >> 8, po & 255, ip >> 24, ip >> 16 & 255, ip >> 8 & 255, ip & 255 }; memcpy(&r.d[20], a, 12); add(r); return;
    }
    for (int i = 0; i < 2; i++) {
        nat_t *t = N(i);
        if (t->pub != k->to.ip) continue;
        for (int j = 0; j < t->n; j++) if (t->m[j].port == k->to.port && t->m[j].in.ip == home(i).ip &&
            (t->type == CONE || (t->m[j].to.ip == k->from.ip && t->m[j].to.port == k->from.port))) { toadapter(i, k->from, k->d, k->n); break; }
    }
}
static void start(int i) { uint8_t r[32]; for (int k = 0; k < 32; k++) r[k] = (uint8_t)(rand() >> 7); P[i].udp = udp; P[i].room = room; P[i].ctx = (void *)(intptr_t)i;
    memcpy(P[i].stun, STUN, sizeof STUN); p2p_start(&P[i], key, ids[i], r, home(i), now); lastseq[i] = 0; }
static uint32_t seq[2];
static void run(uint32_t ms)
{
    for (uint32_t e = now + ms; now < e; now++) {
        for (int i = 0; i < 4096; i++) if (q[i].live && q[i].at <= now) { pkt_t k = q[i]; q[i].live = false; deliver(&k); }
        for (int i = 0; i < 2; i++) {
            p2p_tick(&P[i], now);
            if (now % 17 == 0) { uint8_t d[72] = { 0 }; seq[i]++; memcpy(d, &seq[i], 4); d[70] = 0x5A; p2p_send(&P[i], d); }
        }
    }
}
static void setup(int a, int b) { memset(q, 0, sizeof q); memset(nat, 0, sizeof nat); memset(P, 0, sizeof P); got[0] = got[1] = 0; nlog = 0; broker = true;
    nat[0].type = a; nat[1].type = b; nat[0].pub = 0x51020304; nat[1].pub = 0x52030405; nat[0].next = 40000; nat[1].next = 50000; }
static int bad_;
static void ck(bool ok, const char *w) { printf("%s %s\n", ok ? "ok  " : "FAIL", w); if (!ok) bad_++; }
int main(void)
{
    char w[160];
    for (int i = 0; i < 32; i++) key[i] = (uint8_t)(i * 7 + 1);
    for (int a = 0; a < 4; a++) for (int b = a; b < 4; b++) {
        int through = 0; uint32_t worst = 0;
        for (int k = 0; k < 40; k++) {
            srand((unsigned)(k * 100 + a * 10 + b)); loss = k % 4 * 5; samelan = false; setup(a, b); now = rand() % 5000 + 100; const uint32_t t = now;
            start(0); run((uint32_t)(rand() % 4000)); start(1); const uint32_t t1 = now; (void)t;
            while (now - t1 < 30000 && !(got[0] && got[1])) run(50);
            if (got[0] && got[1]) { through++; if (now - t1 > worst) worst = now - t1; }
            else if (k == 0) snprintf(w, sizeof w, "  (they say: %d %d)", p2p_state(&P[0], now), p2p_state(&P[1], now));
        }
        const bool can = a != NOUDP && b != NOUDP && !(b == SYM && a != CONE);
        char z[160]; snprintf(z, sizeof z, "%s + %s router: %d/40 through%s", nm[a], nm[b], through, can ? "" : w);
        if (can) { char y[40]; snprintf(y, 40, ", worst %lu ms", (unsigned long)worst); strcat(z, y); }
        ck(can ? through == 40 : through == 0, z);
    }
    srand(5); loss = 0; samelan = true; setup(REST, REST); start(0); start(1); run(5000); ck(got[0] > 100 && got[1] > 100 && (P[0].to.ip >> 16) == 0xC0A8, "same home: straight across it");
    samelan = false; loss = 5; setup(REST, REST); start(0); start(1); run(6000);
    broker = false; uint32_t g = got[0]; run(60000); ck(got[0] - g > 3000 && P[0].open && P[1].open, "goes on for a minute with the message server gone");
    broker = true; nat[1].n = 0; nat[1].next = 61000; run(12000); g = got[0]; run(3000); ck(got[0] - g > 120, "one router restarts with new ports: finds its way again");
    start(1); run(8000); g = got[0]; uint32_t g1 = got[1]; run(3000); ck(got[0] - g > 120 && got[1] - g1 > 120, "one console starts again: through again");
    g = P[0].bad; uint8_t o[72], junk[P2P_UDP]; for (int k = 0; k < 5000; k++) { memset(junk, 0, sizeof junk); memcpy(junk, "MDLP\2", 5); for (int j = 5; j < P2P_UDP; j++) junk[j] = (uint8_t)rand(); if (p2p_udp_in(&P[0], (p2p_addr_t){ 1, 1 }, junk, P2P_UDP, o, now)) ck(false, "junk taken"); }
    ck(P[0].bad - g == 5000 && P[0].to.ip != 1, "5000 forged packets: all refused");
    uint32_t r = 0; for (int k = 0; k < 2000000; k++) { uint16_t n = (uint16_t)(rand() % 128); uint8_t f[128]; for (int j = 0; j < n; j++) f[j] = (uint8_t)rand(); if (n > 24 && (k & 1)) { f[0] = f[1] = 1; f[4] = 0x21; f[5] = 0x12; f[6] = 0xA4; f[7] = 0x42; memcpy(&f[8], P[0].txid[0], 12); f[2] = 0; f[3] = (uint8_t)(rand() % n); } r += (uint32_t)p2p_udp_in(&P[0], (k & 1) ? STUN[0] : (p2p_addr_t){ 9, 9 }, f, n, o, now); }
    ck(r == 0, "2 million random packets: none taken, no crash");
    int leak = 0; for (int i = 0; i < nlog && i < 4096; i++) for (int j = 0; j + 4 <= P2P_SIG; j++) if (!memcmp(&log_room[i][j], "\x51\x02\x03\x04", 4) || !memcmp(&log_room[i][j], "\x52\x03\x04\x05", 4)) leak++;
    ck(!leak, "no internet address readable in the messages on the server");
    printf("p2p_check: %d failed\n", bad_); return bad_ != 0;
}
