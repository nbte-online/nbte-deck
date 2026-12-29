/* nl_wpa.h - talks to the unit's wpa_supplicant (0.7.3) over its control socket: the list of networks and joining.
 *
 * The program answers short text commands on a local datagram socket <dir>/<interface>. The same way works for the
 * copy NetLink starts and for the one the unit's own network service may already run on the interface: two copies on
 * one interface would fight over the radio. Nothing is saved in the program's configuration.
 */
#ifndef NL_WPA_H
#define NL_WPA_H

/* Use the control socket <dir>/<iface> of network stack `stack` ("" = the main one). -> 1 it answers. */
int nl_wpa_open(const char *dir, const char *iface, const char *stack);
int nl_wpa_alive(void);                         /* the opened one still answers */
void nl_wpa_close(void);

int nl_wpa_searching(void);                     /* a search is running: a new one would start it over */
int nl_wpa_scan(void);                          /* start a search; its results come seconds later. -> 1 accepted */
/* The protected networks seen, strongest first, as an ESP32 `scan` reply: "ok scan 2: My iPhone (-48) | Home (-80)"
 * (read by nl_scan_names). Names are the exact bytes of the air frame. -> count, -1 no answer. */
int nl_wpa_networks(char *out, int cap);

int nl_wpa_join(const char *ssid, const char *psk);     /* join this WPA2 network only. -> its number, -1 refused */
int nl_wpa_joined(void);                        /* 1 connected and the password was right */
void nl_wpa_forget(int network);
void nl_wpa_forget_all(void);
void nl_wpa_quit(void);                         /* the program ends */

#endif
