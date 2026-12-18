/* aa_ui.c - see aa_ui.h. Sizes are in units of the canvas height / 540 (the emulator's 1440x540 screen). */
#include "aa_ui.h"
#include "aa_icons.h"
#include "aa_version.h"
#include "aa_lang.h"

#ifdef QNX_TARGET
#include "qnxmini.h"
#else
#include <string.h>
#include <stdio.h>
#endif

/* site palette (cloud/web-src/src/style.css) */
#define C_TEXT NBTE_RGB(242, 242, 242)
#define C_MUTED NBTE_RGB(185, 178, 164)
#define C_LINE NBTE_RGB(74, 77, 82)
#define C_BLUE NBTE_RGB(43, 149, 255)
#define C_LINK NBTE_RGB(127, 191, 255)
#define C_OK NBTE_RGB(127, 207, 162)
#define C_WARN NBTE_RGB(227, 169, 72)
#define C_ERR NBTE_RGB(242, 139, 130)

static int U(const NbteCanvas *c, int v) { return v * c->h / 540; }

/* ---- model ---- */

static const char *field(const char *p, char *out, int cap) {   /* copies up to TAB / newline, returns past it */
    int n = 0;
    while (*p && *p != '\t' && *p != '\n') { if (n < cap - 1) out[n++] = *p; p++; }
    out[n] = 0;
    return *p == '\t' ? p + 1 : p;
}

static int to_int(const char *s) {
    int neg = *s == '-', v = 0;
    if (neg) s++;
    while (*s >= '0' && *s <= '9') v = v * 10 + (*s++ - '0');
    return neg ? -v : v;
}

void aa_parse(AaModel *m, const char *text) {
    memset(m, 0, sizeof *m);
    m->progress = -1;
    char key[16], val[24];
    for (const char *p = text; *p;) {
        p = field(p, key, sizeof key);
        if (!strcmp(key, "app") && m->napps < AA_MAX_APPS) {
            AaApp *a = &m->apps[m->napps++];
            p = field(p, a->id, sizeof a->id);
            p = field(p, a->name, sizeof a->name);
            p = field(p, a->summary, sizeof a->summary);
            p = field(p, a->installed, sizeof a->installed);
            p = field(p, a->latest, sizeof a->latest);
            p = field(p, val, sizeof val);
            a->good = to_int(val);
            p = field(p, val, sizeof val);
            a->bad = to_int(val);
            p = field(p, val, sizeof val);
            if (val[0] >= '1' && val[0] <= '9' && (!val[1] || (val[1] >= '0' && val[1] <= '9' && !val[2])))
                a->attention = to_int(val);
            if (a->attention) p = field(p, a->reason, sizeof a->reason);
        } else if (!strcmp(key, "tabs")) {
            for (m->ntabs = 0; m->ntabs < AA_MAX_TABS && *p && *p != '\n'; m->ntabs++)
                p = field(p, m->tabs[m->ntabs], sizeof m->tabs[0]);
        } else if (!strcmp(key, "buttons")) {
            for (m->nbuttons = 0; m->nbuttons < AA_MAX_BUTTONS && *p && *p != '\n'; m->nbuttons++)
                p = field(p, m->buttons[m->nbuttons], sizeof m->buttons[0]);
        } else if (!strcmp(key, "account")) p = field(p, m->account, sizeof m->account);
        else if (!strcmp(key, "link")) p = field(p, m->link, sizeof m->link);
        else if (!strcmp(key, "status")) p = field(p, m->status, sizeof m->status);
        else if (!strcmp(key, "note")) p = field(p, m->note, sizeof m->note);
        else if (!strcmp(key, "error")) p = field(p, m->error, sizeof m->error);
        else if (!strcmp(key, "code")) {
            p = field(p, m->code, sizeof m->code);
            p = field(p, val, sizeof val);
            m->code_s = to_int(val);
        }
        else {
            p = field(p, val, sizeof val);
            if (!strcmp(key, "view")) m->card = !strcmp(val, "card") ? 1 : !strcmp(val, "connect") ? 2 : 0;
            else if (!strcmp(key, "layout")) m->list = !strcmp(val, "list");
            else if (!strcmp(key, "sel")) m->sel = to_int(val);
            else if (!strcmp(key, "button")) m->button = to_int(val);
            else if (!strcmp(key, "progress")) m->progress = to_int(val);
            else if (!strcmp(key, "restart")) m->restart = to_int(val);
            else if (!strcmp(key, "mode")) m->apps_mode = !strcmp(val, "apps") ? 1 : !strcmp(val, "home") ? 2 : 0;
            else if (!strcmp(key, "tab")) m->tab = to_int(val);
        }
        while (*p && *p != '\n') p++;
        if (*p) p++;
    }
    if (m->sel < -m->ntabs) m->sel = -m->ntabs;
    if (m->tab < 0 || m->tab >= m->ntabs) m->tab = 0;
    int rows = 1 + m->napps + (m->restart ? 1 : 0);
    if (m->sel >= rows) m->sel = rows ? rows - 1 : 0;
}

int aa_state(const AaApp *a) {
    if (!a->installed[0] || !strcmp(a->installed, "-")) return AA_NOT_INSTALLED;
    return aa_version_newer(a->latest, a->installed) ? AA_UPDATE : AA_INSTALLED;
}

int aa_rows_visible(int height) { return (height - height * 150 / 540) / (height * 76 / 540); }

/* ---- drawing helpers ---- */

