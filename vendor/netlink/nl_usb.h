/* Apple USB control and legacy bulk transfers through the runtime QNX client library. */
#ifndef NL_USB_H
#define NL_USB_H
#include "qnxmini.h"

int nl_usbmode(int mode);
int nl_ipheth_run(const char *tun);
const char *nl_usb_open(int network);
void nl_usb_close(void);
int nl_control(int request, int index, uint8_t *out, int len);
int nl_receive(uint8_t *raw);
int nl_transmit(const uint8_t *frame, int n);
#endif
