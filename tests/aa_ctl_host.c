/* aa_ctl_host.c - host test of the app screens' state (src/aa_ctl.c): catalog chunks, ring, press, consent, restart row,
 * the store's tabs, the apps mode (manager) and taps.
 * Built and run by build.sh: build/aa_ctl_host prints FAIL lines and exits 1 on any failure.
 */
#include <stdio.h>
#include <string.h>
#include "aa_ctl.h"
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

static void test_apps_mode(AaCtl *a) {
    aa_ctl_local(a, "app\tDeck\tApp Installer\t-\t1.7.0\napp\tHeroSwap\tHeroSwap\t-\t1.0.0\n");
    aa_ctl_command(a, "open apps", 0);
    CHECK(a->mode == AA_MODE_APPS && aa_ctl_count(a) == 3 && has(a, "mode\tapps\n") && !has(a, "tabs\t"));
    CHECK(has(a, "app\tRCDash\tDash\tdash\t-\t2.0.0\t\t\n"));     /* an official app not installed: after, to get */
    CHECK(!has(a, "app\tnf-aa\t"));                       /* community apps stay in the store */
    CHECK(has(a, "app\tHeroSwap\tHeroSwap\tswap\t1.0.0\t1.1.0\t\t\n"));   /* summary, latest from the catalog */
    aa_ctl_command(a, "ring -3", 0);
    CHECK(a->sel == 0);                                  /* no tabs here */
    aa_ctl_command(a, "tap 1", 0);                       /* an installed app opens at once */
    CHECK(a->action == AA_ACT_OPEN && !a->open && !strcmp(a->target, "Deck") && !a->card);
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
    aa_ctl_command(a, "back", 0);                        /* Back: straight to Apps */
    CHECK(a->mode == AA_MODE_APPS && !a->card && aa_ctl_level(a) == 0);
    aa_ctl_command(a, "open apps", 0);
    aa_ctl_command(a, "tap 3", 0);                       /* RCDash, not installed: the store's card, Install */
    CHECK(a->mode == AA_MODE_STORE && has(a, "buttons\tInstall\tBack\n"));
    a->button = AA_BUTTON_LAST;                          /* what deck-qnx sets when an install ends */
    aa_ctl_local(a, "app\tDeck\tApp Installer\t-\t1.7.0\napp\tHeroSwap\tHeroSwap\t-\t1.0.0\n"
                    "app\tRCDash\tDash\t-\t2.0.0\n");
    CHECK(has(a, "button\t2\n") && has(a, "buttons\tOpen\tRemove\tBack\n"));   /* Back, not Remove */
    aa_ctl_command(a, "ring -1", 0);
    CHECK(a->button == 1);
    aa_ctl_command(a, "back", 0);
    CHECK(a->mode == AA_MODE_APPS);
    aa_ctl_local(a, "app\tDeck\tApp Installer\t-\t1.7.0\napp\tHeroSwap\tHeroSwap\t-\t1.0.0\n");
    aa_ctl_local(a, "app\tDeck\tApp Installer\t-\t1.7.0\n");
    CHECK(aa_ctl_count(a) == 3 && has(a, "app\tHeroSwap\tHero\tswap\t-\t1.1.0\t\t\n"));   /* removed: to get */
    aa_ctl_command(a, "open apps", 0);
    aa_ctl_command(a, "press", 0);                       /* the first tile: the store, in the same window */
    CHECK(a->mode == AA_MODE_STORE && a->from_apps && aa_ctl_level(a) == 1 && !strcmp(a->want, "catalog"));
    aa_ctl_command(a, "tap 1", 0);
    CHECK(aa_ctl_level(a) == 2);
    aa_ctl_command(a, "back", 0);
    aa_ctl_command(a, "back", 0);                        /* Back from the store: the apps again */
    CHECK(a->mode == AA_MODE_APPS && aa_ctl_level(a) == 0);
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
    test_apps_mode(&a);
    if (failures) return 1;
    printf("aa_ctl ok\n");
    return 0;
}
