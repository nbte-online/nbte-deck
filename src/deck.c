/* deck.c - App Installer on the head unit (deck-qnx): installs HMI plug-in apps sent over the car Wi-Fi (UDP 50020,
 * protocol ndk_proto.h) from a paired device. Nothing is installed, removed or rolled back without the user pressing
 * Approve on the iDrive screen (Deck plugin, deck_app.cpp); devices pair by comparing a 6-digit code on both screens.
 *
 *   deck-qnx serve  [--conf FILE] [--state DIR] [--data DIR] [--plugins DIR] [--port N]
 *   deck-qnx stop   [--state DIR]
 *   deck-qnx status [--state DIR]
 *   deck-qnx heroes                (prints "brand theme CHASSIS sha256 size" per hero picture)
 *
 * Config (key=value): port=50020 data=/var/opt/nbtdeck plugins=/var/opt/hmi/data/ID5/Plugins idle_exit=1800
 * State dir (RAM): deck.pid, screen.txt (for the screen), cmd (from the screen: pair | approve ID | deny ID | forget),
 *                  deck.log
 * Data dir (persistent /var): clients.txt (paired devices: id, key, name), incoming.pkg, stage/, backup/<App>.<time>/
 *
 * Install = stage every file (sha256 checked after write) -> move the current app folder to backup/ -> move the staged
 * folder in -> read every file back and compare sha256 -> on any failure put the backup back. Up to 3 backups per app;
 * Roll back restores the newest one. The HMI loads plug-ins at start: restart iDrive after installing.
 *
 * Hero pictures (HEROES / HERO_READ, read-only): <ro>/<brand>/<theme>/assetDB/Domains/Main/Heroes/hero_myvehicle_<C>/
 * <name>.png, the same tree HeroSwap writes; <ro> = DECK_HERO_ROOT (tests) or the first of HERO_ROOTS that has heroes.
 *
 * Diag logs (LOGS / LOG_READ, read-only, Deck >= 1.4.0): only while <plugins>/Diag/nbtapp.ini exists (installing the
 * Diag app is the owner's consent; the website shows it to admins only). LOGS lists, one "size path" line each, the
 * regular files directly in <state>/../diag and in the root=DIR lines of Diag/diag.conf (only under /dev/shmem/,
 * /var/opt/ or the plugins dir, no ".."): names ending in .log .txt .conf .json, never cloud.txt / clients.txt or a
 * name with key, pass, secret or token. LOGS with offset 0 also starts Diag/diag.sh <state>/../diag (at most every
 * 20 s; read-only commands: processes, network, mounts, coding summary). LOG_READ serves only a path LOGS lists.
 *
 * Package (written by deck_client.py pack): "NDKPKG1\n" | name[32] | version[16] | count u32 |
 *   count x (path_len u16 | mode u16 (1 = executable) | size u32 | sha256[32] | path | data), little-endian.
 *   Paths are relative to the app folder: letters, digits, . _ - and /, no "..", no hidden components.
 */
#include "ndk_net.h"
#include "ndk_crypto.h"
#include "ndk_proto.h"
#ifndef QNX_TARGET
#include <sys/wait.h>
#endif
#ifdef QNX_TARGET
#define QM_WNOHANG_OR_HOST QM_WNOHANG
#else
#define QM_WNOHANG_OR_HOST WNOHANG
#endif
#include "../vendor/netlink/nl_core.h"  /* nl_dns_build / nl_dns_parse_a (NetLink) for the online mode */

#define DECK_VERSION "1.4.2"
#define MAX_UDP 4
#define MAX_CLIENTS 16
#define MAX_FILES 128
#define PAIR_WINDOW_S 120
#define PENDING_TIMEOUT_S 120
#define KEEP_BACKUPS 3

#ifndef O_RDWR
#define O_RDWR 2
#endif

typedef struct { uint8_t id[8]; uint8_t key[32]; char name[32]; } Client;
typedef struct {
    int used;
    uint8_t id[8];
    uint8_t nonce[16];
    uint32_t last_seq;
    uint8_t last_resp[NDK_HDR + NDK_MAX_PAYLOAD + NDK_MAC];
    int last_resp_len;
} Session;

enum { REQ_NONE, REQ_PAIR, REQ_INSTALL, REQ_REMOVE, REQ_ROLLBACK, REQ_RESTART, REQ_NBTF };
enum { ST_PENDING, ST_DONE, ST_DENIED, ST_FAILED };
typedef struct {
    unsigned id;
    int kind, state;
    uint8_t client[8];
    char app[33];
    char line1[96], line2[96], line3[96];         /* screen lines, <= SCREEN_COLS each */
    char msg[160];
    long created;
} Request;

typedef struct {                                 /* pairing in progress (kept after approval so polls still verify) */
    int used;
    uint8_t id[8], cpub[32], hpub[32], key[32];
    char name[32];
    unsigned req;
} Pairing;

typedef struct {
    int active;
    uint8_t client[8];
    char name[33];
    uint32_t size, high;
    uint8_t sha[32];
} Transfer;

typedef struct { char path[100]; unsigned mode; uint32_t size; uint8_t sha[32]; uint32_t offset; } PkgEntry;
typedef struct { char name[33]; char version[17]; unsigned count; PkgEntry e[MAX_FILES]; } Pkg;

static char g_state[160] = "/dev/shmem/nbtdeck";
static char g_data[160] = "/var/opt/nbtdeck";
static char g_plugins[160] = "/var/opt/hmi/data/ID5/Plugins";
static unsigned g_port = NDK_PORT;
static long g_idle_exit = 1800;
static int g_udp[MAX_UDP], g_nudp;
static Client g_clients[MAX_CLIENTS];
static int g_nclients;
static Session g_sessions[MAX_CLIENTS + 2];
static Request g_req;
static unsigned g_next_req = 1;
static Pairing g_pair;
static Transfer g_xfer;
static Pkg g_pkg;
static long g_pair_until;
static long g_last_activity;
static char g_last_result[160] = "";
static char g_last_screen[1024];
static unsigned long g_bad_mac;
static char g_restart_cmd[200] = "OnOffDSICommander appreset";   /* the whole head unit (iDrive cannot restart alone) */
static long g_restart_at;                          /* when the approved restart runs (after STATUS could say OK) */
static char g_nbtf_root[160] = "/var/opt/nbt-manager";   /* NBT Manager's root (NBTFoundry), for NDKNBT1 packages */
#ifdef QNX_TARGET
static int g_mount_sda0 = 1;                       /* NBT Manager's setup writes to /fs/sda0: remount rw, then ro */
#else
static int g_mount_sda0 = 0;
#endif
static int nbtf_install(char *msg, size_t msgn);
static void restart_now(void);
static size_t nbtf_info(char *out, size_t cap);

/* ---- small helpers ------------------------------------------------------------------------------------------ */
static void pathf(char *dst, size_t n, const char *dir, const char *name) { snprintf(dst, n, "%s/%s", dir, name); }

static void logf_(const char *fmt, ...) {
    char line[300], path[200];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(line, sizeof line - 1, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if (n > (int)sizeof line - 2) n = (int)sizeof line - 2;
    line[n++] = '\n';
    pathf(path, sizeof path, g_state, "deck.log");
    int fd = open(path, O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd >= 0) {
        if (lseek(fd, 0, SEEK_END) > 64 * 1024) {
            close(fd);
            fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        }
        if (fd >= 0) { write(fd, line, (size_t)n); close(fd); }
    }
    write(2, line, (size_t)n);
}

static int read_small(const char *path, char *buf, int cap) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    int n = (int)read(fd, buf, (size_t)cap - 1);
    close(fd);
    if (n < 0) n = 0;
    buf[n] = 0;
    return n;
}

/* tmp + rename where possible; /dev/shmem on QNX 6.5 has no rename(): overwrite in place, then cut the tail */
static int write_atomic(const char *path, const char *text, size_t n, unsigned mode) {
    char tmp[220];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, mode);
    if (fd >= 0) {
        int ok = write(fd, text, n) == (ssize_t)n;
        fsync(fd);
        close(fd);
        if (ok && rename(tmp, path) == 0) return 0;
        unlink(tmp);
    }
    fd = open(path, O_WRONLY | O_CREAT, mode);
    if (fd < 0) return -1;
    int ok = write(fd, text, n) == (ssize_t)n;
    ftruncate(fd, (off_t)n);
    fsync(fd);
    close(fd);
    return ok ? 0 : -1;
}

static void trim(char *s) {
    int n = (int)strlen(s);
    while (n && (s[n - 1] == '\n' || s[n - 1] == '\r' || s[n - 1] == ' ' || s[n - 1] == '\t')) s[--n] = 0;
    int i = 0;
    while (s[i] == ' ' || s[i] == '\t') i++;
    if (i) memmove(s, s + i, (size_t)(n - i + 1));
}

static void hex(const uint8_t *b, size_t n, char *out) {
    static const char d[] = "0123456789abcdef";
    for (size_t i = 0; i < n; i++) { out[2 * i] = d[b[i] >> 4]; out[2 * i + 1] = d[b[i] & 15]; }
    out[2 * n] = 0;
}

static int unhex(const char *s, uint8_t *out, size_t n) {
    for (size_t i = 0; i < n; i++) {
        int v = 0;
        for (int k = 0; k < 2; k++) {
            char c = s[2 * i + k];
            int x = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
            if (x < 0) return -1;
            v = v * 16 + x;
        }
        out[i] = (uint8_t)v;
    }
    return 0;
}

static uint32_t le32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static unsigned le16(const uint8_t *p) { return (unsigned)p[0] | (unsigned)p[1] << 8; }
static void put32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }

static int random_bytes(uint8_t *out, size_t n) {
    int fd = open("/dev/urandom", O_RDONLY);
    if (fd < 0) fd = open("/dev/random", O_RDONLY);
    if (fd < 0) return -1;
    size_t got = 0;
    while (got < n) {
        ssize_t k = read(fd, out + got, n - got);
        if (k <= 0) { close(fd); return -1; }
        got += (size_t)k;
    }
    close(fd);
    return 0;
}

static int valid_app_name(const char *s) {
    size_t n = strlen(s);
    if (n < 1 || n > 32) return 0;
    for (size_t i = 0; i < n; i++) {
        char c = s[i];
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) return 0;
    }
    return 1;
}

static void copy_text(char *dst, size_t cap, const uint8_t *src, size_t n) {   /* printable ASCII only */
    size_t j = 0;
    for (size_t i = 0; i < n && src[i] && j + 1 < cap; i++) dst[j++] = src[i] >= 0x20 && src[i] < 0x7f ? (char)src[i] : '?';
    dst[j] = 0;
}

static int is_dir(const char *path) {
    DIR *d = opendir(path);
    if (!d) return 0;
    closedir(d);
    return 1;
}

static int exists(const char *path) { return access(path, 0) == 0; }

/* ---- file tree operations (all inside data/plugins dirs, names already validated) ---------------------------- */
static int mkdirs(const char *path) {
    char p[256];
    snprintf(p, sizeof p, "%s", path);
    for (char *s = p + 1; *s; s++)
        if (*s == '/') { *s = 0; if (!is_dir(p)) mkdir(p, 0755); *s = '/'; }
    if (!is_dir(p)) mkdir(p, 0755);
    return is_dir(p) ? 0 : -1;
}

static int rm_tree(const char *path) {
    if (!is_dir(path)) return exists(path) ? unlink(path) : 0;
    for (int round = 0; round < 1000; round++) {  /* collect a batch, close the dir, delete it; until empty */
        DIR *d = opendir(path);
        if (!d) return -1;
        char names[32][64];
        int n = 0;
        void *ent;
        while (n < 32 && (ent = readdir(d))) {
            const char *name = qm_dirent_name(ent);
            if (!strcmp(name, ".") || !strcmp(name, "..")) continue;
            snprintf(names[n++], 64, "%s", name);
        }
        closedir(d);
        if (!n) return rmdir(path);
        for (int i = 0; i < n; i++) {
            char p[256];
            snprintf(p, sizeof p, "%s/%s", path, names[i]);
            if (rm_tree(p) != 0) return -1;
        }
    }
    return -1;
}

static int file_sha(const char *path, uint8_t out[32], uint32_t *size) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    NdkSha256 c;
    ndk_sha256_init(&c);
    uint8_t buf[4096];
    uint32_t total = 0;
    ssize_t k;
    while ((k = read(fd, buf, sizeof buf)) > 0) { ndk_sha256_update(&c, buf, (size_t)k); total += (uint32_t)k; }
    close(fd);
    if (k < 0) return -1;
    ndk_sha256_final(&c, out);
    if (size) *size = total;
    return 0;
}

/* copy len bytes of src (from offset) to a new file dst, then read it back and compare sha256 */
static int copy_verified(const char *src, uint32_t offset, uint32_t len, const char *dst, unsigned mode,
                         const uint8_t *want_sha) {
    int in = open(src, O_RDONLY);
    if (in < 0) return -1;
    int out = open(dst, O_WRONLY | O_CREAT | O_TRUNC, mode ? 0755 : 0644);
    if (out < 0) { close(in); return -1; }
    lseek(in, (off_t)offset, SEEK_SET);
    NdkSha256 c;
    ndk_sha256_init(&c);
    uint8_t buf[4096];
    uint32_t left = len;
    int ok = 1;
    while (left && ok) {
        size_t want = left < sizeof buf ? left : sizeof buf;
        ssize_t k = read(in, buf, want);
        if (k <= 0) { ok = 0; break; }
        ndk_sha256_update(&c, buf, (size_t)k);
        if (write(out, buf, (size_t)k) != k) ok = 0;
        left -= (uint32_t)k;
    }
    fsync(out);
    close(out);
    close(in);
    uint8_t src_sha[32], got[32];
    uint32_t got_size = 0;
    ndk_sha256_final(&c, src_sha);
    if (!ok || file_sha(dst, got, &got_size) != 0 || got_size != len || !ndk_equal(got, src_sha, 32)) return -1;
    if (want_sha && !ndk_equal(got, want_sha, 32)) return -1;
    return 0;
}