static NbteColor mix(NbteColor a, NbteColor b, int t, int n) {   /* a..b at t/n, opaque */
    int ra = a >> 24, ga = (a >> 16) & 255, ba = (a >> 8) & 255, rb = b >> 24, gb = (b >> 16) & 255, bb = (b >> 8) & 255;
    return NBTE_RGB(ra + (rb - ra) * t / n, ga + (gb - ga) * t / n, ba + (bb - ba) * t / n);
}

static void vgrad(NbteCanvas *c, int x, int y, int w, int h, NbteColor top, NbteColor bottom) {
    for (int i = 0; i < h; i++) nbte_fill_rect(c, x, y + i, w, 1, mix(top, bottom, i, h > 1 ? h - 1 : 1));
}

/* horizontal fade of a colour from alpha a0 at x to 0 at x + w */
static void hfade(NbteCanvas *c, int x, int y, int w, int h, NbteColor color, int a0) {
    for (int i = 0; i < w; i++) nbte_fill_rect(c, x + i, y, 1, h, (color & ~255u) | (unsigned)(a0 * (w - i) / w));
}

static void frame(NbteCanvas *c, int x, int y, int w, int h, NbteColor color) {
    nbte_fill_rect(c, x, y, w, 1, color);
    nbte_fill_rect(c, x, y + h - 1, w, 1, color);
    nbte_fill_rect(c, x, y, 1, h, color);
    nbte_fill_rect(c, x + w - 1, y, 1, h, color);
}

/* the site's focus mark: a 4 px blue bar with a glow */
static void focus_bar(NbteCanvas *c, int x, int y, int h) {
    int g = U(c, 8);
    for (int i = g; i > 0; i--) nbte_fill_round_rect(c, x - i, y - i / 2, U(c, 4) + 2 * i, h + i, U(c, 3) + i,
                                                      NBTE_RGBA(30, 143, 255, 10));
    nbte_fill_round_rect(c, x, y, U(c, 4), h, U(c, 2), C_BLUE);
}

static void text(NbteCanvas *c, NbteFont *f, int x, int y, const char *s, int size, NbteColor col) {
    s = aa_tr(s);
    if (f) nbte_ttf_text(c, f, x, y, s, U(c, size), col);
    else nbte_text(c, x, y - U(c, size) * 3 / 4, s, U(c, size) / 8 > 0 ? U(c, size) / 8 : 1, col);
}

static int text_w(const NbteCanvas *c, NbteFont *f, const char *s, int size) {
    s = aa_tr(s);
    return f ? nbte_ttf_width(f, s, U(c, size)) : nbte_text_width(s, U(c, size) / 8 > 0 ? U(c, size) / 8 : 1);
}

/* text cut with "..." to fit width */
static void text_fit(NbteCanvas *c, NbteFont *f, int x, int y, const char *s, int size, NbteColor col, int width) {
    char buf[400];
    s = aa_tr(s);
    int n = (int)strlen(s);
    if (n > (int)sizeof buf - 4) n = (int)sizeof buf - 4;
    memcpy(buf, s, (size_t)n);
    buf[n] = 0;
    while (n > 0 && text_w(c, f, buf, size) > width) {
        n--;
        while (n > 0 && ((uint8_t)buf[n] & 0xC0) == 0x80) n--;   /* whole UTF-8 characters */
        memcpy(buf + n, "...", 4);
    }
    text(c, f, x, y, buf, size, col);
}

static void button(NbteCanvas *c, NbteFont *f, int x, int y, int w, const char *label, int primary, int focused) {
    int h = U(c, 52);
    if (focused) for (int i = U(c, 8); i > 0; i--) nbte_fill_rect(c, x - i, y - i, w + 2 * i, h + 2 * i, NBTE_RGBA(30, 143, 255, 9));
    if (primary) { vgrad(c, x, y, w, h, NBTE_RGB(44, 141, 240), NBTE_RGB(20, 98, 194)); frame(c, x, y, w, h, NBTE_RGB(74, 165, 255)); }
    else { vgrad(c, x, y, w, h, NBTE_RGB(53, 55, 59), NBTE_RGB(32, 34, 37)); frame(c, x, y, w, h, focused ? C_BLUE : C_LINE); }
    if (focused) frame(c, x - 1, y - 1, w + 2, h + 2, primary ? NBTE_RGB(160, 210, 255) : C_BLUE);
    int tw = text_w(c, f, label, 24);
    text(c, f, x + (w - tw) / 2, y + h / 2 + U(c, 9), label, 24, NBTE_RGB(255, 255, 255));
}

/* ---- screens ---- */

static void background(NbteCanvas *c) {
    vgrad(c, 0, 0, c->w, c->h, NBTE_RGB(0, 0, 0), NBTE_RGB(11, 11, 10));
    /* the site's warm glow on the left */
    int cy = c->h * 2 / 3, rx = U(c, 300), ry = U(c, 520);
    for (int y = 0; y < c->h; y++) {
        int dy = (y - cy) * 100 / ry;
        for (int x = 0; x < rx; x++) {
            int dx = x * 100 / rx, d2 = dx * dx + dy * dy;
            if (d2 < 10000) nbte_blend_pixel(c, x, y, NBTE_RGB(205, 190, 160), (unsigned)(10000 - d2) * 40 / 10000);
        }
    }
}

static void glyph(NbteCanvas *c, int x, int y, int s, const int16_t *g);
static const AaIcon *icon_of(const char *id);

/* the store once paired: Settings is not a tile but the round gear after the tabs, still row 0 for the knob */
static int lead_up(const AaModel *m) { return !m->apps_mode && m->ntabs > 0; }

/* the store's tabs in the header: fixed places, so a touch finds them without the font (aa_hit) */
static void tab_rect(const NbteCanvas *c, int i, int *x, int *y, int *w, int *h) {
    *x = U(c, 300) + i * U(c, 204), *y = U(c, 14), *w = U(c, 190), *h = U(c, 44);
}

