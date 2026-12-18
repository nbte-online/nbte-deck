/* aa_ctl_host.c - host test of the app screens' state (src/aa_ctl.c): catalog chunks, ring, press, consent, restart row,
 * the store's tabs, the apps mode (manager) and taps.
 * Built and run by build.sh: build/aa_ctl_host prints FAIL lines and exits 1 on any failure.
 */
#include <stdio.h>
#include <string.h>
#include "aa_ctl.h"
#include "aa_lang.h"
#include "aa_ui.h"
#include "aa_version.h"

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
    CHECK(has(a, "tabs\tOfficial\tCommunity\ntab\t0\n"));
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
    CHECK(aa_ctl_consents(a, "HeroSwap", 101));
    CHECK(!aa_ctl_consents(a, "HeroSwap", 102));          /* one install per press */
    CHECK(has(a, "buttons\tBack\n"));                     /* busy: Back only */
    aa_ctl_command(a, "ring 1", 0);
    CHECK(a->button == 0);
    aa_ctl_command(a, "press", 0);
    CHECK(!a->card);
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

/* the own main menu (T57): the stock sections, Apps, the installed apps; a section press opens its HMI state */
static void test_home_mode(AaCtl *a) {
    static char avail[2048], saved[2048];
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
    aa_ctl_command(a, "tap 2", 0);                       /* Weather, Media, Communication */
    CHECK(a->action == AA_ACT_OPEN && !strcmp(a->target, "@30") && !a->open);
    a->action = AA_ACT_NONE;
    aa_ctl_command(a, "open home", 0);
    aa_ctl_command(a, "edit", 0);                        /* MENU again: arranging, every tile listed */
    CHECK(a->hm.edit == AA_EDIT_ARRANGE && has(a, "htile\t@40\tNavigation\tsmall\t0\t") && aa_ctl_level(a) == 1);
    aa_ctl_command(a, "ring 1", 0);                      /* Navigation (hidden), right after Weather */
    aa_ctl_command(a, "press", 0);
    CHECK(a->hm.card && has(a, "buttons\tMove\tShow\tSize: small\tDone\n") && aa_ctl_level(a) == 2);
    aa_ctl_command(a, "tapb 1", 0);                      /* Show */
    CHECK(a->hm.t[aa_home_index(&a->hm, a->sel)].on);
    aa_ctl_command(a, "tapb 2", 0);                      /* Size: wide */
    CHECK(a->hm.t[aa_home_index(&a->hm, a->sel)].size == AA_SIZE_WIDE);
    aa_ctl_command(a, "tapb 0", 0);                      /* Move: the knob carries it up to the top */
    CHECK(a->hm.edit == AA_EDIT_MOVE && !a->hm.card);
    aa_ctl_command(a, "ring -1", 0);
    CHECK(a->sel == 0 && !strcmp(a->hm.t[0].id, "@40"));
    aa_ctl_command(a, "press", 0);                       /* put down */
    CHECK(a->hm.edit == AA_EDIT_ARRANGE);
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

int main(void) {
    static AaCtl a;
    test_versions();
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
    test_settings_tile(&a);
    test_restart_row(&a);
    a.restart = 0;
    a.progress = -1;
    test_tabs_and_taps(&a);
    test_attention(&a);
    test_apps_mode(&a);
    test_headless_card(&a);
    test_home_mode(&a);
    test_language(&a);
    if (failures) return 1;
    printf("aa_ctl ok\n");
    return 0;
}