static int copy_tree(const char *src, const char *dst) {
    if (!is_dir(src)) {
        uint32_t size = 0;
        uint8_t sha[32];
        if (file_sha(src, sha, &size) != 0) return -1;
        return copy_verified(src, 0, size, dst, access(src, 1) == 0, sha);
    }
    if (mkdirs(dst) != 0) return -1;
    DIR *d = opendir(src);
    if (!d) return -1;
    void *ent;
    int rc = 0;
    while (rc == 0 && (ent = readdir(d))) {
        const char *name = qm_dirent_name(ent);
        if (!strcmp(name, ".") || !strcmp(name, "..")) continue;
        char s[256], t[256];
        snprintf(s, sizeof s, "%s/%s", src, name);
        snprintf(t, sizeof t, "%s/%s", dst, name);
        rc = copy_tree(s, t);
    }
    closedir(d);
    return rc;
}

/* rename, or (different filesystem) copy + verify + delete */
static int move_tree(const char *src, const char *dst) {
    if (rename(src, dst) == 0) return 0;
    if (copy_tree(src, dst) != 0) { rm_tree(dst); return -1; }
    return rm_tree(src);
}

/* ---- paired devices ------------------------------------------------------------------------------------------ */
static void clients_load(void) {
    char path[200], buf[4096];
    pathf(path, sizeof path, g_data, "clients.txt");
    g_nclients = 0;
    if (read_small(path, buf, sizeof buf) <= 0) return;
    char *line = buf;
    while (line && *line && g_nclients < MAX_CLIENTS) {
        char *next = strchr(line, '\n');
        if (next) *next++ = 0;
        Client *c = &g_clients[g_nclients];
        if (strlen(line) > 16 + 1 + 64 && line[16] == ' ' && line[81] == ' ' &&
            unhex(line, c->id, 8) == 0 && unhex(line + 17, c->key, 32) == 0) {
            snprintf(c->name, sizeof c->name, "%s", line + 82);
            g_nclients++;
        }
        line = next;
    }
}

static int clients_save(void) {
    char path[200], buf[4096];
    size_t n = 0;
    mkdirs(g_data);
    for (int i = 0; i < g_nclients; i++) {
        char id[17], key[65];
        hex(g_clients[i].id, 8, id);
        hex(g_clients[i].key, 32, key);
        n += (size_t)snprintf(buf + n, sizeof buf - n, "%s %s %s\n", id, key, g_clients[i].name);
    }
    pathf(path, sizeof path, g_data, "clients.txt");
    return write_atomic(path, buf, n, 0600);          /* pairing keys */
}

static Client *client_find(const uint8_t id[8]) {
    for (int i = 0; i < g_nclients; i++)
        if (!memcmp(g_clients[i].id, id, 8)) return &g_clients[i];
    return 0;
}

static void client_remove(const uint8_t id[8]) {
    for (int i = 0; i < g_nclients; i++)
        if (!memcmp(g_clients[i].id, id, 8)) {
            g_clients[i] = g_clients[--g_nclients];
            break;
        }
    for (unsigned i = 0; i < sizeof g_sessions / sizeof g_sessions[0]; i++)
        if (g_sessions[i].used && !memcmp(g_sessions[i].id, id, 8)) g_sessions[i].used = 0;
}

static Session *session_find(const uint8_t id[8], int create) {
    Session *free_slot = 0;
    for (unsigned i = 0; i < sizeof g_sessions / sizeof g_sessions[0]; i++) {
        if (g_sessions[i].used && !memcmp(g_sessions[i].id, id, 8)) return &g_sessions[i];
        if (!g_sessions[i].used && !free_slot) free_slot = &g_sessions[i];
    }
    if (!create) return 0;
    if (!free_slot) free_slot = &g_sessions[0];
    memset(free_slot, 0, sizeof *free_slot);
    free_slot->used = 1;
    memcpy(free_slot->id, id, 8);
    return free_slot;
}

/* ---- screen ------------------------------------------------------------------------------------------------- */
#define SCREEN_COLS 30                            /* iDrive label width at this font; longer text is cut off */

/* split src at a space so the first part fits SCREEN_COLS; a: first part, b: rest (also cut to SCREEN_COLS) */
static void wrap2(const char *src, char *a, char *b, size_t n) {
    size_t len = strlen(src), cut = len;
    if (len > SCREEN_COLS) {
        cut = SCREEN_COLS;
        while (cut > 0 && src[cut] != ' ') cut--;
        if (cut == 0) cut = SCREEN_COLS;
    }
    snprintf(a, n, "%.*s", (int)cut, src);
    while (src[cut] == ' ') cut++;
    snprintf(b, n, "%.*s", SCREEN_COLS, src + cut);
}

/* ---- online mode state (the sync loop itself is below handle_packet) ----------------------------------------- */
#define CL_OUT_CAP 65536
#define CL_RESP_CAP (65536 + 2048)
#define CL_MAX_STACKS 6
enum { CL_OFF, CL_IDLE, CL_CONNECT, CL_SEND, CL_RECV };

static struct {
    char host[64];
    unsigned port;
    char dns[96];
    char box[33], key[65];
    int st, fd, stack, nstacks, fails, sent_pair;
    char stacks[CL_MAX_STACKS][32];
    uint32_t addr;
    int have_addr;
    long next_ms, deadline_ms, online_until_ms;
    uint8_t out[CL_OUT_CAP];             /* responses for the website, sent with the next sync */
    unsigned outn;
    char req[CL_OUT_CAP + 512];          /* the sync in flight: headers + body */
    unsigned reqn, reqoff, reqhdr;
    char resp[CL_RESP_CAP + 1];
    unsigned respn;
    char link[12];                       /* website code while the pairing window is open */
} g_cl = {.port = 80, .dns = "1.1.1.1,8.8.8.8,9.9.9.9", .fd = -1};

static long now_ms(void) {
    struct timespec ts;
    clock_gettime(NDK_CLOCK_MONOTONIC, &ts);
    return (long)ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
}

/* a successful sync within the last 2 minutes */
static int cloud_online(void) { return g_cl.st != CL_OFF && g_cl.online_until_ms > now_ms(); }

/* a response for the website: append to the next sync body (dropped if full - the client asks again) */
static void cloud_queue(const uint8_t *pkt, unsigned n) {
    if (g_cl.outn + 2 + n > sizeof g_cl.out) { logf_("cloud: outbox full, response dropped"); return; }
    g_cl.out[g_cl.outn++] = (uint8_t)n;
    g_cl.out[g_cl.outn++] = (uint8_t)(n >> 8);
    memcpy(g_cl.out + g_cl.outn, pkt, n);
    g_cl.outn += n;
}

/* every response goes out here: fd -1 = the packet came from the website (online mode) */
static void ndk_send(int fd, const uint8_t *pkt, unsigned n, const struct sockaddr_in *to, socklen_t tolen) {
    if (fd < 0) cloud_queue(pkt, n);
    else sendto(fd, pkt, n, 0, (const struct sockaddr *)to, tolen);
}

/* lines 1-4 above Approve/Deny, 5-7 below (see deck_app.cpp / Deck.xml) */
static void write_screen(void) {
    char text[1024], path[200], l1[96], l2[96], l3[96] = "", l4[96] = "", l5[96], l6[96], l7[96] = "";
    long now = (long)time(0);
    int pending = g_req.kind != REQ_NONE && g_req.state == ST_PENDING;
    if (g_pair_until > now)
        snprintf(l1, sizeof l1, "Pairing open: %ld s", g_pair_until - now);
    else
        snprintf(l1, sizeof l1, "Ready - car Wi-Fi, UDP %u", g_port);
    if (pending) {
        snprintf(l2, sizeof l2, "%s", g_req.line1);
        snprintf(l3, sizeof l3, "%s", g_req.line2);
        snprintf(l4, sizeof l4, "%s", g_req.line3);
    } else {
        snprintf(l2, sizeof l2, "Paired devices: %d", g_nclients);
        if (cloud_online()) {                      /* no internet: these lines stay empty, the screen is as before */
            snprintf(l3, sizeof l3, "Online: %.21s", g_cl.host);
            if (g_cl.link[0] && g_pair_until > now)
                snprintf(l4, sizeof l4, "Web code: %.4s-%.4s", g_cl.link, g_cl.link + 4);
        }
    }
    wrap2(g_last_result, l5, l6, sizeof l5);
    if (g_xfer.active && g_xfer.size)
        snprintf(l7, sizeof l7, "Receiving: %u%%", (unsigned)(g_xfer.high * 100u / g_xfer.size)   /* <= 16 MB: fits u32 */);
    else if (pending)
        snprintf(l7, sizeof l7, "Paired devices: %d", g_nclients);
    snprintf(text, sizeof text, "id=%u\n%s\n%s\n%s\n%s\n%s\n%s\n%s\n",
             pending ? g_req.id : 0, l1, l2, l3, l4, l5, l6, l7);
    if (!strcmp(text, g_last_screen)) return;
    snprintf(g_last_screen, sizeof g_last_screen, "%s", text);
    pathf(path, sizeof path, g_state, "screen.txt");
    write_atomic(path, text, strlen(text), 0644);
}

static void set_result(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g_last_result, sizeof g_last_result, fmt, ap);
    va_end(ap);
    logf_("%s", g_last_result);
}

/* ---- requests (everything that needs Approve on the screen) ------------------------------------------------- */
static unsigned request_new(int kind, const uint8_t client[8], const char *app) {
    memset(&g_req, 0, sizeof g_req);
    g_req.id = g_next_req++;
    g_req.kind = kind;
    g_req.state = ST_PENDING;
    memcpy(g_req.client, client, 8);
    snprintf(g_req.app, sizeof g_req.app, "%s", app ? app : "");
    g_req.created = (long)time(0);
    return g_req.id;
}

static int request_busy(void) { return g_req.kind != REQ_NONE && g_req.state == ST_PENDING; }

/* ---- package ------------------------------------------------------------------------------------------------ */
static int valid_rel_path(const char *p) {
    size_t n = strlen(p);
    if (n < 1 || n > 96 || p[0] == '/' || p[n - 1] == '/') return 0;
    int comp_start = 1;
    for (size_t i = 0; i < n; i++) {
        char c = p[i];
        if (comp_start && c == '.') return 0;     /* no hidden files, no "." / ".." */
        if (c == '/') { if (comp_start) return 0; comp_start = 1; continue; }
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.'))
            return 0;
        comp_start = 0;
    }
    return 1;
}

static int pkg_parse(const char *path, Pkg *pkg, char *err, size_t errn) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) { snprintf(err, errn, "cannot open package"); return -1; }
    off_t fsize = lseek(fd, 0, SEEK_END);
    lseek(fd, 0, SEEK_SET);
    uint8_t h[60];
    memset(pkg, 0, sizeof *pkg);
    if (read(fd, h, 60) != 60 || memcmp(h, "NDKPKG1\n", 8)) { close(fd); snprintf(err, errn, "not an NDK package"); return -1; }
    copy_text(pkg->name, sizeof pkg->name, h + 8, 32);
    copy_text(pkg->version, sizeof pkg->version, h + 40, 16);
    pkg->count = le32(h + 56);
    if (!valid_app_name(pkg->name) || pkg->count < 1 || pkg->count > MAX_FILES) {
        close(fd); snprintf(err, errn, "bad package header"); return -1;
    }
    uint32_t pos = 60;
    for (unsigned i = 0; i < pkg->count; i++) {
        uint8_t e[40];
        PkgEntry *pe = &pkg->e[i];
        if (read(fd, e, 40) != 40) { close(fd); snprintf(err, errn, "truncated entry %u", i); return -1; }
        unsigned plen = le16(e);
        pe->mode = le16(e + 2) & 1;
        pe->size = le32(e + 4);
        memcpy(pe->sha, e + 8, 32);
        if (plen < 1 || plen > 96 || read(fd, pe->path, plen) != (ssize_t)plen) {
            close(fd); snprintf(err, errn, "bad path in entry %u", i); return -1;
        }
        pe->path[plen] = 0;
        if (strlen(pe->path) != plen || !valid_rel_path(pe->path)) {
            close(fd); snprintf(err, errn, "refused path %.40s", pe->path); return -1;
        }
        for (unsigned j = 0; j < i; j++)
            if (!strcmp(pkg->e[j].path, pe->path)) { close(fd); snprintf(err, errn, "duplicate %.40s", pe->path); return -1; }
        pos += 40 + plen;
        pe->offset = pos;
        if ((uint64_t)pos + pe->size > (uint64_t)fsize) { close(fd); snprintf(err, errn, "truncated data"); return -1; }
        pos += pe->size;
        lseek(fd, (off_t)pos, SEEK_SET);
    }
    close(fd);
    if ((off_t)pos != fsize) { snprintf(err, errn, "trailing bytes"); return -1; }
    /* every file's sha256 is checked while staging; check the data now too, so a bad package is refused before
       the user is even asked */
    for (unsigned i = 0; i < pkg->count; i++) {
        int f = open(path, O_RDONLY);
        if (f < 0) { snprintf(err, errn, "cannot reopen"); return -1; }
        lseek(f, (off_t)pkg->e[i].offset, SEEK_SET);
        NdkSha256 c;
        ndk_sha256_init(&c);
        uint8_t buf[4096], got[32];
        uint32_t left = pkg->e[i].size;
        while (left) {
            ssize_t k = read(f, buf, left < sizeof buf ? left : sizeof buf);
            if (k <= 0) break;
            ndk_sha256_update(&c, buf, (size_t)k);
            left -= (uint32_t)k;
        }
        close(f);
        ndk_sha256_final(&c, got);
        if (left || !ndk_equal(got, pkg->e[i].sha, 32)) { snprintf(err, errn, "checksum %.40s", pkg->e[i].path); return -1; }
    }
    return 0;
}

static void backup_dir(char *dst, size_t n, const char *app, unsigned long stamp) {
    snprintf(dst, n, "%s/backup/%s.%lu", g_data, app, stamp);
}

