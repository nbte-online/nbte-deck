/* aa_ctl_host.c - host test of the app screens' state (src/aa_ctl.c): catalog chunks, ring, press, consent, restart row,
 * the store's tabs, the apps mode (manager) and taps.
 * Built and run by build.sh: build/aa_ctl_host prints FAIL lines and exits 1 on any failure.
 */
#include <stdio.h>
#include <string.h>
#include "aa_ctl.h"
#include "aa_lang.h"
#include "aa_procs.h"
#include "aa_ui.h"
#include "aa_version.h"
#include "nbte_deck_rows.h"

static int failures;

#define CHECK(cond) do { if (!(cond)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #cond); failures++; } } while (0)

static const char CATALOG[] = "account\towner\napp\tHeroSwap\tHero\tswap\t1.0.0\t1.1.0\napp\tRCDash\tDash\tdash\t-\t2.0.0\n"
                              "app\tnf-aa\tAndroid Auto\tphone\t-\t1.0\tc\t12\t3";

static void test_versions(void) {
    CHECK(aa_version_newer("1.6.2", "1.6.1"));
    CHECK(aa_version_newer("1.10.0", "1.9.9"));
    CHECK(!aa_version_newer("0.3.1", "0.4.0"));                 /* a newer build than the catalog: no Update */
    CHECK(!aa_version_newer("1.6.2", "1.6.2"));
    CHECK(aa_version_newer("0.2.0", "0.2.0-alpha.1"));
    CHECK(!aa_version_newer("0.2.0-alpha.1", "0.2.0"));
    CHECK(aa_version_newer("0.2.0-beta.1", "0.2.0-alpha.1"));
    CHECK(!aa_version_newer("", "1.0"));
}

static int has(const AaCtl *a, const char *line) {
    static char model[AA_CAT_CAP + 512];
    aa_ctl_model(a, model, sizeof model);
    return strstr(model, line) != 0;
}

static void test_catalog_chunks(AaCtl *a) {
    unsigned total = (unsigned)strlen(CATALOG);
    CHECK(aa_ctl_catalog(a, 0, total, (const uint8_t *)CATALOG, 20) == 0);
    CHECK(aa_ctl_catalog(a, 20, total + 1, (const uint8_t *)CATALOG + 20, 5) == -1);   /* total changed */
    CHECK(aa_ctl_catalog(a, 20, total, (const uint8_t *)CATALOG + 20, total - 20) == 1);
    CHECK(aa_ctl_catalog(a, 0, AA_CAT_CAP, (const uint8_t *)CATALOG, 4) == -1);       /* too big */
    CHECK(aa_ctl_count(a) == 2);
    char id[33];
    CHECK(aa_ctl_field(a, 1, 1, id, sizeof id) == 0 && !strcmp(id, "RCDash"));
    CHECK(has(a, "app\tRCDash\tDash\tdash\t-\t2.0.0\t\t\nview\tlist\n"));          /* ours only, newline added */
    CHECK(has(a, "tabs\tnbte.online apps\tCommunity apps\ntab\t0\n"));
    CHECK(!has(a, "layout\t"));                                                         /* the grid by default */
    a->list_layout = 1;
    CHECK(has(a, "layout\tlist\n"));
    a->list_layout = 0;
}

static void test_ring_and_install(AaCtl *a) {
    aa_ctl_command(a, "ring 9", 0);
    CHECK(a->sel == 2);                                  /* clamped to the last app (tile 0 is Connect / Settings) */
    aa_ctl_command(a, "ring -1", 0);
    aa_ctl_command(a, "press", 0);
    CHECK(a->card && a->button == 0 && has(a, "buttons\tOpen\tUpdate\tRemove\tBack\n"));   /* installed: as in Apps */
    aa_ctl_command(a, "ring 1", 0);                      /* Update */
    aa_ctl_command(a, "press", 100);
    CHECK(!strcmp(a->want, "install HeroSwap") && a->progress == 0);
    CHECK(!aa_ctl_consents(a, "RCDash", 101));
    long expires = a->consent_until;                     /* a long download keeps the consent, a silent one does not */
    aa_ctl_renew(a, expires);
    CHECK(a->consent_until == expires + AA_CONSENT_S);
    aa_ctl_renew(a, a->consent_until + 1);
    CHECK(a->consent_until == expires + AA_CONSENT_S);
    a->consent_until = expires;
    CHECK(aa_ctl_consents(a, "HeroSwap", 101));
    CHECK(!aa_ctl_consents(a, "HeroSwap", 102));          /* one install per press */
    /* busy: the same buttons, so the native list's focus row keeps its action; only Back works until the job ends */
    CHECK(has(a, "buttons\tOpen\tUpdating 0%\tRemove\tBack\n"));
    a->progress = 15;
    CHECK(has(a, "buttons\tOpen\tUpdating 15%\tRemove\tBack\n"));
    aa_ctl_command(a, "ring 9", 0);
    aa_ctl_command(a, "press", 0);                       /* Back while it runs, then the card again */
    aa_ctl_command(a, "press", 0);
    CHECK(has(a, "buttons\tOpen\tUpdating 15%\tRemove\tBack\n"));
    snprintf(a->error, sizeof a->error, "no network");   /* failed: Update can be pressed again */
    CHECK(has(a, "buttons\tOpen\tUpdate\tRemove\tBack\n"));
    a->error[0] = 0;
    a->progress = 0;
    aa_ctl_command(a, "ring -9", 0);
    aa_ctl_command(a, "ring 1", 0);
    aa_ctl_command(a, "press", 0);                       /* Update again while it runs: nothing */
    CHECK(a->card && !aa_ctl_consents(a, "HeroSwap", 103) && a->progress == 0);
    a->progress = 100;                                   /* done: the installed version is the latest now */
    {
        static const char done[] = "account\towner\napp\tHeroSwap\tHero\tswap\t1.1.0\t1.1.0\n";
        CHECK(aa_ctl_catalog(a, 0, (unsigned)strlen(done), (const uint8_t *)done, (unsigned)strlen(done)) == 1);
    }
    CHECK(has(a, "buttons\tOpen\tUpdated\tRemove\tBack\n"));     /* the slot stays: no Remove under the focus */
    aa_ctl_command(a, "press", 0);
    CHECK(a->card && !a->action);
    aa_ctl_command(a, "ring 9", 0);
    aa_ctl_command(a, "press", 0);
    CHECK(!a->card && !has(a, "Updated"));
    unsigned total = (unsigned)strlen(CATALOG);           /* the rest of the tests go on from the job running */
    CHECK(aa_ctl_catalog(a, 0, total, (const uint8_t *)CATALOG, total) == 1);
    a->progress = 0;
}

