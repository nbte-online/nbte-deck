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

/* a catalog line belongs to the store's shown tab */
static int in_tab(const AaCtl *a, const char *line) {
    char tab[4];
    line_field(line, 6, tab, sizeof tab);
    return (strcmp(tab, "c") == 0) == (a->tab == 1);
}

/* the catalog's line for an app id, 0 when the account does not list it */
static const char *cat_line(const AaCtl *a, const char *id) {
    char f[40];
    for (const char *p = a->cat; *p; p = next_line(p))
        if (!strncmp(p, "app\t", 4) && line_field(p, 1, f, sizeof f) == 0 && !strcmp(f, id)) return p;
    return 0;
}

/* the unit's own line for an app id (aa_ctl_local), 0 when it is not installed */
static const char *local_line(const AaCtl *a, const char *id) {
    char f[40];
    for (const char *p = a->local; *p; p = next_line(p))
        if (!strncmp(p, "app\t", 4) && line_field(p, 1, f, sizeof f) == 0 && !strcmp(f, id)) return p;
    return 0;
}

/* Apps itself (its own list opening it loops) and App Installer (the list's first tile): never a row of Apps */
int aa_ctl_hidden_in_apps(const char *id) { return !strcmp(id, "Apps") || !strcmp(id, "Deck"); }

/* start of the row-th shown "app" line, 0 when none. Apps: only the installed apps (2026-12-18, owner: apps not
 * on the unit belong to App Installer's store); the store: the shown tab's. */
static const char *app_line(const AaCtl *a, int row) {
    if (a->mode == AA_MODE_HOME) return 0;          /* Home has its own tiles (a->hm) */
    if (a->mode == AA_MODE_STORE) {
        for (const char *p = a->cat; *p; p = next_line(p))
            if (!strncmp(p, "app\t", 4) && in_tab(a, p) && row-- == 0) return p;
        return 0;
    }
    char id[40];
    for (const char *p = a->local; *p; p = next_line(p))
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
    if (a->mode != AA_MODE_STORE && a->sel >= rows) a->sel = rows - 1;
}

int aa_ctl_count(const AaCtl *a) {
    int n = 0;
    while (app_line(a, n)) n++;
    return n;
}