/* newest (or oldest) backup stamp of app, 0 if none; count in *count */
static unsigned long backup_find(const char *app, int newest, int *count) {
    char dir[200];
    snprintf(dir, sizeof dir, "%s/backup", g_data);
    DIR *d = opendir(dir);
    unsigned long best = 0;
    int n = 0;
    size_t al = strlen(app);
    if (d) {
        void *ent;
        while ((ent = readdir(d))) {
            const char *name = qm_dirent_name(ent);
            if (strncmp(name, app, al) || name[al] != '.') continue;
            unsigned long s = (unsigned long)strtol(name + al + 1, 0, 10);
            if (!s) continue;
            n++;
            if (!best || (newest ? s > best : s < best)) best = s;
        }
        closedir(d);
    }
    if (count) *count = n;
    return best;
}

static void backup_prune(const char *app) {
    int n = 0;
    for (int guard = 0; guard < 20; guard++) {
        unsigned long oldest = backup_find(app, 0, &n);
        if (n <= KEEP_BACKUPS || !oldest) return;
        char p[220];
        backup_dir(p, sizeof p, app, oldest);
        logf_("prune backup %s", p);
        if (rm_tree(p) != 0) return;
    }
}

static unsigned long backup_stamp(const char *app) {      /* unique: time, bumped past existing backups */
    unsigned long s = (unsigned long)time(0);
    unsigned long newest = backup_find(app, 1, 0);
    return s > newest ? s : newest + 1;
}

/* move the current app folder (if any) into backup/; returns stamp or 0 (no current folder), -1 on error */
static long backup_current(const char *app, const char *cur) {
    if (!exists(cur)) return 0;
    char bdir[200], dst[220];
    snprintf(bdir, sizeof bdir, "%s/backup", g_data);
    if (mkdirs(bdir) != 0) return -1;
    unsigned long stamp = backup_stamp(app);
    backup_dir(dst, sizeof dst, app, stamp);
    if (move_tree(cur, dst) != 0) return -1;
    logf_("backup %s -> %s", cur, dst);
    return (long)stamp;
}

static void restore_backup(const char *app, const char *cur, long stamp) {
    if (stamp <= 0) return;
    char src[220];
    backup_dir(src, sizeof src, app, (unsigned long)stamp);
    rm_tree(cur);
    if (move_tree(src, cur) == 0) logf_("restored %s from %s", cur, src);
    else logf_("RESTORE FAILED %s from %s", cur, src);
}

static int verify_installed(const char *cur, const Pkg *pkg) {
    for (unsigned i = 0; i < pkg->count; i++) {
        char p[256];
        uint8_t got[32];
        uint32_t size = 0;
        snprintf(p, sizeof p, "%s/%s", cur, pkg->e[i].path);
        if (file_sha(p, got, &size) != 0 || size != pkg->e[i].size || !ndk_equal(got, pkg->e[i].sha, 32)) {
            logf_("verify failed: %s", p);
            return -1;
        }
    }
    return 0;
}

static int do_install(char *msg, size_t msgn) {
    char pkgpath[200], stage[200], cur[200];
    char err[96];
    pathf(pkgpath, sizeof pkgpath, g_data, "incoming.pkg");
    if (pkg_parse(pkgpath, &g_pkg, err, sizeof err) != 0) { snprintf(msg, msgn, "package: %s", err); return -1; }
    if (strcmp(g_pkg.name, g_req.app)) { snprintf(msg, msgn, "package changed"); return -1; }
    snprintf(stage, sizeof stage, "%s/stage/%s", g_data, g_pkg.name);
    pathf(cur, sizeof cur, g_plugins, g_pkg.name);
    rm_tree(stage);
    if (mkdirs(stage) != 0) { snprintf(msg, msgn, "cannot create %s", stage); return -1; }
    for (unsigned i = 0; i < g_pkg.count; i++) {
        const PkgEntry *e = &g_pkg.e[i];
        char dst[256];
        snprintf(dst, sizeof dst, "%s/%s", stage, e->path);
        char *slash = strrchr(dst, '/');
        *slash = 0;
        mkdirs(dst);
        *slash = '/';
        if (copy_verified(pkgpath, e->offset, e->size, dst, e->mode, e->sha) != 0) {
            rm_tree(stage);
            snprintf(msg, msgn, "write failed: %s", e->path);
            return -1;
        }
    }
    if (mkdirs(g_plugins) != 0) { rm_tree(stage); snprintf(msg, msgn, "no plugins folder"); return -1; }
    long stamp = backup_current(g_pkg.name, cur);
    if (stamp < 0) { rm_tree(stage); snprintf(msg, msgn, "backup failed, nothing changed"); return -1; }
    if (move_tree(stage, cur) != 0 || verify_installed(cur, &g_pkg) != 0) {
        restore_backup(g_pkg.name, cur, stamp);
        if (!stamp) rm_tree(cur);
        rm_tree(stage);
        snprintf(msg, msgn, "install failed, previous version kept");
        return -1;
    }
    backup_prune(g_pkg.name);
    unlink(pkgpath);
    snprintf(msg, msgn, "Installed %s %s - restart iDrive", g_pkg.name, g_pkg.version);
    return 0;
}

static int do_remove(char *msg, size_t msgn) {
    char cur[200];
    pathf(cur, sizeof cur, g_plugins, g_req.app);
    long stamp = backup_current(g_req.app, cur);
    if (stamp <= 0) { snprintf(msg, msgn, "remove failed"); return -1; }
    backup_prune(g_req.app);
    snprintf(msg, msgn, "Removed %s (kept as backup) - restart iDrive", g_req.app);
    return 0;
}

static int do_rollback(char *msg, size_t msgn) {
    char cur[200], src[220];
    unsigned long stamp = backup_find(g_req.app, 1, 0);
    if (!stamp) { snprintf(msg, msgn, "no backup"); return -1; }
    backup_dir(src, sizeof src, g_req.app, stamp);
    pathf(cur, sizeof cur, g_plugins, g_req.app);
    long moved = backup_current(g_req.app, cur);      /* the current version becomes a (newer) backup */
    if (moved < 0) { snprintf(msg, msgn, "rollback failed, nothing changed"); return -1; }
    if (move_tree(src, cur) != 0) {
        restore_backup(g_req.app, cur, moved);
        snprintf(msg, msgn, "rollback failed, current version kept");
        return -1;
    }
    backup_prune(g_req.app);
    snprintf(msg, msgn, "Rolled back %s - restart iDrive", g_req.app);
    return 0;
}

static void request_decide(unsigned id, int approve) {
    if (!request_busy() || g_req.id != id) { logf_("screen: %s %u ignored (no such pending request)", approve ? "approve" : "deny", id); return; }
    if (!approve) {
        g_req.state = ST_DENIED;
        snprintf(g_req.msg, sizeof g_req.msg, "denied on the iDrive screen");
        set_result("Denied: %s", g_req.line1);
        if (g_req.kind == REQ_PAIR) g_pair_until = 0;
        return;
    }
    int rc = 0;
    switch (g_req.kind) {
    case REQ_PAIR: {
        Client *c = client_find(g_pair.id);
        if (!c) {
            if (g_nclients == MAX_CLIENTS) { rc = -1; snprintf(g_req.msg, sizeof g_req.msg, "too many paired devices"); break; }
            c = &g_clients[g_nclients++];
        }
        memcpy(c->id, g_pair.id, 8);
        memcpy(c->key, g_pair.key, 32);
        snprintf(c->name, sizeof c->name, "%s", g_pair.name);
        if (clients_save() != 0) { rc = -1; snprintf(g_req.msg, sizeof g_req.msg, "cannot save paired devices"); break; }
        g_pair_until = 0;
        g_cl.link[0] = 0;                              /* the website code is used up: off the screen at once */
        snprintf(g_req.msg, sizeof g_req.msg, "Paired %s", g_pair.name);
        break;
    }
    case REQ_INSTALL: rc = do_install(g_req.msg, sizeof g_req.msg); g_xfer.active = 0; break;
    case REQ_REMOVE: rc = do_remove(g_req.msg, sizeof g_req.msg); break;
    case REQ_ROLLBACK: rc = do_rollback(g_req.msg, sizeof g_req.msg); break;
    case REQ_NBTF: rc = nbtf_install(g_req.msg, sizeof g_req.msg); g_xfer.active = 0; break;
    case REQ_RESTART:
        g_restart_at = (long)time(0) + 3;          /* the client's next STATUS still gets this answer */
        snprintf(g_req.msg, sizeof g_req.msg, "Restarting the head unit");
        break;
    }
    g_req.state = rc == 0 ? ST_DONE : ST_FAILED;
    set_result("%s%s", rc == 0 ? "" : "FAILED: ", g_req.msg);
}

/* ---- packets ------------------------------------------------------------------------------------------------ */
typedef struct {
    int fd;
    struct sockaddr_in from;
    socklen_t fromlen;
    uint8_t type, status;
    uint8_t client[8];
    uint32_t seq;
    const uint8_t *payload;
    unsigned len;
} Pkt;

static void mac_calc(const uint8_t key[32], const uint8_t nonce[16], const uint8_t *data, size_t n, uint8_t out[16]) {
    NdkHmac h;
    uint8_t full[32];
    ndk_hmac_init(&h, key, 32);
    ndk_hmac_update(&h, nonce, 16);
    ndk_hmac_update(&h, data, n);
    ndk_hmac_final(&h, full);
    memcpy(out, full, 16);
}

/* send a response; key/nonce null = unauthenticated (errors before a key is known); session caches it for resends */
static void respond(const Pkt *p, uint8_t status, const void *payload, unsigned len, const uint8_t *key,
                    const uint8_t *nonce, Session *s) {
    uint8_t out[NDK_HDR + NDK_MAX_PAYLOAD + NDK_MAC];
    if (len > NDK_MAX_PAYLOAD) len = NDK_MAX_PAYLOAD;
    memcpy(out, "NDK1", 4);
    out[4] = (uint8_t)(p->type | NDK_RESPONSE);
    out[5] = status;
    out[6] = (uint8_t)len;
    out[7] = (uint8_t)(len >> 8);
    memcpy(out + 8, p->client, 8);
    put32(out + 16, p->seq);
    if (len) memcpy(out + NDK_HDR, payload, len);
    unsigned n = NDK_HDR + len;
    if (key) { mac_calc(key, nonce, out, n, out + n); n += NDK_MAC; }
    ndk_send(p->fd, out, n, &p->from, p->fromlen);
    if (s) { memcpy(s->last_resp, out, n); s->last_resp_len = (int)n; }
}

static void respond_text(const Pkt *p, uint8_t status, const char *text, const uint8_t *key, const uint8_t *nonce, Session *s) {
    respond(p, status, text, (unsigned)strlen(text), key, nonce, s);
}

static void handle_pair_req(const Pkt *p) {
    long now = (long)time(0);
    if (p->len < 32) { respond_text(p, NDK_BAD_REQUEST, "short", 0, 0, 0); return; }
    if (g_pair.used && !memcmp(g_pair.id, p->client, 8) && !memcmp(g_pair.cpub, p->payload, 32) &&
        request_busy() && g_req.id == g_pair.req) {
        respond(p, NDK_OK, g_pair.hpub, 32, 0, 0, 0);    /* resend of the same request */
        return;
    }
    if (g_pair_until <= now) { respond_text(p, NDK_NOT_ALLOWED, "press Pair new device on the iDrive screen first", 0, 0, 0); return; }
    if (request_busy()) { respond_text(p, NDK_BUSY, "another request is waiting on the screen", 0, 0, 0); return; }
    uint8_t secret[32], shared[32], h[32];
    if (random_bytes(secret, 32) != 0) { respond_text(p, NDK_FAILED, "no random source", 0, 0, 0); return; }
    memset(&g_pair, 0, sizeof g_pair);
    g_pair.used = 1;
    memcpy(g_pair.id, p->client, 8);
    memcpy(g_pair.cpub, p->payload, 32);
    copy_text(g_pair.name, sizeof g_pair.name, p->payload + 32, p->len - 32 > 24 ? 24 : p->len - 32);
    if (!g_pair.name[0]) snprintf(g_pair.name, sizeof g_pair.name, "device");
    ndk_x25519(g_pair.hpub, secret, ndk_x25519_base);
    ndk_x25519(shared, secret, g_pair.cpub);
    memset(secret, 0, sizeof secret);
    uint8_t zero = 0;
    for (int i = 0; i < 32; i++) zero |= shared[i];
    if (!zero) { g_pair.used = 0; respond_text(p, NDK_BAD_REQUEST, "bad public key", 0, 0, 0); return; }
    NdkSha256 c;
    ndk_sha256_init(&c);
    ndk_sha256_update(&c, "NDK1 key", 8);
    ndk_sha256_update(&c, shared, 32);
    ndk_sha256_update(&c, g_pair.cpub, 32);
    ndk_sha256_update(&c, g_pair.hpub, 32);
    ndk_sha256_update(&c, g_pair.id, 8);
    ndk_sha256_final(&c, g_pair.key);
    ndk_sha256_init(&c);
    ndk_sha256_update(&c, "NDK1 code", 9);
    ndk_sha256_update(&c, shared, 32);
    ndk_sha256_update(&c, g_pair.cpub, 32);
    ndk_sha256_update(&c, g_pair.hpub, 32);
    ndk_sha256_final(&c, h);
    memset(shared, 0, sizeof shared);
    unsigned code = (unsigned)(((uint32_t)h[0] << 24 | (uint32_t)h[1] << 16 | (uint32_t)h[2] << 8 | h[3]) % 1000000u);
    g_pair.req = request_new(REQ_PAIR, p->client, 0);
    snprintf(g_req.line1, sizeof g_req.line1, "Pair: %s", g_pair.name);
    snprintf(g_req.line2, sizeof g_req.line2, "CODE  %03u %03u", code / 1000, code % 1000);
    snprintf(g_req.line3, sizeof g_req.line3, "Same on device? Approve");
    logf_("pair request from %s", g_pair.name);
    respond(p, NDK_OK, g_pair.hpub, 32, 0, 0, 0);
}

static int mac_ok(const uint8_t *pkt, unsigned n, const uint8_t *key, const uint8_t *nonce) {
    uint8_t m[16];
    mac_calc(key, nonce, pkt, n - NDK_MAC, m);
    return ndk_equal(m, pkt + n - NDK_MAC, 16);
}

