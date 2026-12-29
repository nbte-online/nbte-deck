/* aa_model.h - the app screens' model text as deck-qnx writes it, parsed; no drawing, no I/O (T42, D13).
 *
 * Two views read it: the renderer addapps-qnx (aa_ui.c) draws it over the HMI, and the Deck plugin fills the HMI's
 * own lists with it when deck.conf says addapps_view=native (aa_native.hpp). The texts here are English; pass them
 * through aa_tr (aa_lang.h) before showing them.
 *
 * Model text, one item per line, fields split by TAB:
 *   account <name shown in the header>          (empty / missing: "not paired" screen)
 *   link wait|offline     (no answer from nbte.online yet: the first tile is Settings, the text says why)
 *   app <id> <name> <summary> <installed version or -> <latest version> [<good> <bad> [<count> <reason>]]
 *   view list|card|connect   sel <n>     button <n>   (the focused card button)
 *                         (sel 0 = the first tile; the apps from 1; restart after them; -2/-1 = a focused tab)
 *   mode apps|home|running  (the manager: installed apps, the first tile opens the store; home: the own main menu,
 *                         the stock sections "@<state>" first; else the store)
 *   tabs <name> <name>    tab <n>     (the store's tabs in the header and the shown one)
 *   buttons <label>...    (the card's buttons, left to right; the first is the blue one unless it is Back)
 *   code <XXXX-XXXX> <seconds left>        (the Connect card)
 *   layout grid|list      (the apps as a grid of icon tiles, the default, or as the plain list: deck.conf addapps_view)
 *   status <text>         progress <0..100, -1 = none>        error <text>
 *   restart <1|2>         (the list's last row is "Restart iDrive now"; 2 = pressed, restarting)
 *   run <id> <name> <KB> <percent> <state>   (mode running: an app in memory, parsed into apps[]; state 0 a press asks
 *                         to stop it, 1 asked: the next one stops it, 2 stays)      free <MB>  (free memory, 0 unknown)
 *   htile <id> <name> <size> <on> <info>   (Home, mode home: one tile a line, parsed into apps[]: on 0 = hidden,
 *                         info = summary)       edit <0|1|2>  (Home: 1 arranging, 2 a tile carried by the knob)
 */
#ifndef AA_MODEL_H
#define AA_MODEL_H

#ifdef __cplusplus
extern "C" {
#endif

#define AA_MAX_APPS 40

typedef struct {
    char id[32], name[96], summary[400], installed[24], latest[24];   /* bytes: Cyrillic takes 2 a letter */
    int good, bad;                                         /* the site's ratings, 0 0 = none */
    int run_kb, run_percent, run_state;     /* a running app: memory, CPU load (-1 not known yet), the line's state */
    int attention;
    int hidden;                                            /* Home: a tile the owner hid (shown while arranging) */
    char reason[41];
} AaApp;

#define AA_MAX_TABS 2
#define AA_MAX_BUTTONS 4

typedef struct {
    char account[64], status[240], error[240], code[16];   /* code: the Connect card's web code */
    char note[320];                                       /* a headless app's card: what deck-qnx says about it */
    char link[12];                                         /* "wait" | "offline" before the site answered, "" after */
    AaApp apps[AA_MAX_APPS];
    int napps, card, sel, button, progress, restart, list;   /* list: the plain list instead of the grid */
    int code_s;                                              /* seconds the code is still good for */
    int free_mb;                                            /* running: the unit's free memory */
    int apps_mode, ntabs, tab, nbuttons;                     /* apps_mode: AA_LIST_* */
    int themes;                                              /* the store shows only themes, for the Themes app */
    int edit;                                                /* Home: 1 arranging, 2 moving a tile */
    char tabs[AA_MAX_TABS][24], buttons[AA_MAX_BUTTONS][24];
} AaModel;

enum { AA_LIST_STORE, AA_LIST_APPS, AA_LIST_HOME, AA_LIST_RUNNING };
enum { AA_NOT_INSTALLED, AA_INSTALLED, AA_UPDATE };

void aa_parse(AaModel *m, const char *text);
int aa_badge_count(const AaApp *a);
/* rows of the list: first tile, apps, "Running" (apps mode), restart; the row of the last two, -1 when not there */
int aa_rows_total(const AaModel *m);
int aa_running_row(const AaModel *m);
int aa_restart_row(const AaModel *m);
/* a running app's row: "Weather  -  0.2 MB  1%", or the question whether to stop it */
void aa_run_line(const AaApp *a, char *out, int cap);
int aa_state(const AaApp *a);
/* the first tile: Connect while the site says the car has no account, else Settings (store) / App Installer (apps) */
int aa_connect_lead(const AaModel *m);
const char *aa_lead_name(const AaModel *m);
const char *aa_lead_note(const AaModel *m);
/* the store with tabs keeps Settings as a gear in its header, not as a tile */
int aa_lead_up(const AaModel *m);
const char *aa_title(const AaModel *m);
/* what the screen says when it has no app to show */
const char *aa_empty_text(const AaModel *m);
/* a card's button k as the renderer labels it: the model's buttons, else Install / Update and Back */
int aa_button_count(const AaModel *m);
const char *aa_button_label(const AaModel *m, int k);
/* its text in the owner's language ("Updating 15%": the word is translated, the number stays); a static buffer */
const char *aa_button_text(const AaModel *m, int k);

/* The screen as rows of the HMI's own lists (addapps_view=native): one text per row and what a press on it sends to
 * deck-qnx. The list level: tabs, the first tile, the apps, the restart row. A card: name and state, what is going on,
 * the buttons, then the summary in lines. Home: a row a tile ("aa tap R" opens it, or while moving puts the carried
 * tile there), its card the tile's name and the options. Texts are translated (aa_tr), each at most AA_ROW_TEXT - 1
 * bytes. */
enum { AA_ROW_INFO, AA_ROW_TAP, AA_ROW_BUTTON };   /* press: nothing | "aa tap <arg>" | "aa tapb <arg>" */
enum { AA_MAX_ROWS = 64, AA_ROW_TEXT = 120 };
typedef struct {
    char text[AA_ROW_TEXT];
    int kind, arg;
    int image;          /* ImageID in Deck_ALL_Images.zip shown before the text, 0 = none */
} AaRow;
/* Deck_ALL_Images.zip holds the site's icons (aa_icons.h) as AA_ICON_PX px PNGs, <ImageID>.png with ImageID = the
 * icon's index in AA_ICONS + 1. The ImageDB is fixed at build time: an app without an icon of its own gets the store's.
 * aa_icon_image -> the ImageID of icon id; aa_lead_icon -> the icon id of the first tile (Settings, connect, store). */
enum { AA_ICON_PX = 48 };
int aa_icon_image(const char *id);
const char *aa_lead_icon(const AaModel *m);
/* -> the number of rows written, at most cap */
int aa_native_rows(const AaModel *m, AaRow *rows, int cap);
/* the row a list should have the focus on: the model's sel (or focused button) mapped to a row index */
int aa_native_focus(const AaModel *m, const AaRow *rows, int n);

#ifdef __cplusplus
}
#endif

#endif
