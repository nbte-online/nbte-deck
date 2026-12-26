/* nl_setup_run.c - NetLink Setup in the daemon: probes, actions, requests, setup.txt; see nl_setup_run.h. */
#include "nl_sys.h"
#include "nl_setup.h"
#include "nl_setup_run.h"

#define BIG 65536
#define PROBE_MS 2000
#define FIREWALL_PROBE_MS 10000
#define OUR_RULE "pass quick on %s all\n"

static struct {
    char coding_shell[160];     /* the coding shell, reads commands on stdin */
    char pan_param[48];         /* the coding parameter of the PAN profile */
    char pan_on_value[64];      /* its "on" value when it cannot be derived from the "off" one */
    int coding_timeout_ms;
    char bt_iface[16];          /* prefix of the Bluetooth PAN interface */
    char wifi_iface[64];        /* prefixes of the Wi-Fi client interface, comma-separated */
    char wifi_sock[32];         /* io-pkt stack of the Wi-Fi client, "" default */
    char wifi_driver[32];       /* wpa_supplicant -D, "" not passed */
    char wpa_supplicant[160];
    char pf_anchor_bt[32], pf_anchor_wifi[32];
    char usb_sock[32];          /* our io-pkt stack for the ESP32 USB network */
    int usb_instance;           /* its io-pkt -i instance */
    char esp_addr[24];          /* the ESP32 on its USB network */
    unsigned esp_port;
    char esp_path[64];          /* takes ssid=...&psk=... */
    char esp_local[24];         /* our end of the USB-serial link (tun0 on /nbte) */
    unsigned serial_baud;       /* devc-serusb -b, the ESP32 firmware's SERIAL_BAUD */
    char slip_tun[64];          /* the tun device of /nbte, "" = <usb_sock>/dev/tun0 */
    char self[200];             /* netlink-qnx itself (for "slip"), "" = <plugin dir>/netlink-qnx */
    char data[160];             /* owner state: /var/opt/netlink on the car */
    char deck_backup[160];      /* App Installer backups of old plugin folders: <dir>/NetLink.<stamp>/ */
    char tool_dir[160];         /* tests and the emulator: take the system tools only from here */
    int usb_risky;              /* 1 = also try iPhone variants B and D (lab only, NL_USB_RISKY) */
    int usb_phone_test;         /* 1 = the iPhone USB test may be chosen; off: it restarted the car's head unit */
    int esp_quiet_ms;           /* no ESP32 reply this long: restart the pump (tests shorten it) */
} K;

static char g_dir[200];
static NlPostFn g_post;
static int g_path, g_winner;
static struct {
    int pid, mounted, mount_rc, started, dhcp, won;
    long deadline, wait_until, resume, settle;
    int restore, attempt, pump;
    char gateway[16];
    char classes[512], before[1536], seen[1536];
} g_phone;
static char g_report[20000];     /* usb-setup.txt: kept in the data folder too, a crash must not lose it */
static int g_usb_crashed;        /* variants a restart cut off (bit mask): never tried again */
static long g_dhcp_until, g_lte_poll, g_route_retry;
static char g_lte[120];
static int g_plugged;            /* what nl_usb_lte_plugged saw while another path is chosen */
static long g_next_plug_scan;
static char g_ssid[40], g_psk[72];
static NlFacts F;
static char g_pan_raw[64];      /* PAN value as the coding shell printed it */
static char g_pan_full[112];    /* GROUP.FUNC for setc / caflist (from getc), else pan_param */
static char g_pan_group[64];
static int g_confirmed;
static char g_status[48];
static long g_next[NL_ACT_CHECK + 1];
static long g_next_probe, g_next_firewall_probe;
static int g_wpa_pid;
static char g_dhcp_ifaces[3][16];   /* interfaces we started dhcp.client for (stopped on reset) */
static int g_checks_at_ip = -1;
static char g_ip_seen[16];
static char g_last_screen[1024];
static char g_out[BIG];
static int g_serial, g_ser_vid, g_ser_did;  /* esp-usb: a USB-serial ESP32 (no CDC network): SLIP over tun0 */
static int g_serusb_pid, g_slip_pid, g_usb_kind_known, g_slip_restarts;
static long g_slip_at;                  /* nl_now_ms() when the pump started */
static int g_hotspot_new;               /* a hotspot was just entered: send it, even the same name (new password) */
#define ESP_QUIET_MS 45000              /* the pump asks `status` every 10 s: this long without a reply = dead link */

void nl_setup_conf_defaults(void) {
    memset(&K, 0, sizeof K);
    snprintf(K.coding_shell, sizeof K.coding_shell, "/opt/sys/bin/sysetshellevo");
    snprintf(K.pan_param, sizeof K.pan_param, "PAN_PROFILE");
    K.coding_timeout_ms = 20000;
    snprintf(K.bt_iface, sizeof K.bt_iface, "pan");
    snprintf(K.wifi_iface, sizeof K.wifi_iface, "sta,mlan,wlan");
    snprintf(K.wpa_supplicant, sizeof K.wpa_supplicant, "/opt/conn/bin/wpa_supplicant");
    snprintf(K.pf_anchor_bt, sizeof K.pf_anchor_bt, "filter_BT1");
    snprintf(K.pf_anchor_wifi, sizeof K.pf_anchor_wifi, "filter_USB");
    snprintf(K.usb_sock, sizeof K.usb_sock, "/nbte");
    K.usb_instance = 5;
    snprintf(K.esp_addr, sizeof K.esp_addr, "192.168.7.1");
    K.esp_port = 80;
    snprintf(K.esp_path, sizeof K.esp_path, "/nbte/hotspot");
    snprintf(K.esp_local, sizeof K.esp_local, "192.168.7.2");
    K.serial_baud = 921600;
    K.esp_quiet_ms = ESP_QUIET_MS;
}

int nl_setup_conf_key(const char *k, const char *v) {
#define STR(name, field) if (!strcmp(k, name)) { snprintf(K.field, sizeof K.field, "%s", v); return 1; }
    STR("coding_shell", coding_shell) STR("pan_param", pan_param) STR("pan_on_value", pan_on_value)
    STR("bt_iface", bt_iface) STR("wifi_iface", wifi_iface) STR("wifi_sock", wifi_sock)
    STR("wifi_driver", wifi_driver) STR("wpa_supplicant", wpa_supplicant) STR("pf_anchor_bt", pf_anchor_bt)
    STR("pf_anchor_wifi", pf_anchor_wifi) STR("usb_sock", usb_sock) STR("esp_addr", esp_addr)
    STR("esp_path", esp_path) STR("tool_dir", tool_dir) STR("esp_local", esp_local) STR("slip_tun", slip_tun)
    STR("self", self)
#ifndef QNX_TARGET
    STR("data_dir", data) STR("deck_backup", deck_backup)
#endif
#undef STR
    if (!strcmp(k, "coding_timeout")) { K.coding_timeout_ms = (int)strtol(v, 0, 10) * 1000; return 1; }
    if (!strcmp(k, "usb_instance")) { K.usb_instance = (int)strtol(v, 0, 10); return 1; }
    if (!strcmp(k, "esp_port")) { K.esp_port = (unsigned)strtol(v, 0, 10); return 1; }
    if (!strcmp(k, "serial_baud")) { K.serial_baud = (unsigned)strtol(v, 0, 10); return 1; }
    if (!strcmp(k, "esp_quiet")) { K.esp_quiet_ms = (int)strtol(v, 0, 10) * 1000; return 1; }
    if (!strcmp(k, "usb_risky")) { K.usb_risky = !strcmp(v, "1"); return 1; }
    if (!strcmp(k, "usb_phone_test")) { K.usb_phone_test = !strcmp(v, "1"); return 1; }
    return 0;
}

/* ---- helpers ------------------------------------------------------------------------------------------------ */
static void status(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g_status, sizeof g_status, fmt, ap);
    va_end(ap);
    nl_log("setup: %s", g_status);
}

/* full path of a system tool; four rotating buffers, so two argv arrays can be built side by side */
static const char *tool(const char *name) {
    static const char *const dirs[] = {"/bin", "/sbin", "/usr/bin", "/usr/sbin", "/proc/boot", 0};
    static char paths[4][224];
    static int next;
    char *path = paths[next++ & 3];
    if (K.tool_dir[0]) { snprintf(path, sizeof paths[0], "%s/%s", K.tool_dir, name); return path; }
    for (int i = 0; dirs[i]; i++) {
        snprintf(path, sizeof paths[0], "%s/%s", dirs[i], name);
        if (access(path, X_OK) == 0) return path;
    }
    snprintf(path, sizeof paths[0], "/bin/%s", name);
    return path;
}

static const char *path_sock(void) {
    if (g_path == NL_PATH_USB_SETUP && F.usb_variant != NL_USB_MAIN) return K.usb_sock;
    if (g_path == NL_PATH_ESP_USB) return K.usb_sock;
    if (g_path == NL_PATH_WIFI) return K.wifi_sock;
    return "";
}

const char *nl_setup_check_sock(void) {
    return g_path == NL_PATH_USB_SETUP && F.iface_ip[0] ? path_sock() : 0;
}

static const char *path_anchor(void) {
    if (nl_path_uses_pan(g_path)) return K.pf_anchor_bt;
    if (g_path == NL_PATH_LTE_USB) return "filter_USB";
    if (g_path == NL_PATH_WIFI) return K.pf_anchor_wifi;
    return "";
}

