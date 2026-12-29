/* aa_ctl.h - the app screens' state inside deck-qnx (T42, D13): no I/O, host-testable.
 *
 * One window, two modes:
 *   store  "Add apps" (App Installer): the account's catalog in two tabs, "nbte" (ours) and "Community"; a card per
 *          app with Install / Update / Reinstall and Back.
 *   apps   "Apps" (the app manager, opened by the Apps plugin): the apps installed on this unit (deck-qnx scans the
 *          plugins folder, aa_ctl_local); a card per app with Open, Update (when the catalog has a newer one), Remove
 *          (pressed twice) and Back. Its first tile "App Installer" turns the window into the store; Back returns.
 *   home   the own main menu (T57, "aa open home"): the stock sections as tiles (ids "@<state>": a press asks the
 *          plugin to open that HMI state, action OPEN with target "@20"), then the installed apps as in apps mode.
 *
 * deck-qnx owns this state; a plugin only forwards the controller ("aa open
 * [apps|home|running] | close | back | ring N | press")
 * and the renderer (addapps-qnx) only draws the model text aa_ctl_model writes (format in aa_model.h).
 * Touch: the renderer hit-tests a tap against what it drew and deck-qnx turns it into "tap N" (tile N, tabs -2 / -1),
 * "tapb K" (card button K), "tapback" (the header) or nothing at all, in place of the press the HMI list made of it.
 *
 * The catalog comes from the paired nbte.online account (NDK CATALOG, chunks of "offset u32 | total u32 | bytes"):
 *   account <TAB> <header text>
 *   app <TAB> id <TAB> name <TAB> summary <TAB> installed or - <TAB> latest [<TAB> tab <TAB> good <TAB> bad]
 *          tab: "c" = Community, anything else = ours; good / bad: the site's reviews (thumbs up / down)
 * The car asks for things in the sync header X-Want (aa_ctl_want): "catalog" or "install <id>"; Install pressed
 * here is the owner's consent for that one app, so the matching install request from the account is approved without
 * a second Approve (aa_ctl_consents), within AA_CONSENT_S. A Community app may need more than one package (NBT Manager
 * first): its consent covers up to AA_CONSENT_MAX installs from the account in that time.
 * Installs from here never restart the head unit on their own: after the first one the list gets a last row
 * "Restart iDrive now" (restart 1), and pressing it sets restart 2 for deck-qnx to run its restart command once.
 * Apps' "Running" row (mode RUNNING) lists the apps with a program in memory (aa_ctl_running); a press asks once
 * more, the second one stops the app (action STOP).
 * The store's first tile is Connect (no account yet: action PAIR, the Connect card shows the web code) or Settings
 * (action SETTINGS: the window closes, the App Installer's main screen comes up); Settings too while the site has
 * not answered yet (the model then says "link wait" or "link offline").
 */
#ifndef AA_CTL_H
#define AA_CTL_H

#include <stddef.h>
#include <stdint.h>
#include "aa_home.h"

#define AA_CAT_CAP 8192
#define AA_LOCAL_CAP 8192
#define AA_CONSENT_S 600
#define AA_CONSENT_MAX 3
#define AA_TABS 2
#define AA_RUN_CAP 1536

enum { AA_CARD_NONE, AA_CARD_APP, AA_CARD_CONNECT };   /* card: the apps, one app's card, the Connect card */
enum { AA_MODE_STORE, AA_MODE_APPS, AA_MODE_HOME, AA_MODE_RUNNING };   /* home: the own main menu (T57), see aa_ctl.c */
/* action: for deck-qnx to do once, then set back to 0; OPEN / REMOVE name their app in target */
enum { AA_ACT_NONE, AA_ACT_PAIR, AA_ACT_SETTINGS, AA_ACT_OPEN, AA_ACT_REMOVE, AA_ACT_STOP };
/* card buttons */
/* AA_BTN_UPDATED, AA_BTN_INSTALLED: the Update / Install slot after its job, until the card closes; a press on it
 * does nothing */
enum { AA_BTN_INSTALL, AA_BTN_OPEN, AA_BTN_UPDATE, AA_BTN_REMOVE, AA_BTN_BACK, AA_BTN_UPDATED, AA_BTN_INSTALLED };
/* button: the last one (Back) whatever the buttons are by then (an install ends before the app shows installed) */
#define AA_BUTTON_LAST 99
/* target of action OPEN that means the store page with tiles, not an app */
#define AA_GRID "@grid"

