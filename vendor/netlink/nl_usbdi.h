/* ABI of QNX 6.5 libusbdi (USBD_VERSION 0x0101) */
#ifndef NL_USBDI_H
#define NL_USBDI_H
#include "qnxmini.h"

typedef struct usbd_connection Connection;
typedef struct usbd_desc_node Node;
typedef struct usbd_device Device;
typedef struct usbd_pipe Pipe;
typedef struct usbd_urb Urb;

typedef struct { uint32_t vendor, product, kind, subclass, protocol; } usbd_device_ident_t;
typedef struct {
    uint8_t bus, address;
    uint16_t generation;
    usbd_device_ident_t id;
    uint32_t config, interface_no, alt;
} usbd_device_instance_t;
typedef void (*Notify)(Connection *, usbd_device_instance_t *);
typedef struct {
    uint32_t count;
    Notify insert, remove;
    void (*event)(Connection *, usbd_device_instance_t *, uint16_t);
} usbd_funcs_t;
typedef struct {
    const char *path;
    uint16_t usb, driver;
    uint32_t flags;
    int32_t argc;
    char **argv;
    uint32_t event_size;
    usbd_device_ident_t *match;
    usbd_funcs_t *callbacks;
    uint16_t wait;
    uint8_t priority, reserved[13];
} usbd_connect_parm_t;

typedef union {
    struct {
        uint8_t length, type;
        uint16_t version;
        uint8_t kind, subclass, protocol, packet;
        uint16_t vendor, product, revision;
        uint8_t manufacturer, name, serial_index, configs;
    } device;
    struct {
        uint8_t length, type;
        uint16_t total;
        uint8_t interfaces, value, name, attributes, power;
    } config;
    struct { uint8_t length, type, number, alt, endpoints, kind, subclass, protocol, name; } iface;
    struct {
        uint8_t length, type, address, attributes;
        uint16_t packet;
        uint8_t interval;
    } ep;
} Descriptor;

typedef struct {
    int (*connect)(usbd_connect_parm_t *, Connection **);
    int (*disconnect)(Connection *);
    int (*attach)(Connection *, usbd_device_instance_t *, size_t, Device **);
    int (*detach)(Device *);
    int (*select_config)(Device *, uint8_t);
    int (*select_interface)(Device *, uint8_t, uint8_t);
    Descriptor *(*parse_descriptors)(Device *, Node *, uint8_t, int, Node **);
    int (*open_pipe)(Device *, Descriptor *, Pipe **);
    int (*close_pipe)(Pipe *);
    Urb *(*alloc_urb)(Urb *);
    Urb *(*free_urb)(Urb *);
    void *(*alloc)(size_t);
    void (*free)(void *);
    int (*setup_vendor)(Urb *, uint32_t, uint16_t, uint16_t, uint16_t, uint16_t, void *, uint32_t);
    int (*setup_bulk)(Urb *, uint32_t, void *, uint32_t);
    int (*io)(Urb *, Pipe *, void (*)(Urb *, Pipe *, void *), void *, uint32_t);
    int (*urb_status)(Urb *, uint32_t *, uint32_t *);
} UsbApi;
#endif
