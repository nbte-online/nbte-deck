/* aa_ctl.c - see aa_ctl.h. */
#ifdef QNX_TARGET
#include "qnxmini.h"
#else
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#endif
#include "aa_ctl.h"
#include "aa_version.h"

static const char *const TAB_NAMES[AA_TABS] = {"nbte.online apps", "Community apps"};

/* the home screen's stock tiles: the HMI states a knob press on the stock main menu's tiles opens (ID6), then
 * the Apps manager */
static const char HOME_STOCK[] =
    "@20\tMedia/Radio\n@40\tNavigation\n@30\tCommunication\n@60\tMy Vehicle\n@50\tConnectedDrive\n"
    "@1502\tNotifications\n#apps\tApps\n";

void aa_ctl_init(AaCtl *a) {
    memset(a, 0, sizeof *a);
    a->progress = -1;
}

/* ---- the catalog text ---- */

static const char *next_line(const char *p) {
    p = strchr(p, '\n');
    return p ? p + 1 : 0;
}

/* field i of one line (0 = the kind) into out; -1 when the line has fewer fields */
static int line_field(const char *p, int field, char *out, size_t n) {
    out[0] = 0;
    for (int f = 0; f < field; f++) {
        while (*p && *p != '\t' && *p != '\n') p++;
        if (*p != '\t') return -1;
        p++;
    }
    size_t j = 0;
    while (*p && *p != '\t' && *p != '\n' && j + 1 < n) out[j++] = *p++;
    out[j] = 0;
    return 0;
}

int aa_ctl_community(const char *id) { return !strncmp(id, "nf-", 3) || !strncmp(id, "m-", 2); }

/* a theme's own package, the only kind the Themes app shows and adds */
static int is_theme(const char *id) { return !strncmp(id, "Theme_", 6); }

/* a catalog line belongs to the store's shown tab, or to the list of themes */
static int in_tab(const AaCtl *a, const char *line) {
    char tab[4], id[40];
    if (a->themes) return line_field(line, 1, id, sizeof id) == 0 && is_theme(id);
    line_field(line, 6, tab, sizeof tab);
    return (strcmp(tab, "c") == 0) == (a->tab == 1);
}

/* the catalog's line for an app id, 0 when the account does not list it */
static const char *cat_line(const AaCtl *a, const char *id) {
    char f[40];
    for (const char *p = a->cat; p && *p; p = next_line(p))
        if (!strncmp(p, "app\t", 4) && line_field(p, 1, f, sizeof f) == 0 && !strcmp(f, id)) return p;
    return 0;
}

/* the unit's own line for an app id (aa_ctl_local), 0 when it is not installed */
static const char *local_line(const AaCtl *a, const char *id) {
    char f[40];
    for (const char *p = a->local; p && *p; p = next_line(p))
        if (!strncmp(p, "app\t", 4) && line_field(p, 1, f, sizeof f) == 0 && !strcmp(f, id)) return p;
    return 0;
}

/* Apps itself (its own list opening it loops) and App Installer (the list's first tile): never a row of Apps. Nor a
 * theme's own package (Theme_<name>): it has no screen, the Themes app shows it; App Installer can remove it. */
int aa_ctl_hidden_in_apps(const char *id) {
    return !strcmp(id, "Apps") || !strcmp(id, "Deck") || is_theme(id);
}

/* start of the row-th shown "app" line, 0 when none. Apps: only the installed apps (2026-12-18, owner: apps not
 * on the unit belong to App Installer's store); the store: the shown tab's. */
static const char *app_line(const AaCtl *a, int row) {
    if (a->mode == AA_MODE_HOME || a->mode == AA_MODE_RUNNING) return 0;          /* Home has its own tiles (a->hm) */
    if (a->mode == AA_MODE_STORE) {
        for (const char *p = a->cat; p && *p; p = next_line(p))
            if (!strncmp(p, "app\t", 4) && in_tab(a, p) && row-- == 0) return p;
        return 0;
    }
    char id[40];
    for (const char *p = a->local; p && *p; p = next_line(p))
        if (!strncmp(p, "app\t", 4) && !(line_field(p, 1, id, sizeof id) == 0 && aa_ctl_hidden_in_apps(id))
            && row-- == 0) return p;
    return 0;
}

int aa_ctl_catalog(AaCtl *a, uint32_t offset, uint32_t total, const uint8_t *data, unsigned n) {
    if (total + 1 >= AA_CAT_CAP || offset + n > total) return -1;
    if (offset == 0) a->incoming_total = total;
    else if (total != a->incoming_total) return -1;
    for (unsigned i = 0; i < n; i++) {               /* printable text, TAB and newline only: it goes to a screen */
        uint8_t c = data[i];
        a->incoming[offset + i] = (char)(c == '\t' || c == '\n' || (c >= 32 && c != 127) ? c : '?');
    }
    if (offset + n != total) return 0;
    memcpy(a->cat, a->incoming, total);
    if (total && a->cat[total - 1] != '\n') a->cat[total++] = '\n';   /* the model's next line starts fresh */
    a->cat[total] = 0;
    int rows = aa_ctl_rows(a);
    if (a->sel >= rows) a->sel = rows ? rows - 1 : 0;
    return 1;
}