static void tabs(NbteCanvas *c, NbteFont *f, const AaModel *m) {
    for (int i = 0; i < m->ntabs; i++) {
        int x, y, w, h, shown = i == m->tab, focused = m->sel == i - m->ntabs;
        tab_rect(c, i, &x, &y, &w, &h);
        if (focused) for (int g = U(c, 8); g > 0; g--) nbte_fill_round_rect(c, x - g, y - g, w + 2 * g, h + 2 * g,
                                                                          h / 2 + g, NBTE_RGBA(30, 143, 255, 9));
        if (focused) nbte_fill_round_rect(c, x - 2, y - 2, w + 4, h + 4, h / 2 + 2, C_BLUE);
        nbte_fill_round_rect(c, x, y, w, h, h / 2, shown ? NBTE_RGB(20, 52, 92) : NBTE_RGB(30, 32, 35));
        int tw = text_w(c, f, m->tabs[i], 21);
        text(c, f, x + (w - tw) / 2, y + h / 2 + U(c, 8), m->tabs[i], 21,
             shown || focused ? NBTE_RGB(255, 255, 255) : C_MUTED);
        if (shown) nbte_fill_round_rect(c, x + w / 4, y + h - U(c, 4), w / 2, U(c, 3), U(c, 1), C_BLUE);
    }
    if (!lead_up(m)) return;
    int x, y, w, h, focused = m->sel == 0;
    tab_rect(c, m->ntabs, &x, &y, &w, &h);
    int r = h / 2, cx = x + r, cy = y + r;
    if (focused) for (int g = U(c, 8); g > 0; g--) nbte_disc(c, cx, cy, r + g, NBTE_RGBA(30, 143, 255, 9));
    if (focused) nbte_disc(c, cx, cy, r + 2, C_BLUE);
    nbte_disc(c, cx, cy, r, NBTE_RGB(30, 32, 35));
    const AaIcon *ic = icon_of("_settings");
    if (ic) glyph(c, x - h / 8, y - h / 8, h + h / 4, ic->glyph);
}

static void header(NbteCanvas *c, NbteFont *f, const AaModel *m, const char *title) {
    int h = U(c, 70);
    vgrad(c, 0, 0, c->w, h, NBTE_RGB(23, 24, 26), NBTE_RGB(11, 12, 13));
    nbte_fill_rect(c, 0, h, c->w, 1, NBTE_RGB(0, 0, 0));
    int size = 30;                                   /* a long translation shrinks before the tabs, never under them */
    if (!m->card && m->ntabs) {
        int tx, ty, tw, th;
        tab_rect(c, 0, &tx, &ty, &tw, &th);
        while (size > 18 && U(c, 36) + text_w(c, f, title, size) > tx - U(c, 16)) size--;
    }
    text(c, f, U(c, 36), U(c, 46), title, size, NBTE_RGB(255, 255, 255));
    if (!m->card) tabs(c, f, m);
    const char *who = m->account[0] ? m->account : !m->link[0] ? "not paired"
                      : !strcmp(m->link, "offline") ? "offline" : "connecting...";
    int tw = text_w(c, f, who, 20), x = c->w - U(c, 36) - tw;
    text(c, f, x, U(c, 43), who, 20, C_MUTED);
    nbte_disc(c, x - U(c, 16), U(c, 36), U(c, 5), m->account[0] ? C_OK : NBTE_RGB(106, 103, 96));
    /* the golden hairline under the header */
    for (int x2 = 0; x2 < c->w; x2++) {
        int t = x2 * 100 / c->w, a = t < 22 ? t * 190 / 22 : t < 75 ? 190 - (t - 22) * 150 / 53 : 40 - (t - 75) * 40 / 25;
        nbte_blend_pixel(c, x2, h + U(c, 10), NBTE_RGB(190, 180, 158), (unsigned)(a < 0 ? 0 : a));
    }
}

/* An update alone keeps its blue arrow. */
int aa_badge_count(const AaApp *a) {
    return a->attention ? a->attention + (aa_state(a) == AA_UPDATE) : 0;
}

static void apps_label(const AaApp *a, char *out, int cap, NbteColor *col) {
    int count = aa_badge_count(a);
    if (count) {
        snprintf(out, cap, aa_tr(count == 1 ? "1 action waiting" : "%d actions waiting"), count);
        *col = C_WARN;
        return;
    }
    const char *s = aa_state(a) == AA_UPDATE ? "Update available" : "";
    int n = 0;
    while (s[n] && n < cap - 1) { out[n] = s[n]; n++; }
    out[n] = 0;
    *col = C_LINK;
}

static void state_label(const AaApp *a, char *out, int cap, NbteColor *col) {
    int st = aa_state(a);
    const char *word = aa_tr(st == AA_UPDATE ? "Update to " : st == AA_INSTALLED ? "Installed " : "Get ");
    const char *ver = st == AA_INSTALLED ? a->installed : a->latest;
    int n = 0;
    for (const char *s = word; *s && n < cap - 1; s++) out[n++] = *s;
    for (const char *s = ver; *s && n < cap - 1; s++) out[n++] = *s;
    out[n] = 0;
    *col = st == AA_UPDATE ? C_LINK : st == AA_INSTALLED ? C_OK : C_MUTED;
}