static void handle_pair_poll(const Pkt *p, const uint8_t *raw, unsigned n) {
    if (!g_pair.used || memcmp(g_pair.id, p->client, 8) || !mac_ok(raw, n, g_pair.key, g_pair.hpub)) {
        Client *c = client_find(p->client);           /* already paired earlier and the pairing state is gone */
        respond_text(p, c ? NDK_OK : NDK_DENIED, c ? "paired" : "no pairing in progress", 0, 0, 0);
        return;
    }
    uint8_t st = NDK_DENIED;
    if (g_req.id == g_pair.req) st = g_req.state == ST_PENDING ? NDK_PENDING : g_req.state == ST_DONE ? NDK_OK : NDK_DENIED;
    else if (client_find(p->client)) st = NDK_OK;
    respond_text(p, st, st == NDK_OK ? "paired" : st == NDK_PENDING ? "waiting for Approve" : "denied", g_pair.key, g_pair.hpub, 0);
}

static void info_text(char *out, size_t cap) {
    size_t n = (size_t)snprintf(out, cap, "deck %s\n", DECK_VERSION);
    if (cloud_online()) n += (size_t)snprintf(out + n, cap - n, "feature internet\n");   /* nbtapp.ini requires= */
    n += (size_t)snprintf(out + n, cap - n, "can restart\ncan nbtf\n");   /* RESTART op, NDKNBT1 packages */
    n += nbtf_info(out + n, cap - n);
    /* The reply is one packet (NDK_MAX_PAYLOAD) and the folder may hold many stock plugins besides ours: apps with
     * an nbtapp.ini (ours, what the website's requires= checks) go first, the rest after them while there is room */
    void *ent;
    DIR *d;
    for (int pass = 0; pass < 2; pass++) {
        if (!(d = opendir(g_plugins))) return;
        while ((ent = readdir(d)) && n + 80 < cap) {
            const char *name = qm_dirent_name(ent);
            if (name[0] == '.' || !valid_app_name(name)) continue;
            char p[256], ver[40] = "-";
            snprintf(p, sizeof p, "%s/%s", g_plugins, name);
            if (!is_dir(p)) continue;
            snprintf(p, sizeof p, "%s/%s/nbtapp.ini", g_plugins, name);
            if ((access(p, F_OK) == 0) != (pass == 0)) continue;
            snprintf(p, sizeof p, "%s/%s/version.txt", g_plugins, name);
            if (read_small(p, ver, sizeof ver) > 0) { char *nl = strchr(ver, '\n'); if (nl) *nl = 0; trim(ver); }
            int nb = 0;
            backup_find(name, 1, &nb);
            n += (size_t)snprintf(out + n, cap - n, "app %s %s backups=%d\n", name, ver[0] ? ver : "-", nb);
        }
        closedir(d);
    }
    /* removed apps that still have backups: "gone NAME backups=N" (ROLLBACK brings the newest back) */
    char bdir[200];
    snprintf(bdir, sizeof bdir, "%s/backup", g_data);
    if (!(d = opendir(bdir))) return;
    while ((ent = readdir(d)) && n + 80 < cap) {
        const char *bn = qm_dirent_name(ent);
        const char *dot = strrchr(bn, '.');
        char app[64], p[256];
        if (bn[0] == '.' || !dot || dot == bn || (size_t)(dot - bn) >= sizeof app) continue;
        unsigned long s = (unsigned long)strtol(dot + 1, 0, 10);
        if (!s) continue;
        memcpy(app, bn, (size_t)(dot - bn));
        app[dot - bn] = 0;
        if (!valid_app_name(app)) continue;
        snprintf(p, sizeof p, "%s/%s", g_plugins, app);
        if (is_dir(p)) continue;
        int nb = 0;
        if (backup_find(app, 1, &nb) != s) continue;  /* print each app once: at its newest backup */
        n += (size_t)snprintf(out + n, cap - n, "gone %s backups=%d\n", app, nb);
    }
    closedir(d);
}

/* ---- hero pictures (read-only; the website shows the owner the car's current "My Vehicle" picture) ------------ */
#define HERO_LIST_CAP 32768
static const char *HERO_ROOTS[] = {"/opt/hmi/ID5/data/ro", "/fs/sda0/opt/hmi/ID5/data/ro", 0};
static char g_heroes[HERO_LIST_CAP];
static uint32_t g_heroes_len;

static int hero_word(const char *w) {                  /* brand / theme / chassis: letters, digits, _ - */
    if (!*w || strlen(w) > 31) return 0;
    for (; *w; w++)
        if (!((*w >= 'a' && *w <= 'z') || (*w >= 'A' && *w <= 'Z') || (*w >= '0' && *w <= '9') || *w == '_' || *w == '-')) return 0;
    return 1;
}

/* the first *.png in <ro>/<brand>/<theme>/assetDB/Domains/Main/Heroes/hero_myvehicle_<dirname>; 0 = found */
static int hero_png(const char *ro, const char *brand, const char *theme, const char *dirname, char *out, size_t cap) {
    char dir[320];
    snprintf(dir, sizeof dir, "%s/%s/%s/assetDB/Domains/Main/Heroes/%s", ro, brand, theme, dirname);
    DIR *d = opendir(dir);
    if (!d) return -1;
    void *ent;
    int rc = -1;
    while ((ent = readdir(d))) {
        const char *f = qm_dirent_name(ent);
        size_t l = strlen(f);
        if (f[0] != '.' && l > 4 && (!strcmp(f + l - 4, ".png") || !strcmp(f + l - 4, ".PNG"))) {
            snprintf(out, cap, "%s/%s", dir, f);
            rc = 0;
            break;
        }
    }
    closedir(d);
    return rc;
}

/* fills g_heroes for one root; returns the number of heroes found */
static int heroes_scan_root(const char *ro) {
    int found = 0;
    g_heroes_len = 0;
    DIR *db = opendir(ro);
    if (!db) return 0;
    void *eb;
    while ((eb = readdir(db))) {
        char brand[32];
        snprintf(brand, sizeof brand, "%s", qm_dirent_name(eb));
        if (brand[0] == '.' || !hero_word(brand)) continue;
        char bdir[256];
        snprintf(bdir, sizeof bdir, "%s/%s", ro, brand);
        DIR *dt = opendir(bdir);
        if (!dt) continue;
        void *et;
        while ((et = readdir(dt))) {
            char theme[32], hdir[320];
            snprintf(theme, sizeof theme, "%s", qm_dirent_name(et));
            if (theme[0] == '.' || !hero_word(theme)) continue;
            snprintf(hdir, sizeof hdir, "%s/%s/assetDB/Domains/Main/Heroes", bdir, theme);
            DIR *dh = opendir(hdir);
            if (!dh) continue;
            void *eh;
            while ((eh = readdir(dh))) {
                const char *nm = qm_dirent_name(eh);
                char ch[32], png[400], shx[65];
                uint8_t sha[32];
                uint32_t size = 0;
                if (strncmp(nm, "hero_myvehicle_", 15) || strlen(nm + 15) > 15) continue;
                snprintf(ch, sizeof ch, "%s", nm + 15);
                for (char *c = ch; *c; c++) if (*c >= 'a' && *c <= 'z') *c = (char)(*c - 32);
                if (!hero_word(ch) || hero_png(ro, brand, theme, nm, png, sizeof png) != 0 ||
                    file_sha(png, sha, &size) != 0) continue;
                hex(sha, 32, shx);
                int k = snprintf(g_heroes + g_heroes_len, HERO_LIST_CAP - g_heroes_len, "%s %s %s %s %u\n",
                                 brand, theme, ch, shx, (unsigned)size);
                if (k <= 0 || g_heroes_len + (uint32_t)k >= HERO_LIST_CAP) break;
                g_heroes_len += (uint32_t)k;
                found++;
            }
            closedir(dh);
        }
        closedir(dt);
    }
    closedir(db);
    return found;
}

static const char *hero_root(void) {
    static char chosen[200];
    const char *env = getenv("DECK_HERO_ROOT");
    if (env && *env) return env;
    if (chosen[0]) return chosen;
    for (int i = 0; HERO_ROOTS[i]; i++)
        if (heroes_scan_root(HERO_ROOTS[i]) > 0) { snprintf(chosen, sizeof chosen, "%s", HERO_ROOTS[i]); return chosen; }
    return HERO_ROOTS[0];
}

static void heroes_scan(void) { heroes_scan_root(hero_root()); }

/* reply total u32 | data[off..off+1024) of a buffer or a file */
static void respond_slice(const Pkt *p, const uint8_t *buf, uint32_t blen, const char *path, uint32_t off,
                          const uint8_t *k, const uint8_t *nn, Session *s) {
    uint8_t out[4 + NDK_DATA_CHUNK];
    uint32_t total = 0, n = 0;
    if (buf) {
        total = blen;
        if (off < total) n = total - off > NDK_DATA_CHUNK ? NDK_DATA_CHUNK : total - off;
        if (n) memcpy(out + 4, buf + off, n);
    } else {
        int fd = open(path, O_RDONLY);
        if (fd < 0) { respond_text(p, NDK_FAILED, "cannot read the file", k, nn, s); return; }
        off_t end = lseek(fd, 0, SEEK_END);
        total = end > 0 ? (uint32_t)end : 0;
        if (off < total) {
            ssize_t r = lseek(fd, (off_t)off, SEEK_SET) == (off_t)off ? read(fd, out + 4, NDK_DATA_CHUNK) : -1;
            n = r > 0 ? (uint32_t)r : 0;
        }
        close(fd);
    }
    put32(out, total);
    respond(p, NDK_OK, out, 4 + n, k, nn, s);
}

/* ---- Diag logs ------------------------------------------------------------------------------------------------ */
#define LOG_LIST_CAP 16384
static char g_logs[LOG_LIST_CAP];
static uint32_t g_logs_len;

static int diag_installed(void) {
    char path[200];
    snprintf(path, sizeof path, "%s/Diag/nbtapp.ini", g_plugins);
    return exists(path);
}

static int diag_root_ok(const char *r) {
    size_t pl = strlen(g_plugins);
    if (strstr(r, "..") || r[0] != '/') return 0;
    return !strncmp(r, "/dev/shmem/", 11) || !strncmp(r, "/var/opt/", 9) || (!strncmp(r, g_plugins, pl) && r[pl] == '/');
}

static int diag_name_ok(const char *nm) {
    static const char *ext[] = {".log", ".txt", ".conf", ".json", 0};
    static const char *bad[] = {"key", "pass", "secret", "token", 0};
    char low[256];
    size_t n = strlen(nm), i;
    if (!n || n >= sizeof low || nm[0] == '.') return 0;
    for (i = 0; i <= n; i++) low[i] = (char)((nm[i] >= 'A' && nm[i] <= 'Z') ? nm[i] + 32 : nm[i]);
    if (!strcmp(low, "cloud.txt") || !strcmp(low, "clients.txt")) return 0;
    for (i = 0; bad[i]; i++) if (strstr(low, bad[i])) return 0;
    for (i = 0; ext[i]; i++) {
        size_t el = strlen(ext[i]);
        if (n > el && !strcmp(low + n - el, ext[i])) return 1;
    }
    return 0;
}

static long file_size(const char *path) {          /* regular file size, -1 for a directory or an unreadable one */
    if (is_dir(path)) return -1;
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    off_t end = lseek(fd, 0, SEEK_END);
    close(fd);
    return end < 0 ? -1 : (long)end;
}

static void diag_add_root(const char *root) {
    DIR *d = opendir(root);
    void *e;
    if (!d) return;
    while ((e = readdir(d)) && g_logs_len + 400 < LOG_LIST_CAP) {
        char path[400];
        const char *nm = qm_dirent_name(e);
        if (!diag_name_ok(nm)) continue;
        snprintf(path, sizeof path, "%s/%s", root, nm);
        long size = file_size(path);
        if (size < 0) continue;
        int k = snprintf(g_logs + g_logs_len, LOG_LIST_CAP - g_logs_len, "%ld %s\n", size, path);
        if (k > 0) g_logs_len += (uint32_t)k;
    }
    closedir(d);
}

static long g_snap_at;                             /* when diag.sh was last started (a fresh snapshot is not re-made) */

static void diag_snapshot(const char *dir) {      /* /bin/sh Diag/diag.sh DIR, detached, output only into DIR */
    char sh[220];
    snprintf(sh, sizeof sh, "%s/Diag/diag.sh", g_plugins);
    if (!exists(sh) || (g_snap_at && time(0) - g_snap_at < 20)) return;
    g_snap_at = time(0);
    mkdirs(dir);
    char a0[] = "sh", *argv[] = {a0, sh, (char *)dir, 0};
    char e0[] = "PATH=/proc/boot:/bin:/usr/bin:/sbin:/usr/sbin:/opt/sys/bin";
    char e1[] = "LD_LIBRARY_PATH=/proc/boot:/lib:/usr/lib:/opt/sys/lib:/opt/conn/lib";
    char *envp[] = {e0, e1, 0};
#ifdef QNX_TARGET
    int nullfd = open("/dev/null", O_RDWR);
    if (nullfd < 0) return;
    int fdmap[3] = {nullfd, nullfd, nullfd};
    struct qm_inheritance inh;
    memset(&inh, 0, sizeof inh);
    inh.flags = QM_SPAWN_SETGROUP | QM_SPAWN_SETSIGDEF | QM_SPAWN_SETSIGMASK;
    inh.pgroup = QM_SPAWN_NEWPGROUP;
    inh.sigdefault[0] = inh.sigdefault[1] = ~0ul;
    while (waitpid(-1, 0, QM_WNOHANG) > 0) {}      /* reap the previous snapshot run */
    int pid = spawn("/bin/sh", 3, fdmap, &inh, argv, envp);
    close(nullfd);
#else
    pid_t pid = fork();
    if (pid == 0) {
        if (fork() == 0) { setsid(); execve("/bin/sh", argv, envp); _exit(127); }
        _exit(0);
    }
    if (pid > 0) waitpid(pid, 0, 0);
#endif
    logf_("diag: snapshot started (pid %d)", (int)pid);
}