/* after an install its slot says Installed and does nothing: not Install again, not Remove under the focus */
static void test_installed_slot(AaCtl *a) {
    static const char cat[] = "account\towner\napp\tDiag\tDiag\tlogs\t-\t0.2.2\n";
    static AaCtl kept;
    kept = *a;
    a->progress = -1;                                    /* the job of the tests before is over */
    CHECK(aa_ctl_catalog(a, 0, (unsigned)strlen(cat), (const uint8_t *)cat, (unsigned)strlen(cat)) == 1);
    aa_ctl_local(a, "app\tWeather\tWeather\t-\t1.7.0\n");
    aa_ctl_command(a, "open", 0);
    aa_ctl_command(a, "tap 1", 0);
    CHECK(has(a, "buttons\tInstall\tBack\n"));
    aa_ctl_command(a, "press", 0);
    CHECK(!strcmp(a->want, "install Diag") && has(a, "buttons\tInstalling 0%\tBack\n"));
    a->progress = 100;
    aa_ctl_local(a, "app\tDiag\tDiag\t-\t0.2.2\n");
    CHECK(has(a, "buttons\tInstalled\tRemove\tBack\n"));
    a->want[0] = 0;
    aa_ctl_command(a, "press", 0);
    CHECK(a->card && !a->action && !a->confirm && !a->want[0]);
    aa_ctl_local(a, "app\tDiag\tDiag\t-\t0.2.2\t-\t-\theadless\n");
    aa_ctl_ready(a);                                     /* a theme: there is nothing to open */
    CHECK(has(a, "buttons\tInstalled\tRemove\tBack\n"));
    aa_ctl_local(a, "app\tDiag\tDiag\t-\t0.2.2\n");
    aa_ctl_ready(a);
    CHECK(has(a, "buttons\tOpen\tRemove\tBack\n"));
    aa_ctl_command(a, "back", 0);
    aa_ctl_command(a, "tap 1", 0);
    CHECK(has(a, "buttons\tOpen\tRemove\tBack\n"));
    *a = kept;
}

static void test_settings_tile(AaCtl *a) {
    CHECK(aa_ctl_paired(a));
    a->sel = 0;
    aa_ctl_command(a, "press", 0);                       /* paired: Settings closes the window */
    CHECK(a->action == AA_ACT_SETTINGS && !a->open && has(a, "quit\n"));
    a->action = AA_ACT_NONE;
    a->sel = 2;
    aa_ctl_command(a, "open", 0);
    CHECK(a->sel == -AA_TABS);                           /* the HMI list opens on its first row: the first tab */
    a->sel = 1;
    aa_ctl_command(a, "press", 0);
    CHECK(a->card == AA_CARD_APP);
    aa_ctl_command(a, "back", 0);
    CHECK(!a->card);
}

static void test_restart_row(AaCtl *a) {
    a->progress = 100;
    CHECK(aa_ctl_rows(a) == 3);
    a->restart = 1;
    CHECK(aa_ctl_rows(a) == 4 && has(a, "restart\t1\n"));
    aa_ctl_command(a, "ring 5", 0);
    CHECK(a->sel == 3);
    a->progress = 50;                                    /* an install still running: the row waits */
    aa_ctl_command(a, "press", 0);
    CHECK(a->restart == 1 && !a->card);
    a->progress = 100;
    aa_ctl_command(a, "press", 0);
    CHECK(a->restart == 2);
    aa_ctl_command(a, "close", 0);
    CHECK(has(a, "quit\n"));
}

static void test_tabs_and_taps(AaCtl *a) {
    aa_ctl_command(a, "open", 0);
    CHECK(a->sel == -2 && a->tab == 0);                  /* the store opens on its first tab: the list turns no higher */
    aa_ctl_command(a, "ring 1", 0);                      /* Community focused, not shown yet */
    CHECK(a->sel == -1 && a->tab == 0);
    aa_ctl_command(a, "press", 0);                       /* pressed: shown, the focus stays */
    CHECK(a->sel == -1 && a->tab == 1 && aa_ctl_count(a) == 1 && has(a, "app\tnf-aa\tAndroid Auto\tphone\t-\t1.0\t12\t3\n"));
    aa_ctl_command(a, "ring -5", 0);
    CHECK(a->sel == -2 && a->tab == 1);
    aa_ctl_command(a, "press", 0);                       /* back to Official */
    CHECK(a->tab == 0);
    aa_ctl_command(a, "tap -1", 0);                      /* a tapped tab: shown and focused */
    CHECK(a->tab == 1 && a->sel == -1);
    aa_ctl_command(a, "ring 1", 0);                      /* the gear (Settings) is row 0, then the tiles */
    CHECK(a->sel == 0);
    aa_ctl_command(a, "tap 1", 50);                      /* a tapped tile: its card */
    CHECK(a->card == AA_CARD_APP && has(a, "buttons\tInstall\tBack\n"));
    aa_ctl_command(a, "tapb 0", 50);
    CHECK(!strcmp(a->want, "install nf-aa"));
    CHECK(aa_ctl_consents(a, "NBTManager", 51) && aa_ctl_consents(a, "AndroidAuto", 52));   /* its packages */
    CHECK(aa_ctl_consents(a, "Other", 53) && !aa_ctl_consents(a, "More", 54));             /* AA_CONSENT_MAX */
    a->progress = -1;
    aa_ctl_command(a, "tapb 1", 0);                      /* Back */
    CHECK(!a->card);
    aa_ctl_command(a, "tapback", 0);                     /* the header: the window goes, to the main screen */
    CHECK(!a->open && a->action == AA_ACT_SETTINGS);
    a->action = AA_ACT_NONE;
}

