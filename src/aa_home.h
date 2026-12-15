/* aa_home.h - the tiles of the own home screen (T57): which are shown, in what order, at what size. No I/O.
 *
 * deck-qnx keeps one AaHome inside the app screens' state (aa_ctl.h, mode home) and saves it to
 * /var/opt/nbtdeck/home-tiles.txt whenever `dirty` is set. Saved text, one tile per line, in the shown order:
 *   <id> <TAB> on|off <TAB> small|wide|big
 * ids: "@<HMI state>" a stock section (@20 Media ...), "#apps" the Apps manager, else an installed app's folder.
 * aa_home_merge adds what is new (shown, small, at the end) and drops what is gone, so the file never has to be
 * written by hand.
 *
 * Sizes on the screen's grid: small 1x1, wide 2x1, big 2x2 cells; a wide or big tile shows its live line (the
 * weather's temperature, for one) beside the name.
 *
 * Arranging (MENU pressed on Home): every tile is listed, the hidden ones dimmed. A press opens the tile's options
 * (Move, Show / Hide, Size, Done); Move lifts the tile and the knob carries it, a press puts it down. Back steps out:
 * options -> arranging -> Home.
 */
#ifndef AA_HOME_H
#define AA_HOME_H

#include <stddef.h>

#define AA_HOME_MAX 48
#define AA_HOME_INFO 64

enum { AA_SIZE_SMALL, AA_SIZE_WIDE, AA_SIZE_BIG };
enum { AA_EDIT_OFF, AA_EDIT_ARRANGE, AA_EDIT_MOVE };
enum { AA_HBTN_MOVE, AA_HBTN_SHOW, AA_HBTN_SIZE, AA_HBTN_DONE, AA_HBTNS };

typedef struct {
    char id[33], name[48], info[AA_HOME_INFO];   /* info: the live line of a wide or big tile, "" = none */
    int on, size;
} AaHomeTile;

typedef struct {
    AaHomeTile t[AA_HOME_MAX];
    int n;
    int edit, card, button;   /* card: the focused tile's options while arranging; button: AA_HBTN_* */
    int dirty;                /* changed since the last save */
} AaHome;

/* the saved text (format above); unknown lines are skipped */
void aa_home_load(AaHome *h, const char *saved);
/* the tiles there are now, "id <TAB> name" lines in the default order */
void aa_home_merge(AaHome *h, const char *available);
int aa_home_save(const AaHome *h, char *out, size_t n);
void aa_home_info(AaHome *h, const char *id, const char *info);

/* rows: the tiles on the screen (the shown ones; every one while arranging); index of a row into t, -1 = none */
int aa_home_rows(const AaHome *h);
int aa_home_index(const AaHome *h, int row);

/* the knob, a press and Back on row *sel (moving a tile moves *sel with it); 1 = a press asks to open the tile */
void aa_home_ring(AaHome *h, int *sel, int step);
int aa_home_press(AaHome *h, int *sel);
/* Back: 1 when it stayed inside the arranging, 0 when there was nothing to step out of */
int aa_home_back(AaHome *h, int *sel);
/* MENU on Home: arranging starts, or ends when it was on */
void aa_home_toggle_edit(AaHome *h, int *sel);
/* the label of an options button for tile index `tile` ("Hide" / "Show", "Size: wide" ...) */
const char *aa_home_label(const AaHome *h, int tile, int button);
const char *aa_home_size_name(int size);

#endif