static void diag_scan(int snapshot) {
    char conf[220], text[4096], dir[200];
    g_logs_len = 0;
    g_logs[0] = 0;
    snprintf(dir, sizeof dir, "%s", g_state);    /* the state dir's sibling: /dev/shmem/nbtdeck -> /dev/shmem/diag */
    char *slash = strrchr(dir, '/');
    snprintf(slash ? slash + 1 : dir, sizeof dir - (size_t)(slash ? slash + 1 - dir : 0), "diag");
    if (snapshot) diag_snapshot(dir);
    diag_add_root(dir);
    snprintf(conf, sizeof conf, "%s/Diag/diag.conf", g_plugins);
    if (read_small(conf, text, sizeof text) <= 0) return;
    for (char *line = text, *next; line && *line; line = next) {
        next = strchr(line, '\n');
        if (next) *next++ = 0;
        size_t n = strlen(line);
        while (n && (line[n - 1] == '\r' || line[n - 1] == ' ' || line[n - 1] == '/')) line[--n] = 0;
        if (strncmp(line, "root=", 5) || !diag_root_ok(line + 5) || !strcmp(line + 5, dir)) continue;
        diag_add_root(line + 5);
    }
}

static int diag_listed(const char *path) {         /* path is exactly one of the listed files */
    size_t pl = strlen(path);
    for (const char *l = g_logs; *l; ) {
        const char *nl = strchr(l, '\n'), *sp = strchr(l, ' ');
        if (!nl || !sp || sp > nl) break;
        if ((size_t)(nl - sp - 1) == pl && !strncmp(sp + 1, path, pl)) return 1;
        l = nl + 1;
    }
    return 0;
}

/* ---- NBTFoundry packages and restart (Deck >= 1.4.0) ----------------------------------------------------------
 * NDKNBT1 (built by nbte.online from NBTFoundry's published, signed releases; open-licence packages only):
 *   "NDKNBT1\n" | kind u8 (1 = NBT Manager release .nbtr, 2 = application .nbt) | id[32] | version[16] |
 *   compat[32] | key_len u32 | payload_len u32 | key (PEM) | payload, little-endian, text fields NUL padded.
 * Deck does not judge the signature: NBT Manager's own launcher verifies the payload against the key (and, for an
 * application, its id and compat) and installs it with its own checks, journal and rollback. Kind 1 runs the
 * launcher carried in the release itself (its first component; its size and SHA-256 are checked against the
 * release manifest) with --bootstrap-manager, /fs/sda0 rw only for that run; kind 2 runs the installed launcher
 * with --provision-app (a new application; updates go through NBT Manager on the car). */
#define NBTF_HDR (8 + 1 + 32 + 16 + 32 + 4 + 4)
typedef struct { int kind; char id[33], version[17], compat[33]; uint32_t key_len, len; } NbtPkg;
static NbtPkg g_nbt;