static void test_attention(AaCtl *a) {
    static AaModel m;
    static char model[16384];
    aa_ctl_local(a, "app\tWeather\tWeather\t-\t1.7.0\t1\tSetup\napp\tHeroSwap\tHero\t-\t1.0.0\t99\tFix it\n");
    aa_ctl_command(a, "open apps", 0);
    aa_ctl_model(a, model, sizeof model);
    aa_parse(&m, model);
    CHECK(aa_ctl_updates(a) == 1);
    CHECK(aa_badge_count(&m.apps[0]) == 1 && !strcmp(m.apps[0].reason, "Setup"));
    CHECK(aa_badge_count(&m.apps[1]) == 100 && !strcmp(m.apps[1].reason, "Fix it"));
    aa_parse(&m, CATALOG);
    CHECK(aa_badge_count(&m.apps[0]) == 0 && aa_state(&m.apps[0]) == AA_UPDATE);
}

static void test_apps_mode(AaCtl *a) {
    aa_ctl_local(a, "app\tWeather\tWeather\t-\t1.7.0\napp\tHeroSwap\tHeroSwap\t-\t1.0.0\n");
    aa_ctl_local(a, "app\tApps\tApps\t-\t0.4.2\napp\tDeck\tApp Installer\t-\t1.7.0\n"
                    "app\tWeather\tWeather\t-\t1.7.0\napp\tHeroSwap\tHeroSwap\t-\t1.0.0\n");
    aa_ctl_command(a, "open apps", 0);
    CHECK(!has(a, "app\tApps\t") && !has(a, "app\tDeck\t"));   /* Apps itself and App Installer: no rows */
    CHECK(a->mode == AA_MODE_APPS && aa_ctl_count(a) == 2 && has(a, "mode\tapps\n") && !has(a, "tabs\t"));
    CHECK(!has(a, "app\tRCDash\t"));                   /* an official app not installed: only in the store */
    CHECK(!has(a, "app\tnf-aa\t"));                       /* community apps stay in the store */
    CHECK(has(a, "app\tHeroSwap\tHeroSwap\tswap\t1.0.0\t1.1.0\t\t\n"));   /* summary, latest from the catalog */
    aa_ctl_command(a, "ring -3", 0);
    CHECK(a->sel == 0);                                  /* no tabs here */
    aa_ctl_command(a, "tap 1", 0);                       /* an installed app opens at once */
    CHECK(a->action == AA_ACT_OPEN && !a->open && !strcmp(a->target, "Weather") && !a->card);
    a->action = AA_ACT_NONE;
    aa_ctl_command(a, "open apps:HeroSwap", 0);          /* Apps found no screen: the store's card */
    CHECK(a->mode == AA_MODE_STORE && a->card && aa_ctl_level(a) == 2);
    CHECK(has(a, "buttons\tOpen\tUpdate\tRemove\tBack\n"));
    aa_ctl_command(a, "ring 2", 0);
    aa_ctl_command(a, "press", 0);
    CHECK(has(a, "Remove: sure?") && a->action == AA_ACT_NONE);
    aa_ctl_command(a, "press", 0);
    CHECK(a->action == AA_ACT_REMOVE && !strcmp(a->target, "HeroSwap") && !a->card && a->mode == AA_MODE_APPS);
    a->action = AA_ACT_NONE;
    aa_ctl_command(a, "open apps:HeroSwap", 0);
    aa_ctl_command(a, "back", 0);                        /* Back: straight to Apps, on HeroSwap's row */
    CHECK(a->mode == AA_MODE_APPS && !a->card && aa_ctl_level(a) == 0 && a->sel == 2);
    aa_ctl_local(a, "app\tWeather\tWeather\t-\t1.7.0\n");
    CHECK(aa_ctl_count(a) == 1 && !has(a, "app\tHeroSwap\t"));   /* removed: its row goes */
    aa_ctl_local(a, "app\tWeather\tWeather\t-\t1.7.0\napp\tHeroSwap\tHeroSwap\t-\t1.0.0\n");
    aa_ctl_command(a, "open apps @2", 0);                /* Back from an app: the HMI list is still on row 2 */
    CHECK(a->mode == AA_MODE_APPS && a->sel == 2);
    aa_ctl_command(a, "open apps @99", 0);
    CHECK(a->sel == aa_ctl_rows(a) - 1);
    aa_ctl_command(a, "open apps", 0);
    CHECK(a->sel == 0);
    aa_ctl_command(a, "press", 0);                       /* the first tile: the store, in the same window */
    CHECK(a->mode == AA_MODE_STORE && a->from_apps && aa_ctl_level(a) == 1 && !strcmp(a->want, "catalog"));
    aa_ctl_command(a, "tap 1", 0);
    CHECK(aa_ctl_level(a) == 2);
    aa_ctl_command(a, "back", 0);
    aa_ctl_command(a, "back", 0);                        /* Back from the store: the apps again */
    CHECK(a->mode == AA_MODE_APPS && aa_ctl_level(a) == 0);
    aa_ctl_command(a, "close", 0);
}

/* a headless app (Diag): its tile shows its card here with deck-qnx's note, no Open; Back to its row */
/* the store page with tiles: its JSON, a card from a tile, Back and Remove there */
static void test_store_page(AaCtl *a) {
    char out[4096];
    aa_ctl_init(a);
    snprintf(a->cat, sizeof a->cat, "%s\napp\tOdd\tSay \"hi\"\ta\\b\t-\t1.0", CATALOG);
    aa_ctl_local(a, "app\tHeroSwap\tHero\t-\t1.0.0\n");
    int len = aa_ctl_store_json(a, "ru", out, sizeof out);
    CHECK(len == (int)strlen(out) && len > 0);
    CHECK(strstr(out, "{\"paired\":true,\"known\":true,") == out && strstr(out, "\"language\":\"ru\""));
    CHECK(!strstr(out, "owner"));                        /* the account's name stays on the unit */
    CHECK(strstr(out, "\"installed\":\"1.0.0\",\"latest\":\"1.1.0\",\"update\":true,\"community\":false}"));
    CHECK(strstr(out, "\"id\":\"RCDash\"") && strstr(out, "\"installed\":\"\",\"latest\":\"2.0.0\",\"update\":false"));
    CHECK(strstr(out, "\"community\":true}"));
    CHECK(strstr(out, "Say \\\"hi\\\"") && strstr(out, "a\\\\b"));
    CHECK(aa_ctl_store_json(a, "ru", out, 100) == -1);

    aa_ctl_command(a, "open store:HeroSwap", 0);
    CHECK(a->open && a->card == AA_CARD_APP && aa_ctl_level(a) == 1 && a->from_grid);
    aa_ctl_command(a, "tapb 2", 0);                      /* Remove asks, then keeps the card */
    aa_ctl_command(a, "press", 0);
    CHECK(a->action == AA_ACT_REMOVE && !strcmp(a->target, "HeroSwap") && a->open && a->card);
    a->action = AA_ACT_NONE;
    aa_ctl_command(a, "tapb 99", 0);                     /* Back: the page again */
    CHECK(a->action == AA_ACT_OPEN && !strcmp(a->target, AA_GRID) && !a->open);
    a->action = AA_ACT_NONE;
    aa_ctl_command(a, "open store:nf-aa", 0);            /* the Community tab's card too */
    CHECK(a->card == AA_CARD_APP && a->tab == 1);
    aa_ctl_command(a, "open", 0);
    CHECK(!a->from_grid && !a->card);
    aa_ctl_command(a, "open store:Nothing", 0);          /* not in the catalog: the list */
    CHECK(a->open && !a->card && !a->from_grid);
}