/* run a tool on io-pkt stack `sock`: the "SOCK=..." env entry, or none */
static int run_on(const char *sock, const char *const argv[], const char *input, char *out, int cap, int ms) {
    char env0[48];
    const char *env[2] = {0, 0};
    if (sock && sock[0]) { snprintf(env0, sizeof env0, "SOCK=%s", sock); env[0] = env0; }
    return nl_run(argv, env, input, out, cap, ms);
}

static int spawn_on(const char *sock, const char *const argv[]) {
    char env0[48];
    const char *env[2] = {0, 0};
    if (sock && sock[0]) { snprintf(env0, sizeof env0, "SOCK=%s", sock); env[0] = env0; }
    return nl_spawn(argv, env);
}

static void marker_path(char *dst, int cap) { nl_state_path(dst, cap, "coding-written"); }

static void conf_path(char *dst, int cap) { snprintf(dst, (size_t)cap, "%s/setup.conf", K.data); }

#ifdef QNX_TARGET
int chmod(const char *path, mode_t mode);
#endif

static int store_private(const char *path, const char *text) {
    char tmp[512];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    if (nl_write_private(tmp, text) == 0 && rename(tmp, path) == 0) return 0;
    unlink(tmp);
    return -1;
}

static int migrate_file_from(const char *src_dir, const char *name) {
    char from[512], to[512];
    snprintf(from, sizeof from, "%s/%s", src_dir, name);
    snprintf(to, sizeof to, "%s/%s", K.data, name);
    if (access(to, F_OK) == 0) return 1;
    char tmp[520];
    snprintf(tmp, sizeof tmp, "%s.tmp", to);
    int src = open(from, O_RDONLY);
    if (src < 0) return 0;
    unlink(tmp);
    int dst = open(tmp, O_CREAT | O_WRONLY | O_TRUNC, 0600);
    int n = -1;
    if (dst >= 0) {
        while ((n = (int)read(src, g_out, sizeof g_out)) > 0) {
            if (write(dst, g_out, (size_t)n) != n) break;
        }
        if (close(dst)) n = -1;
    }
    close(src);
    memset(g_out, 0, sizeof g_out);
    if (!n && !rename(tmp, to)) return 1;
    unlink(tmp);
    return 0;
}

static int migrate_file(const char *name) { return migrate_file_from(g_dir, name); }

/* An old App Installer (before 1.6.0) replaced the whole plugin folder on update and left setup.conf only in its
 * backup of the previous folder: take the newest NetLink.<stamp> that still holds one. */
static int newest_deck_backup(char *dst, int cap) {
    char path[512];
    unsigned long best = 0;
    DIR *dir = opendir(K.deck_backup);
    void *entry;
    if (!dir) return 0;
    while ((entry = readdir(dir))) {
        const char *name = qm_dirent_name(entry);
        if (strncmp(name, "NetLink.", 8)) continue;
        unsigned long stamp = (unsigned long)strtol(name + 8, 0, 10);
        snprintf(path, sizeof path, "%s/%s/setup.conf", K.deck_backup, name);
        if (stamp > best && access(path, F_OK) == 0) {
            best = stamp;
            snprintf(dst, (size_t)cap, "%s/%s", K.deck_backup, name);
        }
    }
    closedir(dir);
    return best != 0;
}

static int migrate_backups(const char *src_dir) {
    char path[512];
    snprintf(path, sizeof path, "%s/backups", src_dir);
    DIR *dir = opendir(path);
    if (!dir) return access(path, F_OK) != 0;
    void *entry;
    int ok = 1;
    while ((entry = readdir(dir))) {
        const char *name = qm_dirent_name(entry);
        if (*name == '.') continue;
        char rel[280];
        snprintf(rel, sizeof rel, "backups/%s", name);
        if (!migrate_file_from(src_dir, rel)) ok = 0;
    }
    closedir(dir);
    return ok;
}

static int prepare_data(void) {
    char path[256];
#ifdef QNX_TARGET
    snprintf(K.data, sizeof K.data, "/var/opt/netlink");
    snprintf(K.deck_backup, sizeof K.deck_backup, "/var/opt/nbtdeck/backup");
#else
    if (!K.data[0]) nl_state_path(K.data, sizeof K.data, "data");
#endif
    snprintf(path, sizeof path, "%s", K.data);
    for (char *p = path + 1; *p; p++) {
        if (*p != '/') continue;
        *p = 0;
        if (access(path, F_OK) != 0) mkdir(path, 0700);
        *p = '/';
    }
    mkdir(path, 0700);
    if (chmod(path, 0700)) return 0;
    snprintf(path, sizeof path, "%s/backups", K.data);
    mkdir(path, 0700);
    if (chmod(path, 0700)) return 0;
    conf_path(path, sizeof path);
    if (access(path, F_OK) == 0) return chmod(path, 0600) == 0;
    snprintf(path, sizeof path, "%s/setup.conf", g_dir);
    if (access(path, F_OK) == 0)
        return migrate_backups(g_dir) && migrate_file("setup.conf");
    if (!newest_deck_backup(path, sizeof path)) return 1;
    nl_log("setup: restoring the saved setup from the App Installer backup");
    return migrate_backups(path) && migrate_file_from(path, "setup.conf");
}

static void save_conf(void) {
    char path[240], text[256];
    conf_path(path, sizeof path);
    snprintf(text, sizeof text, "path=%s\nssid=%s\npsk=%s\n", nl_path_key(g_path), g_ssid, g_psk);
    if (g_winner) {
        size_t n = strlen(text);
        snprintf(text + n, sizeof text - n, "usb_variant=%c\n", g_winner);
    }
    if (store_private(path, text) != 0) status("Cannot save setup.conf");
}

static void load_conf(void) {
    char path[240], text[512];
    conf_path(path, sizeof path);
    if (nl_read_file(path, text, sizeof text) < 0) return;
    for (char *line = text; line && *line;) {
        char *next = strchr(line, '\n');
        if (next) *next++ = 0;
        char *eq = strchr(line, '=');
        if (eq) {
            *eq = 0;
            if (!strcmp(line, "path")) g_path = nl_path_parse(eq + 1);
            else if (!strcmp(line, "usb_variant") && eq[1] >= 'A' && eq[1] <= 'E' && !eq[2]) g_winner = eq[1];
            else if (!strcmp(line, "ssid")) snprintf(g_ssid, sizeof g_ssid, "%s", eq + 1);
            else if (!strcmp(line, "psk")) snprintf(g_psk, sizeof g_psk, "%s", eq + 1);
        }
        line = next;
    }
    if (g_winner && !K.usb_risky && (NL_USB_RISKY >> (g_winner - 'A') & 1)) g_winner = 0;
    memset(text, 0, sizeof text);
}

/* ---- coding ------------------------------------------------------------------------------------------------- */
static int coding(const char *script) {
    const char *argv[] = {K.coding_shell, 0};
    int r = nl_run(argv, 0, script, g_out, sizeof g_out, K.coding_timeout_ms);
    if (r < 0) nl_log("setup: coding shell %s: %s", K.coding_shell, r == -1 ? "timed out" : "cannot start");
    return r;
}

/* getc -> 1 on, 0 off, -1 unreadable; `raw` gets the printed value */
static int coding_get(char *raw, int cap) {
    char script[96];
    snprintf(script, sizeof script, "getc %s\nexit\n", K.pan_param);
    if (coding(script) < 0) return -1;
    int v = nl_coding_value(g_out, K.pan_param, raw, cap);
    if (strchr(K.pan_param, '.')) snprintf(g_pan_full, sizeof g_pan_full, "%s", K.pan_param);
    else if (nl_coding_group(g_out, K.pan_param, g_pan_group, sizeof g_pan_group))
        snprintf(g_pan_full, sizeof g_pan_full, "%s.%s", g_pan_group, K.pan_param);
    if (v < 0) nl_log("setup: getc %s gave no readable value: %.120s", K.pan_param, g_out);
    return v;
}

static int coding_set(const char *value) {
    char script[160];
    snprintf(script, sizeof script, "setc %s=%s\nstore\nexit\n", g_pan_full[0] ? g_pan_full : K.pan_param, value);
    return coding(script);
}

static void read_coding(void) {
    int v = coding_get(g_pan_raw, sizeof g_pan_raw);
    F.coding_error = v < 0;
    F.pan_coded = v;
    if (v >= 0) {                                    /* the screen line is short; the raw value goes to the log */
        nl_log("setup: %s = %s", K.pan_param, g_pan_raw);
        status("PAN profile: %s", v ? "on" : "off");
    }
}

static int save_backup(void) {
    char dir[240], path[280];
    char script[96];
    snprintf(script, sizeof script, "dumpc %s\nexit\n", g_pan_group);   /* the group of the PAN profile */
    if (coding(script) < 0 || strlen(g_out) < 64) return 0;
    snprintf(dir, sizeof dir, "%s/backups", K.data);
    mkdir(dir, 0700);
    snprintf(path, sizeof path, "%s/coding-%ld.txt", dir, (long)time(0));
    if (nl_write_private(path, g_out) != 0) return 0;
    nl_log("setup: coding backup %s (%d bytes)", path, (int)strlen(g_out));
    snprintf(path, sizeof path, "%s/pan-before.txt", dir);
    if (access(path, F_OK) != 0) {                   /* the value before our first write stays the restore point */
        char line[80];
        snprintf(line, sizeof line, "%s\n", g_pan_raw);
        if (nl_write_private(path, line) != 0) return 0;
    }
    return 1;
}

