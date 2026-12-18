/* aa_home.c - see aa_home.h. */
#ifdef QNX_TARGET
#include "qnxmini.h"
#else
#include <stdio.h>
#include <string.h>
#endif
#include "aa_lang.h"
#include "aa_home.h"

static const char *const SIZE_NAMES[] = {"small", "wide", "big"};

const char *aa_home_size_name(int size) { return SIZE_NAMES[size >= 0 && size <= AA_SIZE_BIG ? size : 0]; }

/* copies up to TAB / newline into out, returns the start of the next field (or of the next line) */
static const char *take(const char *p, char *out, size_t n) {
    size_t j = 0;
    while (*p && *p != '\t' && *p != '\n') {
        if (j + 1 < n) out[j++] = *p;
        p++;
    }
    out[j] = 0;
    return *p == '\t' ? p + 1 : p;
}

static const char *line_end(const char *p) {
    while (*p && *p != '\n') p++;
    return *p ? p + 1 : p;
}

static int find(const AaHome *h, const char *id) {
    for (int i = 0; i < h->n; i++)
        if (!strcmp(h->t[i].id, id)) return i;
    return -1;
}

void aa_home_load(AaHome *h, const char *saved) {
    memset(h, 0, sizeof *h);
    for (const char *p = saved; p && *p; p = line_end(p)) {
        char id[33], on[8], size[8];
        const char *q = take(take(take(p, id, sizeof id), on, sizeof on), size, sizeof size);
        (void)q;
        if (!id[0] || h->n >= AA_HOME_MAX || find(h, id) >= 0) continue;
        AaHomeTile *t = &h->t[h->n++];
        snprintf(t->id, sizeof t->id, "%s", id);
        t->on = strcmp(on, "off") != 0;
        t->size = !strcmp(size, "big") ? AA_SIZE_BIG : !strcmp(size, "wide") ? AA_SIZE_WIDE : AA_SIZE_SMALL;
    }
}

/* an id the available list names: its name, else 0 */
static int available_name(const char *available, const char *id, char *name, size_t n) {
    char f[33];
    for (const char *p = available; p && *p; p = line_end(p)) {
        const char *q = take(p, f, sizeof f);
        if (!strcmp(f, id)) { take(q, name, n); return 1; }
    }
    return 0;
}

void aa_home_merge(AaHome *h, const char *available) {
    int k = 0;
    for (int i = 0; i < h->n; i++) {                 /* gone: dropped, the order of the rest kept */
        char name[48];
        if (!available_name(available, h->t[i].id, name, sizeof name)) { h->dirty = 1; continue; }
        h->t[k] = h->t[i];
        snprintf(h->t[k].name, sizeof h->t[k].name, "%s", name[0] ? name : h->t[k].id);
        k++;
    }
    h->n = k;
    for (const char *p = available; p && *p; p = line_end(p)) {   /* new: shown, small, at the end */
        char id[33], name[48];
        take(take(p, id, sizeof id), name, sizeof name);
        if (!id[0] || find(h, id) >= 0 || h->n >= AA_HOME_MAX) continue;
        AaHomeTile *t = &h->t[h->n++];
        memset(t, 0, sizeof *t);
        snprintf(t->id, sizeof t->id, "%s", id);
        snprintf(t->name, sizeof t->name, "%s", name[0] ? name : id);
        t->on = 1;
        h->dirty = 1;
    }
}

int aa_home_save(const AaHome *h, char *out, size_t n) {
    int k = 0;
    out[0] = 0;
    for (int i = 0; i < h->n && k < (int)n; i++)
        k += snprintf(out + k, n - (size_t)k, "%s\t%s\t%s\n", h->t[i].id, h->t[i].on ? "on" : "off",
                      aa_home_size_name(h->t[i].size));
    return k < (int)n ? k : (int)n - 1;
}

void aa_home_info(AaHome *h, const char *id, const char *info) {
    int i = find(h, id);
    if (i >= 0) snprintf(h->t[i].info, sizeof h->t[i].info, "%s", info ? info : "");
}

