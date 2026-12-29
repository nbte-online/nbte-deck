/* aa_model.c - see aa_model.h. */
#include "aa_model.h"
#include "aa_version.h"
#include "aa_lang.h"
#include "aa_home.h"      /* AA_HBTN_*: the order of Home's card buttons */
#include "aa_icons.h"      /* AA_ICONS: their order gives the ImageIDs of Deck_ALL_Images.zip */

#ifdef QNX_TARGET
#include "qnxmini.h"
#else
#include <stdio.h>
#include <string.h>
#endif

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

/* One "app" or "htile" row (Home: id name size on info). */
static const char *parse_app(AaApp *a, const char *p, int home) {
    char val[24];
    p = field(p, a->id, sizeof a->id);
    p = field(p, a->name, sizeof a->name);
    if (home) {
        p = field(p, val, sizeof val);
        p = field(p, val, sizeof val);
        a->hidden = !strcmp(val, "0");
        return field(p, a->summary, sizeof a->summary);
    }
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
    return p;
}

/* One "run" row: id name KB percent state. */
static const char *parse_run(AaApp *a, const char *p) {
    char val[24];
    p = field(p, a->id, sizeof a->id);
    p = field(p, a->name, sizeof a->name);
    p = field(p, val, sizeof val);
    a->run_kb = to_int(val);
    p = field(p, val, sizeof val);
    a->run_percent = to_int(val);
    p = field(p, val, sizeof val);
    a->run_state = to_int(val);
    return p;
}

/* A key with one number or word after it. */
static void parse_value(AaModel *m, const char *key, const char *val) {
    if (!strcmp(key, "view")) m->card = !strcmp(val, "card") ? 1 : !strcmp(val, "connect") ? 2 : 0;
    else if (!strcmp(key, "layout")) m->list = !strcmp(val, "list");
    else if (!strcmp(key, "sel")) m->sel = to_int(val);
    else if (!strcmp(key, "button")) m->button = to_int(val);
    else if (!strcmp(key, "progress")) m->progress = to_int(val);
    else if (!strcmp(key, "restart")) m->restart = to_int(val);
    else if (!strcmp(key, "mode") && !strcmp(val, "themes")) m->themes = 1;
    else if (!strcmp(key, "mode")) m->apps_mode = !strcmp(val, "apps") ? 1 : !strcmp(val, "home") ? 2
                                                   : !strcmp(val, "running") ? AA_LIST_RUNNING : 0;
    else if (!strcmp(key, "free")) m->free_mb = to_int(val);
    else if (!strcmp(key, "tab")) m->tab = to_int(val);
    else if (!strcmp(key, "edit")) m->edit = to_int(val);
}

void aa_parse(AaModel *m, const char *text) {
    memset(m, 0, sizeof *m);
    m->progress = -1;
    char key[16], val[24];
    for (const char *p = text; *p;) {
        p = field(p, key, sizeof key);
        int home = !strcmp(key, "htile");
        if ((home || !strcmp(key, "app")) && m->napps < AA_MAX_APPS) p = parse_app(&m->apps[m->napps++], p, home);
        else if (!strcmp(key, "run") && m->napps < AA_MAX_APPS) p = parse_run(&m->apps[m->napps++], p);
        else if (!strcmp(key, "tabs")) {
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
        } else {
            p = field(p, val, sizeof val);
            parse_value(m, key, val);
        }
        while (*p && *p != '\n') p++;
        if (*p) p++;
    }
    if (m->sel < -m->ntabs) m->sel = -m->ntabs;
    if (m->tab < 0 || m->tab >= m->ntabs) m->tab = 0;
    int rows = m->apps_mode == 2 ? m->napps : aa_rows_total(m);   /* Home: no first tile */
    if (m->sel >= rows) m->sel = rows ? rows - 1 : 0;
}

int aa_running_row(const AaModel *m) { return m->apps_mode == AA_LIST_APPS ? m->napps + 1 : -1; }

int aa_restart_row(const AaModel *m) {
    return m->restart ? m->napps + 1 + (m->apps_mode == AA_LIST_APPS) : -1;
}

int aa_rows_total(const AaModel *m) {
    if (m->apps_mode == AA_LIST_RUNNING) return m->napps;
    return 1 + m->napps + (m->apps_mode == AA_LIST_APPS) + (m->restart ? 1 : 0);
}

