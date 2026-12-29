/* nl_wpa.c - see nl_wpa.h. */
#include "nl_wpa.h"
#include "nl_net.h"
#include "nl_setup.h"
#include "nl_sys.h"

#ifndef QNX_TARGET
#include <sys/un.h>
#endif

#define ANSWER_MS 1000          /* one command; the program answers from memory */
#define LIST_MS 3000            /* the whole list */
#define MOST_SEEN 64            /* networks asked for */
#define MOST_KEPT NL_SCAN_MAX   /* networks listed: the rows of the screen */

typedef struct {
    char name[NL_SSID_BYTES];
    int level;
} Seen;

static int g_wpa_fd = -1;
static char g_wpa_own[160];     /* our end of the socket: the program needs an address to answer to */
static char g_wpa_reply[4096];

/* One command. -> length of the answer in g_wpa_reply, -1 none. */
static int ask(const char *command) {
    struct pollfd p = {g_wpa_fd, NL_POLLIN, 0};
    if (g_wpa_fd < 0) return -1;
    while (poll(&p, 1, 0) > 0)                       /* a late answer to an earlier command */
        if (recv(g_wpa_fd, g_wpa_reply, sizeof g_wpa_reply, 0) < 0) return -1;
    if (send(g_wpa_fd, command, strlen(command), 0) < 0 || poll(&p, 1, ANSWER_MS) <= 0) return -1;
    int n = (int)recv(g_wpa_fd, g_wpa_reply, sizeof g_wpa_reply - 1, 0);
    if (n < 0) return -1;
    g_wpa_reply[n] = 0;
    return n;
}

static int accepted(const char *command) { return ask(command) >= 2 && !strncmp(g_wpa_reply, "OK", 2); }

static int local_address(struct sockaddr_un *a, const char *path) {
    memset(a, 0, sizeof *a);
    a->sun_family = AF_UNIX;
    if (strlen(path) >= sizeof a->sun_path) return 0;
    memcpy(a->sun_path, path, strlen(path));
#ifdef QNX_TARGET
    a->sun_len = sizeof *a;
#endif
    return 1;
}

int nl_wpa_open(const char *dir, const char *iface, const char *stack) {
    struct sockaddr_un own, theirs;
    char path[160];
    nl_wpa_close();
    snprintf(path, sizeof path, "%s/%s", dir, iface);
    if (access(path, F_OK) || !local_address(&theirs, path)) return 0;
    snprintf(g_wpa_own, sizeof g_wpa_own, "%s/netlink", dir);
    if (!local_address(&own, g_wpa_own)) return 0;
#ifdef QNX_TARGET
    if (stack[0]) setenv("SOCK", stack, 1); else unsetenv("SOCK");
#else
    (void)stack;
#endif
    g_wpa_fd = socket(AF_UNIX, SOCK_DGRAM, 0);
#ifdef QNX_TARGET
    unsetenv("SOCK");
#endif
    unlink(g_wpa_own);
    if (g_wpa_fd >= 0 && !bind(g_wpa_fd, (struct sockaddr *)&own, sizeof own) &&
        !connect(g_wpa_fd, (struct sockaddr *)&theirs, sizeof theirs) && nl_wpa_alive()) return 1;
    nl_wpa_close();
    return 0;
}

int nl_wpa_alive(void) { return ask("PING") >= 4 && !strncmp(g_wpa_reply, "PONG", 4); }

void nl_wpa_close(void) {
    if (g_wpa_fd < 0) return;
    close(g_wpa_fd);
    g_wpa_fd = -1;
    unlink(g_wpa_own);
}

int nl_wpa_scan(void) { return accepted("SCAN"); }

/* the value of the reply's "key=..." line, 0 when there is none */
static const char *field(const char *key) {
    size_t n = strlen(key);
    for (const char *line = g_wpa_reply; line; line = strchr(line, '\n')) {
        if (*line == '\n') line++;
        if (!strncmp(line, key, n) && line[n] == '=') return line + n + 1;
    }
    return 0;
}

static int hex_digit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

static int hex_byte(const char *p) {
    int high = hex_digit(p[0]), low = high < 0 ? -1 : hex_digit(p[1]);
    return low < 0 ? -1 : high << 4 | low;
}

/* The name and whether there is a password, from the information elements (hex: id, length, body). The program's own
 * "ssid=" line has every letter that is not ASCII replaced, so the name is taken from the elements. */
