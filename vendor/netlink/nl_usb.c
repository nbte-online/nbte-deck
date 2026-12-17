/* Apple USB control and legacy bulk transfers through the runtime QNX client library. */
#include "nl_usb.h"
#include "nl_usbdi.h"

/* One connection per helper process. Only the insertion thread publishes the instance. */
static UsbApi api;
static Connection *conn;
static Device *dev;
static Pipe *control, *in, *out;
static Urb *urb;
static uint8_t *dma;
static int ready, iface;
static usbd_device_instance_t phone;

static void inserted(Connection *c, usbd_device_instance_t *instance) {
    (void)c;
    int empty = 0;
    if (instance->id.vendor != 0x05ac ||
        !__atomic_compare_exchange_n(&ready, &empty, 1, 0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) return;
    phone = *instance;
    __atomic_store_n(&ready, 2, __ATOMIC_RELEASE);
}

static const char *load_api(void) {
    void *lib = dlopen("libusbdi.so.2", QM_RTLD_NOW);
    if (!lib) return "libusbdi.so.2 unavailable";
#define LOAD(fn) if (!(api.fn = dlsym(lib, "usbd_" #fn))) return "missing usbd_" #fn
    LOAD(connect);
    LOAD(disconnect);
    LOAD(attach);
    LOAD(detach);
    LOAD(select_config);
    LOAD(select_interface);
    LOAD(parse_descriptors);
    LOAD(open_pipe);
    LOAD(close_pipe);
    LOAD(alloc_urb);
    LOAD(free_urb);
    LOAD(alloc);
    LOAD(free);
    LOAD(setup_vendor);
    LOAD(setup_bulk);
    LOAD(io);
    LOAD(urb_status);
#undef LOAD
    return 0;
}

static const char *endpoints(Node *node, int count) {
    Descriptor *rx = 0, *tx = 0;
    for (int i = 0; i < count; i++) {
        Descriptor *d = api.parse_descriptors(dev, node, 5, i, 0);
        if (!d || (d->ep.attributes & 3) != 2) continue;
        if (d->ep.address & 128) rx = d;
        else tx = d;
    }
    if (!rx || !tx || api.open_pipe(dev, rx, &in) || api.open_pipe(dev, tx, &out)) return "bulk pipes unavailable";
    return 0;
}

static const char *network_interface(int count) {
    for (int i = 0; i < count; i++) {
        Node *config = 0;
        Descriptor *cfg = api.parse_descriptors(dev, 0, 2, i, &config);
        if (!cfg) continue;
        for (int j = 0; j < 256; j++) {
            Node *node = 0;
            Descriptor *d = api.parse_descriptors(dev, config, 4, j, &node);
            if (!d) break;
            if (d->iface.kind != 255 || d->iface.subclass != 253 ||
                d->iface.protocol != 1 || d->iface.alt != 1) continue;
            iface = d->iface.number;
            if (phone.config != cfg->config.value && api.select_config(dev, cfg->config.value))
                return "cannot select configuration";
            if (api.select_interface(dev, iface, 1)) return "cannot select alternate 1";
            return endpoints(node, d->iface.endpoints);
        }
    }
    return "no ipheth interface";
}

const char *nl_usb_open(int network) {
    static usbd_device_ident_t match = {0x05ac, ~0u, ~0u, ~0u, ~0u};
    static usbd_funcs_t callbacks = {3, inserted, 0, 0};
    static usbd_connect_parm_t params = {
        .path = "/dev/io-usb/io-usb", .usb = 0x0110, .driver = 0x0101,
        .match = &match, .callbacks = &callbacks, .wait = 1
    };
    const char *error = load_api();
    if (error) return error;
    if (api.connect(&params, &conn)) return "usbd_connect failed";
    for (int i = 0; i < 100; i++) {
        if (__atomic_load_n(&ready, __ATOMIC_ACQUIRE) == 2) break;
        usleep(50000);
    }
    if (__atomic_load_n(&ready, __ATOMIC_ACQUIRE) != 2) return "Apple USB insertion timeout";
    if (api.attach(conn, &phone, 0, &dev)) return "usbd_attach failed";
    Descriptor *d = api.parse_descriptors(dev, 0, 1, 0, 0);
    if (!d || api.open_pipe(dev, d, &control)) return "control pipe unavailable";
    urb = api.alloc_urb(0);
    dma = api.alloc(1516);
    if (!urb || !dma) return "USB allocation failed";
    return network ? network_interface(d->device.configs) : 0;
}

void nl_usb_close(void) {
    if (out) api.close_pipe(out);
    if (in) api.close_pipe(in);
    if (control) api.close_pipe(control);
    if (urb) api.free_urb(urb);
    if (dma) api.free(dma);
    if (dev) api.detach(dev);
    if (conn) api.disconnect(conn);
}

static int transfer(Pipe *pipe, int timeout, uint8_t *dst, int cap) {
    uint32_t status, n;
    int rc = api.io(urb, pipe, 0, 0, timeout);
    if (api.urb_status(urb, &status, &n)) return -1;
    if (pipe == in && (status >> 24) == 4) return 0;
    if (rc || (status >> 24) != 1 || n > (unsigned)cap) return -1;
    if (dst) memcpy(dst, dma, n);
    return (int)n;
}

int nl_control(int request, int index, uint8_t *dst, int len) {
    if (api.setup_vendor(urb, 1 | 4, request, 0xc0, 0, index < 0 ? iface : index, dma, len)) return -1;
    return transfer(control, 5000, dst, len);
}

int nl_receive(uint8_t *raw) {
    if (api.setup_bulk(urb, 1 | 4, dma, 1516)) return -1;
    return transfer(in, 25, raw, 1516);
}

int nl_transmit(const uint8_t *frame, int n) {
    if (n < 14 || n > 1514) return -1;
    memcpy(dma, frame, n);
    if (api.setup_bulk(urb, 2, dma, n)) return -1;
    return transfer(out, 1000, 0, n) == n ? 0 : -1;
}

int nl_usbmode(int mode) {
    uint8_t b[4] = {0};
    const char *error = nl_usb_open(0);
    int ok = 0;
    if (error) printf("%s\n", error);
    else if (!mode) {
        int n = nl_control(0x45, 0, b, 4);
        ok = n == 4 && (b[0] == 3 || b[0] == 5) && b[1] == 3 && b[2] == 3 && !b[3];
        printf("GET_MODE length=%d reply=%u:%u:%u:%u\n", n, b[0], b[1], b[2], b[3]);
    } else {
        int n = nl_control(0x52, mode, b, 1);
        ok = n == 1 && !b[0];
        printf("SET_MODE mode=%d length=%d result=%d\n", mode, n, n == 1 ? b[0] : -1);
    }
    nl_usb_close();
    return !ok;
}
