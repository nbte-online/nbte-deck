/* Legacy ipheth. Only this process owns the USB pipes and the open tun descriptor. */
#include "nl_net.h"
#include "nl_sys.h"
#include "nl_usb.h"
#include "nl_frames.h"

static Lease lease;
static uint8_t phone[64], gateway[6], tx[1514];
static int carrier, bound, offered, tun = -1;
static unsigned long rx_count, tx_count;
static long retry, next_status;
static const char *phase = "waiting";

static void report(const char *error) {
    char path[200], text[256];
    nl_state_path(path, sizeof path, "ipheth-status");
    snprintf(text, sizeof text, "carrier=%d mac=%02x:%02x:%02x dhcp=%s rx=%lu tx=%lu %s\n",
             carrier, phone[0], phone[1], phone[2], phase, rx_count, tx_count, error ? error : "");
    nl_write_private(path, text);
}

static int publish(void) {
    char path[200], text[80], ip[16], gw[16], mask[16];
    uint32_t addr;
    memcpy(&addr, lease.ip, 4);
    nl_ntoa(addr, ip, sizeof ip);
    memcpy(&addr, lease.gw, 4);
    nl_ntoa(addr, gw, sizeof gw);
    memcpy(&addr, lease.mask, 4);
    nl_ntoa(addr, mask, sizeof mask);
    snprintf(text, sizeof text, "%s %s %s", ip, gw, mask);
    nl_state_path(path, sizeof path, "ipheth-lease");
    return nl_write_private(path, text);
}

static int send_frame(int len) {
    if (nl_transmit(tx, len)) return -1;
    tx_count++;
    return 0;
}

static int received(const uint8_t *f, int n) {
    rx_count++;
    if (!bound) {
        if (!dhcp_parse(f, n, &lease, offered ? 5 : 2)) return 0;
        retry = 0;
        if (!offered) {
            offered = 1;
            phase = "request";
        } else {
            bound = 1;
            phase = "bound";
            if (publish()) return -1;
        }
        report(0);
        return 0;
    }
    if (arp_parse(f, n, &lease, gateway) == 1)
        return send_frame(arp_build(tx, &lease, f + 22, f + 28));
    if (eth_type(f, n) == 0x800 && n >= 34 && (f[14] >> 4) == 4 && !memcmp(f + 30, lease.ip, 4)) {
        int len = f[16] * 256 + f[17];
        if (len >= 20 && len <= n - 14 && write(tun, f + 14, len) != len) return -1;
    }
    return 0;
}

static int pump(long now) {
    uint8_t raw[1516];
    const uint8_t *frame = 0;
    int known = memcmp(gateway, "\0\0\0\0\0\0", 6) != 0;
    if (now >= retry) {
        retry = now + 2000;
        if (!bound) {
            phase = offered ? "request" : "discover";
            if (send_frame(dhcp_build(tx, &lease, offered))) return -1;
        } else if (!known && send_frame(arp_build(tx, &lease, 0, lease.gw))) return -1;
    }
    if (bound && known) {
        struct pollfd p = {tun, NL_POLLIN, 0};
        int r = poll(&p, 1, 0);
        if (r < 0) return -1;
        if (r) {
            int n = (int)read(tun, tx + 14, 1500);
            if (n <= 0) return -1;
            ethernet(tx, lease.mac, gateway, 0x800);
            if ((tx[14] >> 4) == 4 && send_frame(n + 14)) return -1;
        }
    }
    int len = nl_receive(raw);
    if (len < 0) return -1;
    if (!len) { usleep(5000); return 0; }      /* idle: a driver that answers empty at once must not spin the CPU */
    int n = unwrap(raw, len, &frame);
    return n ? received(frame, n) : 0;
}

static const char *run(const char *path) {
    if (nl_control(0, -1, phone, 64) < 6) return "GET_MACADDR failed";
    memcpy(lease.mac, phone, 6);    /* as Linux ipheth: the address the phone hands out is the host side's */
    uint32_t id = (uint32_t)nl_now_ms() ^ (uint32_t)getpid();
    memcpy(lease.xid, &id, 4);
    tun = open(path, O_RDWR);
    if (tun < 0) return "cannot open tun";
    for (;;) {
        long now = nl_now_ms();
        if (now >= next_status) {
            uint8_t b[64];
            int len = nl_control(0x45, -1, b, 64);
            if (len < 1) return "CARRIER_CHECK failed";
            carrier = b[len == 1 ? 0 : 1] == 4;
            next_status = now + 1000;
            report(0);
        }
        if (!carrier) usleep(100000);
        else if (pump(now)) return "packet transfer failed";
    }
}

int nl_ipheth_run(const char *path) {
    const char *error = nl_usb_open(1);
    if (!error) error = run(path);
    report(error);
    if (tun >= 0) close(tun);
    nl_usb_close();
    return 1;
}
