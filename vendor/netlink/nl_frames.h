/* Pure Ethernet, ARP and DHCP packet helpers for legacy ipheth. */
#ifndef NL_FRAMES_H
#define NL_FRAMES_H
#include "qnxmini.h"

/* Addresses and transaction IDs are in wire order. Builders need a 1514-byte destination. */
typedef struct {
    uint8_t mac[6], xid[4], ip[4], server[4], mask[4], gw[4], dns[4], requested[4];
    uint32_t seconds;
} Lease;

int unwrap(const uint8_t *raw, int n, const uint8_t **frame);
int eth_type(const uint8_t *frame, int n);
void ethernet(uint8_t *frame, const uint8_t *src, const uint8_t *dst, int type);
int arp_build(uint8_t *frame, const Lease *l, const uint8_t *peer, const uint8_t *ip);
int arp_parse(const uint8_t *frame, int n, const Lease *l, uint8_t *gateway);
uint16_t ip_sum(const uint8_t *p, int n, unsigned sum);
uint16_t udp_sum(const uint8_t *ip, int n);
int dhcp_build(uint8_t *frame, const Lease *l, int request);
int dhcp_parse(const uint8_t *frame, int n, Lease *l, int expected);
#endif