/* Installed apps with a newer version in the catalog; -1 before the catalog came (nothing known yet). The apps'
 * own counts are not added here: the Apps tile reads their attention files itself, Deck may not be running. */
int aa_ctl_updates(const AaCtl *a) {
    int total = 0;
    char id[40], have[24], latest[24];
    if (!a->cat[0]) return -1;
    for (const char *p = a->local; p && *p; p = next_line(p)) {
        if (strncmp(p, "app\t", 4) || line_field(p, 1, id, sizeof id) || aa_ctl_hidden_in_apps(id)) continue;
        const char *cat = cat_line(a, id);
        line_field(p, 4, have, sizeof have);
        if (cat && !line_field(cat, 5, latest, sizeof latest)) total += aa_version_newer(latest, have);
    }
    return total;
}

void aa_ctl_local(AaCtl *a, const char *lines) {
    snprintf(a->local, sizeof a->local, "%s", lines);
    int rows = aa_ctl_rows(a);
    if (a->mode != AA_MODE_STORE && a->sel >= rows) a->sel = rows ? rows - 1 : 0;
}

/* start of the row-th line of the running apps, 0 when none */
static const char *running_line(const AaCtl *a, int row) {
    const char *p = a->running;
    while (p && *p && row--) p = next_line(p);
    return p && *p ? p : 0;
}

void aa_ctl_name(const AaCtl *a, const char *id, char *out, size_t n) {
    const char *mine = local_line(a, id);
    if (!mine || line_field(mine, 2, out, n) || !out[0]) snprintf(out, n, "%s", id);
}

/* The focus stays on its app when another one starts or ends above it. */
void aa_ctl_running(AaCtl *a, const char *lines, int free_mb) {
    char focused[33] = "", id[33];
    const char *p = a->mode == AA_MODE_RUNNING ? running_line(a, a->sel) : 0;
    int n = 0;
    if (p) line_field(p, 0, focused, sizeof focused);
    a->running[0] = 0;
    a->free_mb = free_mb;
    for (p = lines; p && *p; p = next_line(p)) {
        int len = (int)strcspn(p, "\n");
        line_field(p, 0, id, sizeof id);
        if (!local_line(a, id) || n + len + 1 >= (int)sizeof a->running) continue;
        n += snprintf(a->running + n, sizeof a->running - (size_t)n, "%.*s\n", len, p);
    }
    if (a->mode != AA_MODE_RUNNING) return;
    int rows = aa_ctl_rows(a);
    if (a->sel >= rows) a->sel = rows ? rows - 1 : 0;
    for (int r = 0; r < rows; r++) {
        line_field(running_line(a, r), 0, id, sizeof id);
        if (!strcmp(id, focused)) a->sel = r;
    }
}

int aa_ctl_count(const AaCtl *a) {
    int n = 0;
    while (app_line(a, n)) n++;
    return n;
}

int aa_ctl_rows(const AaCtl *a) {
    if (a->mode == AA_MODE_HOME) return aa_home_rows(&a->hm);
    if (a->mode == AA_MODE_RUNNING) {
        int n = 0;
        while (running_line(a, n)) n++;
        return n;
    }
    return 1 + aa_ctl_count(a) + (a->mode == AA_MODE_APPS) + (a->restart ? 1 : 0);
}

int aa_ctl_home_available(const AaCtl *a, char *out, size_t n) {
    int k = snprintf(out, n, "%s", HOME_STOCK);
    char id[40], name[48];
    for (const char *p = a->local; *p && k < (int)n; p = next_line(p))
        if (!strncmp(p, "app\t", 4) && line_field(p, 1, id, sizeof id) == 0 && !aa_ctl_hidden_in_apps(id)) {
            line_field(p, 2, name, sizeof name);
            k += snprintf(out + k, n - (size_t)k, "%s\t%s\n", id, name[0] ? name : id);
        }
    return k < (int)n ? k : (int)n - 1;
}

int aa_ctl_paired(const AaCtl *a) {
    const char *p = strstr(a->cat, "account\t");
    return p && (p == a->cat || p[-1] == '\n') && p[8] && p[8] != '\n';
}

int aa_ctl_known(const AaCtl *a) {
    const char *p = strstr(a->cat, "account\t");
    return p && (p == a->cat || p[-1] == '\n');
}

void aa_ctl_no_owner(AaCtl *a) {
    snprintf(a->cat, sizeof a->cat, "account\t\n");
    if (a->mode == AA_MODE_STORE) a->sel = 0;
    if (a->card == AA_CARD_APP && a->mode == AA_MODE_STORE) a->card = 0;
}

/* Fields of a shown app. An installed one (in apps mode) gives id, name and version, the catalog the rest; the
 * installed version (4) is always the unit's own, "-" when not installed, so a card is right just after a remove. */