/* the first tile: Connect when the site says the car has no account, else Settings (the App Installer's own screen) */
static int connect_lead(const AaModel *m) { return !m->apps_mode && !m->account[0] && !m->link[0]; }
static const char *lead_name(const AaModel *m) {
    return m->apps_mode ? "App Installer" : connect_lead(m) ? "Connect" : "Settings";
}
static const char *lead_note(const AaModel *m) {
    return m->apps_mode ? "New apps and updates" : connect_lead(m) ? "Link this car to nbte.online" : "Pairing, devices, status";
}
static const char *title_of(const AaModel *m) { return m->apps_mode == 2 ? "Home" : m->apps_mode ? "Apps" : "Add apps"; }
static const char *empty_text(const AaModel *m) {
    if (m->apps_mode) return "No apps installed yet";
    if (m->ntabs && m->tab == 1) return "No community apps for this car yet";
    if (connect_lead(m)) return "Connect this car to your nbte.online account first";
    return !strcmp(m->link, "offline") ? "No internet: the apps come from your nbte.online account"
                                       : "Loading the catalog...";
}

static void lead_row(NbteCanvas *c, NbteFont *f, const AaModel *m, int y, int sel) {
    text(c, f, U(c, 36), y + U(c, 32), lead_name(m), 27, sel ? NBTE_RGB(255, 255, 255) : C_LINK);
    text(c, f, U(c, 36), y + U(c, 60), lead_note(m), 19, C_MUTED);
}

/* the last row once something was installed here: one restart for all of them */
static void restart_row(NbteCanvas *c, NbteFont *f, const AaModel *m, int y, int sel) {
    text(c, f, U(c, 36), y + U(c, 32), m->restart == 2 ? "Restarting iDrive..." : "Restart iDrive now", 27,
         sel ? NBTE_RGB(255, 255, 255) : C_LINK);
    text(c, f, U(c, 36), y + U(c, 60), "New apps appear after the restart; install all you want first", 19, C_MUTED);
}

/* NBT-style scrollbar at the right edge: a thin track and a blue thumb; shown is how many of total
 * rows fit, first the top one. Nothing when everything fits. */
static void scrollbar(NbteCanvas *c, int y0, int y1, int first, int shown, int total) {
    if (total <= shown || y1 <= y0) return;
    int x = c->w - U(c, 16), w = U(c, 5) < 3 ? 3 : U(c, 5), h = y1 - y0;
    int th = h * shown / total, span;
    if (th < U(c, 40)) th = U(c, 40);
    span = h - th;
    int ty = y0 + (total - shown > 0 ? span * first / (total - shown) : 0);
    nbte_fill_round_rect(c, x, y0, w, h, w / 2, NBTE_RGBA(74, 77, 82, 150));
    nbte_fill_round_rect(c, x, ty, w, th, w / 2, C_BLUE);
}

static void list_view(NbteCanvas *c, NbteFont *f, const AaModel *m) {
    header(c, f, m, title_of(m));
    int top = U(c, 96), rh = U(c, 76), rows = aa_rows_visible(c->h), first = 0, skip = lead_up(m);   /* aa_hit too */
    if (m->sel - skip >= rows) first = m->sel - skip - rows + 1;
    first += skip;
    int total = 1 + m->napps + (m->restart ? 1 : 0);
    for (int r = 0; r < rows && first + r < total; r++) {
        int y = top + r * rh, sel = first + r == m->sel;
        if (sel) { hfade(c, 0, y, c->w * 2 / 3, rh - U(c, 4), NBTE_RGB(30, 143, 255), 44); focus_bar(c, 0, y + U(c, 8), rh - U(c, 20)); }
        if (first + r == 0) { lead_row(c, f, m, y, sel); continue; }
        if (first + r == m->napps + 1) { restart_row(c, f, m, y, sel); continue; }
        const AaApp *a = &m->apps[first + r - 1];
        char st[48];
        NbteColor sc;
        if (m->apps_mode) apps_label(a, st, sizeof st, &sc);
        else state_label(a, st, sizeof st, &sc);
        int sw = text_w(c, f, st, 22);
        text_fit(c, f, U(c, 36), y + U(c, 32), a->name, 27, sel ? NBTE_RGB(255, 255, 255) : C_TEXT, c->w - sw - U(c, 110));
        text_fit(c, f, U(c, 36), y + U(c, 60), a->summary, 19, C_MUTED, c->w - sw - U(c, 110));
        text(c, f, c->w - U(c, 36) - sw, y + U(c, 44), st, 22, sc);
        nbte_fill_rect(c, U(c, 36), y + rh - 1, c->w - U(c, 72), 1, NBTE_RGBA(74, 77, 82, 120));
    }
    if (!m->napps && first == skip) text(c, f, U(c, 36), top + (skip ? 0 : rh) + U(c, 40), empty_text(m), 24, C_MUTED);
    scrollbar(c, top, c->h - U(c, 16), first - skip, rows, total - skip);
}

/* ---- grid ---- */

int aa_grid_cols(int width, int height) {
    int cols = (width - 2 * (height * 36 / 540)) / (height * 260 / 540);
    return cols < 2 ? 2 : cols > 6 ? 6 : cols;
}

int aa_grid_rows(int height) {
    int rows = (height - height * 104 / 540) / (height * 216 / 540);
    return rows < 1 ? 1 : rows;
}

static int isqrt(int v) {
    int r = 0;
    for (int b = 1 << 30; b; b >>= 2)
        if (v >= r + b) { v -= r + b; r = (r >> 1) + b; } else r >>= 1;
    return r;
}

