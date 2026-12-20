/* aa_ui.h - "Add apps" screen of the App Installer (T42, D13): model and drawing, no I/O.
 *
 * The renderer (addapps.c) reads the model that deck-qnx writes (catalog from the paired nbte.online account)
 * and draws it with aa_draw. Look of the site: dark gradients, blue focus bar, blue primary button, the site's app icons
 * (aa_icons.h, generated from its apps.js; other apps get a letter on a colour picked from the name, as on the site).
 *
 * The model text and its parsed form are in aa_model.h.
 */
#ifndef AA_UI_H
#define AA_UI_H

#include "nbte_ttf.h"
#include "aa_model.h"

/* what a touch at a canvas point hits (aa_hit) */
enum { AA_HIT_NONE, AA_HIT_TILE, AA_HIT_BUTTON, AA_HIT_BACK };

/* Rows that fit the list at this canvas height (the list scrolls to keep sel visible). */
int aa_rows_visible(int height);
/* The grid: tiles per row at this canvas size, and rows that fit (it scrolls by rows to keep sel visible). */
int aa_grid_cols(int width, int height);
int aa_grid_rows(int height);
void aa_draw(NbteCanvas *c, NbteFont *font, const AaModel *m);
/* The picture of ImageID image (aa_icon_image) in an s x s square at x, y; 0 when there is no such icon. */
int aa_draw_icon_image(NbteCanvas *c, int x, int y, int s, int image);
/* The target under canvas point x, y as aa_draw lays it out: AA_HIT_TILE with the row in *index (a tab: -2/-1),
 * AA_HIT_BUTTON with the card button, AA_HIT_BACK for the header title (Back), else AA_HIT_NONE. */
int aa_hit(const NbteCanvas *c, const AaModel *m, int x, int y, int *index);

#endif