int aa_ctl_field(const AaCtl *a, int row, int field, char *out, size_t n) {
    const char *p = app_line(a, row), *mine;
    char id[40];
    out[0] = 0;
    if (!p || !n) return -1;
    line_field(p, 1, id, sizeof id);
    mine = local_line(a, id);
    if (field == 4 && a->local[0]) {
        if (mine) return line_field(mine, 4, out, n);
        snprintf(out, n, "-");
        return 0;
    }
    if (p == mine && field == 3 && line_field(p, 3, out, n) == 0 && out[0] && strcmp(out, "-")) return 0;
    if (p == mine && (field == 3 || field >= 5)) {
        const char *c = cat_line(a, id);
        return c ? line_field(c, field, out, n) : -1;
    }
    return line_field(p, field, out, n);
}

static int busy(const AaCtl *a) { return a->progress >= 0 && a->progress < 100 && !a->error[0]; }   /* as aa_ui */

/* the selected app has a newer version in the catalog */
static int has_update(const AaCtl *a) {
    char have[24], latest[24];
    aa_ctl_field(a, a->sel - 1, 4, have, sizeof have);
    aa_ctl_field(a, a->sel - 1, 5, latest, sizeof latest);
    return aa_version_newer(latest, have);
}

/* the selected app is on the unit: a version in its "installed" field, "-" = not */
static int installed(const AaCtl *a) {
    char have[24];
    aa_ctl_field(a, a->sel - 1, 4, have, sizeof have);
    return have[0] && strcmp(have, "-") != 0;
}

/* the selected app has no screen of its own (nbtapp.ini headless=yes, field 7 of its local line): no Open, the
 * tile shows its card with deck-qnx's note instead (Diag: what its logs hold) */
int aa_ctl_headless(const AaCtl *a) {
    char id[33], h[12];
    if (aa_ctl_field(a, a->sel - 1, 1, id, sizeof id) != 0) return 0;
    const char *mine = local_line(a, id);
    return mine && line_field(mine, 7, h, sizeof h) == 0 && !strcmp(h, "headless");
}

void aa_ctl_ready(AaCtl *a) {
    if (!aa_ctl_headless(a)) a->installed_sel = 0;
}

/* the open card is of the app whose install is running */
static int own_job(const AaCtl *a) {
    char id[33];
    return a->card == AA_CARD_APP && busy(a) && aa_ctl_field(a, a->sel - 1, 1, id, sizeof id) == 0
           && !strcmp(id, a->job);
}

int aa_ctl_buttons(const AaCtl *a, int *out) {
    int n = 0;
    char id[33];
    /* the same buttons while a job runs (presses wait, press_card) and the Update slot after it: the native list keeps
       its focus row over new rows, so a row must not turn into another action under it (Update into Remove) */
    if (!installed(a)) out[n++] = AA_BTN_INSTALL;
    else {                                           /* the same card in Apps and in the store */
        aa_ctl_field(a, a->sel - 1, 1, id, sizeof id);
        if (a->installed_sel == a->sel) out[n++] = AA_BTN_INSTALLED;   /* Open: after a restart */
        else if (!aa_ctl_headless(a)) out[n++] = AA_BTN_OPEN;
        if (has_update(a)) out[n++] = AA_BTN_UPDATE;
        else if (a->updated_sel == a->sel) out[n++] = AA_BTN_UPDATED;
        if (strcmp(id, "Deck") && strcmp(id, "Apps")) out[n++] = AA_BTN_REMOVE;   /* the manager and the installer stay */
    }
    out[n++] = AA_BTN_BACK;
    return n;
}

int aa_ctl_button(const AaCtl *a) {
    int b[4], n = aa_ctl_buttons(a, b);
    return a->button < 0 ? 0 : a->button >= n ? n - 1 : a->button;
}

int aa_ctl_level(const AaCtl *a) {
    if (a->mode == AA_MODE_HOME) return a->hm.edit ? 1 + a->hm.card : 0;   /* arranging: Back stays on Home */
    int below = (a->from_apps && a->mode == AA_MODE_STORE) || a->mode == AA_MODE_RUNNING;
    return (a->from_home ? 1 : 0) + (a->card ? 1 : 0) + below;
}

/* ---- commands ---- */

/* Install / Update for the selected app: tell the account (X-Want) and remember the consent */
static void press_install(AaCtl *a, long now) {
    char id[33];
    if (aa_ctl_field(a, a->sel - 1, 1, id, sizeof id) != 0 || !id[0]) return;
    snprintf(a->want, sizeof a->want, "install %s", id);
    snprintf(a->consent, sizeof a->consent, "%s", id);
    snprintf(a->job, sizeof a->job, "%s", id);
    a->consent_until = now + AA_CONSENT_S;
    a->consent_left = aa_ctl_community(id) ? AA_CONSENT_MAX : 1;
    snprintf(a->status, sizeof a->status, "Asking your account for it...");
    a->error[0] = 0;
    a->progress = 0;
}