static int on_value(char *on, int cap) {
    if (K.pan_on_value[0]) { snprintf(on, (size_t)cap, "%s", K.pan_on_value); return 1; }
    if (nl_coding_on_from_off(g_pan_raw, on, cap)) return 1;
    char script[140];
    snprintf(script, sizeof script, "caflist %s.*\nexit\n", g_pan_full[0] ? g_pan_full : K.pan_param);
    if (coding(script) < 0) return 0;
    return nl_coding_on_value(g_out, K.pan_param, on, cap);
}

static void mark_written(void) {
    char path[200];
    marker_path(path, sizeof path);
    nl_write_file(path, "1\n");
}

/* backup -> setc + store -> read back -> rollback when it did not stick */
static void write_coding(void) {
    char on[64], raw[64];
    g_confirmed = 0;                                 /* one attempt per Confirm */
    if (!g_pan_raw[0]) { status("PAN value unknown: not written"); return; }
    if (!save_backup()) { status("Coding backup failed: not written"); return; }
    if (!on_value(on, sizeof on)) { status("No PAN on value: set pan_on_value"); return; }
    nl_log("setup: writing %s=%s (was %s)", K.pan_param, on, g_pan_raw);
    coding_set(on);
    if (coding_get(raw, sizeof raw) == 1) {
        mark_written();
        F.pan_coded = 1;
        snprintf(g_pan_raw, sizeof g_pan_raw, "%s", raw);
        nl_log("setup: %s = %s", K.pan_param, raw);
        status("Coding written: PAN on");
        return;
    }
    coding_set(g_pan_raw);
    F.pan_coded = -1;
    status("Coding did not take: rolled back");
}

/* ---- network ------------------------------------------------------------------------------------------------ */
static int find_iface(const char *text) {
    char list[64];
    snprintf(list, sizeof list, "%s", g_path == NL_PATH_WIFI ? K.wifi_iface :
                                      g_path == NL_PATH_ESP_USB ? "ecm,tun" : K.bt_iface);
    for (char *p = list; p && *p;) {
        char *comma = strchr(p, ',');
        if (comma) *comma++ = 0;
        if (nl_ifconfig_find(text, p, 0, F.iface, sizeof F.iface, F.iface_ip, sizeof F.iface_ip)) return 1;
        p = comma;
    }
    return 0;
}

static int usb_scan(int *bus, int *dev) {
    static char pidin[16384];
    const char *ps[] = {tool("pidin"), "arg", 0};
    const char *usb[] = {tool("usb"), "-v", 0};
    if (g_path == NL_PATH_USB_SETUP) {
        if (nl_run(usb, 0, 0, g_out, sizeof g_out, 3000)) return 0;
        g_phone.pid = nl_usb_iphone(g_out, g_phone.classes, sizeof g_phone.classes);
        return g_phone.pid != 0;
    }
    int busy[8];
    nl_run(ps, 0, 0, pidin, sizeof pidin, 3000);
    int nbusy = nl_pidin_usb_busy(pidin, busy, 8);
    if (nl_run(usb, 0, 0, g_out, sizeof g_out, 3000) < 0) return 0;
    if (g_path == NL_PATH_LTE_USB)
        return nl_usb_find_lte(g_out, busy, nbusy, bus, dev, &F.usb_present);
    if (nl_usb_find_net(g_out, busy, nbusy, bus, dev)) { g_serial = 0; return 1; }
    g_serial = nl_usb_find_serial(g_out, &g_ser_vid, &g_ser_did);
    return 0;
}

/* the ESP32 answered `status` lately: the pump writes esp-status on every reply */
static char g_heard[24];                 /* the pump's reply count (esp-heard) as last seen */
static long g_heard_at;                  /* nl_now_ms() when it last changed */

/* the ESP32 answered within esp_quiet: the pump counts its status replies in esp-heard (no stat() on QNX here) */
static int esp_fresh(void) {
    char path[200], text[24] = "";
    nl_state_path(path, sizeof path, "esp-heard");
    if (nl_read_file(path, text, sizeof text) > 0 && strcmp(text, g_heard)) {
        snprintf(g_heard, sizeof g_heard, "%s", text);
        g_heard_at = nl_now_ms();
    }
    return g_heard_at && nl_now_ms() - g_heard_at < K.esp_quiet_ms;
}

/* A live pump alone is not a link: after a head unit restart the ESP32 may still boot, or the serial port hangs
 * (car 2026-12-18: no link until one more restart). No reply for esp_quiet: restart the pump, every second
 * time the USB serial driver too, so the port is found again. */
static int serial_up(void) {
    if (!g_serial || !nl_pid_alive(g_slip_pid)) return 0;
    if (esp_fresh() || nl_now_ms() - g_slip_at < K.esp_quiet_ms) return 1;
    status("ESP32 does not answer: restarting the link");
    nl_pid_stop(g_slip_pid);
    g_slip_pid = 0;
    if (++g_slip_restarts % 2 == 0) {
        nl_pid_stop(g_serusb_pid);
        g_serusb_pid = 0;
    }
    return 0;
}

/* the ESP32 already keeps our hotspot (NVS, survives its restarts): no need to send the password again */
static int esp_has_hotspot(void) {
    char path[200], text[512], want[64];
    if (!g_ssid[0]) return 0;
    nl_state_path(path, sizeof path, "esp-status");
    if (nl_read_file(path, text, sizeof text) <= 0) return 0;
    snprintf(want, sizeof want, " ssid=%s ", g_ssid);
    return strstr(text, want) != 0;
}

/* the ESP32 is already online (wifi=up): it keeps a hotspot of its own, the hotspot steps are done (T39) */
static int esp_online(void) {
    char path[200], text[512];
    nl_state_path(path, sizeof path, "esp-status");
    return nl_read_file(path, text, sizeof text) > 0 && strstr(text, " wifi=up") != 0;
}

/* what the ESP32 reports (the pump keeps its last replies in <state>), shown on the status row */
static void esp_note(void) {
    char path[200], text[512], note[48] = "";
    nl_state_path(path, sizeof path, "esp-status");
    if (nl_read_file(path, text, sizeof text) > 0) {
        const char *ip = strstr(text, " ip=");
        if (strstr(text, "wifi=up") && ip) snprintf(note, sizeof note, "ESP32 online %.*s", (int)strcspn(ip + 4, " "), ip + 4);
        else if (strstr(text, "wifi=connecting")) snprintf(note, sizeof note, "ESP32 joining the hotspot...");
    }
    nl_state_path(path, sizeof path, "esp-scan");
    if (!note[0] && nl_read_file(path, text, sizeof text) > 0) {
        char *list = strchr(text, ':');                  /* "ok scan 2: My iPhone (-48) | Home (-80)" */
        if (list && g_ssid[0] && !strstr(list, g_ssid)) snprintf(note, sizeof note, "ESP32 does not see %s", g_ssid);
        else if (list) snprintf(note, sizeof note, "Seen:%s", list + 1);
    }
    if (note[0] && strcmp(note, g_status)) snprintf(g_status, sizeof g_status, "%s", note);
}

static int firewall_has_rule(void) {
    const char *argv[] = {tool("pfctl"), "-a", path_anchor(), "-s", "rules", 0};
    if (run_on("", argv, 0, g_out, sizeof g_out, 3000) != 0) return 0;
    if (g_path == NL_PATH_LTE_USB) {
        const char *rule = "pass quick on ecm0 all";
        for (const char *p = g_out; p && *p;) {
            size_t len = strcspn(p, "\r\n");
            if (len == strlen(rule) && !strncmp(p, rule, len)) return 1;
            p = p[len] ? p + len + 1 : 0;
        }
        return 0;
    }
    return nl_pf_has_pass(g_out, F.iface);
}

/* Ownership markers in RAM survive daemon restarts but expire with the network stack at reboot. */
static int owned(const char *name, int change) {
    char path[200];
    nl_state_path(path, sizeof path, name);
    if (change > 0) return nl_write_private(path, "1\n") == 0;
    if (change < 0) return unlink(path) == 0;
    return access(path, F_OK) == 0;
}

static void probe_lte(void) {
    int bus, dev;
    int up = 0;
    if (!strcmp(F.iface, "ecm0")) {
        const char *line = strstr(g_out, "ecm0:");
        const char *flags = line ? strstr(line, "<UP") : 0;
        up = flags && flags < line + strcspn(line, "\n");
    }
    F.usb_present = 0;
    F.usb_found = usb_scan(&bus, &dev);
    F.usb_stack = F.usb_found && up;
    if (!F.usb_stack || !F.iface_ip[0]) {
        g_lte[0] = 0;
        g_lte_poll = g_route_retry = 0;
    }
    if (!F.usb_stack) {
        if (!F.usb_found) F.iface[0] = 0;
        F.iface_ip[0] = 0;
        g_dhcp_until = g_next_firewall_probe = 0;
    }
}

static void lte_network(void) {
    long now = nl_now_ms();
    if (!F.firewall_open || !F.iface_ip[0]) return;
    if (!g_route_retry || (!F.online && now >= g_route_retry)) {
        const char *route[] = {tool("route"), "add", "default", "192.168.8.1", 0};
        if (!run_on("", route, 0, g_out, sizeof g_out, 3000)) owned("lte-route", 1);
        g_route_retry = now + 30000;
    }
    if (now >= g_lte_poll) {
        g_status[0] = 0;
        nl_hilink_status(g_lte, sizeof g_lte);
        g_lte_poll = now + 10000;
    }
}

