/* addapps.c - "Add apps" renderer (addapps-qnx): own QNX Screen window over the HMI (D12 level 3, D13).
 *
 *   addapps-qnx [--owner PID] [WIDTH HEIGHT [X Y]]        default the display's size (else 1440x540) at 0,0
 *
 * The window is shown in place of the HMI through nbte_overlay (LayerManagerControl, surface 256 hidden) and the
 * HMI comes back when the model says "hide" or "quit", when the owner (deck-qnx) is gone, on SIGTERM, and through
 * the overlay's guard process when this one dies any other way. The HMI keeps the controller meanwhile: the plugin
 * turns it into the model deck-qnx writes. As a safety net, a model that has not changed for IDLE_GIVE_BACK_S with
 * no install running gives the HMI back too (in case the controller does not reach a hidden HMI); the next change
 * shows the window again.
 * Draws through the SDK (nbte_screen, nbte_ttf, nbte_draw). Draws aa_ui from the model file deck-qnx writes (MODEL_PATH, see aa_model.h) and draws again when its bytes change.
 * Touch: the HMI keeps every touch and turns a tap into its hidden list's select + press, which lose the column
 * of a tile. So this process also reads the touch reports (nbte_touch, read-only) and writes what lies under the
 * finger to TAP_PATH as "<seq> <time> <command>" (tap N | tapb K | tapback | none); deck-qnx uses it for the press
 * that follows, or on its own when none follows (the header). A finger dragged up or down writes "ring N" instead
 * (a row per row height): deck-qnx scrolls at once, as with the knob. A touch also shows a window the idle net gave back.
 * It has no network and no install logic: the catalog and the installs belong to deck-qnx and the paired account.
 * A line "hide" in the model hides the window, "quit" ends the process. The font is the unit's own UI font, read
 * at start (nothing of it is shipped); without it the built-in bitmap font is used.
 */
#include "qnxmini.h"
#include "aa_ui.h"
#include "aa_lang.h"
#include "nbte_screen.h"
#include "nbte_overlay.h"
#include "nbte_touch.h"

#define MODEL_PATH "/dev/shmem/addapps.txt"
#define MODEL_MAX 16384
#define TAP_PATH "/dev/shmem/nbtdeck/aa_tap"
#define IDLE_GIVE_BACK_S 90   /* no change this long and no install running: the HMI comes back (see main) */

static const char *const FONTS[] = {
    "/opt/hmi/ID5/data/ro/common/font/BMWTARG.ttf",
    "/fs/sda0/opt/hmi/ID5/data/ro/common/font/BMWTARG.ttf",
};

static int read_file(const char *path, char *buf, int cap) {
    int fd = open(path, O_RDONLY), n = 0, r;
    if (fd < 0) return -1;
    while (n < cap - 1 && (r = (int)read(fd, buf + n, (size_t)(cap - 1 - n))) > 0) n += r;
    close(fd);
    buf[n] = 0;
    return n;
}

static int load_font(NbteFont *font) {
    for (unsigned i = 0; i < sizeof FONTS / sizeof FONTS[0]; i++) {
        int fd = open(FONTS[i], O_RDONLY);
        if (fd < 0) continue;
        off_t len = lseek(fd, 0, 2);
        lseek(fd, 0, 0);
        uint8_t *data = len > 0 ? malloc((size_t)len) : 0, *cache = malloc(1 << 20);
        int n = 0, r;
        while (data && n < len && (r = (int)read(fd, data + n, (size_t)(len - n))) > 0) n += r;
        close(fd);
        if (data && cache && n == len && nbte_ttf_init(font, data, (uint32_t)len, cache, 1 << 20) == 0) {
            printf("addapps: font %s\n", FONTS[i]);
            return 0;
        }
        free(data);
        free(cache);
    }
    printf("addapps: no font, bitmap text\n");
    return -1;
}

static int has_line(const char *text, const char *word) {
    int n = (int)strlen(word);
    for (const char *p = text; *p;) {
        if (!strncmp(p, word, (size_t)n) && (p[n] == '\n' || !p[n])) return 1;
        while (*p && *p != '\n') p++;
        if (*p) p++;
    }
    return 0;
}

