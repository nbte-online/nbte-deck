/* Apple USB control and legacy bulk transfers through the runtime QNX client library. */
#include "nl_usb.h"
#include "nbte_usbdi.h"

/* One connection per helper process. Only the insertion thread publishes the instance. */
static UsbApi api;
static UsbConnection *conn;
static UsbDevice *dev;
static UsbPipe *control, *in, *out;
static UsbUrb *urb;
static uint8_t *dma;
static UsbTransfer sending, receiving;   /* bulk transfers go on after usbd_io() returns, see nbte_usbdi.h */
static uint8_t *received, *sent;
static int ready, iface;
static usbd_device_instance_t phone;

static void inserted(UsbConnection *c, usbd_device_instance_t *instance) {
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
    LOAD(abort_pipe);
#undef LOAD
    return 0;
}

static const char *endpoints(UsbNode *node, int count) {
    UsbDescriptor *rx = 0, *tx = 0;
    for (int i = 0; i <= count; i++) {              /* the library counts the control endpoint as 0 */
        UsbDescriptor *d = api.parse_descriptors(dev, node, 5, i, 0);
        if (!d || (d->ep.attributes & 3) != 2) continue;
        if (d->ep.address & 128) rx = d;
        else tx = d;
    }
    if (!rx || !tx || api.open_pipe(dev, rx, &in) || api.open_pipe(dev, tx, &out)) return "bulk pipes unavailable";
    return 0;
}

static const char *network_interface(UsbNode *root, int count) {
    for (int i = 0; i < count; i++) {
        UsbNode *config = 0;
        UsbDescriptor *cfg = api.parse_descriptors(dev, root, 2, i, &config);
        if (!cfg) continue;
        for (int j = 0; j < 256; j++) {
            UsbNode *node = 0;
            UsbDescriptor *d = api.parse_descriptors(dev, config, 4, j, &node);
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
    UsbNode *root = 0;
    UsbDescriptor *d = api.parse_descriptors(dev, 0, 1, 0, &root);
    if (!d || api.open_pipe(dev, d, &control)) return "control pipe unavailable";
    urb = api.alloc_urb(0);
    dma = api.alloc(1516);
    sending.urb = api.alloc_urb(0);
    receiving.urb = api.alloc_urb(0);
    sent = api.alloc(1516);
    received = api.alloc(1516);
    if (!urb || !dma || !sending.urb || !receiving.urb || !sent || !received) return "USB allocation failed";
    return network ? network_interface(root, d->device.configs) : 0;
}

void nl_usb_close(void) {
    int ended = usb_transfer_cancel(&api, &sending) & usb_transfer_cancel(&api, &receiving);
    if (!ended) return;         /* the library still uses the pipes and the memory: the end of the process frees them */
    if (out) api.close_pipe(out);
    if (in) api.close_pipe(in);
    if (control) api.close_pipe(control);
    if (urb) api.free_urb(urb);
    if (sending.urb) api.free_urb(sending.urb);
    if (receiving.urb) api.free_urb(receiving.urb);
    if (dma) api.free(dma);
    if (sent) api.free(sent);
    if (received) api.free(received);
    if (dev) api.detach(dev);
    if (conn) api.disconnect(conn);
}

int nl_control(int request, int index, uint8_t *dst, int len) {
    uint32_t status = 0, n = 0;
    if (api.setup_vendor(urb, USB_IN | USB_SHORT_OK, request, 0xc0, 0, index < 0 ? iface : index, dma, len)) return -1;
    if (api.io(urb, control, 0, 0, 5000)) return -1;
    api.urb_status(urb, &status, &n);
    if ((status >> 24) != USB_DONE || n > (unsigned)len) return -1;
    memcpy(dst, dma, n);
    return (int)n;
}

/* One read stays open between the calls; 0 = nothing has come yet. */
int nl_receive(uint8_t *raw) {
    static int open_read;
    if (!open_read) {
        if (api.setup_bulk(receiving.urb, USB_IN | USB_SHORT_OK, received, 1516) ||
            usb_transfer_start(&api, &receiving, in)) return -1;
        open_read = 1;
    }
    if (!usb_transfer_wait(&receiving, 25)) return 0;
    open_read = 0;
    int n = usb_transfer_result(&api, &receiving);
    if (n < 0 || n > 1516) return -1;
    memcpy(raw, received, n);
    return n;
}

int nl_transmit(const uint8_t *frame, int n) {
    if (n < 14 || n > 1514) return -1;
    memcpy(sent, frame, n);
    if (api.setup_bulk(sending.urb, USB_OUT, sent, n) || usb_transfer_start(&api, &sending, out)) return -1;
    if (!usb_transfer_wait(&sending, 1000)) return -1;      /* the caller gives up and closes */
    return usb_transfer_result(&api, &sending) == n ? 0 : -1;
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