static void test_headless_card(AaCtl *a) {
    aa_ctl_local(a, "app\tWeather\tWeather\t-\t1.7.0\t0\t\t-\n"
                    "app\tDiag\tDiag\t-\t0.2.2\t0\t\theadless\n");
    aa_ctl_command(a, "open apps", 0);
    CHECK(aa_ctl_count(a) == 2);
    aa_ctl_command(a, "tap 2", 0);
    CHECK(a->action == AA_ACT_NONE && a->card == AA_CARD_APP && a->mode == AA_MODE_APPS && aa_ctl_headless(a));
    CHECK(has(a, "buttons\tRemove\tBack\n") && !has(a, "\tOpen\t"));
    snprintf(a->note, sizeof a->note, "Logs now: 3 files");
    CHECK(has(a, "note\tLogs now: 3 files\n"));
    aa_ctl_command(a, "back", 0);
    CHECK(!a->card && a->sel == 2 && !has(a, "note\t"));
    a->note[0] = 0;
    aa_ctl_command(a, "tap 1", 0);                       /* an app with a screen still opens at once */
    CHECK(a->action == AA_ACT_OPEN && !strcmp(a->target, "Weather"));
    a->action = AA_ACT_NONE;
    aa_ctl_command(a, "close", 0);
    CHECK(aa_ctl_hidden_in_apps("Theme_amber") && !aa_ctl_hidden_in_apps("Themes"));  /* the Themes app shows it */
}

/* the head unit in Russian (owner 2026-12-18: always English): words, formats, the app's own summary_ru */
static void test_language(AaCtl *a) {
    char out[200];
    CHECK(!strcmp(aa_tr("Back"), "Back"));               /* English until the HMI says otherwise */
    aa_lang_set("ru");
    CHECK(!strcmp(aa_lang(), "ru") && !strcmp(aa_tr("Back"), "Назад") && !strcmp(aa_tr("Restart iDrive now"),
                                                                                  "Перезапустить iDrive"));
    CHECK(!strcmp(aa_tr("Weather"), "Weather"));         /* no translation: the text itself */
    snprintf(out, sizeof out, aa_tr("Downloading %s"), "Diag");
    CHECK(!strcmp(out, "Загрузка Diag"));
    aa_ctl_local(a, "app\tDiag\tDiag\tЛоггер для админов\t0.2.2\t0\t\theadless\n");
    aa_ctl_command(a, "open apps", 0);
    aa_ctl_field(a, 0, 3, out, sizeof out);
    CHECK(!strcmp(out, "Логгер для админов"));
    aa_ctl_command(a, "close", 0);
    aa_lang_set("en");
}

/* the daemon's model now as the native rows (addapps_view=native) -> rows; *focus: the row the list should be on */
static int native_rows(const AaCtl *a, AaRow *rows, int *focus) {
    static AaModel m;
    static char model[AA_CAT_CAP + 512];
    aa_ctl_model(a, model, sizeof model);
    aa_parse(&m, model);
    int n = aa_native_rows(&m, rows, AA_MAX_ROWS);
    *focus = aa_native_focus(&m, rows, n);
    return n;
}

/* "open themes": the Themes app adds themes with this window, so it holds the theme packages and nothing else */
static void test_themes_mode(void) {
    static AaCtl a;
    static AaRow rows[AA_MAX_ROWS];
    int focus;
    aa_ctl_init(&a);
    a.online = 1;
    aa_ctl_command(&a, "open themes", 0);
    CHECK(a.open && !strcmp(a.want, "catalog") && has(&a, "mode\tthemes\n") && has(&a, "link\twait\n"));
    int n = native_rows(&a, rows, &focus);
    CHECK(n == 1 && rows[0].kind != AA_ROW_TAP);          /* loading: no Settings and no tabs to press */
    a.online = 0;
    n = native_rows(&a, rows, &focus);
    CHECK(n >= 1 && !strncmp(rows[0].text, "No internet: themes", 19));
    aa_ctl_command(&a, "press", 0);
    CHECK(a.action == AA_ACT_NONE);                       /* App Installer's settings stay in App Installer */

    a.online = 1;
    aa_ctl_no_owner(&a);                                  /* not linked: the way to link is here */
    n = native_rows(&a, rows, &focus);
    CHECK(n >= 1 && rows[0].kind == AA_ROW_TAP && rows[0].arg == 0);
    aa_ctl_command(&a, "tap 0", 0);
    CHECK(a.card == AA_CARD_CONNECT && a.action == AA_ACT_PAIR);
    a.action = AA_ACT_NONE;
    aa_ctl_command(&a, "close", 0);

    snprintf(a.cat, sizeof a.cat, "%s\napp\tTheme_gold\tTheme: Gold\tgold\t-\t1.0.1"
             "\napp\tTheme_jdm\tTheme: JDM\tjdm\t1.0.0\t1.0.1", CATALOG);
    aa_ctl_command(&a, "open themes", 0);
    CHECK(aa_ctl_count(&a) == 2 && a.sel == 1 && !has(&a, "tabs\t") && !has(&a, "HeroSwap"));
    a.restart = 1;                                        /* another app's restart is not this list's row */
    n = native_rows(&a, rows, &focus);
    CHECK(n == 2 && rows[0].arg == 1 && rows[1].arg == 2 && focus == 0);
    CHECK(strstr(rows[0].text, "Gold") == rows[0].text && !strstr(rows[1].text, "Theme:"));
    aa_ctl_command(&a, "tap -1", 0);
    CHECK(a.sel == 1 && a.tab == 0 && !a.card);
    aa_ctl_command(&a, "tap 1", 0);
    CHECK(a.card == AA_CARD_APP && aa_ctl_level(&a) == 1);
    aa_ctl_command(&a, "press", 0);
    CHECK(!strcmp(a.want, "install Theme_gold"));
    a.want[0] = 0;
    aa_ctl_command(&a, "back", 0);
    CHECK(a.open && !a.card && a.themes && aa_ctl_level(&a) == 0);
    aa_ctl_command(&a, "tapback", 0);
    CHECK(!a.open && a.action == AA_ACT_NONE);
    aa_ctl_command(&a, "open", 0);                        /* App Installer's own list is whole again */
    CHECK(!a.themes && aa_ctl_count(&a) == 4 && has(&a, "HeroSwap"));
}