/* hsl(h, s%, l%) as CSS computes it */
static NbteColor hsl(int h, int s, int l) {
    h = ((h % 360) + 360) % 360;
    int chroma = (100 - (2 * l - 100 < 0 ? 100 - 2 * l : 2 * l - 100)) * s * 255 / 10000;   /* 0..255 */
    int hh = h % 120, x = chroma * (60 - (hh < 60 ? 60 - hh : hh - 60)) / 60, m = l * 255 / 100 - chroma / 2;
    int r = 0, g = 0, b = 0;
    if (h < 60) { r = chroma; g = x; } else if (h < 120) { r = x; g = chroma; } else if (h < 180) { g = chroma; b = x; }
    else if (h < 240) { g = x; b = chroma; } else if (h < 300) { r = x; b = chroma; } else { r = chroma; b = x; }
    return NBTE_RGB(r + m, g + m, b + m);
}

static NbteColor rgb24(uint32_t v) { return NBTE_RGB((int)(v >> 16) & 255, (int)(v >> 8) & 255, (int)v & 255); }

/* the icon's rounded square (radius 0.24 of the size, as AppIcon.vue) with the site's 140deg gradient */
static void icon_box(NbteCanvas *c, int x, int y, int s, NbteColor c0, NbteColor c1) {
    int r = s * 24 / 100, tmax = s * (643 + 766);
    for (int j = 0; j < s; j++)
        for (int i = 0; i < s; i++) {
            int cx = i < r ? r : i >= s - r ? s - r - 1 : i, cy = j < r ? r : j >= s - r ? s - r - 1 : j, cover = 255;
            if (cx != i && cy != j) {   /* a corner: coverage from the distance to its centre, in 1/256 px */
                int dx = (i - cx) * 256, dy = (j - cy) * 256, d = isqrt(dx * dx + dy * dy) - r * 256 + 128;
                cover = d >= 256 ? 0 : d <= 0 ? 255 : 255 - d;
            }
            if (cover) nbte_blend_pixel(c, x + i, y + j, mix(c0, c1, i * 643 + j * 766, tmax), (unsigned)cover);
        }
}

/* a generated glyph (aa_icons.h) stroked white in the middle 58% of the icon, stroke 1.8 of 24 units */
static void glyph(NbteCanvas *c, int x, int y, int s, const int16_t *g) {
    int gs = s * 58 / 100, ox = x * 256 + (s - gs) * 128, oy = y * 256 + (s - gs) * 128, w = gs * 192 / 10;
    int unit = gs * 256 / (24 * AA_ICON_SCALE);   /* q8 px per glyph point unit */
    for (const int16_t *p = g; *p != -2;) {
        for (; p[2] >= 0; p += 2)
            nbte_line_q8(c, ox + p[0] * unit, oy + p[1] * unit, ox + p[2] * unit, oy + p[3] * unit, w,
                         NBTE_RGB(255, 255, 255));
        p += 3;   /* the last point and the -1 */
    }
}

static const AaIcon *icon_of(const char *id) {
    for (unsigned i = 0; i < sizeof AA_ICONS / sizeof AA_ICONS[0]; i++)
        if (!strcmp(AA_ICONS[i].id, id)) return &AA_ICONS[i];
    return 0;
}

/* the site's icon for our apps; others get the first letter on a hue picked from the name (AppIcon.vue) */
static void app_icon(NbteCanvas *c, NbteFont *f, int x, int y, int s, const AaApp *a) {
    const AaIcon *ic = icon_of(a->id);
    if (ic) { icon_box(c, x, y, s, rgb24(ic->c0), rgb24(ic->c1)); glyph(c, x, y, s, ic->glyph); return; }
    const char *name = a->name[0] ? a->name : "?";
    int hue = 7;
    for (const char *p = name; *p; p++) hue = (hue * 31 + (uint8_t)*p) % 360;
    icon_box(c, x, y, s, hsl(hue, 60, 52), hsl(hue + 40, 55, 28));
    char letter[5] = {0};
    int n = 1;
    while (n < 4 && ((uint8_t)name[n] & 0xC0) == 0x80) n++;   /* one whole UTF-8 character */
    memcpy(letter, name, (size_t)n);
    if (letter[0] >= 'a' && letter[0] <= 'z') letter[0] -= 32;
    int size = s * 540 / c->h / 2, lw = text_w(c, f, letter, size);
    text(c, f, x + (s - lw) / 2, y + s / 2 + U(c, size) * 36 / 100, letter, size, NBTE_RGB(255, 255, 255));
}

/* a small round badge on the icon's top-right corner: update (blue, arrow up) or installed (green, tick) */
static void badge(NbteCanvas *c, NbteFont *f, int x, int y, int s, int st, int count) {
    if (count) {
        char digits[8];
        snprintf(digits, sizeof digits, "%d", count);
        int size = s * 540 / c->h / 4, width = text_w(c, f, digits, size);
        int r = (width > U(c, size) ? width : U(c, size)) / 2 + U(c, 4);
        int cx = x + s - r / 2, cy = y + r / 2;
        nbte_disc(c, cx, cy, r + U(c, 3), NBTE_RGB(14, 14, 15));
        nbte_disc(c, cx, cy, r, C_WARN);
        text(c, f, cx - width / 2, cy + U(c, size) / 3, digits, size, NBTE_RGB(14, 14, 15));
        return;
    }
    if (st == AA_NOT_INSTALLED) return;
    int r = s * 15 / 100, cx = x + s - r / 2, cy = y + r / 2, w = r * 256 / 4;
    nbte_disc(c, cx, cy, r + U(c, 3), NBTE_RGB(14, 14, 15));
    nbte_disc(c, cx, cy, r, st == AA_UPDATE ? C_BLUE : NBTE_RGB(46, 160, 96));
    int X = cx * 256, Y = cy * 256, k = r * 256 / 2;
    NbteColor white = NBTE_RGB(255, 255, 255);
    if (st == AA_UPDATE) {
        nbte_line_q8(c, X, Y + k, X, Y - k, w, white);
        nbte_line_q8(c, X - k * 8 / 10, Y - k / 5, X, Y - k, w, white);
        nbte_line_q8(c, X + k * 8 / 10, Y - k / 5, X, Y - k, w, white);
    } else {
        nbte_line_q8(c, X - k * 8 / 10, Y, X - k / 4, Y + k * 6 / 10, w, white);
        nbte_line_q8(c, X - k / 4, Y + k * 6 / 10, X + k * 8 / 10, Y - k / 2, w, white);
    }
}

