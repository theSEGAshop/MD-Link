/* rss_net.h - RSS feeds for the Mega Drive Media Centre (core 0, called from radio_net.c). TSS Studios. */
#ifndef RSS_NET_H
#define RSS_NET_H
#include <stdint.h>
#include <stdbool.h>
void rss_query(uint8_t kind, uint8_t page, const char *arg, bool wifi_up);   /* MDMC_LIST_RSS_* */
void rss_desc(uint8_t index);                                                /* MDMC_UP_RSSDESC */
void rss_poll(uint32_t now_ms);
#endif