static void test_home_arrange(AaCtl *a);

/* what pidin -F "%a|%n|%d|" prints on a unit: a heading, its own complaints, stock programs, ours */
static const char PIDIN[] = "     pid|name| data|\ncouldn't fill_status()\n\n"
    "       1|procnto-smp-instr | 0|\n   90000|opt/hmi/ID5/bin/HmiMain3D | 185M|\n"
    " 8495148|var/opt/hmi/data/ID5/Plugins/Weather/weatherd | 204K|\n"
    " 8495200|var/opt/hmi/data/ID5/Plugins/Deck/deck-qnx | 564K|\n"
    " 8495300|var/opt/hmi/data/ID5/Plugins/HeroSwap/one | 8M|\n"
    " 8495301|var/opt/hmi/data/ID5/Plugins/HeroSwap/two | 100K|\n"
    " 8495400|var/opt/browser-wk/wkscreen-3e81b74f | 40M|\n";

static void test_procs(void) {
    static AaProcs now, before;
    char lines[AA_RUN_CAP];
    aa_procs_parse(&before, PIDIN);
    CHECK(before.n == 4 && !strcmp(before.p[0].app, "Browser") && !strcmp(before.p[3].app, "Weather"));   /* sorted */
    const AaProc *hero = aa_procs_find(&before, "HeroSwap");
    CHECK(hero && hero->npid == 2 && hero->pid[1] == 8495301 && hero->kb == 8292);
    CHECK(!aa_procs_find(&before, "HmiMain3D"));                                     /* never a stock program */
    now = before;
    before.at_ms = 1000;
    now.at_ms = 4000;
    before.p[3].cpu_ms = 500;
    now.p[3].cpu_ms = 860;
    now.p[2].pid[0]++;                                                               /* started again meanwhile */
    before.p[2].cpu_ms = now.p[2].cpu_ms = 10;
    aa_procs_usage(&now, &before);
    CHECK(now.p[3].percent == 12 && now.p[2].percent == -1);
    aa_procs_lines(&now, lines, sizeof lines);
    CHECK(strstr(lines, "HeroSwap\t8292\t-1\nWeather\t204\t12\n") != 0);
    CHECK(aa_procs_free_mb("CPU:ARM\nFreeMem:668Mb/2048Mb BootTime") == 668 && aa_procs_free_mb("") == -1);
}

/* Apps' "Running": rows, the question before a stop, Deck stays, Back */
static void test_running(AaCtl *a) {
    static const char LINES[] = "Browser\t40960\t3\nDeck\t564\t1\nWeather\t204\t-1\n";
    static AaRow rows[AA_MAX_ROWS];
    int focus, n;
    a->status[0] = 0;
    aa_ctl_local(a, "app\tDeck\tApp Installer\t-\t1.7.0\napp\tWeather\tWeather\t-\t1.7.0\n");
    aa_ctl_command(a, "open apps", 0);
    CHECK(aa_ctl_rows(a) == 3);                          /* App Installer, Weather, Running */
    aa_ctl_command(a, "tap 2", 0);
    CHECK(a->mode == AA_MODE_RUNNING && aa_ctl_level(a) == 1 && has(a, "mode\trunning\n"));
    aa_ctl_command(a, "press", 0);                       /* the list is not there yet */
    CHECK(a->action == AA_ACT_NONE);
    aa_ctl_running(a, LINES, 668);                       /* Browser is not among the installed ones: left out */
    CHECK(aa_ctl_rows(a) == 2 && has(a, "run\tDeck\tApp Installer\t564\t1\t2\nrun\tWeather\tWeather\t204\t-1\t0\n"));
    n = native_rows(a, rows, &focus);
    CHECK(n >= 4 && !strcmp(rows[0].text, "App Installer  -  0.6 MB  1%") && rows[0].kind == AA_ROW_INFO);
    CHECK(!strcmp(rows[1].text, "Weather  -  0.2 MB") && !strcmp(rows[2].text, "Free memory: 668 MB"));
    aa_ctl_command(a, "tap 0", 0);
    aa_ctl_command(a, "tap 0", 0);
    CHECK(a->action == AA_ACT_NONE);                     /* App Installer shows this list: it stays */
    aa_ctl_command(a, "tap 1", 0);
    CHECK(a->action == AA_ACT_NONE && has(a, "\t-1\t1\n"));
    aa_ctl_command(a, "ring -1", 0);                     /* turned away: asks again next time */
    aa_ctl_command(a, "ring 1", 0);
    aa_ctl_command(a, "press", 0);
    CHECK(a->action == AA_ACT_NONE);
    n = native_rows(a, rows, &focus);
    CHECK(!strcmp(rows[1].text, "Stop Weather: sure?") && focus == 1);
    aa_ctl_command(a, "press", 0);
    CHECK(a->action == AA_ACT_STOP && !strcmp(a->target, "Weather") && a->open);
    a->action = AA_ACT_NONE;
    aa_ctl_running(a, "Deck\t564\t1\n", 668);           /* it is gone: the focus stays on a row */
    CHECK(a->sel == 0);
    aa_ctl_command(a, "back", 0);
    CHECK(a->mode == AA_MODE_APPS && a->sel == 2 && a->open);
    aa_ctl_command(a, "open running", 0);
    CHECK(a->mode == AA_MODE_RUNNING);
    aa_ctl_command(a, "tapback", 0);
    CHECK(a->mode == AA_MODE_APPS && a->open);
    aa_ctl_command(a, "close", 0);
}