static int nbtf_word(const char *s, int dots) {   /* id / compat: letters, digits, - _ (and . for compat) */
    if (!s[0]) return 0;
    for (; *s; s++)
        if (!((*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z') || (*s >= '0' && *s <= '9') || *s == '-' || *s == '_' ||
              (dots && *s == '.'))) return 0;
    return 1;
}

static int nbt_parse(const char *path, NbtPkg *pk, char *err, size_t errn) {
    uint8_t h[NBTF_HDR];
    int fd = open(path, O_RDONLY);
    if (fd < 0) { snprintf(err, errn, "cannot read the package"); return -1; }
    ssize_t r = read(fd, h, sizeof h);
    off_t end = lseek(fd, 0, SEEK_END);
    close(fd);
    if (r != (ssize_t)sizeof h || memcmp(h, "NDKNBT1\n", 8)) { snprintf(err, errn, "not an NDKNBT1 package"); return -1; }
    memset(pk, 0, sizeof *pk);
    pk->kind = h[8];
    copy_text(pk->id, sizeof pk->id, h + 9, 32);
    copy_text(pk->version, sizeof pk->version, h + 41, 16);
    copy_text(pk->compat, sizeof pk->compat, h + 57, 32);
    pk->key_len = le32(h + 89);
    pk->len = le32(h + 93);
    if (pk->kind != 1 && pk->kind != 2) { snprintf(err, errn, "unknown package kind"); return -1; }
    if (!nbtf_word(pk->id, 0) || !nbtf_word(pk->compat, 1) || !nbtf_word(pk->version, 1)) { snprintf(err, errn, "bad id, version or compat"); return -1; }
    if (!pk->key_len || pk->key_len > 8192 || !pk->len || end < 0 || (uint32_t)end != NBTF_HDR + pk->key_len + pk->len) {
        snprintf(err, errn, "bad sizes"); return -1;
    }
    return 0;
}

/* run argv[0] with stdin from in_path (or /dev/null), stdout+stderr into out_path; exit status, -1 not run/killed */
static int run_prog(char *const argv[], const char *in_path, const char *out_path, int timeout_s) {
    char e0[] = "PATH=/proc/boot:/bin:/usr/bin:/sbin:/usr/sbin:/opt/sys/bin";
    char e1[] = "LD_LIBRARY_PATH=/proc/boot:/lib:/usr/lib:/opt/sys/lib:/opt/conn/lib";
    char *envp[] = {e0, e1, 0};
    int in = open(in_path ? in_path : "/dev/null", O_RDONLY);
    int out = open(out_path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (in < 0 || out < 0) { if (in >= 0) close(in); if (out >= 0) close(out); return -1; }
#ifdef QNX_TARGET
    int fdmap[3] = {in, out, out};
    struct qm_inheritance inh;
    memset(&inh, 0, sizeof inh);
    inh.flags = QM_SPAWN_SETSIGDEF | QM_SPAWN_SETSIGMASK;
    inh.sigdefault[0] = inh.sigdefault[1] = ~0ul;
    pid_t pid = spawn(argv[0], 3, fdmap, &inh, argv, envp);
#else
    pid_t pid = fork();
    if (pid == 0) {
        dup2(in, 0); dup2(out, 1); dup2(out, 2);
        execve(argv[0], argv, envp);
        _exit(127);
    }
#endif
    close(in);
    close(out);
    if (pid <= 0) return -1;
    int status = 0;
    for (long waited = 0;; waited += 100) {
        pid_t w = waitpid(pid, &status, QM_WNOHANG_OR_HOST);
        if (w == pid) break;
        if (w < 0) return -1;
        if (waited > (long)timeout_s * 1000) { kill(pid, 9); waitpid(pid, &status, 0); return -1; }
        usleep(100000);
    }
    return (status & 0x7f) ? -1 : (status >> 8) & 0xff;   /* WIFEXITED / WEXITSTATUS on QNX and POSIX hosts */
}

static void last_line(const char *path, char *out, size_t n) {   /* the launcher's last output line, for the message */
    char buf[2048];
    int k = read_small(path, buf, sizeof buf);
    out[0] = 0;
    if (k <= 0) return;
    while (k > 0 && (buf[k - 1] == '\n' || buf[k - 1] == '\r' || buf[k - 1] == ' ')) buf[--k] = 0;
    char *l = strrchr(buf, '\n');
    copy_text(out, n, (const uint8_t *)(l ? l + 1 : buf), strlen(l ? l + 1 : buf));
}

static int output_has(const char *path, const char *word) {
    char buf[2048];
    int k = read_small(path, buf, sizeof buf);
    return k > 0 && strstr(buf, word) != 0;
}

static void sda0_mount(int rw) {
    if (!g_mount_sda0) return;
    char out[220], a0[] = "/bin/sh", a1[] = "-c";
    char cmd[] = "mount -uw /fs/sda0 || mount -uw qnx6 /fs/sda0", cmd_ro[] = "mount -ur /fs/sda0 || mount -ur qnx6 /fs/sda0";
    char *argv[] = {a0, a1, rw ? cmd : cmd_ro, 0};
    snprintf(out, sizeof out, "%s/nbtf/mount.txt", g_data);
    int rc = run_prog(argv, 0, out, 20);
    logf_("nbtf: /fs/sda0 %s (rc %d)", rw ? "rw" : "ro", rc);
}

/* the launcher inside a release: the first component, after header, manifest and signature */
static int nbtr_launcher(const char *pkg, uint32_t base, uint32_t len, const char *dst, char *err, size_t errn) {
    uint8_t h[16];
    int fd = open(pkg, O_RDONLY);
    if (fd < 0 || lseek(fd, (off_t)base, SEEK_SET) != (off_t)base || read(fd, h, 16) != 16) {
        if (fd >= 0) close(fd);
        snprintf(err, errn, "cannot read the release"); return -1;
    }
    if (memcmp(h, "NBTRLS", 6) || h[6] < '1' || h[6] > '3' || h[7] != '\n') {
        close(fd); snprintf(err, errn, "release format not supported (NBTRLS1-3)"); return -1;
    }
    uint32_t mlen = (uint32_t)h[8] << 24 | (uint32_t)h[9] << 16 | (uint32_t)h[10] << 8 | h[11];
    uint32_t slen = (uint32_t)h[12] << 24 | (uint32_t)h[13] << 16 | (uint32_t)h[14] << 8 | h[15];
    char man[4096];
    if (mlen == 0 || mlen >= sizeof man || slen > 4096 || 16u + mlen + slen > len || read(fd, man, mlen) != (ssize_t)mlen) {
        close(fd); snprintf(err, errn, "bad release header"); return -1;
    }
    close(fd);
    man[mlen] = 0;
    const char *sz = strstr(man, "\nlauncher_size="), *sh = strstr(man, "\nlauncher_sha256=");
    uint8_t want[32];
    if (!sz || !sh || unhex(sh + 17, want, 32) != 0) { snprintf(err, errn, "release manifest has no launcher"); return -1; }
    uint32_t lsize = (uint32_t)strtol(sz + 15, 0, 10);
    if (!lsize || 16u + mlen + slen + lsize > len) { snprintf(err, errn, "bad launcher size"); return -1; }
    if (copy_verified(pkg, base + 16 + mlen + slen, lsize, dst, 1, want) != 0) {
        snprintf(err, errn, "launcher does not match the release manifest"); return -1;
    }
    return 0;
}

static int nbtf_install(char *msg, size_t msgn) {
    char pkg[200], dir[200], in[220], out[220], launcher[240], err[96], line[96], sha[65], ks[16], ps[16];
    uint8_t digest[32];
    pathf(pkg, sizeof pkg, g_data, "incoming.pkg");
    if (nbt_parse(pkg, &g_nbt, err, sizeof err) != 0) { snprintf(msg, msgn, "package: %s", err); return -1; }
    if (strcmp(g_nbt.id, g_req.app)) { snprintf(msg, msgn, "package changed"); return -1; }
    uint32_t base = NBTF_HDR + g_nbt.key_len;
    snprintf(dir, sizeof dir, "%s/nbtf", g_data);
    rm_tree(dir);
    if (mkdirs(g_data) != 0 || mkdir(dir, 0700) != 0) { snprintf(msg, msgn, "cannot create %s", dir); return -1; }
    /* the launcher reads the key, then the package, from stdin: incoming.pkg after the NDKNBT1 header */
    snprintf(in, sizeof in, "%s/stdin", dir);
    snprintf(out, sizeof out, "%s/out.txt", dir);
    {
        int sfd = open(pkg, O_RDONLY), dfd = open(in, O_WRONLY | O_CREAT | O_TRUNC, 0600);
        int ok = sfd >= 0 && dfd >= 0 && lseek(sfd, NBTF_HDR, SEEK_SET) == NBTF_HDR;
        uint8_t buf[8192];
        ssize_t k;
        while (ok && (k = read(sfd, buf, sizeof buf)) > 0) ok = write(dfd, buf, (size_t)k) == k;
        if (sfd >= 0) close(sfd);
        if (dfd >= 0) close(dfd);
        if (!ok) { rm_tree(dir); snprintf(msg, msgn, "cannot stage the package"); return -1; }
    }
    /* SHA-256 of the payload alone, as the launcher's command line wants it */
    {
        char tmp[220];
        snprintf(tmp, sizeof tmp, "%s/payload", dir);
        int sfd = open(pkg, O_RDONLY), dfd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0600);
        int ok = sfd >= 0 && dfd >= 0 && lseek(sfd, (off_t)base, SEEK_SET) == (off_t)base;
        uint8_t buf[8192];
        ssize_t k;
        while (ok && (k = read(sfd, buf, sizeof buf)) > 0) ok = write(dfd, buf, (size_t)k) == k;
        if (sfd >= 0) close(sfd);
        if (dfd >= 0) close(dfd);
        uint32_t sz = 0;
        if (!ok || file_sha(tmp, digest, &sz) != 0 || sz != g_nbt.len) { rm_tree(dir); snprintf(msg, msgn, "cannot hash the package"); return -1; }
        unlink(tmp);
    }
    hex(digest, 32, sha);
    snprintf(ks, sizeof ks, "%u", (unsigned)g_nbt.key_len);
    snprintf(ps, sizeof ps, "%u", (unsigned)g_nbt.len);
    int rc;
    if (g_nbt.kind == 1) {
        snprintf(launcher, sizeof launcher, "%s/launcher", dir);
        if (nbtr_launcher(pkg, base, g_nbt.len, launcher, err, sizeof err) != 0) { rm_tree(dir); snprintf(msg, msgn, "%s", err); return -1; }
        char a1[] = "--bootstrap-manager";
        char *argv[] = {launcher, a1, ks, ps, g_nbt.compat, sha, 0};
        sda0_mount(1);
        rc = run_prog(argv, in, out, 300);
        sda0_mount(0);
    } else {
        snprintf(launcher, sizeof launcher, "%s/manager/nbt-manager-launcher", g_nbtf_root);
        if (!exists(launcher)) { rm_tree(dir); snprintf(msg, msgn, "install NBT Manager first"); return -1; }
        char a1[] = "--provision-app";
        char *argv[] = {launcher, a1, g_nbt.id, g_nbt.compat, ks, ps, sha, 0};
        rc = run_prog(argv, in, out, 300);
    }
    const char *want = g_nbt.kind == 1 ? "INSTALLED" : "PROVISIONED";
    int ok = rc == 0 && output_has(out, want);
    last_line(out, line, sizeof line);
    logf_("nbtf: %s %s %s: rc %d, %s", g_nbt.kind == 1 ? "bootstrap" : "provision", g_nbt.id, g_nbt.version, rc, line);
    rm_tree(dir);
    unlink(pkg);
    if (!ok) { snprintf(msg, msgn, "%s not installed: %.80s", g_nbt.id, line[0] ? line : "launcher failed"); return -1; }
    snprintf(msg, msgn, "Installed %s %s - restart the head unit", g_nbt.kind == 1 ? "NBT Manager" : g_nbt.id, g_nbt.version);
    return 0;
}

/* INFO lines for NBT Manager: "nbtf manager" when its launcher is installed, "nbtf app ID VERSION" per app */
static size_t nbtf_info(char *out, size_t cap) {
    char p[300];
    size_t n = 0;
    snprintf(p, sizeof p, "%s/manager/nbt-manager-launcher", g_nbtf_root);
    if (!exists(p)) return 0;
    n += (size_t)snprintf(out + n, cap - n, "nbtf manager\n");
    snprintf(p, sizeof p, "%s/apps", g_nbtf_root);
    DIR *d = opendir(p);
    if (!d) return n;
    void *ent;
    while ((ent = readdir(d)) && n + 80 < cap) {
        const char *name = qm_dirent_name(ent);
        char rec[400], buf[512], ver[24] = "-";
        if (name[0] == '.' || !nbtf_word(name, 0) || strlen(name) > 32) continue;
        snprintf(rec, sizeof rec, "%s/state/%s/installed", g_nbtf_root, name);
        if (read_small(rec, buf, sizeof buf) <= 0) continue;
        char *v = strstr(buf, "version=");
        if (v) {
            int i = 0;
            for (v += 8; i < 23 && v[i] && v[i] != '\n' && v[i] != '\r' && v[i] != ' '; i++) ver[i] = v[i];
            ver[i] = 0;
        }
        n += (size_t)snprintf(out + n, cap - n, "nbtf app %s %s\n", name, ver);
    }
    closedir(d);
    return n;
}

static void restart_now(void) {                    /* detached /bin/sh -c restart_cmd; this process may end with it */
    char a0[] = "/bin/sh", a1[] = "-c", out[220];
    char *argv[] = {a0, a1, g_restart_cmd, 0};
    set_result("Restarting the head unit");
    write_screen();
    snprintf(out, sizeof out, "%s/restart.txt", g_data);
    int rc = run_prog(argv, 0, out, 30);
    logf_("restart: '%s' rc %d", g_restart_cmd, rc);
}

static void handle_authed(const Pkt *p, const uint8_t *raw, unsigned n) {
    Client *c = client_find(p->client);
    if (!c) { respond_text(p, NDK_UNKNOWN_CLIENT, "not paired", 0, 0, 0); return; }
    Session *s = session_find(p->client, 0);
    if (!s) {   /* sessions are only created by HELLO */ respond_text(p, NDK_NO_SESSION, "say HELLO first", 0, 0, 0); return; }
    if (!mac_ok(raw, n, c->key, s->nonce)) {
        if (++g_bad_mac <= 5 || g_bad_mac % 100 == 0) logf_("bad mac from %s (%lu)", c->name, g_bad_mac);
        respond_text(p, NDK_BAD_MAC, "bad mac", 0, 0, 0);
        return;
    }
    if (p->seq == s->last_seq && s->last_resp_len) {   /* lost response: send the same answer again */
        ndk_send(p->fd, s->last_resp, (unsigned)s->last_resp_len, &p->from, p->fromlen);
        return;
    }
    if (p->seq <= s->last_seq) { respond_text(p, NDK_REPLAY, "old sequence number", 0, 0, 0); return; }
    s->last_seq = p->seq;
    s->last_resp_len = 0;
    g_last_activity = (long)time(0);
    const uint8_t *k = c->key, *nn = s->nonce;
    char text[NDK_MAX_PAYLOAD];
    char name[33];

    switch (p->type) {
    case NDK_INFO:
        info_text(text, sizeof text);
        respond_text(p, NDK_OK, text, k, nn, s);
        return;
    case NDK_BEGIN: {
        if (p->len < 37) { respond_text(p, NDK_BAD_REQUEST, "short", k, nn, s); return; }
        copy_text(name, sizeof name, p->payload + 36, p->len - 36 > 32 ? 32 : p->len - 36);
        uint32_t size = le32(p->payload);
        if (!valid_app_name(name)) { respond_text(p, NDK_BAD_NAME, "app name: letters, digits, _ -", k, nn, s); return; }
        if (size < 60 || size > NDK_MAX_PKG) { respond_text(p, NDK_TOO_BIG, "package size", k, nn, s); return; }
        if (request_busy()) { respond_text(p, NDK_BUSY, "another request is waiting on the screen", k, nn, s); return; }
        char path[200];
        mkdirs(g_data);
        pathf(path, sizeof path, g_data, "incoming.pkg");
        int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
        if (fd < 0) { respond_text(p, NDK_FAILED, "cannot create incoming.pkg", k, nn, s); return; }
        close(fd);
        memset(&g_xfer, 0, sizeof g_xfer);
        g_xfer.active = 1;
        memcpy(g_xfer.client, p->client, 8);
        snprintf(g_xfer.name, sizeof g_xfer.name, "%s", name);
        g_xfer.size = size;
        memcpy(g_xfer.sha, p->payload + 4, 32);
        logf_("receiving %s, %u bytes, from %s", name, size, c->name);
        respond_text(p, NDK_OK, "send data", k, nn, s);
        return;
    }
    case NDK_DATA: {
        if (!g_xfer.active || memcmp(g_xfer.client, p->client, 8)) { respond_text(p, NDK_BAD_REQUEST, "no transfer", k, nn, s); return; }
        if (p->len < 5) { respond_text(p, NDK_BAD_REQUEST, "short", k, nn, s); return; }
        uint32_t off = le32(p->payload), len = p->len - 4;
        if ((uint64_t)off + len > g_xfer.size || len > NDK_DATA_CHUNK) { respond_text(p, NDK_BAD_REQUEST, "out of range", k, nn, s); return; }
        char path[200];
        pathf(path, sizeof path, g_data, "incoming.pkg");
        int fd = open(path, O_WRONLY);
        int ok = fd >= 0 && lseek(fd, (off_t)off, SEEK_SET) == (off_t)off && write(fd, p->payload + 4, len) == (ssize_t)len;
        if (fd >= 0) close(fd);
        if (!ok) { respond_text(p, NDK_FAILED, "write failed", k, nn, s); return; }
        if (off + len > g_xfer.high) g_xfer.high = off + len;
        uint8_t ack[4];
        put32(ack, off);
        respond(p, NDK_OK, ack, 4, k, nn, s);
        return;
    }
    case NDK_COMMIT: {
        if (!g_xfer.active || memcmp(g_xfer.client, p->client, 8)) { respond_text(p, NDK_BAD_REQUEST, "no transfer", k, nn, s); return; }
        if (request_busy()) { respond_text(p, NDK_BUSY, "another request is waiting on the screen", k, nn, s); return; }
        char path[200], err[96];
        uint8_t sha[32];
        uint32_t size = 0;
        pathf(path, sizeof path, g_data, "incoming.pkg");
        if (file_sha(path, sha, &size) != 0 || size != g_xfer.size || !ndk_equal(sha, g_xfer.sha, 32)) {
            g_xfer.active = 0;
            respond_text(p, NDK_BAD_PACKAGE, "size or sha256 mismatch - send again", k, nn, s);
            return;
        }
        err[0] = 0;
        if (nbt_parse(path, &g_nbt, err, sizeof err) == 0) {          /* an NBTFoundry package (NDKNBT1) */
            if (strcmp(g_nbt.id, g_xfer.name)) {
                g_xfer.active = 0;
                respond_text(p, NDK_BAD_PACKAGE, "name differs from BEGIN", k, nn, s);
                return;
            }
            char rec[300];
            snprintf(rec, sizeof rec, "%s/state/%s/installed", g_nbtf_root, g_nbt.id);
            unsigned id = request_new(REQ_NBTF, p->client, g_nbt.id);
            snprintf(g_req.line1, sizeof g_req.line1, "Install %s (NBTFoundry)", g_nbt.kind == 1 ? "NBT Manager" : g_nbt.id);
            snprintf(g_req.line2, sizeof g_req.line2, "v%.16s, %u KB%s", g_nbt.version, (unsigned)((size + 1023) / 1024),
                     g_nbt.kind == 2 && exists(rec) ? ", already there" : "");
            snprintf(g_req.line3, sizeof g_req.line3, "from %s", c->name);
            logf_("request %u: %s %s", id, g_req.line1, g_req.line2);
            uint8_t idb[4];
            put32(idb, id);
            respond(p, NDK_OK, idb, 4, k, nn, s);
            return;
        }
        err[0] = 0;
        if (pkg_parse(path, &g_pkg, err, sizeof err) != 0 || strcmp(g_pkg.name, g_xfer.name)) {
            g_xfer.active = 0;
            respond_text(p, NDK_BAD_PACKAGE, err[0] ? err : "name differs from BEGIN", k, nn, s);
            return;
        }
        unsigned id = request_new(REQ_INSTALL, p->client, g_pkg.name);
        char cur[200];
        pathf(cur, sizeof cur, g_plugins, g_pkg.name);
        snprintf(g_req.line1, sizeof g_req.line1, "%s %s", exists(cur) ? "Update" : "Install", g_pkg.name);
        snprintf(g_req.line2, sizeof g_req.line2, "v%.12s, %u KB, %u files", g_pkg.version,
                 (unsigned)((size + 1023) / 1024), g_pkg.count);
        snprintf(g_req.line3, sizeof g_req.line3, "from %s", c->name);
        logf_("request %u: %s %s", id, g_req.line1, g_req.line2);
        uint8_t idb[4];
        put32(idb, id);
        respond(p, NDK_OK, idb, 4, k, nn, s);
        return;
    }
    case NDK_STATUS: {
        if (p->len < 4) { respond_text(p, NDK_BAD_REQUEST, "short", k, nn, s); return; }
        uint32_t id = le32(p->payload);
        if (g_req.kind == REQ_NONE || g_req.id != id || memcmp(g_req.client, p->client, 8)) {
            respond_text(p, NDK_FAILED, "unknown request", k, nn, s);
            return;
        }
        uint8_t st = g_req.state == ST_PENDING ? NDK_PENDING : g_req.state == ST_DONE ? NDK_OK
                   : g_req.state == ST_DENIED ? NDK_DENIED : NDK_FAILED;
        respond_text(p, st, st == NDK_PENDING ? "waiting for Approve on the iDrive screen" : g_req.msg, k, nn, s);
        return;
    }
    case NDK_REMOVE:
    case NDK_ROLLBACK: {
        copy_text(name, sizeof name, p->payload, p->len > 32 ? 32 : p->len);
        if (!valid_app_name(name)) { respond_text(p, NDK_BAD_NAME, "app name", k, nn, s); return; }
        if (request_busy()) { respond_text(p, NDK_BUSY, "another request is waiting on the screen", k, nn, s); return; }
        char cur[200];
        pathf(cur, sizeof cur, g_plugins, name);
        if (p->type == NDK_REMOVE && !exists(cur)) { respond_text(p, NDK_FAILED, "not installed", k, nn, s); return; }
        if (p->type == NDK_ROLLBACK && !backup_find(name, 1, 0)) { respond_text(p, NDK_FAILED, "no backup", k, nn, s); return; }
        unsigned id = request_new(p->type == NDK_REMOVE ? REQ_REMOVE : REQ_ROLLBACK, p->client, name);
        snprintf(g_req.line1, sizeof g_req.line1, "%s %s", p->type == NDK_REMOVE ? "Remove" : "Roll back", name);
        snprintf(g_req.line2, sizeof g_req.line2, "from %s", c->name);
        snprintf(g_req.line3, sizeof g_req.line3, "%s", p->type == NDK_REMOVE ? "(kept as backup)" : "");
        logf_("request %u: %s %s", id, g_req.line1, g_req.line2);
        uint8_t idb[4];
        put32(idb, id);
        respond(p, NDK_OK, idb, 4, k, nn, s);
        return;
    }
    case NDK_RESTART: {
        if (request_busy()) { respond_text(p, NDK_BUSY, "another request is waiting on the screen", k, nn, s); return; }
        unsigned id = request_new(REQ_RESTART, p->client, 0);
        snprintf(g_req.line1, sizeof g_req.line1, "Restart the head unit now?");
        snprintf(g_req.line2, sizeof g_req.line2, "new apps appear after it");
        snprintf(g_req.line3, sizeof g_req.line3, "from %s", c->name);
        logf_("request %u: restart, from %s", id, c->name);
        uint8_t idb[4];
        put32(idb, id);
        respond(p, NDK_OK, idb, 4, k, nn, s);
        return;
    }
    case NDK_HEROES: {
        if (p->len < 4) { respond_text(p, NDK_BAD_REQUEST, "short", k, nn, s); return; }
        uint32_t off = le32(p->payload);
        if (off == 0) heroes_scan();
        respond_slice(p, (const uint8_t *)g_heroes, g_heroes_len, 0, off, k, nn, s);
        return;
    }
    case NDK_HERO_READ: {
        char spec[100], *brand = spec, *theme, *ch, png[400], dn[48];
        if (p->len < 9) { respond_text(p, NDK_BAD_REQUEST, "short", k, nn, s); return; }
        copy_text(spec, sizeof spec, p->payload + 4, p->len - 4 > 96 ? 96 : p->len - 4);
        theme = strchr(spec, '/');
        ch = theme ? strchr(theme + 1, '/') : 0;
        if (!ch) { respond_text(p, NDK_BAD_REQUEST, "brand/theme/CHASSIS", k, nn, s); return; }
        *theme++ = 0;
        *ch++ = 0;
        if (!hero_word(brand) || !hero_word(theme) || !hero_word(ch) || strlen(ch) > 15) {
            respond_text(p, NDK_BAD_NAME, "brand/theme/CHASSIS", k, nn, s);
            return;
        }
        const char *ro = hero_root();
        snprintf(dn, sizeof dn, "hero_myvehicle_%s", ch);
        if (hero_png(ro, brand, theme, dn, png, sizeof png) != 0) {   /* directory names may be lower case */
            for (char *c = dn + 15; *c; c++) if (*c >= 'A' && *c <= 'Z') *c = (char)(*c + 32);
            if (hero_png(ro, brand, theme, dn, png, sizeof png) != 0) {
                respond_text(p, NDK_FAILED, "no such hero", k, nn, s);
                return;
            }
        }
        respond_slice(p, 0, 0, png, le32(p->payload), k, nn, s);
        return;
    }
    case NDK_LOGS:
    case NDK_LOG_READ: {
        if (p->len < 4) { respond_text(p, NDK_BAD_REQUEST, "short", k, nn, s); return; }
        if (!diag_installed()) { respond_text(p, NDK_NOT_ALLOWED, "Diag is not installed", k, nn, s); return; }
        uint32_t off = le32(p->payload);
        if (p->type == NDK_LOGS) {
            if (off == 0) diag_scan(1);
            respond_slice(p, (const uint8_t *)g_logs, g_logs_len, 0, off, k, nn, s);
            return;
        }
        char path[400];
        if (p->len < 6) { respond_text(p, NDK_BAD_REQUEST, "short", k, nn, s); return; }
        copy_text(path, sizeof path, p->payload + 4, p->len - 4 > 398 ? 398 : p->len - 4);
        if (off == 0) diag_scan(0);
        if (!diag_listed(path)) { respond_text(p, NDK_BAD_NAME, "not a Diag log", k, nn, s); return; }
        respond_slice(p, 0, 0, path, off, k, nn, s);
        return;
    }
    case NDK_UNPAIR: {
        uint8_t key[32];
        memcpy(key, c->key, 32);
        uint8_t nonce[16];
        memcpy(nonce, s->nonce, 16);
        logf_("unpaired %s", c->name);
        client_remove(p->client);
        clients_save();
        respond_text(p, NDK_OK, "unpaired", key, nonce, 0);
        return;
    }
    }
    respond_text(p, NDK_BAD_REQUEST, "unknown type", k, nn, s);
}

static void handle_packet(int fd, const uint8_t *raw, unsigned n, const struct sockaddr_in *from, socklen_t fromlen) {
    Pkt p;
    if (n < NDK_HDR || memcmp(raw, "NDK1", 4)) return;   /* not ours: stay silent */
    memset(&p, 0, sizeof p);
    p.fd = fd;
    p.from = *from;
    p.fromlen = fromlen;
    p.type = raw[4];
    memcpy(p.client, raw + 8, 8);
    p.seq = le32(raw + 16);
    p.len = le16(raw + 6);
    p.payload = raw + NDK_HDR;
    int authed = p.type != NDK_PAIR_REQ && p.type != NDK_HELLO;
    if (p.type & NDK_RESPONSE) return;
    if (p.len > NDK_MAX_PAYLOAD || NDK_HDR + p.len + (authed ? NDK_MAC : 0) != n) return;
    if (p.type == NDK_PAIR_REQ) { handle_pair_req(&p); return; }
    if (p.type == NDK_PAIR_POLL) { handle_pair_poll(&p, raw, n); return; }
    if (p.type == NDK_HELLO) {
        if (!client_find(p.client)) { respond_text(&p, NDK_UNKNOWN_CLIENT, "not paired", 0, 0, 0); return; }
        Session *s = session_find(p.client, 1);
        if (random_bytes(s->nonce, 16) != 0) { respond_text(&p, NDK_FAILED, "no random source", 0, 0, 0); return; }
        s->last_seq = 0;
        s->last_resp_len = 0;
        respond(&p, NDK_OK, s->nonce, 16, 0, 0, 0);
        return;
    }
    handle_authed(&p, raw, n);
}

/* ---- online mode ("cloud"): only while the head unit has internet ------------------------------------------------
 * docs/online-install.md. deck-qnx POSTs /v1/hu/sync to cloud_host:cloud_port (plain HTTP/1.0, one connection per
 * sync, non-blocking inside the main poll loop). Body: our NDK1 responses, framed u16le len | packet. Reply: NDK1
 * requests from the website, same framing, fed to handle_packet like UDP datagrams (fd -1); their responses wait in
 * g_cl.out for the next sync. The server long-polls (holds an empty reply ~20 s). NDK1 does all the security (mac,
 * seq, pairing with Approve on this screen); the box id/key only keep strangers from draining our mailbox.
 * No cloud_host or no internet: the screen shows nothing new and the Wi-Fi/ESP32 path works as before. */
/* copy exactly n chars of the given class from src to out (NUL-terminated); 0 if src has fewer */
static int take_chars(const char *src, char *out, int n, int upper_alnum) {
    for (int i = 0; i < n; i++) {
        char c = src[i];
        int ok = upper_alnum ? ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z')) : ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'));
        if (!ok) return 0;
        out[i] = c;
    }
    out[n] = 0;
    return 1;
}