static int read_elements(const char *hex, Seen *seen) {
    int id, len, locked = 0;
    seen->name[0] = 0;
    while (hex && (id = hex_byte(hex)) >= 0 && (len = hex_byte(hex + 2)) >= 0) {
        hex += 4;
        if (strspn(hex, "0123456789abcdef") < (size_t)len * 2) break;
        if (id == 0 && len > 0 && len < NL_SSID_BYTES) {
            for (int i = 0; i < len; i++) {
                int c = hex_byte(hex + 2 * i);
                if (c < ' ') return 0;               /* zeros: a hidden network; the rest cannot be shown */
                seen->name[i] = (char)c;
            }
            seen->name[len] = 0;
        }
        if (id == 48 || (id == 221 && !strncmp(hex, "0050f201", 8))) locked = 1;     /* RSN, WPA */
        hex += 2 * len;
    }
    return seen->name[0] && locked;
}

/* Keeps the list sorted by level, one entry for each name (a network may have several stations). */
static int keep(Seen *list, int count, const Seen *add) {
    int at = 0;
    for (int i = 0; i < count; i++) {
        if (strcmp(list[i].name, add->name)) continue;
        if (list[i].level >= add->level) return count;
        memmove(list + i, list + i + 1, (size_t)(--count - i) * sizeof *list);
        break;
    }
    while (at < count && list[at].level >= add->level) at++;
    if (at >= MOST_KEPT) return count;
    if (count == MOST_KEPT) count--;
    memmove(list + at + 1, list + at, (size_t)(count - at) * sizeof *list);
    list[at] = *add;
    return count + 1;
}

int nl_wpa_networks(char *out, int cap) {
    Seen list[MOST_KEPT], seen;
    char command[16];
    int count = 0;
    long until = nl_now_ms() + LIST_MS;
    for (int i = 0; i < MOST_SEEN && nl_now_ms() < until; i++) {
        snprintf(command, sizeof command, "BSS %d", i);
        int n = ask(command);
        if (n < 0) return -1;
        if (n == 0 || !strncmp(g_wpa_reply, "FAIL", 4)) break;             /* past the last one */
        const char *level = field("level");
        seen.level = level ? (int)strtol(level, 0, 10) : -100;
        if (seen.level > 63) seen.level -= 256;     /* the driver's byte comes without its sign: 214 is -42 dBm */
        if (read_elements(field("ie"), &seen)) count = keep(list, count, &seen);
    }
    int len = snprintf(out, (size_t)cap, "ok scan %d:", count);
    for (int i = 0; i < count && len < cap - 48; i++)
        len += snprintf(out + len, (size_t)(cap - len), "%s %s (%d)", i ? " |" : "", list[i].name, list[i].level);
    return count;
}

static int set(int network, const char *what, const char *value) {
    char command[160];
    snprintf(command, sizeof command, "SET_NETWORK %d %s %s", network, what, value);
    int ok = accepted(command);
    memset(command, 0, sizeof command);
    return ok;
}

int nl_wpa_join(const char *ssid, const char *psk) {
    char name[2 * NL_SSID_BYTES], pass[72], command[32];
    int n = ask("ADD_NETWORK");
    if (n <= 0 || g_wpa_reply[0] < '0' || g_wpa_reply[0] > '9') return -1;
    int network = (int)strtol(g_wpa_reply, 0, 10);
    for (n = 0; ssid[n] && n < NL_SSID_BYTES - 1; n++)              /* hex: any letter, also a quote mark */
        snprintf(name + 2 * n, 3, "%02x", (unsigned char)ssid[n]);
    snprintf(pass, sizeof pass, "\"%s\"", psk);
    snprintf(command, sizeof command, "SELECT_NETWORK %d", network);
    int ok = set(network, "ssid", name) && set(network, "psk", pass) && set(network, "key_mgmt", "WPA-PSK") &&
             set(network, "scan_ssid", "1") && accepted(command);
    memset(pass, 0, sizeof pass);
    if (ok) return network;
    nl_wpa_forget(network);
    return -1;
}

static int in_state(const char *name) {
    if (ask("STATUS") < 0) return 0;
    const char *state = field("wpa_state");
    return state && !strncmp(state, name, strlen(name));
}

int nl_wpa_searching(void) { return in_state("SCANNING"); }

int nl_wpa_joined(void) { return in_state("COMPLETED"); }

void nl_wpa_forget_all(void) { accepted("REMOVE_NETWORK all"); }

void nl_wpa_quit(void) { accepted("TERMINATE"); }

void nl_wpa_forget(int network) {
    char command[32];
    if (network < 0) return;
    snprintf(command, sizeof command, "REMOVE_NETWORK %d", network);
    accepted(command);
}