static void probe(int online, const char *local_ip, int checks) {
    char path[200], sockdir[64];
    const char *ifc[] = {tool("ifconfig"), "-a", 0};
    marker_path(path, sizeof path);
    F.coding_written = access(path, F_OK) == 0;
    snprintf(path, sizeof path, "%s/backups/pan-before.txt", K.data);
    F.coding_backup = access(path, F_OK) == 0;
    F.hotspot_known = g_ssid[0] && g_psk[0];
    F.iface[0] = F.iface_ip[0] = 0;
    if (run_on(path_sock(), ifc, 0, g_out, sizeof g_out, 3000) == 0) {
        if (g_path == NL_PATH_LTE_USB)
            nl_ifconfig_find(g_out, "ecm0", 0, F.iface, sizeof F.iface, F.iface_ip, sizeof F.iface_ip);
        else find_iface(g_out);
    }
    if (g_path == NL_PATH_LTE_USB) probe_lte();
    if (g_path == NL_PATH_ESP_USB) {
        int bus, dev;
        snprintf(sockdir, sizeof sockdir, "%s/dev/socket", K.usb_sock);
        F.usb_stack = access(sockdir, F_OK) == 0;
        /* a restarted daemon finds /nbte already up and would skip the scan: learn the device kind once anyway,
         * else a serial ESP32 is taken for a CDC one (TCP to 192.168.7.1, no pump) - car run 2026-12-10 */
        if (F.usb_stack && !g_serial && !g_usb_kind_known) g_usb_kind_known = usb_scan(&bus, &dev) || g_serial;
        if (g_serial) F.usb_stack = F.usb_stack && serial_up();
        F.usb_found = F.usb_stack || usb_scan(&bus, &dev) || g_serial;
        if (g_serial && F.usb_stack && !F.esp_told && !g_hotspot_new) F.esp_told = esp_has_hotspot();
        if (g_serial && F.usb_stack && !g_hotspot_new && esp_online()) F.hotspot_known = F.esp_told = 1;
        if (g_serial && F.usb_stack && !F.online) esp_note();
    }
    if (g_path == NL_PATH_WIFI) F.joined = nl_pid_alive(g_wpa_pid);
    if (!F.iface[0] || (g_path == NL_PATH_LTE_USB && !F.usb_stack)) F.firewall_open = 0;
    else if (path_anchor()[0] && nl_now_ms() >= g_next_firewall_probe) {
        F.firewall_open = firewall_has_rule();       /* the BT stack may reload its anchor: look again */
        g_next_firewall_probe = nl_now_ms() + FIREWALL_PROBE_MS;
    }
    if (g_path == NL_PATH_LTE_USB) lte_network();
    if (strcmp(g_ip_seen, F.iface_ip)) {             /* a new address: older checks do not count */
        snprintf(g_ip_seen, sizeof g_ip_seen, "%s", F.iface_ip);
        g_checks_at_ip = checks;
    }
    F.online = online && F.iface_ip[0] && local_ip && !strcmp(local_ip, F.iface_ip);
    F.checked = F.iface_ip[0] && checks > g_checks_at_ip;
}

static void start_dhcp(void) {
    static char pidin[16384];
    char flag[24];
    const char *ps[] = {tool("pidin"), "arg", 0};
    int pids[4];
    const char *argv[] = {tool("dhcp.client"), "-i", F.iface, "-n", 0};
    if (g_path == NL_PATH_USB_SETUP) {
        if (nl_pid_alive(g_phone.dhcp)) return;
        g_phone.dhcp = spawn_on(path_sock(), argv);
        if (g_phone.dhcp < 0) status("Cannot start dhcp.client");
        return;
    }
    snprintf(flag, sizeof flag, "-i %s", F.iface);
    nl_run(ps, 0, 0, pidin, sizeof pidin, 3000);
    if (nl_pidin_find(pidin, "dhcp.client", flag, pids, 4)) { status("dhcp.client runs on %s", F.iface); return; }
    /* -n: keep the head unit's own resolver settings; NetLink and its consumers query DNS servers directly */
    if (spawn_on(path_sock(), argv) < 0) { status("Cannot start dhcp.client"); return; }
    if (g_path == NL_PATH_LTE_USB) {
        owned("lte-dhcp", 1);
        status("Waiting for DHCP on ecm0");
        return;
    }
    for (int i = 0; i < 3; i++) {
        if (!strcmp(g_dhcp_ifaces[i], F.iface)) break;
        if (!g_dhcp_ifaces[i][0]) { snprintf(g_dhcp_ifaces[i], sizeof g_dhcp_ifaces[i], "%s", F.iface); break; }
    }
    status("dhcp.client started on %s", F.iface);
}

static void orig_path(char *dst, int cap, const char *anchor) {
    char name[64];
    snprintf(name, sizeof name, "pf-%s.orig", anchor);
    nl_state_path(dst, cap, name);
}

/* the anchor's rules plus ours; what was there before is kept in RAM for reset */
static void open_firewall(void) {
    static char rules[16384];
    char orig[200], file[200], ours[48];
    const char *anchor = path_anchor();
    const char *show[] = {tool("pfctl"), "-a", anchor, "-s", "rules", 0};
    if (run_on("", show, 0, g_out, sizeof g_out, 3000) != 0) { status("pfctl cannot read %s", anchor); return; }
    nl_pf_rules_only(g_out, rules, sizeof rules - 64);
    orig_path(orig, sizeof orig, anchor);
    if (access(orig, F_OK) != 0 && nl_write_private(orig, rules)) {
        status("Cannot save firewall rules");
        return;
    }
    snprintf(ours, sizeof ours, OUR_RULE, F.iface);
    snprintf(rules + strlen(rules), 64, "%s", ours);
    nl_state_path(file, sizeof file, "pf-load.rules");
    if (nl_write_private(file, rules)) { status("Cannot stage firewall rules"); return; }
    const char *load[] = {tool("pfctl"), "-a", anchor, "-f", file, 0};
    int r = run_on("", load, 0, g_out, sizeof g_out, 3000);
    unlink(file);
    F.firewall_open = r == 0 && firewall_has_rule();
    if (F.firewall_open) status("Firewall: %s open in %s", F.iface, anchor);
    else status("pfctl failed (%d) for %s", r, anchor);
}

static void restore_firewall(const char *anchor) {
    char orig[200];
    if (!anchor[0]) return;
    orig_path(orig, sizeof orig, anchor);
    if (access(orig, F_OK) != 0) return;
    const char *load[] = {tool("pfctl"), "-a", anchor, "-f", orig, 0};
    const char *flush[] = {tool("pfctl"), "-a", anchor, "-F", "rules", 0};
    char text[64];
    int r = nl_read_file(orig, text, sizeof text) > 0 ? run_on("", load, 0, 0, 0, 3000) : run_on("", flush, 0, 0, 0, 3000);
    nl_log("setup: anchor %s restored (%d)", anchor, r);
    if (!r) unlink(orig);
}

/* /dev/serusbN of the USB-serial driver, "" none */
static int find_serusb(char *tty, int cap) {
    char dir[200];
    snprintf(dir, sizeof dir, "%s/dev", K.tool_dir[0] ? K.tool_dir : "");
    DIR *d = opendir(dir);
    void *ent;
    tty[0] = 0;
    if (!d) return 0;
    while ((ent = readdir(d))) {
        const char *name = qm_dirent_name(ent);
        if (!strncmp(name, "serusb", 6)) { snprintf(tty, (size_t)cap, "%s/%s", dir, name); break; }
    }
    closedir(d);
    return tty[0] != 0;
}

/* One piece per call, the next tick does the next: USB-serial driver, our io-pkt stack /nbte, tun0 with the link
 * addresses and the default route to the ESP32, then the pump (netlink-qnx slip) between the serial port and tun0. */
static void start_empty_stack(void) {
    char inst[12], prefix[48];
    snprintf(inst, sizeof inst, "-i%d", K.usb_instance);
    snprintf(prefix, sizeof prefix, "prefix=%s", K.usb_sock);
    const char *pkt[] = {tool("io-pkt-v4-hc"), inst, "-ptcpip", prefix, 0};
    if (nl_spawn(pkt, 0) < 0) status("Cannot start io-pkt");
    else status("Network stack %s started", K.usb_sock);
}