static void cloud_ids(void) {                     /* random box id + key, once, in the persistent data dir */
    char path[200], buf[200];
    pathf(path, sizeof path, g_data, "cloud.txt");
    if (read_small(path, buf, sizeof buf) > 0) {
        char *b = strstr(buf, "box="), *k = strstr(buf, "key=");
        if (b && k && take_chars(b + 4, g_cl.box, 32, 0) && take_chars(k + 4, g_cl.key, 64, 0)) return;
    }
    uint8_t r[48];
    if (random_bytes(r, sizeof r) != 0) { g_cl.st = CL_OFF; return; }
    hex(r, 16, g_cl.box);
    hex(r + 16, 32, g_cl.key);
    snprintf(buf, sizeof buf, "box=%s\nkey=%s\n", g_cl.box, g_cl.key);
    if (write_atomic(path, buf, strlen(buf), 0600) != 0) logf_("cloud: cannot write %s", path);
}

static void cloud_init(void) {
    g_cl.fd = -1;
    if (!g_cl.host[0]) { g_cl.st = CL_OFF; return; }
    g_cl.st = CL_IDLE;
    cloud_ids();
    if (g_cl.st == CL_OFF) return;
    g_cl.nstacks = 0;
    g_cl.stacks[g_cl.nstacks++][0] = 0;
#ifdef QNX_TARGET
    DIR *d = opendir("/");                        /* the emulator routes the internet only on /idrive */
    if (d) {
        void *ent;
        while ((ent = readdir(d)) && g_cl.nstacks < CL_MAX_STACKS) {
            const char *name = qm_dirent_name(ent);
            char p[64];
            if (name[0] == '.' || !strcmp(name, "dev") || !strcmp(name, "proc") || !strcmp(name, "net") || strlen(name) > 24)
                continue;
            snprintf(p, sizeof p, "/%s/dev/socket", name);
            if (access(p, 0) == 0) snprintf(g_cl.stacks[g_cl.nstacks++], sizeof g_cl.stacks[0], "/%s", name);
        }
        closedir(d);
    }
#endif
    logf_("cloud: %s:%u, box %.8s..., %d network stack(s)", g_cl.host, g_cl.port, g_cl.box, g_cl.nstacks);
}

static void use_stack(int i) {
#ifdef QNX_TARGET
    if (i >= 0 && g_cl.stacks[i][0]) setenv("SOCK", g_cl.stacks[i], 1); else unsetenv("SOCK");
#else
    (void)i;
#endif
}

static int ipv4_parse(const char *s, uint32_t *out) {   /* "a.b.c.d" (ends at NUL or ',') -> network order */
    uint8_t b[4];
    for (int i = 0; i < 4; i++) {
        if (*s < '0' || *s > '9') return 0;
        long v = 0;
        while (*s >= '0' && *s <= '9') v = v * 10 + (*s++ - '0');
        if (v > 255 || (i < 3 && *s++ != '.')) return 0;
        b[i] = (uint8_t)v;
    }
    if (*s && *s != ',') return 0;
    memcpy(out, b, 4);
    return 1;
}

/* own DNS query (the HU system resolver is often not configured); blocks <= 1.5 s */
static int udp_dns(uint32_t server, const char *host, uint32_t *out) {
    uint8_t q[300], r[512];
    uint16_t id = (uint16_t)(now_ms() ^ 0x4e44);
    int qn = nl_dns_build(q, sizeof q, id, host);
    if (qn < 0) return 0;
    use_stack(g_cl.stack);
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    use_stack(-1);
    if (fd < 0) return 0;
    struct sockaddr_in a;
    ndk_sockaddr(&a, server, 53);
    int ok = 0;
    if (sendto(fd, q, (size_t)qn, 0, (struct sockaddr *)&a, sizeof a) == qn) {
        long until = now_ms() + 1500;
        while (!ok) {
            long left = until - now_ms();
            struct pollfd p = {fd, NDK_POLLIN, 0};
            if (left <= 0 || poll(&p, 1, (int)left) <= 0) break;
            ssize_t k = recvfrom(fd, r, sizeof r, 0, 0, 0);
            if (k > 0 && nl_dns_parse_a(r, (int)k, id, out) == 1) ok = 1;
        }
    }
    close(fd);
    return ok;
}

static int cloud_resolve(void) {
    if (g_cl.have_addr) return 1;
    if (ipv4_parse(g_cl.host, &g_cl.addr)) return g_cl.have_addr = 1;
    for (const char *p = g_cl.dns; p && *p;) {
        uint32_t srv;
        if (ipv4_parse(p, &srv) && udp_dns(srv, g_cl.host, &g_cl.addr)) return g_cl.have_addr = 1;
        p = strchr(p, ',');
        if (p) p++;
    }
    struct hostent *he = gethostbyname(g_cl.host);
    if (he && he->h_length == 4 && he->h_addr_list && he->h_addr_list[0]) {
        memcpy(&g_cl.addr, he->h_addr_list[0], 4);
        return g_cl.have_addr = 1;
    }
    return 0;
}

static void cloud_close(void) {
    if (g_cl.fd >= 0) close(g_cl.fd);
    g_cl.fd = -1;
    g_cl.st = CL_IDLE;
}

/* offline: the first round tries each network stack quickly, then 30 s doubling up to 5 min */
static void cloud_fail(const char *why) {
    int was_online = cloud_online();
    if ((g_cl.st == CL_CONNECT || g_cl.st == CL_SEND) && g_cl.reqn > g_cl.reqhdr) {
        unsigned bn = g_cl.reqn - g_cl.reqhdr;      /* the server never got these responses: send them next time */
        if (g_cl.outn + bn <= sizeof g_cl.out) {
            memmove(g_cl.out + bn, g_cl.out, g_cl.outn);
            memcpy(g_cl.out, g_cl.req + g_cl.reqhdr, bn);
            g_cl.outn += bn;
        }
    }
    g_cl.reqn = g_cl.reqhdr = 0;
    cloud_close();
    g_cl.fails++;
    g_cl.online_until_ms = 0;
    g_cl.link[0] = 0;
    g_cl.stack = (g_cl.stack + 1) % g_cl.nstacks;
    if (g_cl.fails % 3 == 0) g_cl.have_addr = 0;
    long wait = 2000;
    if (g_cl.fails > g_cl.nstacks) {
        int k = g_cl.fails - g_cl.nstacks - 1;
        wait = 30000L << (k > 4 ? 4 : k);
        if (wait > 300000) wait = 300000;
    }
    g_cl.next_ms = now_ms() + wait;
    if (was_online || g_cl.fails == 1 || g_cl.fails == g_cl.nstacks + 1)
        logf_("cloud: offline (%s), retry in %ld s", why, wait / 1000);
}

static void cloud_start(void) {
    if (!cloud_resolve()) { cloud_fail("DNS"); return; }
    use_stack(g_cl.stack);
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    use_stack(-1);
    if (fd < 0) { cloud_fail("socket"); return; }
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
    struct sockaddr_in a;
    ndk_sockaddr(&a, g_cl.addr, g_cl.port);
    g_cl.fd = fd;
    if (connect(fd, (struct sockaddr *)&a, sizeof a) != 0 && NDK_ERRNO != NDK_EINPROGRESS && NDK_ERRNO != NDK_EINTR) {
        cloud_fail("connect");
        return;
    }
    long pair_left = g_pair_until - (long)time(0);
    if (pair_left < 0) pair_left = 0;
    g_cl.sent_pair = pair_left > 0;
    int h = snprintf(g_cl.req, 512, "POST /v1/hu/sync HTTP/1.0\r\nHost: %s\r\nUser-Agent: nbtdeck/" DECK_VERSION
                     "\r\nX-Box: %s\r\nX-Box-Key: %s\r\nX-Deck: " DECK_VERSION "\r\nX-Pair: %ld\r\n"
                     "Content-Type: application/octet-stream\r\nContent-Length: %u\r\n\r\n",
                     g_cl.host, g_cl.box, g_cl.key, pair_left, g_cl.outn);
    memcpy(g_cl.req + h, g_cl.out, g_cl.outn);    /* responses made while this sync runs go with the next one */
    g_cl.reqn = (unsigned)h + g_cl.outn;
    g_cl.reqhdr = (unsigned)h;
    g_cl.reqoff = 0;
    g_cl.outn = 0;
    g_cl.respn = 0;
    g_cl.st = CL_CONNECT;
    g_cl.deadline_ms = now_ms() + 5000;
}

static void cloud_reply(void) {
    g_cl.resp[g_cl.respn] = 0;
    char *body = strstr(g_cl.resp, "\r\n\r\n");
    int code = 0;
    if (!strncmp(g_cl.resp, "HTTP/1.", 7) && g_cl.resp[8] == ' ') code = (int)strtol(g_cl.resp + 9, 0, 10);
    if (!body || code != 200) {
        char why[32];
        snprintf(why, sizeof why, "HTTP %d", code);
        if (code == 403) logf_("cloud: server refused our box key (403)");
        cloud_fail(why);
        return;
    }
    *body = 0;
    body += 4;
    unsigned bn = g_cl.respn - (unsigned)(body - g_cl.resp);
    if (!cloud_online()) logf_("cloud: online via %s", g_cl.stacks[g_cl.stack][0] ? g_cl.stacks[g_cl.stack] : "default stack");
    g_cl.fails = 0;
    g_cl.online_until_ms = now_ms() + 120000;
    char *lk = strstr(g_cl.resp, "\r\nX-Link: ");
    char code8[12] = "";
    if (lk && g_cl.sent_pair && take_chars(lk + 10, code8, 8, 1))
        snprintf(g_cl.link, sizeof g_cl.link, "%s", code8);
    else if (!g_cl.sent_pair)
        g_cl.link[0] = 0;
    cloud_close();
    const uint8_t *b = (const uint8_t *)body;
    unsigned off = 0;
    struct sockaddr_in none;
    memset(&none, 0, sizeof none);
    while (off + 2 <= bn) {
        unsigned n = le16(b + off);
        if (off + 2 + n > bn) break;
        handle_packet(-1, b + off + 2, n, &none, sizeof none);
        off += 2 + n;
    }
    g_cl.next_ms = now_ms();                      /* long-poll: start the next sync at once */
}