static void to_store(AaCtl *a) {
    a->mode = AA_MODE_STORE;
    a->from_apps = 1;
    a->tab = 0;
    a->sel = aa_ctl_paired(a) ? -AA_TABS : 0;        /* the first tab: the HMI list cannot turn above where it opens */
    a->card = 0;
    snprintf(a->want, sizeof a->want, "catalog");
}

/* the first tile: the store (apps mode), Connect, or Settings once paired or unknown */
static void press_lead(AaCtl *a) {
    if (a->mode != AA_MODE_STORE) { to_store(a); return; }
    if (a->themes && (!aa_ctl_known(a) || aa_ctl_paired(a))) return;
    if (!aa_ctl_known(a) || aa_ctl_paired(a)) { a->action = AA_ACT_SETTINGS; a->open = 0; return; }
    a->action = AA_ACT_PAIR;
    a->card = AA_CARD_CONNECT;
    a->button = 0;
}

/* The store's card of app id (Update, Remove; Install for one not on the unit), Back returning to Apps; 0 when the
 * account's catalog does not list it */
static int store_card(AaCtl *a, const char *id) {
    char f[40];
    if (!cat_line(a, id)) return 0;
    to_store(a);
    a->from_apps = 2;                                /* Back from this card goes straight to Apps */
    for (a->tab = 0; a->tab < AA_TABS; a->tab++)
        for (int r = 0; app_line(a, r); r++)
            if (aa_ctl_field(a, r, 1, f, sizeof f) == 0 && !strcmp(f, id)) {
                a->sel = r + 1;
                a->card = AA_CARD_APP;
                a->confirm = 0;
                a->button = 0;
                return 1;
            }
    a->tab = 0;
    return 1;
}

/* Apps: an installed app opens at once; its Update and Remove live in the store's card (store_card). Apps itself
 * and an app the catalog does not list keep the card here. */
static int press_apps_tile(AaCtl *a) {
    char id[33];
    if (aa_ctl_field(a, a->sel - 1, 1, id, sizeof id) != 0 || !id[0]) return 0;
    if (installed(a) && aa_ctl_headless(a)) {         /* no screen: its card here at once, with the note */
        a->card = AA_CARD_APP;
        a->confirm = 0;
        a->button = 0;
        return 1;
    }
    if ((installed(a) && strcmp(id, "Apps")) || id[0] == '@') {   /* "@N": a stock section of the home screen */
        snprintf(a->target, sizeof a->target, "%s", id);
        a->action = AA_ACT_OPEN;
        a->open = 0;
        return 1;
    }
    return store_card(a, id);
}

/* App Installer runs this very list */
static int stoppable(const char *id) { return strcmp(id, "Deck") != 0; }

/* A running app: the first press asks, the second one on the same row stops it. */
static void press_running(AaCtl *a) {
    char id[33];
    const char *p = running_line(a, a->sel);
    if (!p) return;
    line_field(p, 0, id, sizeof id);
    if (!stoppable(id)) return;
    if (strcmp(a->stopping, id)) { snprintf(a->stopping, sizeof a->stopping, "%s", id); return; }
    snprintf(a->target, sizeof a->target, "%s", id);
    a->action = AA_ACT_STOP;
    a->stopping[0] = 0;
}

static void to_running(AaCtl *a) {
    a->mode = AA_MODE_RUNNING;
    a->sel = 0;
    a->stopping[0] = 0;
    a->running[0] = 0;                               /* deck-qnx fills it at its next step */
    if (!busy(a)) a->status[0] = 0;
}

static void press_tiles(AaCtl *a) {
    int count = aa_ctl_count(a), run = a->mode == AA_MODE_APPS;
    if (a->mode == AA_MODE_RUNNING) { press_running(a); return; }
    if (a->sel < 0) { a->tab = a->sel + AA_TABS; return; }   /* a tab: shown; the focus stays, the knob goes on down */
    if (a->sel == 0) { press_lead(a); return; }
    if (run && a->sel == count + 1) { to_running(a); return; }
    if (a->restart && a->sel == count + run + 1) {         /* the restart tile; never while an install runs */
        if (!busy(a)) a->restart = 2;
        return;
    }
    if (!count) { snprintf(a->want, sizeof a->want, "catalog"); return; }
    if (a->mode != AA_MODE_STORE && press_apps_tile(a)) return;
    a->card = AA_CARD_APP;
    a->confirm = 0;
    a->button = 0;
}

static int back_mode(const AaCtl *a) { return a->home && !a->from_home ? AA_MODE_HOME : AA_MODE_APPS; }

/* Home: a press on a tile. A stock section or an app opens (action OPEN), "#apps" turns the window into Apps. */
static void press_home(AaCtl *a) {
    if (!aa_home_press(&a->hm, &a->sel)) return;
    const AaHomeTile *t = &a->hm.t[aa_home_index(&a->hm, a->sel)];
    if (!strcmp(t->id, "#apps")) {
        a->mode = AA_MODE_APPS;
        a->from_home = a->sel + 1;                   /* Back comes to this tile */
        a->sel = 0;
        return;
    }
    snprintf(a->target, sizeof a->target, "%s", t->id);
    a->action = AA_ACT_OPEN;
    a->open = 0;
}