static void start_serial(void) {
    char tty[96], arg[48], baud[16], sockdir[64], tun[96], self[224];
    if (!find_serusb(tty, sizeof tty)) {
        if (nl_pid_alive(g_serusb_pid)) { status("Waiting for the USB serial port"); return; }
        snprintf(arg, sizeof arg, "vid=0x%04x,did=0x%04x", g_ser_vid, g_ser_did);
        snprintf(baud, sizeof baud, "-b%u", K.serial_baud);
        const char *drv[] = {tool("devc-serusb"), "-E", "-F", baud, "-d", arg, 0};
        g_serusb_pid = nl_spawn(drv, 0);
        if (g_serusb_pid < 0) status("Cannot start devc-serusb");
        else status("USB serial %04x:%04x", g_ser_vid, g_ser_did);
        return;
    }
    snprintf(sockdir, sizeof sockdir, "%s/dev/socket", K.usb_sock);
    if (access(sockdir, F_OK) != 0) {
        start_empty_stack();
        return;
    }
    const char *show[] = {tool("ifconfig"), "tun0", 0};
    const char *create[] = {tool("ifconfig"), "tun0", "create", 0};
    const char *addr[] = {tool("ifconfig"), "tun0", K.esp_local, K.esp_addr, "netmask", "255.255.255.252", "up", 0};
    const char *route[] = {tool("route"), "add", "default", K.esp_addr, 0};
    if (run_on(K.usb_sock, show, 0, 0, 0, 3000) != 0) run_on(K.usb_sock, create, 0, g_out, sizeof g_out, 3000);
    run_on(K.usb_sock, addr, 0, g_out, sizeof g_out, 3000);
    run_on(K.usb_sock, route, 0, g_out, sizeof g_out, 3000);         /* "exists" on the second pass is fine */
    if (K.slip_tun[0]) snprintf(tun, sizeof tun, "%s", K.slip_tun);
    else snprintf(tun, sizeof tun, "%s/dev/tun0", K.usb_sock);
    if (access(tun, F_OK) != 0) { status("No %s", tun); return; }
    if (nl_pid_alive(g_slip_pid)) return;
    if (K.self[0]) snprintf(self, sizeof self, "%s", K.self);
    else snprintf(self, sizeof self, "%s/netlink-qnx", g_dir);
    char state[200];
    nl_state_path(state, sizeof state, "");
    if (state[0] && state[strlen(state) - 1] == '/') state[strlen(state) - 1] = 0;
    const char *pump[] = {self, "slip", "--tty", tty, "--tun", tun, "--state", state, 0};
    char old[200];
    nl_state_path(old, sizeof old, "esp-status");
    unlink(old);                                   /* replies of an earlier pump say nothing about this link */
    nl_state_path(old, sizeof old, "esp-heard");
    unlink(old);
    g_slip_at = nl_now_ms();
    g_heard[0] = 0;
    g_heard_at = 0;
    g_slip_pid = nl_spawn(pump, 0);
    if (g_slip_pid < 0) status("Cannot start the SLIP pump");
    else status("ESP32 link %s <-> %s", tty, tun);
}

static const char *ecm_driver(void) {
    return access("/lib/dll/devnp-ecm.so", F_OK) ? "/lib/devnp-ecm.so" : "/lib/dll/devnp-ecm.so";
}

/* ---- the guard of the iPhone USB test ------------------------------------------------------------------------ */
/* A variant can take the whole head unit down (it did, twice), and nothing here can catch that. So the letter goes
 * to flash before the attempt: found at the next start, it names the variant to blame and bars it for good. */
static void data_path(char *dst, int cap, const char *name) { snprintf(dst, (size_t)cap, "%s/%s", K.data, name); }

static void write_report(void) {
    char path[240];
    nl_state_path(path, sizeof path, "usb-setup.txt");
    if (nl_write_private(path, g_report)) status("Cannot write USB report");
    data_path(path, sizeof path, "usb-setup.txt");
    if (store_private(path, g_report)) status("Cannot save USB report");
}

static void phone_note(const char *fmt, ...) {
    size_t n = strlen(g_report);
    if (n > sizeof g_report * 3 / 4) n = 0;         /* old attempts make room */
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g_report + n, sizeof g_report - n, fmt, ap);
    va_end(ap);
    write_report();
}

/* 0 = the letter is on flash; without it the variant must not start */
static int guard_set(int variant) {
    char path[240], text[4] = {(char)('A' + variant), '\n', 0};
    data_path(path, sizeof path, "usb-trying");
    if (store_private(path, text)) return -1;
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    int rc = fsync(fd);
    close(fd);
    sync();                         /* the rename too */
    return rc;
}

static void guard_clear(void) {
    char path[240];
    data_path(path, sizeof path, "usb-trying");
    if (!unlink(path)) sync();
}

static void bar_variant(int variant) {
    char path[240], text[NL_USB_VARIANTS + 2];
    int n = 0;
    g_usb_crashed |= 1 << variant;
    for (int i = 0; i < NL_USB_VARIANTS; i++)
        if (g_usb_crashed >> i & 1) text[n++] = (char)('A' + i);
    text[n++] = '\n';
    text[n] = 0;
    data_path(path, sizeof path, "usb-crashed");
    if (store_private(path, text)) status("Cannot save the barred variant");
    sync();
}

/* At start: what the last test left. The test itself never resumes, or a crash would repeat at every start. */
static void guard_start(void) {
    char path[240], text[16];
    data_path(path, sizeof path, "usb-setup.txt");
    if (nl_read_file(path, g_report, sizeof g_report) > 0) write_report();
    else g_report[0] = 0;
    data_path(path, sizeof path, "usb-crashed");
    if (nl_read_file(path, text, sizeof text) > 0)
        for (const char *c = text; *c; c++)
            if (*c >= 'A' && *c < 'A' + NL_USB_VARIANTS) g_usb_crashed |= 1 << (*c - 'A');
    if (g_path == NL_PATH_USB_SETUP) {
        g_path = NL_PATH_NONE;
        status("The iPhone USB test does not resume");
        save_conf();
    }
    data_path(path, sizeof path, "usb-trying");
    if (nl_read_file(path, text, sizeof text) > 0 && *text >= 'A' && *text < 'A' + NL_USB_VARIANTS) {
        bar_variant(*text - 'A');
        phone_note("%c cut off by a restart, barred\n", *text);
        status("Variant %c ended in a restart, now barred", *text);
    }
    guard_clear();
    if (g_winner && g_usb_crashed >> (g_winner - 'A') & 1) g_winner = 0;
    nl_state_path(path, sizeof path, "usb-test");   /* the HMI shows the test's button only with this file */
    if (K.usb_phone_test) nl_write_file(path, "1\n");
    else unlink(path);
}

static int usb_answers(void) {
    const char *usb[] = {tool("usb"), "-v", 0};
    return nl_run(usb, 0, 0, g_out, sizeof g_out, 3000) == 0;
}

static void helper_path(char *self, int cap) {
    if (K.self[0]) snprintf(self, cap, "%s", K.self);
    else snprintf(self, cap, "%s/netlink-qnx", g_dir);
}

static int phone_mode(int mode) {
    char self[240], arg[] = "0", result[128];
    arg[0] += mode;
    helper_path(self, sizeof self);
    const char *args[] = {self, "usbmode", arg, 0};
    int rc = nl_run(args, 0, 0, result, sizeof result, 12000);
    nl_trim(result);
    /* Child stderr shares stdout. Keep only the known protocol result in diagnostics. */
    const char *reply = "no valid reply";
    if (strstr(result, "libusbdi.so.2 unavailable")) reply = "libusbdi.so.2 unavailable";
    else if (!mode && strstr(result, "reply=3:3:3:0")) reply = "3:3:3:0";
    else if (!mode && strstr(result, "reply=5:3:3:0")) reply = "5:3:3:0";
    else if (mode && strstr(result, "length=1 result=0")) reply = "accepted";
    phone_note("D %s index=%d rc=%d %s\n", mode ? "SET_MODE" : "GET_MODE", mode, rc, reply);
    if (rc) return 0;
    if (mode) return strstr(result, "length=1 result=0") != 0;
    if (strstr(result, "reply=3:3:3:0")) return 1;
    if (strstr(result, "reply=5:3:3:0")) return 5;
    return 0;
}

static void switch_mode(void) {
    static const int modes[] = {3, 5, 4};
    if (!g_phone.attempt) {
        g_phone.restore = phone_mode(0);
        if (!g_phone.restore) { g_phone.deadline = nl_now_ms(); return; }
        if (g_phone.restore == 5) phone_note("D noninitial mode ambiguous, restore target 5\n");
    }
    int mode = modes[g_phone.attempt++];
    if (!phone_mode(mode)) { g_phone.deadline = nl_now_ms(); return; }
    g_phone.wait_until = nl_now_ms() + 10000;
    g_phone.deadline = g_phone.wait_until + 20000;
    status("USB mode %d, waiting for iPhone", mode);
}

static void stop_ipheth(void) {
    char path[200];
    nl_pid_stop(g_phone.pump);
    g_phone.pump = 0;
    if (g_phone.gateway[0]) {
        const char *del[] = {tool("route"), "delete", "default", g_phone.gateway, 0};
        run_on(K.usb_sock, del, 0, 0, 0, 3000);
        g_phone.gateway[0] = 0;
    }
    nl_state_path(path, sizeof path, "ipheth-lease");
    unlink(path);
}

static int start_ipheth(void) {
    char self[240], tun[96], path[200];
    const char *create[] = {tool("ifconfig"), "tun0", "create", 0};
    if (run_on(K.usb_sock, create, 0, 0, 0, 3000)) return -1;
    snprintf(F.iface, sizeof F.iface, "tun0");
    if (K.slip_tun[0]) snprintf(tun, sizeof tun, "%s", K.slip_tun);
    else snprintf(tun, sizeof tun, "%s/dev/tun0", K.usb_sock);
    helper_path(self, sizeof self);
    nl_state_path(path, sizeof path, "ipheth-lease");
    unlink(path);
    nl_state_path(path, sizeof path, "ipheth-status");
    unlink(path);
    const char *args[] = {self, "ipheth", "--tun", tun, "--state", g_state, 0};
    g_phone.pump = nl_spawn(args, 0);
    return g_phone.pump > 0 ? 0 : -1;
}