/* the site's ratings: a green arrow up with the good count, a grey one down with the bad; nothing when unrated */
static int rating(NbteCanvas *c, NbteFont *f, int x, int y, const AaApp *a, int size) {
    if (a->good <= 0 && a->bad <= 0) return 0;
    char n[2][12];
    int v[2] = {a->good, a->bad}, x0 = x, k = U(c, size) * 256 / 3, w = U(c, size) * 256 / 9;
    for (int i = 0; i < 2; i++) {
        int t = v[i] < 0 ? 0 : v[i] > 99999 ? 99999 : v[i], j = 0;
        char tmp[8];
        do tmp[j++] = (char)('0' + t % 10); while ((t /= 10) && j < 7);
        for (int q = 0; q < j; q++) n[i][q] = tmp[j - 1 - q];
        n[i][j] = 0;
    }
    for (int i = 0; i < 2; i++) {
        NbteColor col = i ? C_MUTED : C_OK;
        int X = x * 256 + k, Y = (y - U(c, size) * 3 / 8) * 256, d = i ? -k : k;   /* a chevron, tip up or down */
        nbte_line_q8(c, X - k * 8 / 10, Y + d / 2, X, Y - d / 2, w, col);
        nbte_line_q8(c, X + k * 8 / 10, Y + d / 2, X, Y - d / 2, w, col);
        x += U(c, size) * 3 / 4;
        text(c, f, x, y, n[i], size, col);
        x += text_w(c, f, n[i], size) + U(c, size) * 2 / 3;
    }
    return x - x0;
}

static void tile_box(NbteCanvas *c, int x, int y, int w, int h, int focused) {
    int rad = U(c, 14);
    if (!focused) { nbte_fill_round_rect(c, x, y, w, h, rad, NBTE_RGBA(255, 255, 255, 7)); return; }
    for (int i = U(c, 10); i > 0; i--) nbte_fill_round_rect(c, x - i, y - i, w + 2 * i, h + 2 * i, rad + i,
                                                           NBTE_RGBA(30, 143, 255, 7));
    nbte_fill_round_rect(c, x - 2, y - 2, w + 4, h + 4, rad + 2, C_BLUE);
    nbte_fill_round_rect(c, x, y, w, h, rad, NBTE_RGB(16, 30, 48));
    vgrad(c, x + rad, y + 1, w - 2 * rad, U(c, 3), NBTE_RGB(60, 130, 210), NBTE_RGB(16, 30, 48));
}

static void tile(NbteCanvas *c, NbteFont *f, const AaModel *m, int index, int x, int y, int w, int h) {
    int focused = index == m->sel, s = U(c, 104), ix = x + (w - s) / 2, iy = y + U(c, 18);
    tile_box(c, x, y, w, h, focused);
    const char *name, *state;
    char st[48];
    NbteColor sc;
    if (index == 0) {
        const AaIcon *ic = icon_of(m->apps_mode ? "_store" : connect_lead(m) ? "_connect" : "_settings");
        if (ic) { icon_box(c, ix, iy, s, rgb24(ic->c0), rgb24(ic->c1)); glyph(c, ix, iy, s, ic->glyph); }
        name = lead_name(m), state = lead_note(m);
        sc = connect_lead(m) ? C_LINK : C_MUTED;
    } else if (index == m->napps + 1) {
        const AaIcon *ic = icon_of("_restart");
        if (ic) { icon_box(c, ix, iy, s, rgb24(ic->c0), rgb24(ic->c1)); glyph(c, ix, iy, s, ic->glyph); }
        name = m->restart == 2 ? "Restarting..." : "Restart iDrive";
        state = "New apps appear after it";
        sc = C_LINK;
    } else {
        const AaApp *a = &m->apps[index - 1];
        app_icon(c, f, ix, iy, s, a);
        int st_now = aa_state(a);
        if (m->apps_mode && st_now == AA_INSTALLED) st_now = AA_NOT_INSTALLED;
        badge(c, f, ix, iy, s, st_now, aa_badge_count(a));
        rating(c, f, x + U(c, 12), y + U(c, 30), a, 17);
        if (m->apps_mode) apps_label(a, st, sizeof st, &sc);
        else state_label(a, st, sizeof st, &sc);
        name = a->name, state = st;
    }
    int room = w - U(c, 24), nw = text_w(c, f, name, 24), sw = text_w(c, f, state, 19);
    text_fit(c, f, x + (w - (nw < room ? nw : room)) / 2, y + U(c, 156), name, 24,
             focused ? NBTE_RGB(255, 255, 255) : C_TEXT, room);
    text_fit(c, f, x + (w - (sw < room ? sw : room)) / 2, y + U(c, 186), state, 19, sc, room);
}