static int number(const char *s) {
    int v = 0;
    for (; *s >= '0' && *s <= '9'; s++) v = v * 10 + (*s - '0');
    return v;
}

/* one line for deck-qnx in aa_tap: "<seq> <time> <command>"; /dev/shmem refuses rename on the unit, so a failed
 * rename falls back to one short write (as deck-qnx's write_atomic) */
static void write_tap_line(const char *command) {
    /* every renderer starts a new range: deck-qnx keeps the last seq it used across renderers, and a new one
     * counting from 1 again had its first touch taken for an old one (the HMI's press then hit the focused tile) */
    static unsigned seq;
    if (!seq) seq = (unsigned)(getpid() % 200000) * 10000u;
    char line[64];
    int k = snprintf(line, sizeof line, "%u %ld %s\n", ++seq, (long)time(0), command);
    int fd = open(TAP_PATH ".tmp", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) {
        int ok = write(fd, line, (size_t)k) == k;
        close(fd);
        if (ok && rename(TAP_PATH ".tmp", TAP_PATH) == 0) return;
        unlink(TAP_PATH ".tmp");
    }
    fd = open(TAP_PATH, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return;
    write(fd, line, (size_t)k);
    close(fd);
}

/* where LayerManager shows the HMI (x y w h on the screen); a panel touch goes back to canvas pixels through it */
static int g_place[4];

static void panel_to_canvas(const NbteCanvas *c, int *x, int *y) {
    if (g_place[2] <= 0 || g_place[3] <= 0) return;
    *x = (*x - g_place[0]) * c->w / g_place[2];
    *y = (*y - g_place[1]) * c->h / g_place[3];
}

/* a finger came down at panel x, y: tell deck-qnx what it touched (the HMI's press follows) */
static void write_tap(const NbteCanvas *c, const AaModel *m, int x, int y, const int *pos) {
    char command[32];
    panel_to_canvas(c, &x, &y);
    int index, hit = aa_hit(c, m, x - pos[2], y - pos[3], &index);
    if (hit == AA_HIT_TILE) snprintf(command, sizeof command, "tap %d", index);
    else if (hit == AA_HIT_BUTTON) snprintf(command, sizeof command, "tapb %d", index);
    else if (hit == AA_HIT_BACK) snprintf(command, sizeof command, "tapback");
    else snprintf(command, sizeof command, "none");
    write_tap_line(command);
}

/* A finger dragged up or down the list (a touch screen has no knob to scroll with): one "ring" of a row per row
 * height it moved, the way the knob scrolls, so the focus and the scroll stay one thing. The line replaces the
 * finger's tap, so a swipe opens nothing. The card has no list to scroll. */
static void swipe_scroll(const NbteCanvas *c, const AaModel *m, int start_y, int y, int *done_rows) {
    if (m->card) return;
    int row_h = m->list ? (c->h - c->h * 104 / 540) / aa_rows_visible(c->h) : c->h * 216 / 540;
    int rows = (start_y - y) / (row_h > 0 ? row_h : 1);
    if (rows == *done_rows) return;
    int step = m->list ? 1 : aa_grid_cols(c->w, c->h);
    char command[32];
    snprintf(command, sizeof command, "ring %d", (rows - *done_rows) * step);
    *done_rows = rows;
    write_tap_line(command);
}

static volatile int g_stop;
static void on_term(int sig) { (void)sig; g_stop = 1; }

/* shows the window in place of the HMI or gives the HMI back; a failed show leaves the HMI as it was */
static void set_shown(NbteScreen *screen, NbteOverlay *overlay, int ready, int on) {
    nbte_screen_visible(screen, on);
    if (!ready) return;
    if (on) nbte_overlay_show(overlay);
    else nbte_overlay_restore(overlay);
}

/* 1 when a finger came down or moved. A window the idle net gave back comes again first (the model did not say
 * "hide"), so the touch lands on it and not on the blank HMI list under it. */
static int poll_touch(NbteTouch *touch, NbteScreen *screen, NbteOverlay *overlay, int ready, const AaModel *m,
                      const char *text, const int *pos) {
    static int start_y, done_rows, pressed;
    NbteTouchEvent ev[8];
    int n = nbte_touch_poll(touch, ev, 8), active = 0;
    for (int i = 0; i < n; i++) {
        if (ev[i].state == NBTE_TOUCH_UP) { pressed = 0; continue; }
        if (ev[i].state == NBTE_TOUCH_MOVE) {
            if (pressed && screen->visible) swipe_scroll(&screen->canvas, m, start_y, ev[i].y, &done_rows);
            active = 1;
            continue;
        }
        if (!screen->visible && text[0] && !has_line(text, "hide")) set_shown(screen, overlay, ready, 1);
        if (screen->visible) write_tap(&screen->canvas, m, ev[i].x, ev[i].y, pos);
        start_y = ev[i].y, done_rows = 0, pressed = 1, active = 1;
    }
    return active;
}

int main(int argc, char **argv) {
    if (nbte_overlay_guard_main(argc, argv)) return 0;
    int owner = 0, pos[4] = {1440, 540, 0, 0}, npos = 0;
    for (int i = 1; i < argc; i++)
        if (!strcmp(argv[i], "--owner") && i + 1 < argc) owner = number(argv[++i]);
        else if (npos < 4) pos[npos++] = number(argv[i]);
    static NbteFont font;
    static AaModel model;
    static char text[MODEL_MAX], last[MODEL_MAX];
    static NbteScreen screen;
    static NbteOverlay overlay;
    if (npos == 0) {                 /* the HMI's own size (1280x480 on some cars) and where it is on the screen */
        if (nbte_overlay_hmi_geometry(&pos[0], &pos[1], g_place) == 0)
            printf("addapps: HMI surface %dx%d at %d,%d %dx%d\n", pos[0], pos[1], g_place[0], g_place[1],
                   g_place[2], g_place[3]);
        else if (nbte_screen_display_size(&pos[0], &pos[1]) == 0)
            printf("addapps: display %dx%d\n", pos[0], pos[1]);
    }
    if (nbte_screen_open_as(&screen, pos[0], pos[1], pos[2], pos[3], NBTE_OVERLAY_SURFACE)) return 1;
    int ready = nbte_overlay_open(&overlay, NBTE_OVERLAY_SURFACE, pos[0], pos[1], argv[0]) == 0;
    signal(15, on_term);
    NbteFont *fp = load_font(&font) == 0 ? &font : 0;
    static NbteTouch touch;
    printf("addapps: touch %s\n", nbte_touch_open(&touch) == 0 ? "on" : "off (no BPF)");
    printf("addapps: window %dx%d, owner %d\n", pos[0], pos[1], owner);
    long changed = (long)time(0);
    aa_lang_load();
    for (int first = 1, turn = 0; !g_stop && !(owner > 0 && kill(owner, 0) != 0); usleep(20000)) {
        if (poll_touch(&touch, &screen, &overlay, ready, &model, last, pos)) changed = (long)time(0);
        if (read_file(MODEL_PATH, text, MODEL_MAX) < 0) text[0] = 0;
        int idle = (long)time(0) - changed > IDLE_GIVE_BACK_S && (model.progress < 0 || model.progress >= 100);
        if (idle && screen.visible) set_shown(&screen, &overlay, ready, 0);
        int lang = ++turn % 50 == 0 && aa_lang_load();   /* the HMI language, once a second */
        if (!first && !lang && !strcmp(text, last)) continue;
        memcpy(last, text, sizeof text);
        changed = (long)time(0);
        if (has_line(text, "quit")) break;
        aa_parse(&model, text);
        aa_draw(&screen.canvas, fp, &model);
        nbte_screen_present(&screen);
        int show = !has_line(text, "hide");
        if (first || show != screen.visible) set_shown(&screen, &overlay, ready, show);
        first = 0;
    }
    set_shown(&screen, &overlay, ready, 0);
    nbte_touch_close(&touch);
    printf("addapps: quit\n");
    return 0;
}
