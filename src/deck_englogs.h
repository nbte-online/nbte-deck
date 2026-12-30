/* Engine logs their owner sent from the car: Engine Monitor's "Send to nbte.online" puts them into
 * <data's parent>/enginemon/logs/send. Deck serves only that folder and only names Engine Monitor makes; the account
 * server says DONE when it has the whole file, then the file moves to ../sent (Engine Monitor keeps the last ones).
 *   ENGLOGS     offset u32               -> total u32 | part of the list, "size name\n" per file
 *   ENGLOG_READ offset u32 | name        -> total u32 | part of the file
 *   ENGLOG_DONE size u32 | name          -> OK (moved); FAILED when the size is not the file's
 * The sync carries "X-Logs: 1" while a file waits. Included by deck.c only. */
#ifndef DECK_ENGLOGS_H
#define DECK_ENGLOGS_H

static char g_englist[4096];
static uint32_t g_englist_len;

static void englog_path(char *out, size_t n, const char *sub, const char *name) {
    char base[160];
    snprintf(base, sizeof base, "%s", g_data);
    char *slash = strrchr(base, '/');
    if (slash) *slash = 0;
    snprintf(out, n, "%s/enginemon/logs/%s%s%s", base, sub, name[0] ? "/" : "", name);
}

static int englog_name_ok(const char *nm) {          /* engine-YYYYMMDD-hhmmss.csv */
    static const char form[] = "engine-dddddddd-dddddd.csv";
    size_t i;
    if (strlen(nm) != sizeof form - 1) return 0;
    for (i = 0; i < sizeof form - 1; i++) {
        int digit = i >= 7 && form[i] == 'd';
        if (digit ? (nm[i] < '0' || nm[i] > '9') : nm[i] != form[i]) return 0;
    }
    return 1;
}

static void englog_scan(void) {
    char dir[220], path[300];
    void *e;
    g_englist_len = 0;
    g_englist[0] = 0;
    englog_path(dir, sizeof dir, "send", "");
    DIR *d = opendir(dir);
    if (!d) return;
    while ((e = readdir(d)) && g_englist_len + 60 < sizeof g_englist) {
        const char *nm = qm_dirent_name(e);
        if (!englog_name_ok(nm)) continue;
        snprintf(path, sizeof path, "%s/%s", dir, nm);
        long size = file_size(path);
        if (size <= 0) continue;
        g_englist_len += (uint32_t)snprintf(g_englist + g_englist_len, sizeof g_englist - g_englist_len,
                                            "%ld %s\n", size, nm);
    }
    closedir(d);
}

static int englog_waiting(void) {                    /* asked by every sync: the folder is looked at once in 5 s */
    static long at;
    static int waiting;
    long now = mono_s();
    if (!at || now - at >= 5) {
        at = now ? now : 1;
        englog_scan();
        waiting = g_englist_len > 0;
    }
    return waiting;
}

static void englog_packet(const Pkt *p, const uint8_t *k, const uint8_t *nn, Session *s) {
    char name[64], path[300], sent[300];
    if (p->len < 4) { respond_text(p, NDK_BAD_REQUEST, "short", k, nn, s); return; }
    uint32_t v = le32(p->payload);
    if (p->type == NDK_ENGLOGS) {
        if (v == 0) englog_scan();
        respond_slice(p, (const uint8_t *)g_englist, g_englist_len, 0, v, k, nn, s);
        return;
    }
    copy_text(name, sizeof name, p->payload + 4, p->len - 4 > 63 ? 63 : p->len - 4);
    if (!englog_name_ok(name)) { respond_text(p, NDK_BAD_NAME, "not an engine log", k, nn, s); return; }
    englog_path(path, sizeof path, "send", name);
    if (p->type == NDK_ENGLOG_READ) { respond_slice(p, 0, 0, path, v, k, nn, s); return; }
    long size = file_size(path);
    if (size < 0) { respond_text(p, NDK_OK, "already done", k, nn, s); return; }     /* a repeated DONE */
    if ((uint32_t)size != v) { respond_text(p, NDK_FAILED, "another size", k, nn, s); return; }
    englog_path(sent, sizeof sent, "sent", "");
    mkdirs(sent);
    englog_path(sent, sizeof sent, "sent", name);
    if (rename(path, sent) != 0) { respond_text(p, NDK_FAILED, "cannot move it", k, nn, s); return; }
    logf_("engine log %s is in the account", name);
    respond_text(p, NDK_OK, "done", k, nn, s);
}

#endif