/* Back in Apps that Home opened: Home again, on the Apps tile */
static int back_home(AaCtl *a) {
    if (!a->from_home || a->mode != AA_MODE_APPS || a->card) return 0;
    a->mode = AA_MODE_HOME;
    a->sel = a->from_home - 1;
    a->from_home = 0;
    return 1;
}

/* a card's Back: to its tiles, or to Apps when Apps opened the store's card (store_card) */
static void card_back(AaCtl *a) {
    a->card = 0;
    a->confirm = 0;
    a->updated_sel = a->installed_sel = 0;
    if (a->from_grid) {                              /* the tiles page opened this card: the window goes, it comes */
        a->from_grid = 0;
        a->open = 0;
        a->action = AA_ACT_OPEN;
        snprintf(a->target, sizeof a->target, "%s", AA_GRID);
    }
    if (a->from_apps == 2) { a->mode = back_mode(a); a->from_apps = 0; a->tab = 0; a->sel = a->apps_sel; }
}

static void press_card(AaCtl *a, long now) {
    int b[4], k = aa_ctl_button(a);
    aa_ctl_buttons(a, b);
    if (a->card == AA_CARD_CONNECT || b[k] == AA_BTN_BACK) { card_back(a); return; }
    if (busy(a) || b[k] == AA_BTN_UPDATED || b[k] == AA_BTN_INSTALLED) return;   /* one job, or done */
    if (b[k] == AA_BTN_UPDATE) a->updated_sel = a->sel;
    if (b[k] == AA_BTN_INSTALL) a->installed_sel = a->sel;
    if (b[k] == AA_BTN_INSTALL || b[k] == AA_BTN_UPDATE) { press_install(a, now); a->confirm = 0; return; }
    aa_ctl_field(a, a->sel - 1, 1, a->target, sizeof a->target);
    if (b[k] == AA_BTN_OPEN) { a->action = AA_ACT_OPEN; a->open = 0; a->card = 0; return; }
    if (!a->confirm) { a->confirm = 1; return; }     /* Remove: the label asks once more */
    a->action = AA_ACT_REMOVE;
    if (a->from_grid) { a->confirm = 0; return; }    /* the card stays and says how to finish */
    card_back(a);                                    /* a card Apps opened: Apps again, without the app */
}

static void ring(AaCtl *a, int step) {
    if (a->mode == AA_MODE_HOME) { aa_home_ring(&a->hm, &a->sel, step); return; }
    int rows = aa_ctl_rows(a), low = a->mode == AA_MODE_STORE && aa_ctl_paired(a) ? -AA_TABS : 0;   /* tabs */
    if (a->card == AA_CARD_CONNECT) { a->button = 0; return; }
    if (a->card) {
        int b[4], n = aa_ctl_buttons(a, b);
        a->button = aa_ctl_button(a) + step;
        a->button = a->button < 0 ? 0 : a->button >= n ? n - 1 : a->button;
        if (step) a->confirm = 0;
        return;
    }
    a->sel += step;
    if (step) a->stopping[0] = 0;
    if (a->sel >= rows) a->sel = rows - 1;
    if (a->sel < low) a->sel = low;
}

static void open_cmd(AaCtl *a, const char *arg) {
    a->open = 1;
    a->card = 0;
    a->updated_sel = a->installed_sel = 0;
    a->from_apps = 0;
    a->from_home = 0;
    a->from_grid = 0;
    a->hm.edit = a->hm.card = 0;
    a->tab = 0;
    a->themes = !strcmp(arg, "themes");
    a->home = !strncmp(arg, "home", 4);
    a->mode = a->home ? AA_MODE_HOME : !strncmp(arg, "apps", 4) ? AA_MODE_APPS : AA_MODE_STORE;
    /* the HMI list opens on its first row and turns no higher: the store starts on its first tab, so both are reached */
    a->sel = a->mode == AA_MODE_STORE && aa_ctl_paired(a) ? (a->themes ? 1 : -AA_TABS) : 0;
    if (!strncmp(arg, "running", 7)) { to_running(a); return; }   /* a shortcut: Back leads to Apps */
    snprintf(a->want, sizeof a->want, "catalog");    /* apps mode too: the Update buttons need the latest versions */
    if (!strncmp(arg, "apps @", 6) || !strncmp(arg, "home @", 6)) {   /* the HMI list kept row N (Back from an app) */
        int row = (int)strtol(arg + 6, 0, 10), rows = aa_ctl_rows(a);
        a->sel = row < 0 ? 0 : row < rows ? row : rows - 1;
        return;
    }
    if (!strncmp(arg, "store:", 6)) {                /* a tile of the store page: the same card, one level deep */
        if (store_card(a, arg + 6) && a->card) a->from_grid = 1;
        a->from_apps = 0;
        return;
    }
    if (strncmp(arg, "apps:", 5)) return;
    a->apps_sel = 0;
    for (int r = 0; app_line(a, r); r++) {           /* "apps:ID", an app with no screen: its row in Apps */
        char f[40];
        if (aa_ctl_field(a, r, 1, f, sizeof f) == 0 && !strcmp(f, arg + 5)) a->apps_sel = r + 1;
    }
    if (store_card(a, arg + 5)) return;              /* the store's card; Back comes to that row */
    if (a->apps_sel) { a->sel = a->apps_sel; a->card = AA_CARD_APP; }   /* not in the catalog: the card here */
}