int aa_home_rows(const AaHome *h) {
    if (h->edit) return h->n;
    int rows = 0;
    for (int i = 0; i < h->n; i++) rows += h->t[i].on;
    return rows;
}

int aa_home_index(const AaHome *h, int row) {
    if (row < 0) return -1;
    if (h->edit) return row < h->n ? row : -1;
    for (int i = 0; i < h->n; i++)
        if (h->t[i].on && row-- == 0) return i;
    return -1;
}

/* the shown row of tile i, or of the nearest shown tile before it (after it when none is before) */
static int row_of(const AaHome *h, int i) {
    int row = -1;
    for (int j = 0; j < h->n && j <= i; j++) row += h->t[j].on;
    return row < 0 ? 0 : row;
}

static int clamp(int v, int low, int high) { return v < low ? low : v > high ? high : v; }

void aa_home_ring(AaHome *h, int *sel, int step) {
    int rows = aa_home_rows(h);
    if (h->card) { h->button = clamp(h->button + step, 0, AA_HBTNS - 1); return; }
    if (h->edit == AA_EDIT_MOVE) {                   /* the lifted tile goes with the knob */
        int i = clamp(*sel, 0, h->n - 1);
        for (; step > 0 && i + 1 < h->n; step--, i++) {
            AaHomeTile t = h->t[i];
            h->t[i] = h->t[i + 1];
            h->t[i + 1] = t;
            h->dirty = 1;
        }
        for (; step < 0 && i > 0; step++, i--) {
            AaHomeTile t = h->t[i];
            h->t[i] = h->t[i - 1];
            h->t[i - 1] = t;
            h->dirty = 1;
        }
        *sel = i;
        return;
    }
    *sel = rows ? clamp(*sel + step, 0, rows - 1) : 0;
}

static void press_option(AaHome *h, int i) {
    AaHomeTile *t = &h->t[i];
    switch (h->button) {
    case AA_HBTN_MOVE: h->card = 0; h->edit = AA_EDIT_MOVE; break;
    case AA_HBTN_SHOW: t->on = !t->on; h->dirty = 1; break;
    case AA_HBTN_SIZE: t->size = (t->size + 1) % (AA_SIZE_BIG + 1); h->dirty = 1; break;
    default: h->card = 0; break;
    }
}

int aa_home_press(AaHome *h, int *sel) {
    int i = aa_home_index(h, *sel);
    if (i < 0) return 0;
    if (!h->edit) return 1;
    if (h->edit == AA_EDIT_MOVE) { h->edit = AA_EDIT_ARRANGE; return 0; }
    if (!h->card) { h->card = 1; h->button = 0; return 0; }
    press_option(h, i);
    return 0;
}

void aa_home_toggle_edit(AaHome *h, int *sel) {
    if (!h->edit) {
        int i = aa_home_index(h, *sel);
        h->edit = AA_EDIT_ARRANGE;
        *sel = i < 0 ? 0 : i;
        return;
    }
    int i = clamp(*sel, 0, h->n ? h->n - 1 : 0);
    h->edit = AA_EDIT_OFF;
    h->card = 0;
    *sel = aa_home_rows(h) ? row_of(h, i) : 0;
}

int aa_home_back(AaHome *h, int *sel) {
    if (h->card) { h->card = 0; return 1; }
    if (h->edit == AA_EDIT_MOVE) { h->edit = AA_EDIT_ARRANGE; return 1; }
    if (h->edit) { aa_home_toggle_edit(h, sel); return 1; }
    return 0;
}

const char *aa_home_label(const AaHome *h, int tile, int button) {
    static char size[64];
    const AaHomeTile *t = tile >= 0 && tile < h->n ? &h->t[tile] : 0;
    switch (button) {
    case AA_HBTN_MOVE: return "Move";
    case AA_HBTN_SHOW: return t && !t->on ? "Show" : "Hide";
    case AA_HBTN_SIZE:
        snprintf(size, sizeof size, aa_tr("Size: %s"), aa_tr(aa_home_size_name(t ? t->size : 0)));
        return size;
    default: return "Done";
    }
}