static int apply_lease(void) {
    char path[200], text[80];
    nl_state_path(path, sizeof path, "ipheth-lease");
    if (nl_read_file(path, text, sizeof text) <= 0) return 0;
    if (strspn(text, "0123456789. ") != strlen(text)) return -1;
    char *gw = strchr(text, ' ');
    if (!gw) return -1;
    *gw++ = 0;
    char *mask = strchr(gw, ' ');
    if (!mask) return -1;
    *mask++ = 0;
    if (strlen(gw) >= sizeof g_phone.gateway) return -1;
    const char *addr[] = {tool("ifconfig"), "tun0", text, gw, "netmask", mask, "up", 0};
    const char *route[] = {tool("route"), "add", "default", gw, 0};
    if (run_on(K.usb_sock, addr, 0, 0, 0, 3000) || run_on(K.usb_sock, route, 0, 0, 0, 3000)) return -1;
    snprintf(g_phone.gateway, sizeof g_phone.gateway, "%s", gw);
    unlink(path);
    return 1;
}

static void probe_ipheth(void) {
    if (!nl_pid_alive(g_phone.pump)) {
        g_phone.pump = 0;
        g_phone.deadline = nl_now_ms();
        g_phone.won = F.online = 0;
    } else if (!g_phone.gateway[0] && apply_lease() < 0) {
        phone_note("E cannot configure tun0 or route\n");
        g_phone.deadline = nl_now_ms();
    }
}

static void phone_report(void) {
    if (F.usb_variant == NL_USB_IPHETH && !g_phone.mount_rc) {
        char path[200], info[256];
        nl_state_path(path, sizeof path, "ipheth-status");
        if (nl_read_file(path, info, sizeof info) > 0) phone_note("E %s", info);
    }
    phone_note(
             "time=%ld variant=%c vid=05ac pid=%04x classes=%s\n"
             "mount=%d interfaces=%s iface=%s address=%s internet=%s\n",
             (long)time(0), 'A' + F.usb_variant, g_phone.pid, g_phone.classes, g_phone.mount_rc,
             g_phone.seen[0] ? g_phone.seen : g_phone.before, F.iface,
             F.iface_ip[0] ? "yes" : "no", F.online ? "yes" : "no");
}

static void phone_down(void) {
    if (F.usb_variant == NL_USB_IPHETH) stop_ipheth();
    nl_pid_stop(g_phone.dhcp);
    g_phone.dhcp = 0;
    if (F.iface[0]) {
        const char *destroy[] = {tool("ifconfig"), F.iface, "destroy", 0};
        if (run_on(path_sock(), destroy, 0, 0, 0, 2000)) status("Cannot destroy %s", F.iface);
    }
    /* Keep a winning D link until teardown: restoring re-enumerates the phone. */
    if (g_phone.restore) phone_mode(g_phone.restore);
    g_phone.restore = g_phone.attempt = g_phone.wait_until = 0;
    F.iface[0] = F.iface_ip[0] = g_ip_seen[0] = 0;
    F.online = F.checked = g_phone.mounted = g_phone.started = 0;
    g_phone.before[0] = g_phone.seen[0] = 0;
    g_phone.mount_rc = -2;
    g_phone.deadline = 0;
    g_next[NL_ACT_CHECK] = g_next[NL_ACT_DHCP] = 0;
}

static int phone_list(char *list, int cap) {
    const char *ls[] = {tool("ifconfig"), "-l", 0};
    if (run_on(path_sock(), ls, 0, g_out, sizeof g_out, 2000) || strlen(g_out) + 3 > (size_t)cap) return 0;
    nl_trim(g_out);
    if (!g_out[0]) return 0;
    for (char *s = g_out; *s; s++) if (*s == '\t' || *s == '\n' || *s == '\r') *s = ' ';
    snprintf(list, (size_t)cap, " %s ", g_out);
    return 1;
}

static void phone_interface(void) {
    if (!phone_list(g_phone.seen, sizeof g_phone.seen)) return;
    for (const char *s = g_phone.seen; *s;) {
        s += strspn(s, " ");
        int len = (int)strcspn(s, " ");
        if (!len) break;
        char word[20];
        if (len < (int)sizeof F.iface && *s != '-') {
            snprintf(word, sizeof word, " %.*s ", len, s);
            if (!strstr(g_phone.before, word)) {
                snprintf(F.iface, sizeof F.iface, "%.*s", len, s);
                if (!strncmp(s, "ncm", 3) || !strncmp(s, "ecm", 3) || !strncmp(s, "rndis", 5)) break;
            }
        }
        s += len;
    }
    if (!F.iface[0]) return;
    const char *up[] = {tool("ifconfig"), F.iface, "up", 0};
    if (run_on(path_sock(), up, 0, 0, 0, 2000)) status("Cannot bring up %s", F.iface);
}

static void phone_mount(void) {
    char options[64], sockdir[64];
    snprintf(sockdir, sizeof sockdir, "%s/dev/socket", K.usb_sock);
    if (path_sock()[0] && access(sockdir, F_OK)) {
        if (!g_phone.started) { start_empty_stack(); g_phone.started = 1; }
        return;
    }
    if (F.usb_variant == NL_USB_IPHETH) {
        g_phone.mounted = 1;
        g_phone.mount_rc = start_ipheth();
        if (g_phone.mount_rc) g_phone.deadline = nl_now_ms();
        return;
    }
    if (!phone_list(g_phone.before, sizeof g_phone.before)) return;
    snprintf(options, sizeof options, "vid=0x05ac,did=0x%04x,verbose=1", g_phone.pid);
    const char *driver = F.usb_variant == NL_USB_ECM ? ecm_driver() : "/lib/devnp-usbdnet.so";
    const char *mount[] = {tool("mount"), "-T", "io-pkt", "-o", options, driver, 0};
    g_phone.mount_rc = run_on(path_sock(), mount, 0, 0, 0, 3000);
    g_phone.mounted = 1;
    if (g_phone.mount_rc) {
        phone_list(g_phone.seen, sizeof g_phone.seen);
        g_phone.deadline = nl_now_ms();
    }
}

static void phone_address(int online, const char *local_ip, int checks) {
    char name[16];
    const char *show[] = {tool("ifconfig"), F.iface, 0};
    F.iface_ip[0] = 0;
    if (!run_on(path_sock(), show, 0, g_out, sizeof g_out, 2000))
        nl_ifconfig_find(g_out, F.iface, 0, name, sizeof name, F.iface_ip, sizeof F.iface_ip);
    if (strcmp(g_ip_seen, F.iface_ip)) {
        snprintf(g_ip_seen, sizeof g_ip_seen, "%s", F.iface_ip);
        g_checks_at_ip = checks;
        g_next[NL_ACT_CHECK] = 0;
    }
    F.checked = F.iface_ip[0] && checks > g_checks_at_ip;
    F.online = F.checked && online && local_ip && !strcmp(local_ip, F.iface_ip);
}

static void phone_next_variant(void) {
    for (int i = 0; i < NL_USB_VARIANTS; i++)
        if (!(F.usb_failed & (1 << i))) { F.usb_variant = i; return; }
}

/* The variant gave no internet: undo it, see that the USB service lives, wait for the owner's Try again. */
static void phone_failed(void) {
    int restored = g_phone.restore, variant = F.usb_variant;
    phone_down();
    F.usb_failed |= 1 << variant;
    g_status[0] = 0;
    if (usb_answers()) {
        phone_next_variant();
        F.usb_hold = F.usb_failed != NL_USB_ALL_FAILED;
    } else {
        bar_variant(variant);
        phone_note("%c: the USB service does not answer, barred, test stopped\n", 'A' + variant);
        F.usb_failed = NL_USB_ALL_FAILED;
        status("USB stopped answering after variant %c", 'A' + variant);
    }
    guard_clear();
    if (restored) g_phone.resume = nl_now_ms() + 10000;
}

static void phone_won(void) {
    g_phone.won = 1;
    g_phone.settle = nl_now_ms() + 120000;          /* the mark stays: a crash may come with the traffic */
    g_winner = 'A' + F.usb_variant;
    save_conf();
    status("Variant %c works", g_winner);
}

/* The letter goes to flash now, the variant starts at the next probe. */
static void phone_begin(void) {
    phone_note("%c starts time=%ld\n", 'A' + F.usb_variant, (long)time(0));
    if (guard_set(F.usb_variant)) {
        F.usb_hold = 1;
        status("Cannot save the mark, not started");
        return;
    }
    g_phone.deadline = nl_now_ms() + 20000 + PROBE_MS;
    g_phone.mount_rc = -2;
    status("Trying variant %c", 'A' + F.usb_variant);
}