static void grid_view(NbteCanvas *c, NbteFont *f, const AaModel *m) {
    header(c, f, m, title_of(m));
    int cols = aa_grid_cols(c->w, c->h), rows = aa_grid_rows(c->h), margin = U(c, 36), top = U(c, 96);
    int skip = lead_up(m), tw = (c->w - 2 * margin) / cols, th = U(c, 216);
    int total = 1 + m->napps + (m->restart ? 1 : 0) - skip, q = m->sel - skip;   /* aa_hit mirrors it */
    int first = q > 0 && q / cols >= rows ? q / cols - rows + 1 : 0, last_row = total ? (total - 1) / cols : 0;
    for (int r = 0; r < rows; r++)
        for (int k = 0; k < cols; k++) {
            int index = (first + r) * cols + k;
            if (index < total) tile(c, f, m, index + skip, margin + k * tw + U(c, 8), top + r * th + U(c, 6),
                                    tw - U(c, 16), th - U(c, 16));
        }
    int ex = skip ? margin + U(c, 8) : margin + tw + U(c, 24);
    if (!m->napps && first == 0) text_fit(c, f, ex, top + U(c, 110), empty_text(m), 24, C_MUTED, c->w - ex - U(c, 48));
    scrollbar(c, top + U(c, 6), c->h - U(c, 16), first, rows, last_row + 1);
}

/* the site's .job box: amber while working, green when done, red on error */
static void job_box(NbteCanvas *c, NbteFont *f, const AaModel *m, int x, int y, int w) {
    int h = U(c, 92), err = m->error[0] != 0, done = !err && m->progress >= 100;
    NbteColor edge = err ? NBTE_RGB(92, 47, 42) : done ? NBTE_RGB(47, 92, 64) : NBTE_RGB(92, 71, 34);
    NbteColor bar = err ? C_ERR : done ? C_OK : C_WARN;
    NbteColor bg = err ? NBTE_RGB(42, 21, 18) : done ? NBTE_RGB(18, 41, 28) : NBTE_RGB(42, 33, 18);
    for (int i = 0; i < w; i++) nbte_fill_rect(c, x + i, y, 1, h, mix(bg, NBTE_RGB(14, 12, 10), i < w * 7 / 10 ? i : w * 7 / 10, w * 7 / 10));
    frame(c, x, y, w, h, edge);
    nbte_fill_rect(c, x, y, U(c, 4), h, bar);
    text_fit(c, f, x + U(c, 24), y + U(c, 38), err ? m->error : m->status, 22, C_TEXT, w - U(c, 48));
    if (m->progress >= 0 && !err) {
        int bw = w - U(c, 48), p = m->progress > 100 ? 100 : m->progress;
        nbte_fill_rect(c, x + U(c, 24), y + U(c, 60), bw, U(c, 6), NBTE_RGB(30, 28, 24));
        nbte_fill_rect(c, x + U(c, 24), y + U(c, 60), bw * p / 100, U(c, 6), bar);
    }
}

/* summary wrapped on spaces into at most `lines` lines */
static void paragraph(NbteCanvas *c, NbteFont *f, int x, int y, int width, const char *s, int size, int lines) {
    char line[400];
    s = aa_tr(s);
    for (int l = 0; l < lines && *s; l++) {
        int n = 0, cut = 0;
        const char *p = s;
        while (*p) {
            int k = 1;                                   /* one whole UTF-8 character */
            while (k < 4 && ((uint8_t)p[k] & 0xC0) == 0x80) k++;
            if (n + k >= (int)sizeof line) break;
            memcpy(line + n, p, (size_t)k);
            n += k;
            p += k;
            line[n] = 0;
            if (text_w(c, f, line, size) > width) { n -= k; p -= k; break; }
            if (*p == ' ' || !*p) cut = n;
        }
        if (*p && cut) { n = cut; p = s + cut; }
        line[n] = 0;
        if (l == lines - 1 && *p) text_fit(c, f, x, y, s, size, C_MUTED, width);
        else text(c, f, x, y, line, size, C_MUTED);
        while (*p == ' ') p++;
        s = p;
        y += U(c, size + 10);
    }
}

/* the card's buttons: fixed places, so a touch finds them without the font (aa_hit) */
static void button_rect(const NbteCanvas *c, int k, int *x, int *y, int *w) {
    *x = U(c, 36) + k * U(c, 224), *y = c->h - U(c, 96), *w = U(c, 200);
}

static void card_buttons(NbteCanvas *c, NbteFont *f, const AaModel *m, const AaApp *a) {
    static const char *const fallback[] = {"Install", "Back"};
    int n = m->nbuttons, busy = m->progress >= 0 && m->progress < 100 && !m->error[0];
    for (int k = 0; k < (n ? n : busy ? 1 : 2); k++) {
        const char *label = n ? m->buttons[k] : busy ? "Back" : k ? "Back" : aa_state(a) == AA_UPDATE ? "Update" : fallback[0];
        int x, y, w;
        button_rect(c, k, &x, &y, &w);
        button(c, f, x, y, w, label, k == 0 && strcmp(label, "Back"), m->button == k);
    }
}

static void card_view(NbteCanvas *c, NbteFont *f, const AaModel *m) {
    const AaApp *a = &m->apps[m->sel - 1];
    header(c, f, m, title_of(m));
    int x = U(c, 36), y = U(c, 140), s = U(c, 112), tx = x + s + U(c, 28);
    app_icon(c, f, x, U(c, 100), s, a);
    text_fit(c, f, tx, y, a->name, 40, NBTE_RGB(255, 255, 255), c->w * 9 / 20 - tx - U(c, 24));
    char ver[80];
    NbteColor sc;
    state_label(a, ver, sizeof ver, &sc);
    text(c, f, tx, y + U(c, 40), ver, 22, sc);
    int rw = rating(c, f, tx, y + U(c, 76), a, 20);
    if (rw) text(c, f, tx + rw, y + U(c, 76), "on nbte.online", 18, C_MUTED);
    paragraph(c, f, x, y + U(c, 112), c->w * 2 / 5, a->summary, 22, 3);
    if (a->reason[0]) text_fit(c, f, x, y + U(c, 214), a->reason, 22, C_WARN, c->w * 2 / 5);
    else if (m->note[0]) paragraph(c, f, x, y + U(c, 214), c->w * 2 / 5, m->note, 20, 3);
    card_buttons(c, f, m, a);
    if (m->status[0] || m->error[0]) job_box(c, f, m, c->w * 9 / 20, y - U(c, 30), c->w * 11 / 20 - U(c, 36));
}

