/* aa_ui.h - "Add apps" screen of the App Installer (T42, D13): model and drawing, no I/O.
 *
 * The renderer (addapps.c) reads the model that deck-qnx writes (catalog from the paired nbte.online account)
 * and draws it with aa_draw. Look of the site: dark gradients, blue focus bar, blue primary button, the site's app icons
 * (aa_icons.h, generated from its apps.js; other apps get a letter on a colour picked from the name, as on the site).
 *
 * Model text, one item per line, fields split by TAB:
 *   account <name shown in the header>          (empty / missing: "not paired" screen)
 *   link wait|offline     (no answer from nbte.online yet: the first tile is Settings, the text says why)
 *   app <id> <name> <summary> <installed version or -> <latest version> [<good> <bad> [<count> <reason>]]
 *   view list|card|connect   sel <n>     button <n>   (the focused card button)
 *                         (sel 0 = the first tile; the apps from 1; restart after them; -2/-1 = a focused tab)
 *   mode apps|home        (the manager: installed apps, the first tile opens the store; home: the own main menu,
 *                         the stock sections "@<state>" first; else the store)
 *   tabs <name> <name>    tab <n>     (the store's tabs in the header and the shown one)
 *   buttons <label>...    (the card's buttons, left to right; the first is the blue one unless it is Back)
 *   code <XXXX-XXXX> <seconds left>        (the Connect card)
 *   layout grid|list      (the apps as a grid of icon tiles, the default, or as the plain list: deck.conf addapps_view)
 *   status <text>         progress <0..100, -1 = none>        error <text>
 *   restart <1|2>         (the list's last row is "Restart iDrive now"; 2 = pressed, restarting)
 */
#ifndef AA_UI_H
#define AA_UI_H

#include "nbte_ttf.h"

#define AA_MAX_APPS 40

typedef struct {
    char id[32], name[96], summary[400], installed[24], latest[24];   /* bytes: Cyrillic takes 2 a letter */
    int good, bad;                                         /* the site's ratings, 0 0 = none */
    int attention;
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
    int apps_mode, ntabs, tab, nbuttons;                     /* apps_mode: 1 apps, 2 home */
    char tabs[AA_MAX_TABS][24], buttons[AA_MAX_BUTTONS][24];
} AaModel;

/* what a touch at a canvas point hits (aa_hit) */
enum { AA_HIT_NONE, AA_HIT_TILE, AA_HIT_BUTTON, AA_HIT_BACK };

enum { AA_NOT_INSTALLED, AA_INSTALLED, AA_UPDATE };

void aa_parse(AaModel *m, const char *text);
int aa_badge_count(const AaApp *a);
int aa_state(const AaApp *a);
/* Rows that fit the list at this canvas height (the list scrolls to keep sel visible). */
int aa_rows_visible(int height);
/* The grid: tiles per row at this canvas size, and rows that fit (it scrolls by rows to keep sel visible). */
int aa_grid_cols(int width, int height);
int aa_grid_rows(int height);
void aa_draw(NbteCanvas *c, NbteFont *font, const AaModel *m);
/* The target under canvas point x, y as aa_draw lays it out: AA_HIT_TILE with the row in *index (a tab: -2/-1),
 * AA_HIT_BUTTON with the card button, AA_HIT_BACK for the header title (Back), else AA_HIT_NONE. */
int aa_hit(const NbteCanvas *c, const AaModel *m, int x, int y, int *index);

#endif