static void phone_probe(int online, const char *local_ip, int checks) {
    /* B loads a driver into the main io-pkt (stock CarPlay's stack) and D re-enumerates the iPhone: never on a car */
    if (!K.usb_risky) F.usb_failed |= NL_USB_RISKY;
    F.usb_failed |= g_usb_crashed;
    if (F.usb_failed == NL_USB_ALL_FAILED || F.usb_hold || nl_now_ms() < g_phone.resume) return;
    if (g_phone.resume) {
        if (!usb_scan(0, 0)) { F.usb_found = 0; return; }
        F.usb_found = 1;
        g_phone.resume = 0;
    }
    if (!F.usb_found) {
        F.usb_found = usb_scan(0, 0);
        if (!F.usb_found) return;
        F.usb_variant = g_winner ? g_winner - 'A' : 0;
        if (F.usb_failed >> F.usb_variant & 1) phone_next_variant();
    }
    if (!g_phone.deadline) { phone_begin(); return; }
    if (F.usb_variant == NL_USB_MODE && !g_phone.wait_until) switch_mode();
    if (nl_now_ms() < g_phone.wait_until) return;
    if (!g_phone.mounted && nl_now_ms() < g_phone.deadline &&
        (F.usb_variant != NL_USB_MODE || usb_scan(0, 0))) phone_mount();
    if (F.usb_variant == NL_USB_IPHETH && g_phone.mounted) probe_ipheth();
    if (g_phone.mounted && !g_phone.mount_rc && !F.iface[0]) phone_interface();
    if (F.iface[0] && (F.usb_variant != NL_USB_IPHETH || (g_phone.pump && g_phone.gateway[0])))
        phone_address(online, local_ip, checks);
    if (g_phone.won && g_phone.settle && nl_now_ms() >= g_phone.settle) { guard_clear(); g_phone.settle = 0; }
    if (g_phone.won) return;
    if (F.online || nl_now_ms() >= g_phone.deadline) {
        phone_report();
        if (F.online) { phone_won(); return; }
        if (F.usb_variant == NL_USB_MODE && !F.iface[0] && g_phone.restore && g_phone.attempt < 3) {
            g_phone.wait_until = g_phone.deadline = g_phone.mounted = 0;
            g_phone.before[0] = g_phone.seen[0] = 0;
            return;
        }
        phone_failed();
    }
}

static void attach_lte(void) {
    int bus, dev;
    char arg[32];
    if (!F.iface[0]) {
        const char *show[] = {tool("ifconfig"), "ecm0", 0};
        if (run_on("", show, 0, g_out, sizeof g_out, 2000) != 0) {
            if (!usb_scan(&bus, &dev)) return;
            snprintf(arg, sizeof arg, "devnum=%d", dev);
            const char *driver = ecm_driver();
            const char *mount[] = {tool("mount"), "-T", "io-pkt", "-o", arg, driver, 0};
            if (run_on("", mount, 0, g_out, sizeof g_out, 3000)) { status("Cannot attach CDC-ECM"); return; }
            owned("lte-mount", 1);
        }
    }
    const char *up[] = {tool("ifconfig"), "ecm0", "up", 0};
    if (run_on("", up, 0, g_out, sizeof g_out, 2000)) status("Cannot bring up ecm0");
    else owned("lte-up", 1);
}

static void start_usb_stack(void) {
    int bus, dev;
    if (g_path == NL_PATH_LTE_USB) { attach_lte(); return; }
    char inst[12], devarg[80], prefix[48];
    if (!usb_scan(&bus, &dev)) {
        if (g_serial) start_serial();
        else status("No free USB network device");
        return;
    }
    snprintf(inst, sizeof inst, "-i%d", K.usb_instance);
    snprintf(devarg, sizeof devarg, "path=/dev/io-usb/io-usb,busnum=%d,devnum=%d", bus, dev);
    snprintf(prefix, sizeof prefix, "prefix=%s", K.usb_sock);
    const char *argv[] = {tool("io-pkt-v4-hc"), inst, "-d", "/lib/devnp-ecm.so", devarg, "-ptcpip", prefix, 0};
    if (nl_spawn(argv, 0) < 0) { status("Cannot start io-pkt"); return; }
    status("USB network %s: bus %d dev %d", K.usb_sock, bus, dev);
}

/* over the serial link: the pump sends <state>/esp-cmd as a 'C' frame and keeps the reply in <state>/esp-reply */
static void tell_esp_serial(void) {
    char reply_path[200], cmd_path[200], reply[256], cmd[200];
    nl_state_path(reply_path, sizeof reply_path, "esp-reply");
    nl_state_path(cmd_path, sizeof cmd_path, "esp-cmd");
    if (nl_read_file(reply_path, reply, sizeof reply) > 0 && strstr(reply, "ok wifi")) {
        F.esp_told = 1;
        g_hotspot_new = 0;
        unlink(reply_path);
        status("ESP32 has the hotspot");
        return;
    }
    unlink(reply_path);
    snprintf(cmd, sizeof cmd, "wifi \"%s\" \"%s\"", g_ssid, g_psk);
    int ok = nl_write_private(cmd_path, cmd) == 0;
    memset(cmd, 0, sizeof cmd);
    status(ok ? "Sending the hotspot to the ESP32" : "Cannot write esp-cmd");
}

static void tell_esp(void) {
    char ssid[128], psk[200], body[360], err[64] = "";
    if (g_serial) { tell_esp_serial(); return; }
    if (!g_post) { status("No HTTP client"); return; }
    nl_form_encode(g_ssid, ssid, sizeof ssid);
    nl_form_encode(g_psk, psk, sizeof psk);
    snprintf(body, sizeof body, "ssid=%s&psk=%s", ssid, psk);
    F.esp_told = g_post(K.usb_sock, K.esp_addr, K.esp_port, K.esp_path, body, err, sizeof err);
    memset(body, 0, sizeof body);
    memset(psk, 0, sizeof psk);
    if (F.esp_told) status("ESP32 has the hotspot");
    else status("ESP32: %s", err);
    if (F.esp_told) g_hotspot_new = 0;
}

static void join_hotspot(void) {
    char conf[512], path[200];
    if (nl_pid_alive(g_wpa_pid)) return;
    if (!F.iface[0]) {
        nl_log("setup: none of the Wi-Fi client interfaces %s is up", K.wifi_iface);
        status("No Wi-Fi client found");
        return;
    }
    if (nl_wpa_conf(g_ssid, g_psk, conf, sizeof conf) < 0) { status("Hotspot name or password invalid"); return; }
    nl_state_path(path, sizeof path, "wpa.conf");
    int ok = nl_write_private(path, conf) == 0;
    memset(conf, 0, sizeof conf);
    if (!ok) { status("Cannot write wpa.conf"); return; }
    const char *argv[8] = {K.wpa_supplicant, "-i", F.iface, "-c", path, 0, 0, 0};
    if (K.wifi_driver[0]) { argv[5] = "-D"; argv[6] = K.wifi_driver; }
    g_wpa_pid = spawn_on(K.wifi_sock, argv);
    if (g_wpa_pid < 0) status("Cannot start wpa_supplicant");
    else status("wpa_supplicant on %s", F.iface);
}

/* undo the runtime changes of the current path */
static void stop_lte_dhcp(void) {
    int pids[4];
    if (!owned("lte-dhcp", 0)) return;
    const char *ps[] = {tool("pidin"), "arg", 0};
    nl_run(ps, 0, 0, g_out, sizeof g_out, 3000);
    int n = nl_pidin_find(g_out, "dhcp.client", "-i ecm0", pids, 4);
    for (int i = 0; i < n; i++) nl_pid_stop(pids[i]);
    owned("lte-dhcp", -1);
}

static void address_lte(void) {
    if (!g_dhcp_until) {
        start_dhcp();
        g_dhcp_until = nl_now_ms() + 10000;
    }
    if (nl_now_ms() < g_dhcp_until) {
        g_next[NL_ACT_DHCP] = g_dhcp_until;
        return;
    }
    stop_lte_dhcp();
    const char *addr[] = {tool("ifconfig"), "ecm0", "192.168.8.100", "netmask", "255.255.255.0", "up", 0};
    if (run_on("", addr, 0, g_out, sizeof g_out, 3000)) status("Cannot set static address");
    else owned("lte-static", 1);
}

static void reset_lte(void) {
    int dhcp = owned("lte-dhcp", 0);
    stop_lte_dhcp();
    if (owned("lte-route", 0)) {
        const char *route[] = {tool("route"), "delete", "default", "192.168.8.1", 0};
        run_on("", route, 0, g_out, sizeof g_out, 3000);
        owned("lte-route", -1);
    }
    if (dhcp || owned("lte-static", 0)) {
        char name[16], ip[16];
        const char *show[] = {tool("ifconfig"), "-a", 0};
        const char *del[] = {tool("ifconfig"), "ecm0", ip, "delete", 0};
        if (!run_on("", show, 0, g_out, sizeof g_out, 3000) &&
            nl_ifconfig_find(g_out, "ecm0", 0, name, sizeof name, ip, sizeof ip) && ip[0] &&
            (dhcp || !strcmp(ip, "192.168.8.100"))) run_on("", del, 0, g_out, sizeof g_out, 3000);
        owned("lte-static", -1);
    }
    if (owned("lte-up", 0)) {
        const char *down[] = {tool("ifconfig"), "ecm0", "down", 0};
        run_on("", down, 0, g_out, sizeof g_out, 3000);
        owned("lte-up", -1);
    }
    if (owned("lte-mount", 0)) {
        const char *detach[] = {tool("ifconfig"), "ecm0", "destroy", 0};
        if (run_on("", detach, 0, g_out, sizeof g_out, 3000)) nl_log("setup: cannot detach ecm0");
        else owned("lte-mount", -1);
    }
    restore_firewall("filter_USB");
    g_dhcp_until = g_lte_poll = g_route_retry = 0;
    g_lte[0] = 0;
}