/* the own main menu (T57): the stock sections, Apps, the installed apps; a section press opens its HMI state */
static void test_home_mode(AaCtl *a) {
    static AaRow rows[AA_MAX_ROWS];
    int n, focus;
    static char avail[2048];
    aa_ctl_local(a, "app\tWeather\tWeather\t-\t1.7.0\napp\tDeck\tApp Installer\t-\t1.6.12\n");
    aa_ctl_home_available(a, avail, sizeof avail);
    CHECK(strstr(avail, "@20\tMedia/Radio\n") && strstr(avail, "#apps\tApps\n") && strstr(avail, "Weather\tWeather\n"));
    CHECK(!strstr(avail, "HeroSwap"));                   /* not installed: only Apps lists it to get */
    aa_home_load(&a->hm, "Weather\ton\tbig\n@40\toff\tsmall\nGone\ton\tsmall\n");
    aa_home_merge(&a->hm, avail);
    CHECK(a->hm.dirty && !strcmp(a->hm.t[0].id, "Weather") && a->hm.t[0].size == AA_SIZE_BIG);
    CHECK(aa_home_rows(&a->hm) == a->hm.n - 1);          /* Navigation hidden, "Gone" dropped */
    aa_ctl_command(a, "open home", 0);
    CHECK(a->mode == AA_MODE_HOME && a->home && a->sel == 0 && has(a, "mode\thome\n"));
    CHECK(has(a, "htile\tWeather\tWeather\tbig\t1\t") && !has(a, "htile\t@40\t"));
    n = native_rows(a, rows, &focus);                    /* native: a row a tile, a press opens it */
    CHECK(n == aa_home_rows(&a->hm) && !strcmp(rows[0].text, "Weather") && rows[0].kind == AA_ROW_TAP);
    CHECK(rows[1].arg == 1 && rows[1].image == aa_icon_image("@20") && rows[1].image != aa_icon_image("_store"));
    CHECK(focus == 0);
    aa_ctl_command(a, "tap 2", 0);                       /* Weather, Media, Communication */
    CHECK(a->action == AA_ACT_OPEN && !strcmp(a->target, "@30") && !a->open);
    a->action = AA_ACT_NONE;
    test_home_arrange(a);
}

/* Home arranging: a tile's card (Move, Show, Size), carrying it with the knob and with native rows, the Apps tile */
static void test_home_arrange(AaCtl *a) {
    static AaRow rows[AA_MAX_ROWS];
    int n, focus;
    static char saved[2048];
    aa_ctl_command(a, "open home", 0);
    aa_ctl_command(a, "edit", 0);                        /* MENU again: arranging, every tile listed */
    CHECK(a->hm.edit == AA_EDIT_ARRANGE && has(a, "htile\t@40\tNavigation\tsmall\t0\t") && aa_ctl_level(a) == 1);
    aa_ctl_command(a, "ring 1", 0);                      /* Navigation (hidden), right after Weather */
    aa_ctl_command(a, "press", 0);
    CHECK(a->hm.card && has(a, "buttons\tMove\tShow\tSize: small\tDone\n") && aa_ctl_level(a) == 2);
    n = native_rows(a, rows, &focus);                    /* the card: the options first, then the tile */
    CHECK(n == 5 && rows[0].kind == AA_ROW_BUTTON && !strcmp(rows[1].text, "Show") && rows[1].arg == 1);
    CHECK(!strcmp(rows[4].text, "Navigation") && rows[4].kind == AA_ROW_INFO && focus == 0);
    aa_ctl_command(a, "tapb 1", 0);                      /* Show */
    CHECK(a->hm.t[aa_home_index(&a->hm, a->sel)].on);
    aa_ctl_command(a, "tapb 2", 0);                      /* Size: wide */
    CHECK(a->hm.t[aa_home_index(&a->hm, a->sel)].size == AA_SIZE_WIDE);
    aa_ctl_command(a, "tapb 0", 0);                      /* Move: the knob carries it up to the top */
    CHECK(a->hm.edit == AA_EDIT_MOVE && !a->hm.card);
    n = native_rows(a, rows, &focus);                    /* the carried tile is marked */
    CHECK(!strcmp(rows[1].text, "\xc2\xbb Navigation") && focus == 1);
    aa_ctl_command(a, "ring -1", 0);
    CHECK(a->sel == 0 && !strcmp(a->hm.t[0].id, "@40"));
    aa_ctl_command(a, "press", 0);                       /* put down */
    CHECK(a->hm.edit == AA_EDIT_ARRANGE);
    aa_ctl_command(a, "press", 0);                       /* a native row press while moving: there and down */
    aa_ctl_command(a, "tapb 0", 0);
    aa_ctl_command(a, "tap 1", 0);
    CHECK(a->hm.edit == AA_EDIT_ARRANGE && a->sel == 1 && !strcmp(a->hm.t[1].id, "@40"));
    aa_ctl_command(a, "press", 0);
    aa_ctl_command(a, "tapb 0", 0);
    aa_ctl_command(a, "tap 0", 0);                       /* and back to the top */
    CHECK(a->hm.edit == AA_EDIT_ARRANGE && !strcmp(a->hm.t[0].id, "@40"));
    aa_ctl_command(a, "back", 0);
    CHECK(a->hm.edit == AA_EDIT_OFF && aa_ctl_level(a) == 0);
    aa_home_save(&a->hm, saved, sizeof saved);
    CHECK(!strncmp(saved, "@40\ton\twide\nWeather\ton\tbig\n", 27));
    for (int r = 0; r < aa_ctl_rows(a); r++)            /* the Apps tile: Apps in the same window, Back home */
        if (!strcmp(a->hm.t[aa_home_index(&a->hm, r)].id, "#apps")) a->sel = r;
    int apps_row = a->sel;
    aa_ctl_command(a, "press", 0);
    CHECK(a->mode == AA_MODE_APPS && aa_ctl_level(a) == 1);
    aa_ctl_command(a, "back", 0);
    CHECK(a->mode == AA_MODE_HOME && a->sel == apps_row && aa_ctl_level(a) == 0);
    aa_ctl_command(a, "open apps", 0);
    CHECK(a->mode == AA_MODE_APPS && !a->home);
    aa_ctl_command(a, "close", 0);
}

