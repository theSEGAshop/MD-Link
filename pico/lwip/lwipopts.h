/* lwipopts.h - lwIP for the adapter: no OS, polled from core 0 (pico_cyw43_arch_lwip_poll). The values are
 * those of the Raspberry Pi pico-examples (lwipopts_examples_common.h, and its MQTT client example). */
#ifndef _LWIPOPTS_H
#define _LWIPOPTS_H

#define NO_SYS                      1
#define LWIP_SOCKET                 0
#define MEM_LIBC_MALLOC             0
#define MEM_ALIGNMENT               4
/* lwIP's heap. mqtt_client_new() takes one mqtt_client_t out of it (mem_calloc): 4528 bytes with the MQTT
 * options below (4096 output ring + 256 receive buffer + 8 request slots), more than the 4000 the pico-examples
 * use with MQTT's default 256-byte ring. With MEM_SIZE 4000 it always returns NULL ("MQTT NEW FAIL", LED error
 * code 2). The same heap also holds outgoing TCP data (LWIP_NETIF_TX_SINGLE_PBUF) and the DNS/DHCP work. main.c
 * has a _Static_assert that keeps this big enough. */
#define MEM_SIZE                    (24 * 1024)
#define MEMP_NUM_TCP_SEG            32
#define MEMP_NUM_ARP_QUEUE          10
#if PICO_RP2350
#define PBUF_POOL_SIZE              48      /* (room for a full https window and the radio's stream) */
#else
#define PBUF_POOL_SIZE              32      /* (Pico W: less RAM) */
#endif
#define LWIP_ARP                    1
#define LWIP_ETHERNET               1
#define LWIP_ICMP                   1
#define LWIP_RAW                    1
#define TCP_MSS                     1460
/* (16 segments: a TLS record is up to 16 KB and can't be read until all of it is in, so a smaller window
   stalls an https download for good - Feedspot's server sends full-size records) */
#define TCP_WND                     (16 * TCP_MSS)
#define TCP_SND_BUF                 (8 * TCP_MSS)
#define TCP_SND_QUEUELEN            ((4 * (TCP_SND_BUF) + (TCP_MSS - 1)) / (TCP_MSS))
#define LWIP_NETIF_STATUS_CALLBACK  1
#define LWIP_NETIF_LINK_CALLBACK    1
#define LWIP_NETIF_HOSTNAME         1
#define LWIP_NETCONN                0
#define MEM_STATS                   0
#define SYS_STATS                   0
#define MEMP_STATS                  0
#define LINK_STATS                  0
#define LWIP_CHKSUM_ALGORITHM       3
#define LWIP_DHCP                   1
#define LWIP_IPV4                   1
#define LWIP_TCP                    1
#define LWIP_UDP                    1
#define LWIP_DNS                    1
#define MEMP_NUM_UDP_PCB            8       /* DHCP, a lockstep game, and one for each name being looked up */
#define LWIP_TCP_KEEPALIVE          1
#define LWIP_NETIF_TX_SINGLE_PBUF   1
#define DHCP_DOES_ARP_CHECK         0
#define LWIP_DHCP_DOES_ACD_CHECK    0

/* lwIP's MQTT client (lwip/apps/mqtt.h): room for a burst of small messages, and its timer */
#define MQTT_OUTPUT_RINGBUF_SIZE    4096
#define MQTT_VAR_HEADER_BUFFER_LEN  256
#define MQTT_REQ_MAX_IN_FLIGHT      8
#define MEMP_NUM_SYS_TIMEOUT        (LWIP_NUM_SYS_TIMEOUT_INTERNAL + 8)
#include "pico/rand.h"
#define LWIP_RAND()                 ((u32_t)get_rand_32())
#define LWIP_DHCP_BOOTP_FILE        0


/* the RSS feeds (radio/rss_net.c): TLS through lwIP's altcp layer and mbedTLS (no certificate check) */
#define LWIP_ALTCP                  1
#define LWIP_ALTCP_TLS              1
#define LWIP_ALTCP_TLS_MBEDTLS      1
#define ALTCP_MBEDTLS_AUTHMODE      MBEDTLS_SSL_VERIFY_NONE

#endif