static void reset(void) {
    static char pidin[16384];
    char path[200], flag[24];
    const char *ps[] = {tool("pidin"), "arg", 0};
    int pids[8];
    if (g_path == NL_PATH_USB_SETUP) {
        phone_down();
        guard_clear();
        memset(&g_phone, 0, sizeof g_phone);
        return;
    }
    if (g_path == NL_PATH_LTE_USB) { reset_lte(); return; }
    nl_pid_stop(g_wpa_pid);
    g_wpa_pid = 0;
    nl_state_path(path, sizeof path, "wpa.conf");
    unlink(path);
    nl_run(ps, 0, 0, pidin, sizeof pidin, 3000);
    for (int i = 0; i < 3; i++) {
        if (!g_dhcp_ifaces[i][0]) continue;
        snprintf(flag, sizeof flag, "-i %s", g_dhcp_ifaces[i]);
        int n = nl_pidin_find(pidin, "dhcp.client", flag, pids, 8);
        for (int j = 0; j < n; j++) nl_pid_stop(pids[j]);
        g_dhcp_ifaces[i][0] = 0;
    }
    char prefix[48];
    snprintf(prefix, sizeof prefix, "prefix=%s", K.usb_sock);
    nl_pid_stop(g_slip_pid);
    g_slip_pid = 0;
    int n = nl_pidin_find(pidin, "io-pkt", prefix, pids, 8);
    for (int j = 0; j < n; j++) nl_pid_stop(pids[j]);
    nl_pid_stop(g_serusb_pid);
    g_serusb_pid = 0;
    g_serial = g_usb_kind_known = 0;
    nl_state_path(path, sizeof path, "esp-cmd");
    unlink(path);
    restore_firewall(K.pf_anchor_bt);
    restore_firewall(K.pf_anchor_wifi);
    nl_log("setup: reset (%s)", nl_path_key(g_path));
}

static void restore_coding(void) {
    char path[240], before[80], raw[64];
    snprintf(path, sizeof path, "%s/backups/pan-before.txt", K.data);
    if (nl_read_file(path, before, sizeof before) <= 0) { status("No coding backup to restore"); return; }
    nl_trim(before);
    coding_set(before);
    int v = coding_get(raw, sizeof raw);
    if (v >= 0 && !strcmp(raw, before)) {
        mark_written();
        nl_log("setup: %s = %s", K.pan_param, raw);
        status("Coding restored: PAN %s", v ? "on" : "off");
    } else {
        status("Restore did not take (see log)");
    }
    F.pan_coded = -1;
}

/* ---- requests from the HMI ---------------------------------------------------------------------------------- */
static void choose(int path) {
    if (g_path != NL_PATH_NONE) reset();
    g_path = path;
    nl_facts_init(&F);
    g_confirmed = 0;
    memset(g_next, 0, sizeof g_next);
    g_next_probe = g_next_firewall_probe = 0;
    g_ip_seen[0] = 0;
    g_status[0] = 0;
    save_conf();
    nl_log("setup: path %s", nl_path_key(path));
}

static void handle_request(void) {
    char path[200], text[256];
    nl_state_path(path, sizeof path, "setup-request");
    if (nl_read_file(path, text, sizeof text) < 0) return;
    unlink(path);
    char *arg = strchr(text, '\n');
    if (arg) *arg++ = 0;
    nl_trim(text);
    if (!strncmp(text, "path ", 5)) {
        int wanted = nl_path_parse(text + 5);
        if (wanted == NL_PATH_USB_SETUP && !K.usb_phone_test) status("The iPhone USB test is switched off");
        else choose(wanted);
    } else if (!strcmp(text, "confirm")) {
        g_confirmed = 1;
        g_next[NL_ACT_WRITE_CODING] = 0;
    } else if (!strcmp(text, "retry")) {               /* Try again: the current step's action now */
        memset(g_next, 0, sizeof g_next);
        g_status[0] = 0;
        F.usb_hold = 0;
    } else if (!strcmp(text, "reset")) {
        choose(NL_PATH_NONE);
    } else if (!strcmp(text, "restore-coding")) {
        choose(NL_PATH_NONE);
        restore_coding();
    } else if (!strcmp(text, "hotspot") && arg) {
        char *pass = strchr(arg, '\n'), conf[512];
        if (pass) *pass++ = 0;
        if (pass) nl_trim(pass);
        if (!pass || nl_wpa_conf(arg, pass, conf, sizeof conf) < 0) {
            status("Hotspot: name 1-32, password 8-63");
        } else {
            snprintf(g_ssid, sizeof g_ssid, "%s", arg);
            snprintf(g_psk, sizeof g_psk, "%s", pass);
            F.esp_told = 0;
            g_hotspot_new = 1;
            if (nl_pid_alive(g_wpa_pid)) { nl_pid_stop(g_wpa_pid); g_wpa_pid = 0; }    /* rejoin with the new one */
            save_conf();
            status("Hotspot saved: %s", g_ssid);
        }
        memset(conf, 0, sizeof conf);
    } else {
        nl_log("setup: unknown request");
    }
    memset(text, 0, sizeof text);
    g_next_probe = 0;
}

/* ---- loop --------------------------------------------------------------------------------------------------- */
void nl_setup_start(const char *plugin_dir, NlPostFn post) {
    snprintf(g_dir, sizeof g_dir, "%s", plugin_dir);
    g_post = post;
    nl_facts_init(&F);
    if (!prepare_data()) status("Cannot prepare saved setup");
    load_conf();
    guard_start();
    if (g_path != NL_PATH_NONE) nl_log("setup: reapplying %s", nl_path_key(g_path));
}

static long retry_ms(int action) {
    switch (action) {
    case NL_ACT_READ_CODING: return 30000;
    case NL_ACT_DHCP: return 30000;
    case NL_ACT_JOIN: return 20000;
    case NL_ACT_CHECK: return 20000;
    default: return 15000;
    }
}

/* One USB port: when the chosen path is not LTE but a stick is in the port, say so on the Setup screen. */
static void scan_plugged(void) {
    long now = nl_now_ms();
    if (g_path == NL_PATH_USB_SETUP) { g_plugged = 0; return; }
    if (g_path == NL_PATH_LTE_USB || (g_path != NL_PATH_NONE && F.usb_found)) { g_plugged = 0; return; }
    if (now < g_next_plug_scan) return;
    g_next_plug_scan = now + 10000;
    const char *usb[] = {tool("usb"), "-v", 0};
    int was = g_plugged;
    g_plugged = nl_run(usb, 0, 0, g_out, sizeof g_out, 3000) < 0 ? 0 : nl_usb_lte_plugged(g_out);
    if (g_plugged != was && g_plugged)
        nl_log("setup: LTE stick in the USB port%s", g_plugged == 2 ? ", not HiLink" : "");
}

static void write_screen(const NlPlan *p) {
    char text[1024], path[200];
    NlPlan shown = *p;
    const char *line = g_status;
    if (g_path == NL_PATH_LTE_USB) {
        if (!shown.hint[1]) shown.hint[1] = g_status;
        line = g_lte[0] ? g_lte : "LTE: waiting for link";
    } else if (g_plugged) {
        shown.hint[0] = g_plugged == 1 ? "LTE stick in the USB port:" : "USB modem, not in HiLink mode:";
        shown.hint[1] = g_plugged == 1 ? "choose LTE USB modem to use it" : "switch it to HiLink first";
    }
    nl_setup_screen(g_path, &shown, F.coding_backup, line, text, sizeof text);
    if (!strcmp(text, g_last_screen)) return;
    snprintf(g_last_screen, sizeof g_last_screen, "%s", text);
    nl_state_path(path, sizeof path, "setup.txt");
    nl_write_file(path, text);
}

int nl_setup_tick(int online, const char *local_ip, int checks) {
    NlPlan p;
    int want_check = 0;
    handle_request();
    long now = nl_now_ms();
    if (g_path != NL_PATH_NONE && now >= g_next_probe) {
        if (g_path == NL_PATH_USB_SETUP) phone_probe(online, local_ip, checks);
        else probe(online, local_ip, checks);
        g_next_probe = now + PROBE_MS;
    }
    nl_setup_plan(g_path, &F, g_confirmed, &p);
    if (!p.needs_confirm) g_confirmed = 0;
    if (g_path != NL_PATH_NONE && p.action && now >= g_next[p.action]) {
        g_next[p.action] = now + retry_ms(p.action);
        switch (p.action) {
        case NL_ACT_READ_CODING: read_coding(); break;
        case NL_ACT_WRITE_CODING: write_coding(); break;
        case NL_ACT_USB_STACK:
            if (g_path != NL_PATH_USB_SETUP) start_usb_stack();
            break;
        case NL_ACT_TELL_ESP: tell_esp(); break;
        case NL_ACT_JOIN: join_hotspot(); break;
        case NL_ACT_DHCP:
            if (g_path == NL_PATH_LTE_USB) address_lte();
            else if (g_path != NL_PATH_USB_SETUP || F.usb_variant != NL_USB_IPHETH) start_dhcp();
            break;
        case NL_ACT_FIREWALL: open_firewall(); break;
        case NL_ACT_CHECK: want_check = 1; break;
        }
        g_next_probe = 0;                            /* see the result on the next tick */
        nl_setup_plan(g_path, &F, g_confirmed, &p);
    }
    scan_plugged();
    write_screen(&p);
    return want_check;
}