int aa_state(const AaApp *a) {
    if (!a->installed[0] || !strcmp(a->installed, "-")) return AA_NOT_INSTALLED;
    return aa_version_newer(a->latest, a->installed) ? AA_UPDATE : AA_INSTALLED;
}

/* An update alone keeps its blue arrow. */
int aa_badge_count(const AaApp *a) {
    return a->attention ? a->attention + (aa_state(a) == AA_UPDATE) : 0;
}

/* the first tile: Connect when the site says the car has no account, else Settings (the App Installer's own screen) */
int aa_connect_lead(const AaModel *m) { return !m->apps_mode && !m->account[0] && !m->link[0]; }
const char *aa_lead_name(const AaModel *m) {
    return m->apps_mode ? "App Installer" : aa_connect_lead(m) ? "Connect" : "Settings";
}
const char *aa_lead_note(const AaModel *m) {
    if (m->apps_mode) return "New apps and updates";
    return aa_connect_lead(m) ? "Link this car to nbte.online" : "Pairing, devices, status";
}
const char *aa_title(const AaModel *m) {
    static const char *const titles[] = {"Add apps", "Apps", "Home", "Running"};
    return titles[m->apps_mode];
}
const char *aa_empty_text(const AaModel *m) {
    if (m->apps_mode == AA_LIST_RUNNING) return "Reading the list...";
    if (m->apps_mode) return "No apps installed yet";
    if (m->ntabs && m->tab == 1) return "No community apps for this car yet";
    if (aa_connect_lead(m)) return "Connect this car to your nbte.online account first";
    if (m->themes && strcmp(m->link, "wait"))
        return m->link[0] ? "No internet: themes come from nbte.online" : "No more themes for this car yet";
    return !strcmp(m->link, "offline") ? "No internet: the apps come from your nbte.online account"
                                       : "Loading the catalog...";
}

int aa_lead_up(const AaModel *m) { return !m->apps_mode && m->ntabs > 0; }

int aa_button_count(const AaModel *m) {
    if (m->card == 2) return 1;
    if (m->nbuttons) return m->nbuttons;
    return m->progress >= 0 && m->progress < 100 && !m->error[0] ? 1 : 2;
}

const char *aa_button_label(const AaModel *m, int k) {
    if (m->card == 2 || k < 0 || k >= aa_button_count(m)) return "Back";
    if (m->nbuttons) return m->buttons[k];
    if (aa_button_count(m) == 1 || k) return "Back";
    return m->sel >= 1 && m->sel <= m->napps && aa_state(&m->apps[m->sel - 1]) == AA_UPDATE ? "Update" : "Install";
}

/* the length of the word in a running button's label ("Updating 15%": 8), 0 for the other labels */
static int work_word(const char *label) {
    const char *space = strchr(label, ' ');
    return space && space[1] >= '0' && space[1] <= '9' && strchr(space, '%') ? (int)(space - label) : 0;
}

const char *aa_button_text(const AaModel *m, int k) {
    static char text[48];
    char word[24];
    const char *label = aa_button_label(m, k);
    const int len = work_word(label);
    if (!len) return aa_tr(label);
    snprintf(word, sizeof word, "%.*s", len, label);
    snprintf(text, sizeof text, "%s%s", aa_tr(word), label + len);
    return text;
}

/* one of the card's buttons shows the percentage itself */
static int button_works(const AaModel *m) {
    for (int k = 0; k < m->nbuttons; k++) if (work_word(m->buttons[k])) return 1;
    return 0;
}

static int row_add(AaRow *rows, int n, int cap, int kind, int arg, const char *a, const char *b) {
    if (n >= cap) return n;
    AaRow *r = &rows[n];
    int k = 0;
    for (const char *p = a; p && *p && k < AA_ROW_TEXT - 1; p++) r->text[k++] = *p;
    for (const char *p = b; p && *p && k < AA_ROW_TEXT - 1; p++) r->text[k++] = *p;
    if (!k) r->text[k++] = ' ';                  /* an empty cell collapses the row */
    r->text[k] = 0;
    r->kind = kind;
    r->arg = arg;
    r->image = 0;
    return n + 1;
}

