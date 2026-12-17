/* Pure Ethernet, ARP and DHCP packet helpers for legacy ipheth. */
#include "nl_frames.h"

static const uint8_t broadcast[6] = {255,255,255,255,255,255};

static unsigned word(const uint8_t *p) { return p[0] * 256u + p[1]; }
static void put(uint8_t *p, unsigned v) { p[0] = v >> 8; p[1] = v; }

int unwrap(const uint8_t *raw, int n, const uint8_t **frame) {
    if (n < 16 || n > 1516) return 0; /* includes the four-byte notification */
    *frame = raw + 2;
    return n - 2;
}

int eth_type(const uint8_t *frame, int n) {
    return n >= 14 && n <= 1514 ? (int)word(frame + 12) : 0;
}

void ethernet(uint8_t *frame, const uint8_t *src, const uint8_t *dst, int type) {
    memcpy(frame, dst, 6);
    memcpy(frame + 6, src, 6);
    put(frame + 12, type);
}

int arp_build(uint8_t *f, const Lease *l, const uint8_t *peer, const uint8_t *ip) {
    ethernet(f, l->mac, peer ? peer : broadcast, 0x806);
    memcpy(f + 14, "\0\1\10\0\6\4", 6);
    put(f + 20, peer ? 2 : 1);
    memcpy(f + 22, l->mac, 6);
    memcpy(f + 28, l->ip, 4);
    if (peer) memcpy(f + 32, peer, 6);
    else memset(f + 32, 0, 6);
    memcpy(f + 38, ip, 4);
    return 42;
}

/* Return the opcode for packets addressed to us, learning only from the router. */
int arp_parse(const uint8_t *f, int n, const Lease *l, uint8_t *gateway) {
    if (n < 42 || eth_type(f, n) != 0x806 || memcmp(f + 14, "\0\1\10\0\6\4", 6) ||
        memcmp(f + 38, l->ip, 4) || memcmp(f + 6, f + 22, 6) || (f[6] & 1)) return 0;
    int op = word(f + 20);
    if (op != 1 && (op != 2 || memcmp(f + 32, l->mac, 6))) return 0;
    if (!memcmp(f + 28, l->gw, 4)) memcpy(gateway, f + 22, 6);
    return op;
}

uint16_t ip_sum(const uint8_t *p, int n, unsigned sum) {
    for (; n >= 2; n -= 2, p += 2) sum += word(p);
    if (n) sum += *p << 8;
    while (sum >> 16) sum = (sum & 65535) + (sum >> 16);
    return (uint16_t)~sum;
}

uint16_t udp_sum(const uint8_t *ip, int n) {
    return ip_sum(ip + 20, n, 65535u - ip_sum(ip + 12, 8, 17 + n));
}

int dhcp_build(uint8_t *f, const Lease *l, int request) {
    uint8_t *ip = f + 14, *udp = ip + 20, *boot = udp + 8, *opt = boot + 240;
    memset(f, 0, 342);
    ethernet(f, l->mac, broadcast, 0x800);
    ip[0] = 0x45;
    put(ip + 2, 328);
    ip[8] = 64;
    ip[9] = 17;
    memset(ip + 16, 255, 4);
    put(ip + 10, ip_sum(ip, 20, 0));
    put(udp, 68);
    put(udp + 2, 67);
    put(udp + 4, 308);
    memcpy(boot, "\1\1\6", 3);
    memcpy(boot + 4, l->xid, 4);
    boot[10] = 128;
    memcpy(boot + 28, l->mac, 6);
    memcpy(boot + 236, "\x63\x82\x53\x63", 4);
    *opt++ = 53;
    *opt++ = 1;
    *opt++ = request ? 3 : 1;
    if (request) {
        *opt++ = 50;
        *opt++ = 4;
        memcpy(opt, l->ip, 4);
        opt += 4;
        *opt++ = 54;
        *opt++ = 4;
        memcpy(opt, l->server, 4);
        opt += 4;
    }
    const uint8_t params[] = {55,4,1,3,6,51,255};
    memcpy(opt, params, sizeof params);
    unsigned sum = udp_sum(ip, 308);
    put(udp + 6, sum ? sum : 65535);
    return 342;
}

static int options(const uint8_t *p, int n, Lease *l) {
    int type = 0;
    while (n > 0) {
        int tag = *p++;
        n--;
        if (!tag) continue;
        if (tag == 255) return type;
        if (!n || *p >= n) return 0;
        int len = *p++;
        if (tag == 53 && len == 1) type = *p;
        if (len == 4) {
            if (tag == 50) memcpy(l->requested, p, 4);
            if (tag == 54) memcpy(l->server, p, 4);
            if (tag == 1) memcpy(l->mask, p, 4);
            if (tag == 51) l->seconds = (word(p) << 16) | word(p + 2);
        }
        if (len >= 4 && len % 4 == 0) {
            if (tag == 3) memcpy(l->gw, p, 4);
            if (tag == 6) memcpy(l->dns, p, 4);
        }
        n -= len + 1;
        p += len;
    }
    return 0;
}

int dhcp_parse(const uint8_t *f, int n, Lease *l, int expected) {
    if (n < 282 || eth_type(f, n) != 0x800) return 0;
    const uint8_t *ip = f + 14, *udp = ip + 20, *boot = udp + 8;
    unsigned len = word(udp + 4);
    if (*ip != 0x45 || ip[9] != 17 || (word(ip + 6) & 0x3fff) || ip_sum(ip, 20, 0) ||
        len < 248 || len + 34 > (unsigned)n || word(ip + 2) != len + 20 ||
        word(udp) != 67 || word(udp + 2) != 68 || (word(udp + 6) && udp_sum(ip, len))) return 0;
    if (memcmp(boot, "\2\1\6", 3) || memcmp(boot + 4, l->xid, 4) || memcmp(boot + 28, l->mac, 6) ||
        memcmp(boot + 236, "\x63\x82\x53\x63", 4) || !boot[16]) return 0;
    Lease tmp = *l;
    memset(tmp.server, 0, 4);
    if (options(boot + 240, len - 248, &tmp) != expected || !tmp.server[0]) return 0;
    if (expected == 5 && (memcmp(tmp.server, l->server, 4) || memcmp(boot + 16, l->ip, 4) ||
                          !tmp.mask[0] || !tmp.gw[0])) return 0;
    memcpy(tmp.ip, boot + 16, 4);
    *l = tmp;
    return 1;
}