/* the Connect card: the code to type on nbte.online (deck-qnx opened pairing for it) */
static void connect_view(NbteCanvas *c, NbteFont *f, const AaModel *m) {
    header(c, f, m, "Connect");
    int x = U(c, 36), y = U(c, 140), s = U(c, 112), tx = x + s + U(c, 28);
    const AaIcon *ic = icon_of("_connect");
    if (ic) { icon_box(c, x, U(c, 100), s, rgb24(ic->c0), rgb24(ic->c1)); glyph(c, x, U(c, 100), s, ic->glyph); }
    text(c, f, tx, y, "Link this car to your account", 34, NBTE_RGB(255, 255, 255));
    text(c, f, tx, y + U(c, 40), "On your phone: nbte.online > My cars > Add a car, then type this code", 22, C_MUTED);
    char left[64];
    if (m->code[0]) {
        text(c, f, tx, y + U(c, 130), m->code, 64, C_LINK);
        int n = m->code_s < 0 ? 0 : m->code_s > 999 ? 999 : m->code_s, k = 0;   /* "Good for N s", no stdio */
        for (const char *g = aa_tr("Good for "); *g && k < 40; g++) left[k++] = *g;
        if (n >= 100) left[k++] = (char)('0' + n / 100);
        if (n >= 10) left[k++] = (char)('0' + n / 10 % 10);
        left[k++] = (char)('0' + n % 10);
        const char *unit = aa_tr(" s");
        memcpy(left + k, unit, strlen(unit) + 1);
        text(c, f, tx, y + U(c, 175), left, 20, C_MUTED);
    } else text(c, f, tx, y + U(c, 120), m->error[0] ? m->error : "Getting a code from nbte.online...", 24,
                m->error[0] ? C_ERR : C_MUTED);
    text(c, f, tx, y + U(c, 220), "Then 6 digits show on the site and here: the same? Press Approve", 20, C_MUTED);
    int bx, by, bw;
    button_rect(c, 0, &bx, &by, &bw);
    button(c, f, bx, by, bw, "Back", 0, 1);
}

void aa_draw(NbteCanvas *c, NbteFont *f, const AaModel *m) {
    background(c);
    if (m->card == 2) connect_view(c, f, m);
    else if (m->card && m->sel >= 1 && m->sel <= m->napps) card_view(c, f, m);
    else if (m->list) list_view(c, f, m);
    else grid_view(c, f, m);
}

/* ---- touch ---- */

static int inside(int x, int y, int rx, int ry, int rw, int rh) { return x >= rx && x < rx + rw && y >= ry && y < ry + rh; }

static int hit_tiles(const NbteCanvas *c, const AaModel *m, int x, int y, int *index) {
    int skip = lead_up(m), total = 1 + m->napps + (m->restart ? 1 : 0) - skip, q = m->sel - skip;
    int margin = U(c, 36), top = U(c, 96);
    if (m->list) {                                    /* as list_view */
        int rh = U(c, 76), rows = aa_rows_visible(c->h), first = q >= rows ? q - rows + 1 : 0, r;
        if (y < top || (r = (y - top) / rh) >= rows || first + r >= total) return AA_HIT_NONE;
        *index = first + r + skip;
        return AA_HIT_TILE;
    }
    int cols = aa_grid_cols(c->w, c->h), rows = aa_grid_rows(c->h), tw = (c->w - 2 * margin) / cols, th = U(c, 216);
    int first = q > 0 && q / cols >= rows ? q / cols - rows + 1 : 0;
    for (int r = 0; r < rows; r++)                    /* as grid_view */
        for (int k = 0; k < cols; k++) {
            int i = (first + r) * cols + k;
            if (i < total && inside(x, y, margin + k * tw + U(c, 8), top + r * th + U(c, 6), tw - U(c, 16), th - U(c, 16))) {
                *index = i + skip;
                return AA_HIT_TILE;
            }
        }
    return AA_HIT_NONE;
}

int aa_hit(const NbteCanvas *c, const AaModel *m, int x, int y, int *index) {
    *index = 0;
    if (inside(x, y, 0, 0, U(c, 280), U(c, 70))) return AA_HIT_BACK;
    if (m->card) {
        int n = m->card == 2 ? 1 : m->nbuttons ? m->nbuttons : 2;
        for (int k = 0; k < n; k++) {
            int bx, by, bw;
            button_rect(c, k, &bx, &by, &bw);
            if (inside(x, y, bx, by, bw, U(c, 52))) { *index = k; return AA_HIT_BUTTON; }
        }
        return AA_HIT_NONE;
    }
    for (int i = 0; i < m->ntabs; i++) {
        int tx, ty, tw, th;
        tab_rect(c, i, &tx, &ty, &tw, &th);
        if (inside(x, y, tx, ty, tw, th)) { *index = i - m->ntabs; return AA_HIT_TILE; }
    }
    if (lead_up(m)) {                                 /* the gear: Settings */
        int tx, ty, tw, th;
        tab_rect(c, m->ntabs, &tx, &ty, &tw, &th);
        if (inside(x, y, tx, ty, th, th)) { *index = 0; return AA_HIT_TILE; }
    }
    return hit_tiles(c, m, x, y, index);
}