/* characters of one native list row: a stock list row is about 680 px wide at 1440x540 and clips past ~32 */
enum { AA_WRAP = 30 };

/* bytes of the first `chars` UTF-8 characters of text (all of it when shorter), within cap bytes */
static int utf8_prefix(const char *text, int chars, int cap) {
    int at = 0;
    for (int c = 0; c < chars && text[at]; c++) {
        int next = at + 1;
        while ((text[next] & 0xc0) == 0x80) next++;
        if (next > cap) break;
        at = next;
    }
    return at;
}

/* text in lines of at most width characters (UTF-8, Cyrillic counts one each), broken at spaces */
static int row_wrap(AaRow *rows, int n, int cap, const char *text, int width) {
    while (*text == ' ') text++;
    while (*text && n < cap) {
        int cut = utf8_prefix(text, width, AA_ROW_TEXT - 1);
        if (text[cut]) {
            int half = utf8_prefix(text, width / 2, cut), at = cut;
            while (at > half && text[at] != ' ') at--;
            if (text[at] == ' ') cut = at;
        }
        char line[AA_ROW_TEXT];
        memcpy(line, text, (size_t)cut);
        line[cut] = 0;
        n = row_add(rows, n, cap, AA_ROW_INFO, 0, line, 0);
        text += cut;
        while (*text == ' ') text++;
    }
    return n;
}

static const char *state_word(const AaApp *a) {
    int st = aa_state(a);
    return aa_tr(st == AA_UPDATE ? "Update to " : st == AA_INSTALLED ? "Installed " : "Get ");
}

static int utf8_chars(const char *text) {
    int chars = 0;
    for (const unsigned char *p = (const unsigned char *)text; *p; p++) chars += (*p & 0xc0) != 0x80;
    return chars;
}

/* characters an app's row of the list shows whole (its icon takes the first column; ~36 clip at 1440x540) */
enum { AA_LIST_FIT = 34 };

/* An app's row in the store: "Name  -  Update to 1.3.0". When that is too long (a long name, the Russian words), the
 * short form "Name - Update 1.3.0" (an installed app: the version alone), and the name cut with ".." if even that is
 * too long. In Apps (name_only) the name alone: the row is there to open the app (2026-12-21, owner: the version and
 * installed or not are App Installer's). */
static void app_line(const AaApp *a, int name_only, char line[AA_ROW_TEXT]) {
    int st = aa_state(a);
    if (name_only) {
        snprintf(line, AA_ROW_TEXT, "%s", a->name);
        if (utf8_chars(line) <= AA_LIST_FIT) return;
        int cut = utf8_prefix(a->name, AA_LIST_FIT - 2, AA_ROW_TEXT - 3);
        snprintf(line, AA_ROW_TEXT, "%.*s..", cut, a->name);
        return;
    }
    const char *ver = st == AA_INSTALLED ? a->installed : a->latest;
    snprintf(line, AA_ROW_TEXT, "%s  -  %s%s", a->name, state_word(a), ver);
    if (utf8_chars(line) <= AA_LIST_FIT) return;
    char tail[64];
    snprintf(tail, sizeof tail, " - %s%s", st == AA_UPDATE ? aa_tr("Update ") : st == AA_INSTALLED ? "" : aa_tr("Get "),
             ver);
    int room = AA_LIST_FIT - utf8_chars(tail);
    if (utf8_chars(a->name) <= room) { snprintf(line, AA_ROW_TEXT, "%s%s", a->name, tail); return; }
    int cut = utf8_prefix(a->name, room > 4 ? room - 2 : 2, AA_ROW_TEXT - 70);
    snprintf(line, AA_ROW_TEXT, "%.*s..%s", cut, a->name, tail);
}

/* ImageID of one of the generated icons by its exact id, 0 when there is none (aa_icon_image: the store's) */
static int own_image(const char *id) {
    for (int i = 0; i < (int)(sizeof AA_ICONS / sizeof AA_ICONS[0]); i++)
        if (!strcmp(AA_ICONS[i].id, id)) return i + 1;
    return 0;
}