static void back_cmd(AaCtl *a) {                     /* the HMI Back key: a card to its tiles, the store to the apps */
    if (a->mode == AA_MODE_HOME) { aa_home_back(&a->hm, &a->sel); return; }
    if (a->mode == AA_MODE_RUNNING) {                /* to Apps, on the row it opened from */
        a->mode = AA_MODE_APPS;
        a->sel = aa_ctl_count(a) + 1;
        if (!busy(a)) a->status[0] = 0;
        return;
    }
    if (back_home(a)) return;
    if (a->card) { card_back(a); return; }
    if (a->mode == AA_MODE_STORE && a->from_apps) { a->mode = back_mode(a); a->from_apps = 0; a->sel = 0; }
}

void aa_ctl_command(AaCtl *a, const char *cmd, long now) {
    if (!strcmp(cmd, "open") || !strncmp(cmd, "open ", 5)) open_cmd(a, cmd[4] ? cmd + 5 : "");
    else if (!strcmp(cmd, "close")) { a->open = 0; a->card = 0; }
    else if (!strcmp(cmd, "edit")) {                 /* MENU pressed on Home: arranging on / off */
        if (a->mode == AA_MODE_HOME) aa_home_toggle_edit(&a->hm, &a->sel);
    }
    else if (!strcmp(cmd, "back") || !strcmp(cmd, "tapback")) {
        if (!strcmp(cmd, "tapback") && !a->card && !(a->mode == AA_MODE_STORE && a->from_apps)
            && a->mode != AA_MODE_RUNNING && !(a->mode == AA_MODE_HOME && a->hm.edit) && !a->from_home) {
            a->open = 0;                             /* the header of the first level: the window goes */
            a->action = a->mode == AA_MODE_STORE && !a->themes ? AA_ACT_SETTINGS : AA_ACT_NONE;
        } else back_cmd(a);
    } else if (!strncmp(cmd, "ring ", 5)) ring(a, (int)strtol(cmd + 5, 0, 10));
    else if (!strncmp(cmd, "tapb ", 5)) {
        if (a->mode == AA_MODE_HOME && a->hm.card) {
            a->hm.button = (int)strtol(cmd + 5, 0, 10);
            press_home(a);
            return;
        }
        if (!a->card) return;
        a->button = (int)strtol(cmd + 5, 0, 10);
        press_card(a, now);
    } else if (!strncmp(cmd, "tap ", 4)) {
        int sel = (int)strtol(cmd + 4, 0, 10);
        if (a->mode == AA_MODE_HOME) {
            if (a->hm.card || sel < 0 || sel >= aa_ctl_rows(a)) return;
            if (a->hm.edit == AA_EDIT_MOVE) {         /* carried there and put down: one press, as a native row */
                aa_home_ring(&a->hm, &a->sel, sel - a->sel);
                a->hm.edit = AA_EDIT_ARRANGE;
                return;
            }
            a->sel = sel;
            press_home(a);
            return;
        }
        if (a->card || sel < -AA_TABS || sel >= aa_ctl_rows(a)) return;
        if (sel < 0 && (a->themes || !(a->mode == AA_MODE_STORE && aa_ctl_paired(a)))) return;
        if (sel < 0) { a->tab = sel + AA_TABS; a->sel = sel; return; }   /* the knob goes on from the tab */
        a->sel = sel;
        press_tiles(a);
    } else if (!strcmp(cmd, "press")) {
        if (a->mode == AA_MODE_HOME) press_home(a);
        else if (!a->card) press_tiles(a);
        else press_card(a, now);
    }
    /* the card opened again while its install runs: the button's slot stays when it ends, as after the press */
    if (own_job(a)) *(installed(a) ? &a->updated_sel : &a->installed_sel) = a->sel;
}

void aa_ctl_renew(AaCtl *a, long now) {
    if (a->consent[0] && now <= a->consent_until) a->consent_until = now + AA_CONSENT_S;
}

int aa_ctl_consents(AaCtl *a, const char *app, long now) {
    if (!a->consent[0] || now > a->consent_until || a->consent_left <= 0) return 0;
    if (strcmp(a->consent, app) && !aa_ctl_community(a->consent)) return 0;
    if (--a->consent_left <= 0) a->consent[0] = 0;   /* one install per press (a Community app: its packages) */
    return 1;
}