/* pollfd for the main loop; -1 when no sync is in flight */
static int cloud_fd(short *events) {
    if (g_cl.st == CL_CONNECT || g_cl.st == CL_SEND) { *events = NDK_POLLOUT; return g_cl.fd; }
    if (g_cl.st == CL_RECV) { *events = NDK_POLLIN; return g_cl.fd; }
    return -1;
}

/* one step of the sync state machine; revents from poll (0 = nothing / timer tick) */
static void cloud_step(short revents) {
    if (g_cl.st == CL_OFF) return;
    long now = now_ms();
    if (g_cl.st == CL_IDLE) {
        if (now >= g_cl.next_ms) cloud_start();
        return;
    }
    /* "Pair new device" pressed while a long-poll waits: start over so the website code shows at once (the server
       has the whole body already - we are past sending) */
    if (g_cl.st == CL_RECV && g_cl.respn == 0 && !g_cl.sent_pair && g_pair_until > (long)time(0)) {
        cloud_close();
        cloud_start();
        return;
    }
    if (now > g_cl.deadline_ms) { cloud_fail(g_cl.st == CL_CONNECT ? "connect timeout" : "timeout"); return; }
    if (!revents) return;
    if (g_cl.st == CL_CONNECT) {                  /* writable or error: SO_ERROR tells which */
        int e = 0;
        socklen_t el = sizeof e;
        if (getsockopt(g_cl.fd, SOL_SOCKET, SO_ERROR, &e, &el) != 0 || e) { cloud_fail("connect"); return; }
        g_cl.st = CL_SEND;
        g_cl.deadline_ms = now + 10000;
    }
    if (g_cl.st == CL_SEND) {
        ssize_t k = send(g_cl.fd, g_cl.req + g_cl.reqoff, g_cl.reqn - g_cl.reqoff, 0);
        if (k < 0) { if (NDK_ERRNO != NDK_EAGAIN && NDK_ERRNO != NDK_EINTR) cloud_fail("send"); return; }
        g_cl.reqoff += (unsigned)k;
        if (g_cl.reqoff == g_cl.reqn) { g_cl.st = CL_RECV; g_cl.deadline_ms = now + 35000; }
        return;
    }
    if (g_cl.st == CL_RECV) {
        if (g_cl.respn >= CL_RESP_CAP) { cloud_fail("reply too big"); return; }
        ssize_t k = recv(g_cl.fd, g_cl.resp + g_cl.respn, CL_RESP_CAP - g_cl.respn, 0);
        if (k < 0) { if (NDK_ERRNO != NDK_EAGAIN && NDK_ERRNO != NDK_EINTR) cloud_fail("recv"); return; }
        if (k > 0) { g_cl.respn += (unsigned)k; return; }
        if (!g_cl.respn) { cloud_fail("empty reply"); return; }
        cloud_reply();                            /* k == 0: the server closed = the whole reply is here */
    }
}

/* ---- screen commands -------------------------------------------------------------------------------------- */
static void poll_cmd(void) {
    char path[200], buf[128];
    pathf(path, sizeof path, g_state, "cmd");
    if (read_small(path, buf, sizeof buf) <= 0) return;
    if (unlink(path) != 0) write_atomic(path, "", 0, 0666);
    trim(buf);
    if (!buf[0]) return;
    g_last_activity = (long)time(0);
    logf_("screen: %s", buf);
    if (!strcmp(buf, "pair")) {
        g_pair_until = (long)time(0) + PAIR_WINDOW_S;
        set_result("Pairing open for 2 minutes");
    } else if (!strncmp(buf, "approve ", 8)) request_decide((unsigned)strtol(buf + 8, 0, 10), 1);
    else if (!strncmp(buf, "deny ", 5)) request_decide((unsigned)strtol(buf + 5, 0, 10), 0);
    else if (!strcmp(buf, "forget")) {
        g_nclients = 0;
        memset(g_sessions, 0, sizeof g_sessions);
        clients_save();
        set_result("All paired devices forgotten");
    }
}

/* ---- UDP on every io-pkt instance (as rcdash.c) ------------------------------------------------------------- */
static void udp_open_all(void) {
    char socks[MAX_UDP][64];
    int n = 0;
    socks[n++][0] = 0;
#ifdef QNX_TARGET
    DIR *d = opendir("/");
    if (d) {
        void *ent;
        char p[160];
        while ((ent = readdir(d)) && n < MAX_UDP) {
            const char *name = qm_dirent_name(ent);
            if (name[0] == '.' || !strcmp(name, "dev") || !strcmp(name, "proc") || !strcmp(name, "net")) continue;
            snprintf(p, sizeof p, "/%s/dev/socket", name);
            if (access(p, 0) == 0) snprintf(socks[n++], 64, "/%s", name);
        }
        closedir(d);
    }
#endif
    for (int i = 0; i < n && g_nudp < MAX_UDP; i++) {
#ifdef QNX_TARGET
        if (socks[i][0]) setenv("SOCK", socks[i], 1); else unsetenv("SOCK");
#endif
        int fd = socket(AF_INET, SOCK_DGRAM, 0);
        if (fd < 0) continue;
        int one = 1;
        struct sockaddr_in a;
        ndk_sockaddr(&a, INADDR_ANY, g_port);
        setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
        if (bind(fd, (struct sockaddr *)&a, sizeof a) != 0) {
            logf_("udp %u on %s: errno %d", g_port, socks[i][0] ? socks[i] : "default stack", NDK_ERRNO);
            close(fd);
            continue;
        }
        logf_("udp %u on %s", g_port, socks[i][0] ? socks[i] : "default stack");
        g_udp[g_nudp++] = fd;
    }
#ifdef QNX_TARGET
    unsetenv("SOCK");
#endif
}

/* ---- commands ----------------------------------------------------------------------------------------------- */
static void conf_load(const char *path) {
    char buf[1024];
    if (read_small(path, buf, sizeof buf) < 0) return;
    char *line = buf;
    while (line && *line) {
        char *next = strchr(line, '\n');
        if (next) *next++ = 0;
        char *eq = strchr(line, '=');
        if (eq && line[0] != '#') {
            *eq = 0;
            char *k = line, *v = eq + 1;
            trim(k);
            trim(v);
            if (!strcmp(k, "port")) g_port = (unsigned)strtol(v, 0, 10);
            else if (!strcmp(k, "data") && v[0] == '/') snprintf(g_data, sizeof g_data, "%s", v);
            else if (!strcmp(k, "plugins") && v[0] == '/') snprintf(g_plugins, sizeof g_plugins, "%s", v);
            else if (!strcmp(k, "idle_exit")) g_idle_exit = strtol(v, 0, 10);
            else if (!strcmp(k, "cloud_host")) snprintf(g_cl.host, sizeof g_cl.host, "%s", v);
            else if (!strcmp(k, "cloud_port")) g_cl.port = (unsigned)strtol(v, 0, 10);
            else if (!strcmp(k, "cloud_dns") && v[0]) snprintf(g_cl.dns, sizeof g_cl.dns, "%s", v);
            else if (!strcmp(k, "restart_cmd") && v[0]) snprintf(g_restart_cmd, sizeof g_restart_cmd, "%s", v);
            else if (!strcmp(k, "nbtf_root") && v[0] == '/') snprintf(g_nbtf_root, sizeof g_nbtf_root, "%s", v);
            else if (!strcmp(k, "mount_sda0")) g_mount_sda0 = (int)strtol(v, 0, 10);
        }
        line = next;
    }
}

static int pid_running(int *pid_out) {
    char path[200], buf[32];
    pathf(path, sizeof path, g_state, "deck.pid");
    if (read_small(path, buf, sizeof buf) <= 0) return 0;
    int pid = (int)strtol(buf, 0, 10);
    if (pid_out) *pid_out = pid;
    return pid > 0 && kill(pid, 0) == 0;
}

static int cmd_stop(void) {
    int pid = 0;
    char path[200];
    if (!pid_running(&pid)) { printf("not running\n"); return 0; }
    kill(pid, 15);
    for (int i = 0; i < 30 && kill(pid, 0) == 0; i++) usleep(100000);
    pathf(path, sizeof path, g_state, "deck.pid");
    unlink(path);
    printf("stopped %d\n", pid);
    return 0;
}

static int cmd_status(void) {
    char path[200], buf[1024];
    pathf(path, sizeof path, g_state, "screen.txt");
    int running = pid_running(0);
    if (read_small(path, buf, sizeof buf) < 0) snprintf(buf, sizeof buf, "never started\n");
    printf("%s%s", running ? "" : "(not running)\n", buf);
    return running ? 0 : 1;
}

static int cmd_serve(const char *conf, unsigned port_override, const char *data_o, const char *plugins_o) {
    char path[200], buf[32];
    mkdir(g_state, 0777);                          /* the HMI screen writes cmd here */
    int other = 0;
    if (pid_running(&other) && other != (int)getpid()) { printf("already running (pid %d)\n", other); return 0; }
    pathf(path, sizeof path, g_state, "deck.pid");
    snprintf(buf, sizeof buf, "%d\n", (int)getpid());
    write_atomic(path, buf, strlen(buf), 0644);
    conf_load(conf);
    if (port_override) g_port = port_override;
    if (data_o[0]) snprintf(g_data, sizeof g_data, "%s", data_o);
    if (plugins_o[0]) snprintf(g_plugins, sizeof g_plugins, "%s", plugins_o);
    uint8_t probe[4];
    if (random_bytes(probe, 4) != 0) { logf_("no /dev/urandom - refusing to run"); return 1; }
    mkdirs(g_data);
    clients_load();
    logf_("deck " DECK_VERSION " start: port %u, data %s, plugins %s, %d paired", g_port, g_data, g_plugins, g_nclients);
    udp_open_all();
    if (!g_nudp) { logf_("no UDP socket"); return 1; }
    cloud_init();
    g_last_activity = (long)time(0);
    write_screen();
    for (;;) {
        struct pollfd pfd[MAX_UDP + 1];
        for (int i = 0; i < g_nudp; i++) { pfd[i].fd = g_udp[i]; pfd[i].events = NDK_POLLIN; pfd[i].revents = 0; }
        short cev = 0;
        int cfd = cloud_fd(&cev), np = g_nudp;
        if (cfd >= 0) { pfd[np].fd = cfd; pfd[np].events = cev; pfd[np].revents = 0; np++; }
        int r = poll(pfd, (unsigned)np, 250);
        if (r < 0 && NDK_ERRNO != NDK_EINTR) usleep(100000);
        for (int i = 0; r > 0 && i < g_nudp; i++) {
            if (!pfd[i].revents) continue;
            uint8_t data[NDK_HDR + NDK_MAX_PAYLOAD + NDK_MAC + 16];
            struct sockaddr_in from;
            socklen_t fl = sizeof from;
            ssize_t k = recvfrom(g_udp[i], data, sizeof data, 0, (struct sockaddr *)&from, &fl);
            if (k > 0) handle_packet(g_udp[i], data, (unsigned)k, &from, fl);
        }
        cloud_step(cfd >= 0 && r > 0 ? pfd[g_nudp].revents : 0);
        poll_cmd();
        long now = (long)time(0);
        if (g_restart_at && now >= g_restart_at) { g_restart_at = 0; restart_now(); }
        if (request_busy() && now - g_req.created > PENDING_TIMEOUT_S) {
            g_req.state = ST_DENIED;
            snprintf(g_req.msg, sizeof g_req.msg, "not approved within %d s", PENDING_TIMEOUT_S);
            set_result("Timed out: %s", g_req.line1);
        }
        write_screen();
        if (g_idle_exit > 0 && now - g_last_activity > g_idle_exit && !request_busy() && g_pair_until <= now) {
            logf_("idle for %ld s - exit", g_idle_exit);
            pathf(path, sizeof path, g_state, "deck.pid");
            unlink(path);
            return 0;
        }
    }
}

int main(int argc, char **argv) {
    const char *cmd = argc > 1 ? argv[1] : "status";
    char conf[200] = "", data_o[160] = "", plugins_o[160] = "";
    unsigned port = 0;
    for (int i = 2; i < argc; i++) {
        if (!strcmp(argv[i], "--state") && i + 1 < argc) snprintf(g_state, sizeof g_state, "%s", argv[++i]);
        else if (!strcmp(argv[i], "--conf") && i + 1 < argc) snprintf(conf, sizeof conf, "%s", argv[++i]);
        else if (!strcmp(argv[i], "--data") && i + 1 < argc) snprintf(data_o, sizeof data_o, "%s", argv[++i]);
        else if (!strcmp(argv[i], "--plugins") && i + 1 < argc) snprintf(plugins_o, sizeof plugins_o, "%s", argv[++i]);
        else if (!strcmp(argv[i], "--port") && i + 1 < argc) port = (unsigned)strtol(argv[++i], 0, 10);
        else { printf("unknown option %s\n", argv[i]); return 64; }
    }
    if (!conf[0]) pathf(conf, sizeof conf, g_state, "deck.conf");
    if (!strcmp(cmd, "serve")) return cmd_serve(conf, port, data_o, plugins_o);
    if (!strcmp(cmd, "stop")) return cmd_stop();
    if (!strcmp(cmd, "status")) return cmd_status();
    if (!strcmp(cmd, "heroes")) {                      /* diagnostics: the hero list HEROES serves */
        heroes_scan();
        if (g_heroes_len && write(1, g_heroes, g_heroes_len) < 0) return 1;
        return g_heroes_len ? 0 : 1;
    }
    printf("deck " DECK_VERSION "\nusage: deck-qnx serve|stop|status [--conf F] [--state D] [--data D] [--plugins D] [--port N]\n");
    return 64;
}