/* The icon of an action row, by its English label (aa_button_label, aa_ctl's "buttons"), in the tiles' own style */
static int action_image(const char *label) {
    static const char *const kinds[][2] = {
        {"Install", "_install"}, {"Update", "_update"}, {"Installing", "_install"}, {"Updating", "_update"},
        {"Updated", "_done"}, {"Installed", "_done"},
        {"Open", "_open"},
        {"Remove", "_forget"}, {"Remove: sure?", "_forget"}, {"Back", "_back"},
    };
    const int len = work_word(label);
    for (int i = 0; i < (int)(sizeof kinds / sizeof kinds[0]); i++)
        if (len ? !strncmp(label, kinds[i][0], (size_t)len) && !kinds[i][0][len] : !strcmp(label, kinds[i][0]))
            return own_image(kinds[i][1]);
    return 0;
}

void aa_run_line(const AaApp *a, char *out, int cap) {
    int tenths = (a->run_kb * 10 + 512) / 1024;
    if (a->run_state == 1) { snprintf(out, (size_t)cap, aa_tr("Stop %s: sure?"), a->name); return; }
    int k = snprintf(out, (size_t)cap, "%s  -  %d.%d %s", a->name, tenths / 10, tenths % 10, aa_tr("MB"));
    if (a->run_percent >= 0 && k < cap) snprintf(out + k, (size_t)(cap - k), "  %d%%", a->run_percent);
}

/* The running apps, then the free memory and what a stop does. */
static int running_rows(const AaModel *m, AaRow *rows, int cap) {
    char line[AA_ROW_TEXT];
    int n = 0;
    if (!m->napps) return row_wrap(rows, n, cap, aa_tr(aa_empty_text(m)), AA_WRAP);
    for (int i = 0; i < m->napps && n < cap; i++) {
        const AaApp *a = &m->apps[i];
        aa_run_line(a, line, sizeof line);
        n = row_add(rows, n, cap, a->run_state == 2 ? AA_ROW_INFO : AA_ROW_TAP, i, line, 0);
        rows[n - 1].image = a->run_state == 1 ? own_image("_forget") : aa_icon_image(a->id);
    }
    if (m->free_mb > 0) {
        snprintf(line, sizeof line, aa_tr("Free memory: %d MB"), m->free_mb);
        n = row_add(rows, n, cap, AA_ROW_INFO, 0, line, 0);
    }
    return row_wrap(rows, n, cap, m->status[0] ? m->status : aa_tr("Press an app to stop it"), AA_WRAP);
}

static int list_rows(const AaModel *m, AaRow *rows, int cap) {
    int n = 0;
    if (m->ntabs) {      /* one filter row, as iDrive's own option rows: a press shows the next source (tap -ntabs+t) */
        int next = (m->tab + 1) % m->ntabs;
        int before = n;
        n = row_add(rows, n, cap, AA_ROW_TAP, next - m->ntabs, aa_tr("Show: "), aa_tr(m->tabs[m->tab]));
        if (n > before) rows[n - 1].image = own_image("_switch");     /* two arrows: the row changes when pressed */
        n = row_add(rows, n, cap, AA_ROW_INFO, 0, aa_tr(m->tab == 1 ? "From other developers"
                                                                     : "Made and checked by nbte.online"), 0);
    }
    if (!m->themes || aa_connect_lead(m)) {          /* App Installer's settings are not the Themes app's business */
        n = row_add(rows, n, cap, AA_ROW_TAP, 0, aa_tr(aa_lead_name(m)), 0);
        if (n) rows[n - 1].image = aa_icon_image(aa_lead_icon(m));
    }
    for (int i = 0; i < m->napps; i++) {
        char line[AA_ROW_TEXT];
        app_line(&m->apps[i], m->apps_mode != 0, line);
        n = row_add(rows, n, cap, AA_ROW_TAP, i + 1, line, 0);
        if (n) rows[n - 1].image = aa_icon_image(m->apps[i].id);
    }
    if (aa_running_row(m) >= 0 && n < cap) {
        n = row_add(rows, n, cap, AA_ROW_TAP, aa_running_row(m), aa_tr("Running"), 0);
        rows[n - 1].image = own_image("_status");
    }
    if (m->restart && !m->themes && n < cap) {       /* a theme needs none */
        n = row_add(rows, n, cap, AA_ROW_TAP, aa_restart_row(m),
                    aa_tr(m->restart == 2 ? "Restarting iDrive..." : "Restart iDrive now"), 0);
        rows[n - 1].image = own_image("_restart");
    }
    if (!m->napps) n = row_wrap(rows, n, cap, aa_tr(aa_empty_text(m)), AA_WRAP);
    return n;
}

