/* nl_stick.c - start, stop and read the wifistick program, see nl_stick.h. */
#include "nl_stick.h"
#include "nl_setup.h"
#include "nl_sys.h"

#define STOP_MS 10000               /* a transfer in work ends first: a closed pipe under it upsets io-usb */

static int g_pid;

static void forget(const char *name) {
    char path[200];
    nl_state_path(path, sizeof path, name);
    unlink(path);
}

void nl_stick_network(const char *ssid, const char *psk) {
    char path[200], text[128];
    if (!ssid[0] || !psk[0]) { forget("wifistick-conf"); return; }
    nl_state_path(path, sizeof path, "wifistick-conf");
    snprintf(text, sizeof text, "%s\n%s\n", ssid, psk);
    if (nl_write_private(path, text)) nl_log("setup: cannot write the stick's network");
    memset(text, 0, sizeof text);
}

int nl_stick_start(const char *program, const char *firmware, const char *tun) {
    char conf[200];
    forget("wifistick-status");
    forget("wifistick-lease");
    nl_state_path(conf, sizeof conf, "wifistick-conf");
    const char *argv[] = {program, "--state", g_state, "--firmware", firmware, "--conf", conf, "--tun", tun, 0};
    g_pid = nl_spawn(argv, 0);
    return g_pid > 0 ? 0 : -1;
}

void nl_stick_stop(void) {
    nl_pid_stop_in(g_pid, STOP_MS);
    g_pid = 0;
    forget("wifistick-conf");
    forget("wifistick-status");
    forget("wifistick-lease");
}

void nl_stick_stop_strays(const char *pidin) {
    int pids[8];
    int n = nl_pidin_find(pidin, "wifistick", "--state", pids, 8);
    for (int i = 0; i < n; i++)
        if (pids[i] != g_pid) nl_pid_stop_in(pids[i], STOP_MS);
}

int nl_stick_alive(void) { return nl_pid_alive(g_pid); }

int nl_stick_state(void) {
    char path[200], text[128];
    if (!nl_stick_alive()) return NL_STICK_NONE;
    nl_state_path(path, sizeof path, "wifistick-status");
    if (nl_read_file(path, text, sizeof text) <= 0) return NL_STICK_STARTING;
    int word = nl_stick_word(text);
    return word ? word : NL_STICK_STARTING;
}

int nl_stick_lease_text(char *text, int cap) {
    char path[200];
    text[0] = 0;
    if (!nl_stick_alive()) return 0;
    nl_state_path(path, sizeof path, "wifistick-lease");
    if (nl_read_file(path, text, cap) <= 0) text[0] = 0;
    return text[0] != 0;
}