/* actions carry icons in the tiles' style: the filter row two arrows, a card's buttons by their label */
static void test_action_icons(void) {
    AaModel am;
    AaRow ar[16];
    char text[1024];
    aa_parse(&am, "view\tlist\ntabs\tnbte.online apps\tCommunity apps\ntab\t0\n");
    CHECK(aa_native_rows(&am, ar, 16) >= 1 && ar[0].image == aa_icon_image("_switch") && ar[1].image == 0);
    snprintf(text, sizeof text, "view\tcard\nsel\t1\nbuttons\tOpen\tUpdate\tRemove\tBack\n%s", CATALOG);
    aa_parse(&am, text);
    CHECK(aa_native_rows(&am, ar, 16) >= 4 && ar[0].image == aa_icon_image("_open"));
    CHECK(ar[1].image == aa_icon_image("_update") && ar[2].image == aa_icon_image("_forget"));
    CHECK(ar[3].image == aa_icon_image("_back") && ar[3].image != aa_icon_image("_store"));
}

/* Apps (mode apps): a row is the name alone, no state, no version; a long name cut with ".." */
static void test_apps_rows_name_only(void) {
    AaModel apps;
    aa_parse(&apps, "mode\tapps\nview\tlist\napp\tRC\tRaceChrono Display\tx\t1.2.0\t1.3.0\t0\t0\n"
                    "app\tW\tWeather\tx\t0.5.0\t0.5.0\t0\t0\n"
                    "app\tLong\tA very long application name here, longer still\tx\t1.0\t1.0\t0\t0\n");
    AaRow ar[8];
    int an = aa_native_rows(&apps, ar, 8);
    CHECK(an == 5 && !strcmp(ar[1].text, "RaceChrono Display") && !strcmp(ar[2].text, "Weather"));
    CHECK(!strcmp(ar[3].text, "A very long application name her.."));
}

/* addapps_view=native: the model as rows of the HMI's lists, and what a press on each sends */
static void test_native_rows(void) {
    static AaModel m;
    static AaRow rows[AA_MAX_ROWS];
    static char text[1024];
    snprintf(text, sizeof text, "view\tlist\nsel\t2\nrestart\t1\n%s", CATALOG);
    aa_parse(&m, text);
    int n = aa_native_rows(&m, rows, AA_MAX_ROWS);
    CHECK(n == 5 && rows[0].kind == AA_ROW_TAP && rows[0].arg == 0 && !strcmp(rows[0].text, "Settings"));
    CHECK(!strcmp(rows[1].text, "Hero  -  Update to 1.1.0") && rows[1].arg == 1);
    CHECK(!strcmp(rows[2].text, "Dash  -  Get 2.0.0") && rows[2].arg == 2);
    CHECK(rows[4].arg == 4 && !strcmp(rows[4].text, "Restart iDrive now"));
    CHECK(aa_native_focus(&m, rows, n) == 2);
    {   /* a row too long for the list: the short form, then the name cut */
        AaModel longm;
        aa_parse(&longm, "view\tlist\napp\tRC\tRaceChrono Display\tx\t1.2.0\t1.3.0\t0\t0\n"
                         "app\tLong\tA very long application name here\tx\t-\t2.0.0\t0\t0\n");
        AaRow lr[8];
        int ln = aa_native_rows(&longm, lr, 8);
        CHECK(ln >= 3 && !strcmp(lr[ln - 2].text, "RaceChrono Display - Update 1.3.0"));
        CHECK(!strcmp(lr[ln - 1].text, "A very long applicat.. - Get 2.0.0"));
    }
    CHECK(aa_native_rows(&m, rows, 2) == 2);             /* never past cap */
    /* icons: the first tile's and each app's ImageID; "Hero" has no icon of its own -> the store's */
    CHECK(rows[0].image == aa_icon_image("_settings") && rows[0].image > 0);
    CHECK(rows[4].image == aa_icon_image("_restart") && rows[4].image != aa_icon_image("_store"));   /* an action */
    CHECK(rows[1].image == aa_icon_image("_store") && aa_icon_image("Weather") != aa_icon_image("_store"));
    CHECK(aa_icon_image("Deck") == 1);                   /* ImageID = index in AA_ICONS + 1, as aa_images writes */
}

/* a card while its app is installed, and when that has ended */
static void test_progress_rows(void) {
    static AaModel m;
    static AaRow rows[AA_MAX_ROWS];
    static char text[1024];
    snprintf(text, sizeof text, "view\tcard\nsel\t1\nstatus\tDownloading\nprogress\t40\n%s", CATALOG);
    aa_parse(&m, text);
    int n = aa_native_rows(&m, rows, AA_MAX_ROWS);
    /* while it runs the progress stands where the action was and Back stays second: the HMI keeps the focus row */
    CHECK(n >= 4 && rows[0].kind == AA_ROW_INFO && !strcmp(rows[0].text, "Downloading 40%"));
    CHECK(rows[1].kind == AA_ROW_BUTTON && rows[1].arg == 0 && !strcmp(rows[1].text, "Back"));
    CHECK(!strcmp(rows[2].text, "Hero") && !strcmp(rows[3].text, "Update to 1.1.0"));
    /* deck-qnx's own model names the buttons: the pressed one carries the percentage, the status does not repeat it */
    snprintf(text, sizeof text, "view\tcard\nsel\t1\nstatus\tDownloading\nprogress\t15\n"
             "buttons\tOpen\tUpdating 15%%\tRemove\tBack\n%s", CATALOG);
    aa_parse(&m, text);
    n = aa_native_rows(&m, rows, AA_MAX_ROWS);
    CHECK(rows[1].kind == AA_ROW_BUTTON && rows[1].arg == 1 && !strcmp(rows[1].text, "Updating 15%"));
    CHECK(rows[1].image == aa_icon_image("_update") && !strcmp(rows[6].text, "Downloading"));
    aa_lang_set("ru");
    aa_native_rows(&m, rows, AA_MAX_ROWS);
    CHECK(!strcmp(rows[1].text, "Обновление 15%"));
    aa_lang_set("en");
    snprintf(text, sizeof text, "view\tcard\nsel\t1\nprogress\t-1\n%s", CATALOG);
    aa_parse(&m, text);
    n = aa_native_rows(&m, rows, AA_MAX_ROWS);
    CHECK(!strcmp(rows[0].text, "Update") && rows[0].arg == 0 && !strcmp(rows[1].text, "Back") && rows[1].arg == 1);
    CHECK(!strcmp(rows[n - 1].text, "swap") && rows[n - 1].kind == AA_ROW_INFO);
    snprintf(text, sizeof text, "view\tcard\nsel\t1\nprogress\t100\nstatus\tInstalled Hero. Restart iDrive (the last "
             "item) when you are done\n%s", CATALOG);       /* done (100): the status wraps, no percentage */
    aa_parse(&m, text);
    n = aa_native_rows(&m, rows, AA_MAX_ROWS);
    CHECK(!strcmp(rows[4].text, "Installed Hero. Restart iDrive"));
    CHECK(!strcmp(rows[5].text, "(the last item) when you are"));
}