static int connect_rows(const AaModel *m, AaRow *rows, int cap) {
    int n = row_add(rows, 0, cap, AA_ROW_INFO, 0, aa_tr("Link this car to your account"), 0);
    if (m->code[0]) {
        char left[48];
        int s = m->code_s < 0 ? 0 : m->code_s > 999 ? 999 : m->code_s, k = 0;
        if (s >= 100) left[k++] = (char)('0' + s / 100);
        if (s >= 10) left[k++] = (char)('0' + s / 10 % 10);
        left[k++] = (char)('0' + s % 10);
        left[k] = 0;
        n = row_add(rows, n, cap, AA_ROW_INFO, 0, aa_tr("Code: "), m->code);
        if (n && n <= cap) {
            AaRow *r = &rows[n - 1];
            const char *parts[3] = {"   (", aa_tr("Good for "), left};
            int len = (int)strlen(r->text);
            for (int i = 0; i < 3; i++)
                for (const char *p = parts[i]; *p && len < AA_ROW_TEXT - 3; p++) r->text[len++] = *p;
            const char *unit = aa_tr(" s");
            for (const char *p = unit; *p && len < AA_ROW_TEXT - 2; p++) r->text[len++] = *p;
            r->text[len++] = ')';
            r->text[len] = 0;
        }
    } else {
        const char *wait = m->error[0] ? m->error : aa_tr("Getting a code from nbte.online...");
        n = row_add(rows, n, cap, AA_ROW_INFO, 0, wait, 0);
    }
    if (n < cap) {
        n = row_add(rows, n, cap, AA_ROW_BUTTON, 0, aa_tr("Back"), 0);
        rows[n - 1].image = action_image("Back");
    }
    n = row_wrap(rows, n, cap, aa_tr("On your phone: nbte.online > My cars > Add a car, then type this code"), AA_WRAP);
    return row_wrap(rows, n, cap, aa_tr("Then 6 digits show on the site and here: the same? Press Approve"), AA_WRAP);
}

/* " 40%" for a progress of 0..99 (a static buffer: used at once by row_add) */
static const char *progress_text(int progress) {
    static char pct[6];
    int k = 0;
    pct[k++] = ' ';
    if (progress >= 10) pct[k++] = (char)('0' + progress / 10 % 10);
    pct[k++] = (char)('0' + progress % 10);
    pct[k++] = '%';
    pct[k] = 0;
    return pct;
}

static int card_rows(const AaModel *m, AaRow *rows, int cap) {
    const AaApp *a = &m->apps[m->sel - 1];
    int n = 0;
    /* while a job runs the action button goes and only Back is left; its percentage takes the action's row, so the
       rows under the HMI's focus (which keeps its row number over a new model) stay where they were */
    const int working = m->status[0] && m->progress >= 0 && m->progress < 100 && !m->nbuttons && m->card != 2;
    if (working) n = row_add(rows, n, cap, AA_ROW_INFO, 0, m->status, progress_text(m->progress));
    for (int k = 0; k < aa_button_count(m); k++) {  /* actions on top: the list's focus starts on its first row */
        int before = n;
        n = row_add(rows, n, cap, AA_ROW_BUTTON, k, aa_button_text(m, k), 0);
        if (n > before) rows[n - 1].image = action_image(aa_button_label(m, k));
    }
    n = row_add(rows, n, cap, AA_ROW_INFO, 0, a->name, 0);
    if (n) rows[n - 1].image = aa_icon_image(a->id);
    n = row_add(rows, n, cap, AA_ROW_INFO, 0, state_word(a), aa_state(a) == AA_INSTALLED ? a->installed : a->latest);
    /* a percentage only while the work runs: the final "Installed X. Restart iDrive ..." (progress stays 100) wraps */
    if (m->status[0] && m->progress >= 0 && m->progress < 100) {
        if (!working)
            n = row_add(rows, n, cap, AA_ROW_INFO, 0, m->status, button_works(m) ? 0 : progress_text(m->progress));
    } else if (m->status[0]) {
        n = row_wrap(rows, n, cap, m->status, AA_WRAP);
    }
    if (m->error[0]) n = row_wrap(rows, n, cap, m->error, AA_WRAP);
    if (a->reason[0]) n = row_wrap(rows, n, cap, a->reason, AA_WRAP);
    if (m->note[0] && !a->reason[0]) n = row_wrap(rows, n, cap, m->note, AA_WRAP);
    return row_wrap(rows, n, cap, a->summary, AA_WRAP);
}