typedef struct {
    int open, card, sel, button, progress;   /* sel 0 = the first tile, apps from 1, tabs -2 / -1 (store);
                                              * button: index into aa_ctl_buttons; progress -1 = none */
    int mode, from_apps, tab, confirm;       /* confirm: Remove was pressed once on this card */
    int updated_sel;                         /* the app (sel) whose card had Update pressed: its slot stays */
    int installed_sel;                       /* the same for Install */
    int apps_sel;                            /* the Apps row a store card opened from: Back returns to it */
    int action;
    char target[33];                         /* the app of action OPEN / REMOVE */
    char code[16];                           /* the Connect card: the web code deck-qnx shows, "" = none yet */
    int code_s;                              /* seconds the code is still good for */
    char status[240], error[240];
    char note[320];                          /* a headless app's card: deck-qnx's line about it, "" = none */
    char cat[AA_CAT_CAP];                    /* the last complete catalog */
    char incoming[AA_CAT_CAP];
    uint32_t incoming_total;
    char local[AA_LOCAL_CAP];                /* apps mode: what is installed, as catalog "app" lines (aa_ctl_local) */
    char want[48];                           /* for the next sync, "" = nothing */
    char consent[33];                        /* app the owner pressed Install for, "" = none */
    long consent_until;
    char job[33];                            /* app of the last Install / Update press: its button shows the percent */
    int consent_left;                        /* installs the consent still covers */
    int restart;                             /* 0 nothing installed yet, 1 the restart row is offered, 2 pressed */
    int list_layout;                         /* the plain list instead of the icon grid (deck.conf addapps_view=list) */
    int online;                              /* deck-qnx: the sync with nbte.online works (before any catalog) */
    int home;                                /* opened as the home screen: Back from the store returns to it */
    int themes;                              /* opened by the Themes app: the store with only the theme packages */
    int from_grid;                           /* the store card was opened from the tiles page: Back asks for it */
    int from_home;                           /* Apps opened from Home's "#apps" tile: Back returns to Home */
    char running[AA_RUN_CAP];                /* mode RUNNING: "app <TAB> KB <TAB> percent" lines (aa_procs_lines) */
    char stopping[33];                       /* the running app whose row was pressed once: its row asks */
    int free_mb;                             /* the unit's free memory, 0 = not known */
    AaHome hm;                               /* Home's tiles (aa_home.h); deck-qnx loads and saves them */
} AaCtl;

void aa_ctl_init(AaCtl *a);
/* One CATALOG chunk; 1 when the catalog is complete (and now shown), 0 while more is due, -1 on a bad chunk. */
int aa_ctl_catalog(AaCtl *a, uint32_t offset, uint32_t total, const uint8_t *data, unsigned n);
/* The installed apps for apps mode: lines "app <TAB> id <TAB> name <TAB> - <TAB> version [TAB count TAB reason]"
 * Summary and latest come from the catalog when it names the app. */
void aa_ctl_local(AaCtl *a, const char *lines);
/* 1 for the apps Apps never lists as a row: Apps itself and App Installer */
int aa_ctl_hidden_in_apps(const char *id);
/* updates available for the installed apps, -1 before the catalog came */
int aa_ctl_updates(const AaCtl *a);
/* The catalog as JSON for the store page with tiles (res/store.html): paired, known, online, restart, language,
 * status, error, progress and apps. No account name and no key in it. Returns the length, -1 when out is too small. */
int aa_ctl_store_json(const AaCtl *a, const char *language, char *out, size_t cap);
/* A screen command without the "aa " prefix: open [apps[:ID]|store:ID|home|running] | close | back | ring N | press |
 * tap N |
 * tapb K | tapback.
 * now: monotonic seconds. */
void aa_ctl_command(AaCtl *a, const char *cmd, long now);
/* 1 when an install request for this app may run without a second Approve: Install was pressed for it within
 * AA_CONSENT_S (one install per press; a Community app's press covers its other packages too). */
int aa_ctl_consents(AaCtl *a, const char *app, long now);

/* Data of the install the press asked for is arriving: its consent lasts AA_CONSENT_S from now. A big package over a
 * slow link takes longer than that, and asked for Approve at the end. An expired consent does not come back. */
void aa_ctl_renew(AaCtl *a, long now);
/* 1 when the id is a Community app's (not one of ours: its packages have other names) */
int aa_ctl_community(const char *id);
/* Rows of the shown list: the first tile, the apps of the shown tab / mode, then "Running" (apps mode) and
 * the restart row when offered. */
int aa_ctl_rows(const AaCtl *a);
/* the name the screens show for an installed app, its id when it has none */
void aa_ctl_name(const AaCtl *a, const char *id, char *out, size_t n);
/* The apps running now, for mode RUNNING; those that are not installed (no name in the local lines) are left out. */
void aa_ctl_running(AaCtl *a, const char *lines, int free_mb);
/* Home's possible tiles now, "id <TAB> name" lines for aa_home_merge: the stock sections, Apps, the installed apps */
int aa_ctl_home_available(const AaCtl *a, char *out, size_t n);
/* 1 when the catalog names an account (the car is paired with one). */
int aa_ctl_paired(const AaCtl *a);
/* 1 once the site has answered: a catalog, or "no owner" (aa_ctl_no_owner). Until then the first tile is Settings. */
int aa_ctl_known(const AaCtl *a);
/* The site said the car has no account (sync reply header X-Owner: 0): an empty catalog, the first tile Connect. */
void aa_ctl_no_owner(AaCtl *a);
/* Number of apps shown; field i of shown app row (1 id, 2 name, 3 summary, 4 installed, 5 latest, 6 tab, 7 good,
 * 8 bad) into out; -1 when there is no such row or field. */
int aa_ctl_count(const AaCtl *a);
int aa_ctl_field(const AaCtl *a, int row, int field, char *out, size_t n);
/* The card's buttons (AA_BTN_*), in order; returns how many. */
int aa_ctl_buttons(const AaCtl *a, int *out);
/* the selected app has no screen (headless=yes): its tile shows its card, no Open */
int aa_ctl_headless(const AaCtl *a);
/* The app just installed works without a restart: Open takes the Installed slot. An app without a screen keeps
 * Installed there, else Remove would slide under the focus. */
void aa_ctl_ready(AaCtl *a);
/* The focused button: an index into aa_ctl_buttons, AA_BUTTON_LAST and other values out of range clamped. */
int aa_ctl_button(const AaCtl *a);
/* How deep the window is, for the plugin's HMI states: 0 the tiles, 1 a card or the store opened from apps, 2 both. */
int aa_ctl_level(const AaCtl *a);
/* The model text for the renderer (aa_ui.h format); "quit" when the screen is closed. */
int aa_ctl_model(const AaCtl *a, char *out, size_t n);

#endif