/* ---- the model ---- */

/* the shown apps as model lines: "app id name summary installed latest good bad [count reason]" */
static int model_apps(const AaCtl *a, char *out, size_t n) {
    int k = 0;
    char f[9][404];
    for (int r = 0; app_line(a, r) && k < (int)n; r++) {
        for (int i = 1; i <= 8; i++) aa_ctl_field(a, r, i, f[i], sizeof f[i]);
        const char *name = a->themes && !strncmp(f[2], "Theme: ", 7) ? f[2] + 7 : f[2];   /* all of them are */
        const char *mine = local_line(a, f[1]);
        char count[8], reason[41], extra[52] = "";
        if (mine && !line_field(mine, 5, count, sizeof count) && count[0] && strcmp(count, "0")) {
            line_field(mine, 6, reason, sizeof reason);
            snprintf(extra, sizeof extra, "\t%s\t%s", count, reason);
        }
        k += snprintf(out + k, n - (size_t)k, "app\t%s\t%s\t%s\t%s\t%s\t%s\t%s%s\n", f[1], name, f[3],
                      f[4][0] ? f[4] : "-", f[5], f[7], f[8], extra);
    }
    return k;
}

/* the catalog's lines that are not apps (account, error) */
static int model_head(const AaCtl *a, char *out, size_t n) {
    int k = 0;
    for (const char *p = a->cat; p && *p && k < (int)n; p = next_line(p)) {
        if (!strncmp(p, "app\t", 4)) continue;
        const char *e = strchr(p, '\n');
        int len = e ? (int)(e - p) : (int)strlen(p);
        k += snprintf(out + k, n - (size_t)k, "%.*s\n", len, p);
    }
    return k;
}

static int model_card(const AaCtl *a, char *out, size_t n) {
    static const char *labels[] = {"Install", "Open", "Update", "Remove", "Back", "Updated", "Installed"};
    char work[24];
    int b[4], nb = aa_ctl_buttons(a, b), k = snprintf(out, n, "buttons");
    for (int i = 0; i < nb && k < (int)n; i++) {
        const char *l = labels[b[i]];
        if (b[i] == AA_BTN_REMOVE && a->confirm) l = "Remove: sure?";
        if (own_job(a) && (b[i] == AA_BTN_INSTALL || b[i] == AA_BTN_UPDATE)) {   /* pressed: it shows the work */
            snprintf(work, sizeof work, "%s %d%%", b[i] == AA_BTN_UPDATE ? "Updating" : "Installing", a->progress);
            l = work;
        }
        k += snprintf(out + k, n - (size_t)k, "\t%s", l);
    }
    return k < (int)n ? k + snprintf(out + k, n - (size_t)k, "\n") : k;
}

/* Home: "htile id name size on info" per row, "edit N", the options of the focused tile as card buttons */
static int model_home(const AaCtl *a, char *out, size_t n) {
    const AaHome *h = &a->hm;
    int k = 0, focus = aa_home_index(h, a->sel);
#define ADD(...) do { if (k < (int)n) k += snprintf(out + k, n - (size_t)k, __VA_ARGS__); } while (0)
    for (int r = 0; r < aa_home_rows(h); r++) {
        const AaHomeTile *t = &h->t[aa_home_index(h, r)];
        ADD("htile\t%s\t%s\t%s\t%d\t%s\n", t->id, t->name, aa_home_size_name(t->size), t->on, t->info);
    }
    ADD("mode\thome\nsel\t%d\nedit\t%d\nview\t%s\nbutton\t%d\n", a->sel, h->edit, h->card ? "card" : "list",
        h->button);
    if (h->card) {
        ADD("buttons");
        for (int b = 0; b < AA_HBTNS; b++) ADD("\t%s", aa_home_label(h, focus, b));
        ADD("\n");
    }
#undef ADD
    return k < (int)n ? k : (int)n - 1;
}

/* Running: "run id name KB percent state" per app, state 0 may be stopped, 1 asks for the second press, 2 stays */
static int model_running(const AaCtl *a, char *out, size_t n) {
    char id[33], name[48], kb[16], percent[8];
    int k = 0;
#define ADD(...) do { if (k < (int)n) k += snprintf(out + k, n - (size_t)k, __VA_ARGS__); } while (0)
    ADD("mode\trunning\nview\tlist\nsel\t%d\nfree\t%d\n", a->sel, a->free_mb);
    for (const char *p = a->running; p && *p; p = next_line(p)) {
        line_field(p, 0, id, sizeof id);
        line_field(p, 1, kb, sizeof kb);
        line_field(p, 2, percent, sizeof percent);
        aa_ctl_name(a, id, name, sizeof name);
        ADD("run\t%s\t%s\t%s\t%s\t%d\n", id, name, kb, percent, !stoppable(id) ? 2 : !strcmp(id, a->stopping));
    }
    if (a->status[0]) ADD("status\t%s\n", a->status);
#undef ADD
    return k < (int)n ? k : (int)n - 1;
}