int aa_icon_image(const char *id) {
    int store = 0;
    for (int i = 0; i < (int)(sizeof AA_ICONS / sizeof AA_ICONS[0]); i++) {
        if (id && !strcmp(AA_ICONS[i].id, id)) return i + 1;
        if (!strcmp(AA_ICONS[i].id, "_store")) store = i + 1;
    }
    return store;
}

const char *aa_lead_icon(const AaModel *m) {
    return m->apps_mode ? "_store" : aa_connect_lead(m) ? "_connect" : "_settings";
}

/* Home: a row a tile, its live line after the name; arranging also lists the hidden ones, the carried one marked */
static int home_rows(const AaModel *m, AaRow *rows, int cap) {
    int n = 0;
    for (int i = 0; i < m->napps; i++) {
        const AaApp *a = &m->apps[i];
        const char *mark = m->edit == 2 && i == m->sel ? "\xc2\xbb " : "";      /* >> the tile on the knob */
        n = row_add(rows, n, cap, AA_ROW_TAP, i, mark, aa_tr(a->name));
        if (!n || n > cap) continue;
        AaRow *r = &rows[n - 1];
        r->image = aa_icon_image(!strcmp(a->id, "#apps") ? "Apps" : a->id);
        const char *more = a->hidden ? aa_tr("hidden") : a->summary;
        if (!more[0]) continue;
        int len = (int)strlen(r->text);
        for (const char *p = "  -  "; *p && len < AA_ROW_TEXT - 1; p++) r->text[len++] = *p;
        for (const char *p = more; *p && len < AA_ROW_TEXT - 1; p++) r->text[len++] = *p;
        r->text[len] = 0;
    }
    return n;
}

/* Home's card: the tile, then its options as buttons (the model's labels) */
static int home_card_rows(const AaModel *m, AaRow *rows, int cap) {
    const AaApp *a = &m->apps[m->sel];
    int n = 0;
    static const char *const kHomeIcons[AA_HBTNS] = {"_move", "_show", "_size", "_done"};   /* AA_HBTN_* order */
    for (int k = 0; k < m->nbuttons; k++) {
        int before = n;
        n = row_add(rows, n, cap, AA_ROW_BUTTON, k, aa_tr(m->buttons[k]), 0);
        if (n > before && k < AA_HBTNS)
            rows[n - 1].image = own_image(k == AA_HBTN_SHOW && !strcmp(m->buttons[k], "Hide") ? "_hide"
                                                                                                : kHomeIcons[k]);
    }
    n = row_add(rows, n, cap, AA_ROW_INFO, 0, aa_tr(a->name), 0);
    if (n && n <= cap) rows[n - 1].image = aa_icon_image(!strcmp(a->id, "#apps") ? "Apps" : a->id);
    return n;
}

int aa_native_rows(const AaModel *m, AaRow *rows, int cap) {
    if (m->apps_mode == 2) {
        if (m->card && m->sel >= 0 && m->sel < m->napps) return home_card_rows(m, rows, cap);
        return home_rows(m, rows, cap);
    }
    if (m->apps_mode == AA_LIST_RUNNING) return running_rows(m, rows, cap);
    if (m->card == 2) return connect_rows(m, rows, cap);
    if (m->card && m->sel >= 1 && m->sel <= m->napps) return card_rows(m, rows, cap);
    return list_rows(m, rows, cap);
}

int aa_native_focus(const AaModel *m, const AaRow *rows, int n) {
    int kind = m->card ? AA_ROW_BUTTON : AA_ROW_TAP, arg = m->card ? m->button : m->sel;
    for (int r = 0; r < n; r++)
        if (rows[r].kind == kind && rows[r].arg == arg) return r;
    return 0;
}
