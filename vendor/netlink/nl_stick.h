/* nl_stick.h - the wifistick program (wifi/): NetLink's driver for a USB Wi-Fi stick, run beside the daemon.
 *
 * The daemon starts it, hands it the hotspot in a RAM file and reads what it writes: a status word, the address the
 * hotspot gave, the networks around (wifi-scan). A program of its own, so a fault in the driver ends only the driver.
 */
#ifndef NL_STICK_H
#define NL_STICK_H

/* Give it the hotspot; it notices the change itself. Without a name the file is removed: it only lists networks. */
void nl_stick_network(const char *ssid, const char *psk);
int nl_stick_start(const char *program, const char *firmware, const char *tun);  /* -> 0 ok, -1 failed */
/* It gives the stick back to the unit's USB stack before it ends, so it gets longer than other tools. */
void nl_stick_stop(void);
/* Programs left behind by an earlier daemon; `pidin` is the output of `pidin arg`. */
void nl_stick_stop_strays(const char *pidin);
int nl_stick_alive(void);
int nl_stick_state(void);                       /* NL_STICK_*, NL_STICK_NONE when it does not run */
int nl_stick_lease_text(char *text, int cap);   /* "ip gateway mask"; "" and 0 without an address */

#endif