/* the rows before the car is linked, in Russian too */
static void test_unlinked_rows(void) {
    static AaModel m;
    static AaRow rows[AA_MAX_ROWS];
    aa_lang_set("ru");                                   /* wrapped by characters: Cyrillic is 2 bytes each */
    aa_parse(&m, "view\tlist\n");                     /* not linked: "Connect this car ..." */
    int n = aa_native_rows(&m, rows, AA_MAX_ROWS);
    CHECK(n >= 3 && rows[n - 1].kind == AA_ROW_INFO);
    for (int r = 1; r < n; r++) {
        int chars = 0;
        for (const unsigned char *p = (const unsigned char *)rows[r].text; *p; p++) chars += (*p & 0xc0) != 0x80;
        CHECK(chars <= 30 && chars > 10 && (rows[r].text[0] & 0xc0) != 0x80);
    }
    CHECK(!strcmp(rows[1].text, "Сначала привяжите автомобиль к"));   /* 30 characters, 56 bytes */
    aa_lang_set("en");
    aa_parse(&m, "view\tconnect\ncode\tABCD-EFGH\t90\n");
    n = aa_native_rows(&m, rows, AA_MAX_ROWS);
    CHECK(!strcmp(rows[1].text, "Code: ABCD-EFGH   (Good for 90 s)") && rows[2].kind == AA_ROW_BUTTON);
}

/* the rows deck-qnx writes for a plugin's lists (nbte_deck_rows.h): what goes in comes out, presses map to commands */
static void test_deck_rows(void) {
    NbteDeckRow rows[3] = {{'t', 0, 5, "Settings"}, {'b', 2, 0, "Back\tnow"}, {'i', 0, 0, "Caf\xc3\xa9 \xd0\x96"}};
    NbteDeckRow back[NBTE_DECK_ROWS_MAX];
    char text[1024], cmd[32];
    int level, focus;
    int len = nbte_deck_rows_format(rows, 3, 2, 1, text, sizeof text);
    CHECK(len > 0 && !strncmp(text, "level\t2\nfocus\t1\nt\t0\t5\tSettings\n", 31));
    CHECK(nbte_deck_rows_parse(text, back, NBTE_DECK_ROWS_MAX, &level, &focus) == 3 && level == 2 && focus == 1);
    CHECK(back[0].kind == 't' && back[0].image == 5 && !strcmp(back[0].text, "Settings"));
    CHECK(!strcmp(back[1].text, "Back now") && back[1].arg == 2);       /* a tab in a text cannot break the line */
    CHECK(!strcmp(nbte_deck_row_command(&back[0], cmd, sizeof cmd), "aa tap 0"));
    CHECK(!strcmp(nbte_deck_row_command(&back[1], cmd, sizeof cmd), "aa tapb 2"));
    CHECK(!nbte_deck_row_command(&back[2], cmd, sizeof cmd));
    nbte_latin1(back[2].text);
    CHECK(!strcmp(back[2].text, "Caf\xe9 ?"));
    CHECK(nbte_deck_rows_format(rows, 3, 0, 0, text, 30) < 30);         /* a short buffer cuts whole rows */
    CHECK(nbte_deck_rows_parse("level\t1\nx\tbad\n", back, 4, &level, &focus) == 0 && level == 1);
}

int main(void) {
    static AaCtl a;
    test_native_rows();
    test_progress_rows();
    test_unlinked_rows();
    test_apps_rows_name_only();
    test_action_icons();
    test_deck_rows();
    test_versions();
    test_themes_mode();
    aa_ctl_init(&a);
    aa_ctl_command(&a, "open", 0);
    CHECK(!strcmp(a.want, "catalog"));
    CHECK(!aa_ctl_known(&a) && has(&a, "link\toffline\n"));   /* no answer from the site yet */
    a.online = 1;
    CHECK(has(&a, "link\twait\n"));
    aa_ctl_command(&a, "press", 0);                      /* unknown: the first tile is Settings */
    CHECK(a.action == AA_ACT_SETTINGS && !a.open);
    a.action = AA_ACT_NONE;
    aa_ctl_command(&a, "open", 0);
    aa_ctl_no_owner(&a);                                 /* X-Owner: 0 */
    CHECK(aa_ctl_known(&a) && !aa_ctl_paired(&a) && !has(&a, "link\t"));
    aa_ctl_command(&a, "press", 0);                      /* not paired: the first tile is Connect */
    CHECK(a.card == AA_CARD_CONNECT && a.action == AA_ACT_PAIR && has(&a, "view\tconnect\n"));
    snprintf(a.code, sizeof a.code, "ABCD-EFGH");
    a.code_s = 90;
    CHECK(has(&a, "code\tABCD-EFGH\t90\n"));
    a.action = AA_ACT_NONE;
    aa_ctl_command(&a, "back", 0);                       /* HMI Back: to the tiles */
    CHECK(!a.card && !has(&a, "code\t"));
    test_catalog_chunks(&a);
    test_ring_and_install(&a);
    test_installed_slot(&a);
    test_settings_tile(&a);
    test_restart_row(&a);
    a.restart = 0;
    a.progress = -1;
    test_tabs_and_taps(&a);
    test_attention(&a);
    test_apps_mode(&a);
    test_procs();
    test_running(&a);
    test_store_page(&a);
    test_headless_card(&a);
    test_home_mode(&a);
    test_language(&a);
    if (failures) return 1;
    printf("aa_ctl ok\n");
    return 0;
}