int aa_ctl_model(const AaCtl *a, char *out, size_t n) {
    if (!a->open) return snprintf(out, n, "quit\n");
    if (a->mode == AA_MODE_HOME) return model_home(a, out, n);
    if (a->mode == AA_MODE_RUNNING) return model_running(a, out, n);
    static const char *views[] = {"list", "card", "connect"};
    int k = model_head(a, out, n);
#define ADD(...) do { if (k < (int)n) k += snprintf(out + k, n - (size_t)k, __VA_ARGS__); } while (0)
    if (k < (int)n) k += model_apps(a, out + k, n - (size_t)k);
    ADD("view\t%s\nsel\t%d\nbutton\t%d\nprogress\t%d\n", views[a->card], a->sel, aa_ctl_button(a), a->progress);
    if (a->mode == AA_MODE_APPS) ADD("mode\tapps\n");
    else if (a->themes) ADD("mode\tthemes\n");
    else if (aa_ctl_known(a) && aa_ctl_paired(a)) ADD("tabs\t%s\t%s\ntab\t%d\n", TAB_NAMES[0], TAB_NAMES[1], a->tab);
    if (a->card == AA_CARD_APP && k < (int)n) k += model_card(a, out + k, n - (size_t)k);
    if (a->restart) ADD("restart\t%d\n", a->restart);
    if (a->list_layout) ADD("layout\tlist\n");
    if (!aa_ctl_known(a)) ADD("link\t%s\n", a->online ? "wait" : "offline");
    if (a->card == AA_CARD_CONNECT && a->code[0]) ADD("code\t%s\t%d\n", a->code, a->code_s);
    if (a->status[0]) ADD("status\t%s\n", a->status);
    if (a->card == AA_CARD_APP && a->note[0]) ADD("note\t%s\n", a->note);
    if (a->error[0]) ADD("error\t%s\n", a->error);
#undef ADD
    return k;
}

/* ---- the store page ---- */

typedef struct { char *out; size_t cap, len; } JsonText;     /* len runs past cap when the text does not fit */

static void json_add(JsonText *j, const char *text) {
    for (; *text; text++, j->len++)
        if (j->len + 1 < j->cap) j->out[j->len] = *text;
}

static void json_string(JsonText *j, const char *key, const char *value) {
    char one[8];
    json_add(j, "\"");
    json_add(j, key);
    json_add(j, "\":\"");
    for (; *value; value++) {
        unsigned char c = (unsigned char)*value;
        if (c < 0x20) snprintf(one, sizeof one, "\\u%04x", c);
        else snprintf(one, sizeof one, c == '"' || c == '\\' ? "\\%c" : "%c", c);
        json_add(j, one);
    }
    json_add(j, "\"");
}

static void json_flag(JsonText *j, const char *key, int on) {
    json_add(j, "\"");
    json_add(j, key);
    json_add(j, on ? "\":true," : "\":false,");
}

static void json_app(JsonText *j, const AaCtl *a, const char *line) {
    char id[40], text[240], have[24] = "", latest[24];
    line_field(line, 1, id, sizeof id);
    const char *mine = local_line(a, id);
    if (mine) line_field(mine, 4, have, sizeof have);
    line_field(line, 5, latest, sizeof latest);
    json_add(j, "{");
    json_string(j, "id", id);
    json_add(j, ",");
    line_field(line, 2, text, sizeof text);
    json_string(j, "name", text);
    json_add(j, ",");
    line_field(line, 3, text, sizeof text);
    json_string(j, "summary", text);
    json_add(j, ",");
    json_string(j, "installed", have);
    json_add(j, ",");
    json_string(j, "latest", latest);
    json_add(j, ",");
    json_flag(j, "update", mine && aa_version_newer(latest, have));
    json_add(j, aa_ctl_community(id) ? "\"community\":true}" : "\"community\":false}");
}

int aa_ctl_store_json(const AaCtl *a, const char *language, char *out, size_t cap) {
    JsonText j = {out, cap, 0};
    char number[40];
    int apps = 0;
    json_add(&j, "{");
    json_flag(&j, "paired", aa_ctl_paired(a));
    json_flag(&j, "known", aa_ctl_known(a));
    json_flag(&j, "online", a->online);
    json_flag(&j, "restart", a->restart);
    json_string(&j, "language", language);
    json_add(&j, ",");
    json_string(&j, "status", a->status);
    json_add(&j, ",");
    json_string(&j, "error", a->error);
    snprintf(number, sizeof number, ",\"progress\":%d,\"apps\":[", a->progress);
    json_add(&j, number);
    for (const char *p = a->cat; p && *p; p = next_line(p)) {
        if (strncmp(p, "app\t", 4)) continue;
        if (apps++) json_add(&j, ",");
        json_app(&j, a, p);
    }
    json_add(&j, "]}\n");
    if (j.len >= cap) return -1;
    out[j.len] = 0;
    return (int)j.len;
}