int aa_ctl_rows(const AaCtl *a) {
    if (a->mode == AA_MODE_HOME) return aa_home_rows(&a->hm);
    return 1 + aa_ctl_count(a) + (a->restart ? 1 : 0);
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

int aa_ctl_buttons(const AaCtl *a, int *out) {
    int n = 0;
    char id[33];
    /* the same buttons while a job runs (presses wait, press_card) and the Update slot after it: the native list keeps
       its focus row over new rows, so a row must not turn into another action under it (Update into Remove) */
    if (!installed(a)) out[n++] = AA_BTN_INSTALL;
    else {                                           /* the same card in Apps and in the store */
        aa_ctl_field(a, a->sel - 1, 1, id, sizeof id);
        if (!aa_ctl_headless(a)) out[n++] = AA_BTN_OPEN;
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
    if (a->from_home) return 1 + (a->card ? 1 : 0) + (a->from_apps && a->mode == AA_MODE_STORE ? 1 : 0);
    return (a->card ? 1 : 0) + (a->from_apps && a->mode == AA_MODE_STORE ? 1 : 0);
}

/* ---- commands ---- */

/* Install / Update for the selected app: tell the account (X-Want) and remember the consent */
static void press_install(AaCtl *a, long now) {
    char id[33];
    if (aa_ctl_field(a, a->sel - 1, 1, id, sizeof id) != 0 || !id[0]) return;
    snprintf(a->want, sizeof a->want, "install %s", id);
    snprintf(a->consent, sizeof a->consent, "%s", id);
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

static void press_tiles(AaCtl *a) {
    int count = aa_ctl_count(a);
    if (a->sel < 0) { a->tab = a->sel + AA_TABS; return; }   /* a tab: shown; the focus stays, the knob goes on down */
    if (a->sel == 0) { press_lead(a); return; }
    if (a->restart && a->sel == count + 1) {         /* the restart tile; never while an install runs */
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
    a->updated_sel = 0;
    if (a->from_apps == 2) { a->mode = back_mode(a); a->from_apps = 0; a->tab = 0; a->sel = a->apps_sel; }
}

static void press_card(AaCtl *a, long now) {
    int b[4], k = aa_ctl_button(a);
    aa_ctl_buttons(a, b);
    if (a->card == AA_CARD_CONNECT || b[k] == AA_BTN_BACK) { card_back(a); return; }
    if (busy(a) || b[k] == AA_BTN_UPDATED) return;   /* one job at a time; the slot of a done update does nothing */
    if (b[k] == AA_BTN_UPDATE) a->updated_sel = a->sel;
    if (b[k] == AA_BTN_INSTALL || b[k] == AA_BTN_UPDATE) { press_install(a, now); a->confirm = 0; return; }
    aa_ctl_field(a, a->sel - 1, 1, a->target, sizeof a->target);
    if (b[k] == AA_BTN_OPEN) { a->action = AA_ACT_OPEN; a->open = 0; a->card = 0; return; }
    if (!a->confirm) { a->confirm = 1; return; }     /* Remove: the label asks once more */
    a->action = AA_ACT_REMOVE;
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
    if (a->sel < low) a->sel = low;
    if (a->sel >= rows) a->sel = rows - 1;
}

static void open_cmd(AaCtl *a, const char *arg) {
    a->open = 1;
    a->card = 0;
    a->updated_sel = 0;
    a->from_apps = 0;
    a->from_home = 0;
    a->hm.edit = a->hm.card = 0;
    a->tab = 0;
    a->home = !strncmp(arg, "home", 4);
    a->mode = a->home ? AA_MODE_HOME : !strncmp(arg, "apps", 4) ? AA_MODE_APPS : AA_MODE_STORE;
    /* the HMI list opens on its first row and turns no higher: the store starts on its first tab, so both are reached */
    a->sel = a->mode == AA_MODE_STORE && aa_ctl_paired(a) ? -AA_TABS : 0;
    snprintf(a->want, sizeof a->want, "catalog");    /* apps mode too: the Update buttons need the latest versions */
    if (!strncmp(arg, "apps @", 6) || !strncmp(arg, "home @", 6)) {   /* the HMI list kept row N (Back from an app) */
        int row = (int)strtol(arg + 6, 0, 10), rows = aa_ctl_rows(a);
        a->sel = row < 0 ? 0 : row < rows ? row : rows - 1;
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
            && !(a->mode == AA_MODE_HOME && a->hm.edit) && !a->from_home) {
            a->open = 0;                             /* the header of the first level: the window goes */
            a->action = a->mode == AA_MODE_STORE ? AA_ACT_SETTINGS : AA_ACT_NONE;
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
        if (sel < 0 && !(a->mode == AA_MODE_STORE && aa_ctl_paired(a))) return;
        if (sel < 0) { a->tab = sel + AA_TABS; a->sel = sel; return; }   /* the knob goes on from the tab */
        a->sel = sel;
        press_tiles(a);
    } else if (!strcmp(cmd, "press")) {
        if (a->mode == AA_MODE_HOME) press_home(a);
        else if (!a->card) press_tiles(a);
        else press_card(a, now);
    }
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
        const char *mine = local_line(a, f[1]);
        char count[8], reason[41], extra[52] = "";
        if (mine && !line_field(mine, 5, count, sizeof count) && count[0] && strcmp(count, "0")) {
            line_field(mine, 6, reason, sizeof reason);
            snprintf(extra, sizeof extra, "\t%s\t%s", count, reason);
        }
        k += snprintf(out + k, n - (size_t)k, "app\t%s\t%s\t%s\t%s\t%s\t%s\t%s%s\n", f[1], f[2], f[3],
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
    static const char *labels[] = {"Install", "Open", "Update", "Remove", "Back", "Updated"};
    int b[4], nb = aa_ctl_buttons(a, b), k = snprintf(out, n, "buttons");
    for (int i = 0; i < nb && k < (int)n; i++) {
        const char *l = labels[b[i]];
        if (b[i] == AA_BTN_REMOVE && a->confirm) l = "Remove: sure?";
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

int aa_ctl_model(const AaCtl *a, char *out, size_t n) {
    if (!a->open) return snprintf(out, n, "quit\n");
    if (a->mode == AA_MODE_HOME) return model_home(a, out, n);
    static const char *views[] = {"list", "card", "connect"};
    int k = model_head(a, out, n);
#define ADD(...) do { if (k < (int)n) k += snprintf(out + k, n - (size_t)k, __VA_ARGS__); } while (0)
    if (k < (int)n) k += model_apps(a, out + k, n - (size_t)k);
    ADD("view\t%s\nsel\t%d\nbutton\t%d\nprogress\t%d\n", views[a->card], a->sel, aa_ctl_button(a), a->progress);
    if (a->mode == AA_MODE_APPS) ADD("mode\tapps\n");
    else if (a->mode == AA_MODE_HOME) ADD("mode\thome\n");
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
