// deck_app.cpp - libDeck.so: "App Installer" screen in iDrive (My Vehicle -> Vehicle Info) for NBT Evo.
//
// The screen for the deck-qnx daemon next to this library (deck.c): installs HMI apps sent from a paired phone/PC over
// the car Wi-Fi. Everything the daemon wants to do (pair a device, install, remove, roll back) waits here for the
// user: the request and the pairing code show on the screen, Approve / Deny answer it. Opening the screen starts the
// daemon if it is not running (detached, own process group; it exits by itself after 30 idle minutes).
//
// Daemon <-> screen: /dev/shmem/nbtdeck/screen.txt ("id=N" + 7 lines, N = pending request or 0) and
// /dev/shmem/nbtdeck/cmd (this library writes: pair | approve N | deny N | cancel N | forget).
// Approve sends the id of the request that is ON the screen (from the text last shown), never a newer one.
//
// ids shared with Deck.xml:
//   hmiState 650  main: lines 2..4 (raDataModel 612..614, labels 672..674; an empty line is hidden), Approve (602)
//                 and Deny (603), both shown only while a request waits, Pair new device (raAction 601),
//                 Cancel (610), Settings (745, hmiAction 746 -> 740), version line (raDataModel 618)
//   hmiState 740  Settings: list 741 (model 742, press 743, select 744), focusEvents 747 -> 580, 63 -> 500,
//                 748 -> 670 and 749 -> 660. Pair and Forget (press twice) run here (settings_list.hpp).
//   hmiState 670  status: lines 1 and 5..7 (raDataModel 611, 615..617)
//   hmiState 660  how-to text (static labels)
//   hmiState 690  queue (Deck >= 1.5.0): header (raDataModel 619, label 699), one button per action (700..707, raAction
//                 620..627, text in raDataModel 630..637, "[x]" = ticked; pressing one sends "qtoggle REQ ROW"),
//                 Approve ticked (628) / Cancel queue (629) = approve / deny of the queue request; the main screen's
//                 Review queue button (687, hmiAction 607 -> 690) is shown only while a queue waits.
//                 The daemon appends "q=N" and N rows "keep|text" to screen.txt after the 7 lines.
//   hmiState 710  Add apps (Deck >= 1.6.0, T42): main screen button 688 (hmiAction 608). The daemon's renderer
//                 (addapps-qnx) draws the screen over it; list 711 (raListModel 640, blank rows) is the knob only,
//                 selectAction 642 and press (raAction 641). A card is hmiState 712 (list 713). Knob ring, open,
//                 close, Back and the daemon's aa_nav are handled by nbte::DeckWindow (nbte_deck_window.hpp, the
//                 same code the Apps plugin uses for its "aa open apps" window). With addapps_view=native: button 715,
//                 states 720 / 725 with the real rows instead (Deck >= 1.6.21, aa_native.hpp).
//                 With the store view set to tiles: button 717 (raAction 718) opens a page in Browser, whose Options
//                 come back through focusEvent 719 -> 740 (Deck >= 1.6.42, store_view.hpp).
//   hmiState 580  Card for app widgets (Deck >= 1.6.4, T57): Settings (focusEvent 747); a native radiobutton per
//                 home card (571..576, raAction 581..586, raBoolModel 561..566 = chosen, text 591..596). A press moves
//                 plugin widgets to that tile (sdk nbte_tilestate.hpp) and saves the name in
//                 /var/opt/nbtdeck/widget-tile.txt; onInit moves them again after an HMI start.
//   popupHmiState 760  "A request waits for Approve" (Deck >= 1.6.36, T34): popupEvent 766 opens it over any screen
//                 when a request waits and neither the main screen (focus) nor the queue (shown) is up; line 767 = the
//                 request (raDataModel 762), Open App Installer (hmiAction 764 -> 650); the Back key closes it.
//                 Once per request id (watchRun); deck.conf approve_popup=0 turns it off.
//   popupHmiState 754  a notification of any app (Deck >= 1.6.38, T34.4, notify_popup.hpp): popupEvent 753, app
//                 name 751, text 752, Open <App> (button 757, model 758, raAction 750); deck.conf notify_popup=0 = off.
//   hmiState 500  Contents of main menu (T57): Options > Contents of main menu and Settings (event 63) open it;
//                 a group per card (ids 2000 + 32 g, see Deck.xml), its variants and Hide as radio rows. Writes
//                 /var/opt/nbtdeck/pad7 (shown cards in order) and /var/opt/nbtdeck/cards (content, title of new cards).
// Log: /dev/shmem/deck-app.log
#include "qnxmini.h"
#include "bmw_pluginapp.hpp"
#include "nbte_apps.hpp"
#include "nbte_deck_window.hpp"
#include "nbte_deck_list.hpp"
#include "nbte_firmware.hpp"
#include "nbte_hmiscan.hpp"
#include "nbte_hmithread.hpp"
#include "nbte_tilestate.hpp"
#include "nbte_config.h"
#include "nbte_controller.hpp"
#include "nbte_vehicle_cds.hpp"

extern "C" int pthread_self();                   // nbte_speller.hpp asks which thread shows the field
#include "nbte_speller.hpp"

#define DECK_APP_VERSION "1.6.51"

namespace {

const unsigned kMainState = 650;
const unsigned kActPair = 601, kActApprove = 602, kActDeny = 603;
const unsigned kLineModel0 = 611, kLineCount = 7, kStatusModel = 618;
const unsigned kMainLabel0 = 672, kFirstMainLine = 1, kMainLines = 3;   // labels of lines 2..4 on the main screen
const unsigned kActCancelTransfer = 610, kCancelTransferButton = 679;
const unsigned kApproveButton = 681, kDenyButton = 682;
const unsigned kReviewButton = 687, kQueueHeaderModel = 619, kQueueRowButton0 = 700, kQueueRowModel0 = 630;
const unsigned kActQueueRow0 = 620, kActQueueApprove = 628, kActQueueCancel = 629, kQueueMax = 8;
const unsigned kQueueApproveButton = 708, kQueueCancelButton = 709;
const unsigned kAddAppsCard = 712, kEventMain = 60, kEventAaCard = 61, kEventAaList = 62;
const unsigned kAddAppsState = 710, kRingModel = 640, kActAaPress = 641, kActAaSelect = 642;
const char* const kLogPath = "/dev/shmem/deck-app.log";
const unsigned kPollMs = 250;
const unsigned kMaxPolls = 4 * 60 * 30;          // keep refreshing for 30 minutes after the screen was last focused
const char* const kStatusIdle = "App Installer " DECK_APP_VERSION;

bmw::PluginApp* g_app;
bmw::PluginApp* g_live;
void* g_vtbl[2 + bmw::kVtblSlots];
bool g_polling;
unsigned g_polls;
char g_shown[2048];
unsigned g_queueRows = 99;                       // rows shown on the queue screen (99 = not set up yet)
unsigned g_transferId;
unsigned g_shownId;                              // pending request id in the text on the screen now
long g_forgetArmed, g_forgotUntil;
long g_statusUntil;
bool g_native;                                   // deck.conf: addapps_view not overlay/list (aa_native.hpp)
bool g_pairStatus;                               // the status line says "Pairing open" (cleared when the daemon closes the window)
bool g_mainFocus;                                // the main screen 650 has the focus (its focus handler's bool)
bool g_queueShown;                               // the queue screen 690 is shown
unsigned g_popupId;                              // the request the popup was opened for (or seen on our screen)
const unsigned kPopupEvent = 766, kPopupLineModel = 762, kQueueState = 690;
const unsigned kWatchMs = 2000;

void alog(const char* fmt, ...) {
    char line[400];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(line, sizeof line - 1, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if (n > (int)sizeof line - 2) n = (int)sizeof line - 2;
    line[n++] = '\n';
    int fd = open(kLogPath, O_WRONLY | O_CREAT | O_APPEND, 0666);
    if (fd >= 0) { write(fd, line, (size_t)n); close(fd); }
}

void logLine(const char* line) { alog("aa %s", line); }

// The main screen's buttons are textIdModels 2313.. (res/Deck.xml, texts in res/make_texts.py): the HMI shows char
// strings as Latin-1, a TextDB id in its own language. The status lines stay English for that reason. The language
// still goes to deck-qnx and addapps (they draw their own text, apps/deck/src/aa_lang.c).
void showLanguage() {
    static int last = -2;
    int number = nbte::hmiLanguageNumber();
    if (number != last) alog("hmi language %d -> %s", number, nbte::hmiLanguage());
    last = number;
    nbte::deckWriteLanguage();
}

void setStatus(bmw::PluginApp* app, const char* text, int seconds) {
    app->updateModel(kStatusModel, text);
    g_pairStatus = false;
    g_statusUntil = seconds ? (long)time(0) + seconds : 0;
}

// text = "id=N\n" + lines; push the lines to the models, remember N; skip when nothing changed
void setVisible(bmw::PluginApp* app, unsigned component, bool visible) {
    bmw::Parcel p(visible);
    app->setProperty(component, bmw::kPropVisible, p);
}

// The main screen holds no empty rows: a line without text and the answer buttons without a request are hidden.
void showText(bmw::PluginApp* app, const char* text) {
    if (!strcmp(text, g_shown)) return;
    snprintf(g_shown, sizeof g_shown, "%s", text);
    const char* p = text;
    g_shownId = 0;
    if (!strncmp(p, "id=", 3)) {
        g_shownId = (unsigned)strtol(p + 3, 0, 10);
        while (*p && *p != '\n') p++;
        if (*p == '\n') p++;
    }
    for (unsigned i = 0; i < kLineCount; i++) {
        char line[128];
        size_t j = 0;
        while (*p && *p != '\n' && j + 1 < sizeof line) line[j++] = *p++;
        while (*p && *p != '\n') p++;
        if (*p == '\n') p++;
        line[j] = 0;
        app->updateModel(kLineModel0 + i, j ? line : " ");
        if (i >= kFirstMainLine && i < kFirstMainLine + kMainLines)
            setVisible(app, kMainLabel0 + i - kFirstMainLine, j != 0);
    }
    const char* transfer = strstr(text, "\ntransfer=");
    g_transferId = transfer ? (unsigned)strtol(transfer + 10, 0, 10) : 0;
    setVisible(app, kCancelTransferButton, g_transferId != 0);
    setVisible(app, kApproveButton, g_shownId != 0);
    setVisible(app, kDenyButton, g_shownId != 0);
    // queue rows after the 7 lines: "q=N" then "keep|text"
    unsigned rows = 0;
    if (g_shownId && !strncmp(p, "q=", 2)) {
        unsigned n = (unsigned)strtol(p + 2, 0, 10);
        while (*p && *p != '\n') p++;
        if (*p == '\n') p++;
        for (; rows < n && rows < kQueueMax && *p; rows++) {
            char line[96];
            size_t j = (size_t)snprintf(line, sizeof line, "%s ", *p == '1' ? "[x]" : "[  ]");
            if (*p) p++;
            if (*p == '|') p++;
            while (*p && *p != '\n' && j + 1 < sizeof line) line[j++] = *p++;
            while (*p && *p != '\n') p++;
            if (*p == '\n') p++;
            line[j] = 0;
            app->updateModel(kQueueRowModel0 + rows, line);
        }
    }
    if (rows != g_queueRows) {
        for (unsigned i = 0; i < kQueueMax; i++) setVisible(app, kQueueRowButton0 + i, i < rows);
        setVisible(app, kReviewButton, rows != 0);
        setVisible(app, kQueueApproveButton, rows != 0);
        setVisible(app, kQueueCancelButton, rows != 0);
        app->updateModel(kQueueHeaderModel, rows ? "Untick what should not run" : "No queue is waiting");
        g_queueRows = rows;
    }
}

void showStatus(bmw::PluginApp* app) {
    char path[128], text[2048];
    if (!nbte::deckFind()) {
        showText(app, "id=0\n\ndeck-qnx missing\nReinstall Deck over SSH\n\n\n\n\n");
        return;
    }
    if (g_statusUntil && (long)time(0) > g_statusUntil) setStatus(app, kStatusIdle, 0);
    if (!nbte::deckPid()) { showText(app, "id=0\n\nInstaller not running\nLeave and reopen this screen\n\n\n\n\n"); return; }
    nbte::deckPath(path, sizeof path, "screen.txt");
    int n = nbte::deckRead(path, text, sizeof text);
    showText(app, n > 0 ? text : "id=0\n\nStarting...\n\n\n\n\n\n");
    // paired (or the window ran out) before the 120 s: the daemon's line 1 no longer says "Pairing open"
    const char* l1 = n > 0 ? strchr(text, '\n') : 0;
    if (g_pairStatus && l1 && strncmp(l1 + 1, "Pairing open", 12) != 0) setStatus(app, kStatusIdle, 0);
}

// ---- polling (bmw::Runnable stand-in: vtable D1, D0, run) ------------------------------------------------------
struct PollRunnable { void** vptr; };
PollRunnable g_poll;
void* g_pollVtbl[5];
void runnableNoop(void*) {}

void aaNavPoll(bmw::PluginApp* app);

void refreshSettings(bmw::PluginApp* app);

void pollRun(void*) {
    bmw::PluginApp* app = g_live;
    if (!app) { g_polling = false; return; }
    showStatus(app);
    refreshSettings(app);
    aaNavPoll(app);
    if (++g_polls < kMaxPolls) app->post(reinterpret_cast<bmw::Runnable*>(&g_poll), kPollMs);
    else g_polling = false;
}

/* T34: every 2 s for the life of the HMI, a look at the daemon's screen.txt. A new pending request while App Installer
 * is not on the screen opens popup 760 (popupEvent 766: a plain triggerEvent, as UiLab 0.2.9 found; with parameters it
 * never reaches the HMI). Once per request id: a request seen on our own screen gets no popup later either. */
#include "notify_popup.hpp"

PollRunnable g_watch;
void* g_watchVtbl[5];
bmw::PluginApp* g_watchApp;                      // the app the watch loop is posted on
bool g_popupOn = true;

/* A 0/1 key of deck.conf (merged conf, as deckNativeView reads it); `missing` when it is not there. */
bool confOn(const char* key, bool missing) {
    if (!nbte::deckFind()) return missing;
    const size_t n = strlen(key);
    static char conf[2 * NBTE_CONF_SIZE];
    nbte_config(conf, nbte::deckServer().conf, "Deck", NBTE_DECK_DATA, NBTE_DECK_DATA);
    for (const char* line = conf; line && *line;) {
        if (!strncmp(line, key, n) && line[n] == '=') return line[n + 1] != '0';
        line = strchr(line, '\n');
        if (line) line++;
    }
    return missing;
}

void watchRun(void*) {
    bmw::PluginApp* app = g_live;
    if (!app || app != g_watchApp) return;
    if (g_popupOn && nbte::deckPid()) {
        char path[128], text[2048];
        nbte::deckPath(path, sizeof path, "screen.txt");
        int n = nbte::deckRead(path, text, sizeof text);
        unsigned id = n > 0 && !strncmp(text, "id=", 3) ? (unsigned)strtol(text + 3, 0, 10) : 0;
        if (id && id != g_popupId) {
            g_popupId = id;
            if (!g_mainFocus && !g_queueShown) {
                char line[128] = "";                 // line 2 of the screen text: what the request is
                const char* p = strchr(text, '\n');
                if (p) p = strchr(p + 1, '\n');
                if (p) {
                    size_t j = 0;
                    for (p++; *p && *p != '\n' && j + 1 < sizeof line;) line[j++] = *p++;
                    line[j] = 0;
                }
                app->updateModel(kPopupLineModel, line[0] ? line : " ");
                app->triggerEvent(kPopupEvent);
                alog("popup for request %u: %s", id, line);
            }
        }
    }
    notifyScan(app);
    nbte::vehicle::subscribe(app);                   // once; the first run is a watch period after onInit
    nbte::vehicle::refresh();
    app->post(reinterpret_cast<bmw::Runnable*>(&g_watch), kWatchMs);
}

void startWatch(bmw::PluginApp* app) {
    // posted once per app; watchRun posts itself again. A second onInit in the same HMI process (a hot reload keeps
    // this library's statics) brings a new app whose queue has no watch yet, so the check is the app, not a flag.
    if (g_watchApp == app) return;
    g_watchApp = app;
    g_watchVtbl[2] = reinterpret_cast<void*>(&runnableNoop);
    g_watchVtbl[3] = reinterpret_cast<void*>(&runnableNoop);
    g_watchVtbl[4] = reinterpret_cast<void*>(&watchRun);
    g_watch.vptr = g_watchVtbl + 2;
    g_popupOn = confOn("approve_popup", true);
    g_notifyOn = confOn("notify_popup", true);
    alog("approve popup %s, notify popup %s", g_popupOn ? "on" : "off", g_notifyOn ? "on" : "off");
    app->post(reinterpret_cast<bmw::Runnable*>(&g_watch), kWatchMs);
}

/* Opens Contents of main menu from the plugin thread: a focusEvent sent inside requestState is dropped. */
extern const unsigned kEventCards;
const unsigned kCardsState = 500;          // Deck.xml: Contents of main menu
// The HMI's id of our state 500 (50000 + n, new on every plugin load): the last request before 500 shows. A focusEvent
// works only after the stock list has opened, so the first time it follows; later the hook asks for this id instead.
volatile int g_lastState, g_contentsState;

bool onContentsShown(void*, const bmw::Parcel&) {
    if (g_contentsState || g_lastState < 50000) return true;
    g_contentsState = g_lastState;
    alog("contents: HMI state %d", g_lastState);
    return true;
}

PollRunnable g_open;
void* g_openVtbl[5];
unsigned g_openEvent;
void openRun(void*) {
    if (g_live) g_live->triggerEvent(g_openEvent);
}

void openScreen(unsigned event, unsigned ms) {
    g_openEvent = event;
    g_openVtbl[2] = g_openVtbl[3] = reinterpret_cast<void*>(&runnableNoop);
    g_openVtbl[4] = reinterpret_cast<void*>(&openRun);
    g_open.vptr = g_openVtbl + 2;
    if (g_live) g_live->post(reinterpret_cast<bmw::Runnable*>(&g_open), ms);
}

void openContents(unsigned ms) {
    openScreen(kEventCards, ms);
}

/* New home cards wait for their layouts after an HMI start, and a pad controller may only be made on the HMI thread
 * (a plugin Runnable runs on another one: the controller's timer then finds no proc unit and the HMI dies). The HMI
 * thread is reached through nbte_hmithread.hpp: Deck.xml's focusEvent 65 aims at a state no one has
 * (kHmiThreadTarget). Without the hook the cards join on the next screen change. */
void addExtraPads(unsigned mgr);
void cardTitles();
extern unsigned g_padMgr, g_drivePad;
bool cardsOn();
void loadDrivePad();
const unsigned kEventHmiThread = 65, kHmiThreadTarget = 64101;   // Deck.xml focusEvent 65 and its target
PollRunnable g_cardsRetry;
void* g_cardsRetryVtbl[5];
unsigned g_cardsRetries;

void applyDrivePad();
const unsigned kRoutePad = 350;   // PlayNav's route: content of the Navigation card only
extern unsigned g_driveTries;
const unsigned kDriveTries = 400;   // the saved ConnectedDrive choice: asked for this often, then it is done or gone

/* On the HMI thread: the saved ConnectedDrive choice, then adds the waiting cards, or sets their titles in a pass of
 * its own (titles set in the pass that adds the cards leave them undrawn). */
void cardsOnHmiThread() {
    applyDrivePad();
    if (!cardsOn()) return;
    if (g_padMgr) addExtraPads(g_padMgr);
    else cardTitles();
}

void hmiThreadLogLine(const char* line) { alog("%s", line); }

void cardsRetryRun(void*) {
    if (!g_live) return;
    if (!g_padMgr && g_driveTries > kDriveTries) {   // joined: one more event for the titles
        alog("start: cards and the ConnectedDrive choice after %u retries", g_cardsRetries);
        g_live->triggerEvent(kEventHmiThread);
        return;
    }
    if (++g_cardsRetries > 30) {
        alog("start: still waiting, the next screen change goes on");
        return;
    }
    g_live->triggerEvent(kEventHmiThread);
    g_live->post(reinterpret_cast<bmw::Runnable*>(&g_cardsRetry), 2000);
}

/* Starts the retry once the cards wait for their layouts (or the ConnectedDrive choice for its pad) and the focus
 * hook is in place. */
void retryCards() {
    loadDrivePad();
    if (!g_drivePad) g_driveTries = kDriveTries + 1;   // nothing was chosen: the HMI's own tile stays
    if (!g_live || (!g_padMgr && !g_drivePad)) return;
    if (!nbte::hmiThreadInstall(kHmiThreadTarget, &cardsOnHmiThread, &hmiThreadLogLine)) return;
    g_cardsRetryVtbl[2] = g_cardsRetryVtbl[3] = reinterpret_cast<void*>(&runnableNoop);
    g_cardsRetryVtbl[4] = reinterpret_cast<void*>(&cardsRetryRun);
    g_cardsRetry.vptr = g_cardsRetryVtbl + 2;
    g_cardsRetries = 0;
    g_live->post(reinterpret_cast<bmw::Runnable*>(&g_cardsRetry), 2000);
}

void startPolling(bmw::PluginApp* app) {
    g_polls = 0;
    if (g_polling) return;                       // one Runnable in flight at a time (it is a single static object)
    if (!g_pollVtbl[4]) {
        g_pollVtbl[2] = reinterpret_cast<void*>(&runnableNoop);
        g_pollVtbl[3] = reinterpret_cast<void*>(&runnableNoop);
        g_pollVtbl[4] = reinterpret_cast<void*>(&pollRun);
        g_poll.vptr = g_pollVtbl + 2;
    }
    g_polling = true;
    app->post(reinterpret_cast<bmw::Runnable*>(&g_poll), kPollMs);
}

void ensureServer() { if (!nbte::deckEnsure()) alog("deck-qnx missing or spawn failed"); }

bool sendCmd(const char* cmd) {
    bool ok = nbte::deckCmd(cmd);
    alog("cmd %s -> %d", cmd, (int)ok);
    return ok;
}

// ---- handlers -----------------------------------------------------------------------------------------------
bool onPair(void*, const bmw::Parcel&) {
    if (!g_live) return true;
    ensureServer();
    if (sendCmd("pair")) { setStatus(g_live, "Pairing open: pair on device", 120); g_pairStatus = true; }
    startPolling(g_live);
    return true;
}

void decide(bool approve) {
    if (!g_live) return;
    if (!g_shownId) { setStatus(g_live, "Nothing to approve", 4); return; }
    char cmd[32];
    snprintf(cmd, sizeof cmd, "%s %u", approve ? "approve" : "deny", g_shownId);
    if (sendCmd(cmd)) setStatus(g_live, approve ? "Approved - working..." : "Denied", 6);
    startPolling(g_live);
}

bool onCancelTransfer(void*, const bmw::Parcel&) {
    if (!g_live || !g_transferId) return true;
    char cmd[32];
    snprintf(cmd, sizeof cmd, "cancel %u", g_transferId);
    if (sendCmd(cmd)) setStatus(g_live, "Cancelling transfer...", 2);
    startPolling(g_live);
    return true;
}

bool onApprove(void*, const bmw::Parcel&) { decide(true); return true; }

template <unsigned Row> bool onQueueRow(void*, const bmw::Parcel&) {
    if (!g_live) return true;
    if (!g_shownId || Row >= g_queueRows || g_queueRows == 99) return true;
    char cmd[40];
    snprintf(cmd, sizeof cmd, "qtoggle %u %u", g_shownId, Row);
    sendCmd(cmd);
    startPolling(g_live);
    return true;
}
bool onDeny(void*, const bmw::Parcel&) { decide(false); return true; }

bool onForget(void*, const bmw::Parcel&) {
    if (!g_live) return true;
    long now = (long)time(0);
    if (!g_forgetArmed || now - g_forgetArmed >= 5) {
        g_forgetArmed = now;
        setStatus(g_live, "Again in 5 s = unpair ALL", 5);
        return true;
    }
    g_forgetArmed = 0;
    ensureServer();
    if (sendCmd("forget")) {
        g_forgotUntil = now + 6;
        setStatus(g_live, "All devices unpaired", 6);
    }
    return true;
}

// ---- Widget tile: the home tile that shows plugin widgets (nbte_tilestate.hpp) ------------------------------------
const unsigned kActTile0 = 581, kTileChosen0 = 561, kTileModel0 = 591;
const char* const kTilePath = "/var/opt/nbtdeck/widget-tile.txt";
const char* const kTileTitles[nbte::kHomeTileCount] = {"ConnectedDrive", "Media/Radio", "Communication",
                                                       "Navigation",     "My Vehicle",  "Notifications"};
unsigned g_tile;                                 // index in nbte::kHomeTiles; 0 = ConnectedDrive, the stock place

void showTiles(bmw::PluginApp* app) {
    for (unsigned i = 0; i < nbte::kHomeTileCount; i++) {
        app->updateModel(kTileModel0 + i, kTileTitles[i]);
        app->updateModel(kTileChosen0 + i, i == g_tile);
    }
}

/* A tap on the tile with our widgets opens Apps instead of the tile's own menu (Communication: the phone menu); without
 * Apps the stock handler runs. */
int onTileTap(void* controller) {
    alog("widget tile tapped -> Apps");
    if (nbte::openApp("Apps")) return 1;
    return nbte::tileTapStock(nbte::kHomeTiles[g_tile].state)(controller);
}

/* Takes over the tap of the new tile when the firmware allows it, gives the old one back. */
void moveTileTap(unsigned from, unsigned to) {
    if (from != to && nbte::tileTap(nbte::kHomeTiles[from].state))
        nbte::tileTapPatch(nbte::kHomeTiles[from].state, 0, &logLine);
    if (nbte::tileTap(nbte::kHomeTiles[to].state)) nbte::tileTapPatch(nbte::kHomeTiles[to].state, &onTileTap, &logLine);
}

/* Knob press on the home tile (T56): every "open state N" of the HMI goes through the state manager, vtable +0x1c
 * (CHmiCommunicationPadController::padClicked: getter 0x227620, then [obj+8], then requestState(30, 1, 0)). A knob
 * press on a home tile (or the same main menu entry) opens the entry's state [entry+0x68] at 0x3321f0, which returns
 * to 0x332220 (emulator log); the COM key and other screens call from elsewhere and stay stock. */
typedef int (*StateRequest)(void* manager, int state, int a, int b);
StateRequest g_stateRequest;
const unsigned kMenuEntryOpen = 0x332220;   // return address inside the main menu entry's "open"
const int kCommunicationMenu = 30;

void markPadRowsNow();
const int kOptionsMainMenu = 2291;          // Options > Contents of main menu

/* Own home screen (T57): with the Options switch on, the MENU key (state 1 asked from 0x181b1f8) opens Apps' Home
 * (nbte_open_home in apps/apps-menu): the six stock sections and every app in one list, no limit of six tiles. */
const int kMainMenu = 1;
const unsigned kOptionsRow = 0x186f904;     // return address of an Options row's request
const unsigned kMenuKey = 0x181b1f8;        // return address of the MENU key's request
bool g_ownHome;
const char* const kHomePath = "/var/opt/nbtdeck/home-screen.txt";
/* A stock section pressed in Home: Apps sets it (nbte_next_state), then asks for its own state 726 through the plugin
 * framework, whose request comes from 0x10b3c1c on the HMI thread; the hook asks for the section instead. */
const unsigned kPluginEvent = 0x10b3c1c;
volatile int g_nextState;

#include "home_back.hpp"
#include "speller_keys.hpp"

void showCardViews(unsigned mgr);
void addExtraPads(unsigned mgr);
extern unsigned g_padMgr, g_cardMgr;
void applyNavVariant();
void applyContents();
void applyDrivePad();
void hookCarPlayKeys();
extern unsigned g_carPlay;
extern volatile bool g_cardsDirty;

bool openFocusedCard();

void saveMovedCards();
void cardTitles();
bool writeText(const char* path, const char* text, int len);

/* T57 home cards (the new cards, their order and our Contents of main menu) patch the HMI at run time and are not
 * tried on a car yet (2026-12-18: they crashed the owner's unit). Only with the flag file /var/opt/nbtdeck/cards-on,
 * which nothing on the car makes: without it the HMI keeps its stock six cards and its own Contents of main menu. */
/* Every fixed address the home cards call or read, with its word on the ID6 HmiMain3D they were made on (read from
 * the firmware dump, nothing stock in the repo but these words). One word off and the cards stay off. */
const nbte::FirmwareWord kCardsFirmware[] = {
    // std::string(const char*), ~std::string, CGfxDataObservable::trigger: PLT stubs (the third word names the slot)
    {0x021213c, 0xe28fc636u}, {0x0212140, 0xe28cca23u}, {0x0212144, 0xe5bcf28cu},
    {0x0210b7c, 0xe28fc636u}, {0x0210b80, 0xe28cca24u}, {0x0210b84, 0xe5bcf10cu},
    {0x02107bc, 0xe28fc636u}, {0x02107c0, 0xe28cca24u}, {0x02107c4, 0xe5bcf38cu},
    // operator new, CHmiCDrPadController ctor, its setStates, the factory entry by CID, the view release
    {0x0279810, 0xe92d4800u}, {0x0279814, 0xe28db004u}, {0x0279818, 0xebfe5560u},
    {0x0395b1c, 0xe92d4830u}, {0x0395b20, 0xe28db00cu}, {0x0395b24, 0xe1a04000u},
    {0x0395580, 0xe92d4830u}, {0x0395584, 0xe5903000u}, {0x0395588, 0xe1a04000u},
    {0x18d8994, 0xe92d4810u}, {0x18d8998, 0xe28db008u}, {0x18d899c, 0xe1a04000u},
    {0x02803d8, 0xe92d4830u}, {0x02803dc, 0xe5903000u}, {0x02803e0, 0xe28db00cu},
    {0x2abb674, 0x00395580u},   // CDr pad vtable: setStates
    {0x2abb6bc, 0x0039562cu},   // CDr pad vtable: padClicked
    {0x2b1e620, 0x00558260u},   // Media pad vtable
    {0x378ce90, 0x018d9838u},   // CHmiUIFactory vtable
    {0x37872d0, 0x01838184u},   // CHmiPadManager vtable
    {0x3792018, 0x01974078u},   // main menu carousel vtable
    {0x2d7ba18, 0x01060d30u},   // CRhmiPadService vtable
    {0x378eaa4, 0x018fc3fcu},   // title binding vtable
    {0x378ead0, 0x018fd5c8u},   // title observer vtable
};

bool cardsOn() {
    static int on = -1;
    if (on >= 0) return on == 1;
    on = access("/var/opt/nbtdeck/cards-on", 0) == 0;
    unsigned bad = 0;
    if (on && !nbte::firmwareMatches(kCardsFirmware, sizeof kCardsFirmware / sizeof kCardsFirmware[0], &bad)) {
        alog("cards: other firmware at %08x, the main menu stays stock", bad);
        on = 0;
    } else if (on) {
        alog("cards: on, firmware checked");
    }
    return on == 1;
}

/* Without the home cards: only the moves that need no patched card (a Home state the plugin asked for, MENU to the
 * owner's own Home, the knob on the Communication tile opening Apps). */
int cardsOffRequest(void* manager, int state, int a, int b, unsigned from) {
    g_lastState = state;
    if (from == kPluginEvent && g_nextState) {
        int next = g_nextState;
        g_nextState = 0;
        return g_stateRequest(manager, next, a, b);
    }
    if (state == kMainMenu && from == kMenuKey && g_ownHome && nbte::callApp("Apps", "nbte_open_home")) return 1;
    if (state == kCommunicationMenu && from == kMenuEntryOpen && nbte::kHomeTiles[g_tile].state == 2162 &&
        nbte::openApp("Apps"))
        return 1;
    return g_stateRequest(manager, state, a, b);
}

int onStateRequest(void* manager, int state, int a, int b) {
    unsigned caller = reinterpret_cast<unsigned>(__builtin_return_address(0));
    g_stateRequests++;
    if (!cardsOn()) {
        applyDrivePad();   // the owner's ConnectedDrive choice holds with the stock main menu too
        return cardsOffRequest(manager, state, a, b, caller);
    }
    if (g_padMgr) addExtraPads(g_padMgr);
    if (g_cardsDirty && g_cardMgr) g_cardsDirty = false, addExtraPads(g_cardMgr);
    else saveMovedCards();
    cardTitles();
    static unsigned requests;
    if (!g_carPlay && ++requests % 8 == 0 && requests < 400) hookCarPlayKeys();
    applyNavVariant();
    unsigned from = reinterpret_cast<unsigned>(__builtin_return_address(0));
    applyContents();
    if (state == kOptionsMainMenu && from == kOptionsRow && g_live) {   // our Contents of main menu instead
        if (int own = g_contentsState) return g_stateRequest(manager, own, a, b);
        openContents(400);   // its HMI id is not known yet: the stock list opens and ours follows (contentsShown)
    }
    g_lastState = state;
    if (from == kPluginEvent && g_nextState) {
        int next = g_nextState;
        g_nextState = 0;
        alog("Home -> state %d", next);
        return g_stateRequest(manager, next, a, b);
    }
    if (state == kMainMenu && from == kMenuKey && g_ownHome && nbte::callApp("Apps", "nbte_open_home")) {
        alog("MENU -> Home");
        return 1;
    }
    if (from == kMenuEntryOpen && openFocusedCard()) return 1;
    if (state == kCommunicationMenu && from == kMenuEntryOpen && nbte::kHomeTiles[g_tile].state == 2162 &&
        nbte::openApp("Apps")) {
        alog("knob on the Apps tile -> Apps");
        return 1;
    }
    return g_stateRequest(manager, state, a, b);
}

const unsigned kStockStateRequest = 0x181d5e4;   // the state manager's requestState on the ID6 HmiMain3D

/* The vtable entry of requestState, or 0 on other firmware. */
unsigned* stateRequestSlot() {
    if (*reinterpret_cast<const unsigned*>(0xbeffe0) != 0xe59cc01cu ||
        *reinterpret_cast<const unsigned*>(0x227620) != 0xe92d4800u)
        return 0;
    char* holder = static_cast<char*>(reinterpret_cast<void* (*)()>(0x227620)());
    if (!holder) return 0;
    return *reinterpret_cast<unsigned**>(*reinterpret_cast<void**>(holder + 8)) + 7;
}

/* Points requestState to onStateRequest (on) or back to the stock function (off). The stock address is fixed: after a
 * hot reload the entry may still hold the hook of the unloaded copy, which must never be called. */
void hookStateRequest(bool on) {
    unsigned* slot = stateRequestSlot();
    if (!slot) {
        alog("state hook: other firmware");
        return;
    }
    unsigned value = on ? reinterpret_cast<unsigned>(&onStateRequest) : kStockStateRequest;
    unsigned where = reinterpret_cast<unsigned>(slot);
    g_stateRequest = reinterpret_cast<StateRequest>(kStockStateRequest);
    if (*slot == value) return;
    int rc = nbte::remapCodeWords(where & ~0xfffu, &where, &value, 1);
    alog("state hook: %s -> %d (slot %08x now %08x)", on ? "on" : "off", rc, where, *slot);
}

/* The in-order successor of a std::_Rb_tree node (parent +4, left +8, right +12); `header` when there is none. */
unsigned nextTreeNode(unsigned node, unsigned header) {
    const unsigned* w = reinterpret_cast<const unsigned*>(node);
    if (w[3]) {
        node = w[3];
        while (reinterpret_cast<const unsigned*>(node)[2]) node = reinterpret_cast<const unsigned*>(node)[2];
        return node;
    }
    unsigned up = w[1];
    while (up != header && up >= 0x100000 && reinterpret_cast<const unsigned*>(up)[3] == node) {
        node = up;
        up = reinterpret_cast<const unsigned*>(up)[1];
    }
    return up >= 0x100000 ? up : header;   // a broken chain (a map being built) ends the walk
}

bool researchPtr(unsigned p) { return p >= 0x100000 && !(p & 3); }

/* Research log (T56, both tiles at once): the CRhmiPadService objects and the pads in their map (std::map header at
 * +0x10, count at +0x20; node: key string at +0x10, key id at +0x14, pad object at +0x18, view at +0x20). */
void logPadService() {
    static const unsigned kPadService[] = {0x2d7ba18, 0x2d7ba70, 0x2d7ba88};
    unsigned found[4];
    unsigned n = nbte::findObjects(kPadService, 3, found, 4);
    alog("pad service: %u found", n);
    for (unsigned k = 0; k < n; k++) {
        const unsigned* svc = reinterpret_cast<const unsigned*>(found[k]);
        alog("pad service %08x: count %u", found[k], svc[8]);
        if (svc[8] > 32) continue;              // a freed copy left in the heap with the vtable word
        unsigned header = found[k] + 0x10, node = svc[6];
        for (unsigned i = 0; researchPtr(node) && node != header && i < 32; i++) {
            const unsigned* w = reinterpret_cast<const unsigned*>(node);
            if (!researchPtr(w[4]) || w[5] > 0xffff) break;   // not a pad node: a stale map
            const char* key = reinterpret_cast<const char*>(w[4]);
            alog("  pad %08x key '%.40s' id %u obj %08x view %08x", node, key, w[5], w[6], w[8]);
            node = nextTreeNode(node, header);
        }
    }
}

/* Research log (T57): the home carousel of ID6 is CHmiPadManager (vtable 0x37872d0). Map at +8 (header +0xc, count
 * +0x1c): main state -> map of pad state (node: key u16 +0x10, controller +0x14, pad state +0x18, visible u8 +0x1c);
 * map at +0x20 (header +0x24): main state -> order vector {begin, end} of u32 pad states. A controller's container id
 * is its virtual +0x1c. Logged once to learn how many pad containers the scene has. */

void logPadMap(unsigned value) {
    const unsigned* inner = reinterpret_cast<const unsigned*>(value);
    unsigned header = value + 4, node = inner[3];
    alog("  pads: %u", inner[5]);
    for (unsigned i = 0; researchPtr(node) && node != header && i < 32; i++) {
        const unsigned* w = reinterpret_cast<const unsigned*>(node);
        unsigned ctrl = w[5], vt = researchPtr(ctrl) ? *reinterpret_cast<const unsigned*>(ctrl) : 0, id = 0;
        if (researchPtr(vt)) id = reinterpret_cast<unsigned (*)(unsigned)>(reinterpret_cast<const unsigned*>(vt)[7])(ctrl);
        alog("  pad %u ctrl %08x vt %08x state %u visible %u container %u node %08x", w[4] & 0xffff, ctrl, vt,
             w[6], reinterpret_cast<const unsigned char*>(node)[0x1c], id,
             researchPtr(ctrl) ? reinterpret_cast<const unsigned*>(ctrl)[13] : 0);
        node = nextTreeNode(node, header);
    }
}

/* Pad controllers that are not on the home carousel by default: CarPlay, CarLife, ProjectedModes, Car SoC. */
void logSparePads() {
    static const unsigned kVt[] = {0x2ae6608, 0x2aea328, 0x2c78750, 0x2bd64a0, 0x2bd5d70};
    for (unsigned v = 0; v < sizeof kVt / sizeof kVt[0]; v++) {
        unsigned found[4];
        unsigned n = nbte::findObjects(kVt + v, 1, found, 4);
        for (unsigned k = 0; k < n; k++) {
            const unsigned* w = reinterpret_cast<const unsigned*>(found[k]);
            alog("spare pad vt %08x at %08x: %x %x %x %x %x %x %x", kVt[v], found[k], w[1], w[2], w[3], w[4], w[5],
                 w[6], w[13]);
        }
    }
}

/* Experiment (T57): full cards past the stock six, built the way the stock code builds the ConnectedDrive card
 * (0x38d794): operator new(88), CHmiCDrPadController ctor 0x395b1c, manager->register(main 3, pad state, ctrl,
 * visible), then the tile order. Pad states 2233.. are the new cards. Off unless /var/opt/nbtdeck/pad7 exists. */
static const unsigned kFirstPad = 2233, kMaxPads = 8, kLayoutBase = 100100, kLayoutStep = 10;

/* A full card needs a layout state of its own: the UI factory keeps one object per CID. The unit copies the stock
 * ConnectedDrive pad layout with its 7 CIDs (60268..60274, each a field-2 varint) moved to a range of its own; the
 * state name stays, the HMI finds the card's widget by it. Nothing stock is stored anywhere but in the unit. */
static const unsigned kStockCid = 60268, kStockCids = 7;
static const char kStockLayout[] = "/opt/hmi/ID5/data/ro/app/hmiconnecteddrive/hmicdrid6lpad.pba";

struct ExtraPad {
    unsigned ctrl;      // the registered controller, or 0
    unsigned name;      // COW std::string of the layout path once queued in the factory, for loadApp (slot 7)
    char path[40];      // /var/opt/nbtdeck/hmideckpad<k>.pba
};
static ExtraPad g_pads[kMaxPads];
unsigned g_padMgr;      // the pad manager waiting for a layout, or 0
unsigned g_cardMgr;     // the pad manager of the home cards, once known
volatile bool g_cardsDirty;  // Home cards changed: onStateRequest (HMI thread) applies them

unsigned padLayout(unsigned k) { return kLayoutBase + k * kLayoutStep; }

/* The title of new card k is text id kCardTitleBase + k, which the text database does not have: it marks the
 * card's title variant so cardTitles() can put the card's own name there as a literal string. */
static const unsigned kCardTitleBase = 0x7ff00;

/* Puts text id `id` into the title of a pad layout: the "Text" key of the title table's default row is followed
 * by 0x12 0x06 0x60 and a 5-byte varint of 0x20000000 | text id. */
void setPadTitle(unsigned char* b, int len, unsigned id) {
    static const unsigned char kKey[] = {0x12, 0x04, 'T', 'e', 'x', 't', 0x12, 0x06, 0x60};
    if (!id) return;
    for (int i = 0; i + (int)sizeof kKey + 5 <= len; i++) {
        if (memcmp(b + i, kKey, sizeof kKey)) continue;
        unsigned v = 0x20000000u | id;
        unsigned char* q = b + i + sizeof kKey;
        for (int j = 0; j < 4; j++) q[j] = 0x80 | ((v >> (7 * j)) & 0x7f);
        q[4] = v >> 28;
        return;
    }
}

bool writePadLayout(unsigned k) {
    static unsigned char b[4096];
    int fd = open(kStockLayout, O_RDONLY);
    if (fd < 0) return false;
    int len = read(fd, b, sizeof b);
    close(fd);
    if (len <= 0 || len == (int)sizeof b) return false;
    unsigned moved = 0, base = padLayout(k);
    for (int i = 0; i + 3 < len; i++) {
        if (b[i] != 0x10 || !(b[i + 1] & 0x80) || !(b[i + 2] & 0x80) || (b[i + 3] & 0x80)) continue;
        unsigned v = (b[i + 1] & 0x7fu) | (b[i + 2] & 0x7fu) << 7 | (unsigned)b[i + 3] << 14;
        if (v < kStockCid || v >= kStockCid + kStockCids) continue;
        v = base + (v - kStockCid);
        b[i + 1] = 0x80 | (v & 0x7f), b[i + 2] = 0x80 | ((v >> 7) & 0x7f), b[i + 3] = v >> 14;
        moved++;
    }
    setPadTitle(b, len, kCardTitleBase + k);   // a text id of its own: cardTitles() finds and names it
    fd = open(g_pads[k].path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return false;
    bool ok = write(fd, b, (size_t)len) == len;
    close(fd);
    alog("pad %u layout: %d bytes, %u CIDs moved to %u, written %d", k, len, moved, base, ok);
    return ok && moved == kStockCids;
}

unsigned uiFactory() {
    static const unsigned kFactory[] = {0x378ce90};
    unsigned factory;
    return nbte::findObjects(kFactory, 1, &factory, 1) == 1 ? factory : 0;
}

/* Has the UI factory (CHmiUIFactory, vptr 0x378ce90) read the layout file: slot 24 takes a std::list<std::string>
 * of full paths (the reader opens them as given) and queues a CHmiPrepareFile job per name, read on another thread;
 * slot 7 loadApp(name) instantiates it later. std::string is the old COW one: ctor 0x21213c, dtor 0x210b7c. */
void queuePadLayout(unsigned factory, unsigned k) {
    struct Node { Node* next; Node* prev; unsigned str; } head, node;
    char alloc;
    reinterpret_cast<void (*)(unsigned*, const char*, char*)>(0x21213c)(&node.str, g_pads[k].path, &alloc);
    reinterpret_cast<void (*)(unsigned*, const char*, char*)>(0x21213c)(&g_pads[k].name, g_pads[k].path, &alloc);
    head.next = head.prev = &node;
    node.next = node.prev = &head;
    const unsigned* vt = *reinterpret_cast<const unsigned* const*>(factory);
    reinterpret_cast<void (*)(unsigned, Node*)>(vt[24])(factory, &head);
    reinterpret_cast<void (*)(unsigned*)>(0x210b7c)(&node.str);
}

/* The widget of layout `cid` that the carousel adds (container vt[0xdc](1)), or 0 while it is not there:
 * 0x18d8994 finds the factory entry, entry vt[0x1c] gives the container. addSubContainer (0x18d3d10) crashes the
 * HMI on a container without it. */
unsigned padWidget(unsigned factory, unsigned cid) {
    unsigned entry = reinterpret_cast<unsigned (*)(unsigned, unsigned)>(0x18d8994)(factory, cid);
    if (!entry) return 0;
    const unsigned* evt = *reinterpret_cast<const unsigned* const*>(entry);
    unsigned obj = reinterpret_cast<unsigned (*)(unsigned)>(evt[0x1c / 4])(entry);
    if (!obj) return 0;
    const unsigned* vt = *reinterpret_cast<const unsigned* const*>(obj);
    return reinterpret_cast<unsigned (*)(unsigned, int)>(vt[0xdc / 4])(obj, 1);
}

/* The widget of extra card k; queues its layout the first time, loads it once read. */
unsigned extraPadWidget(unsigned factory, unsigned k) {
    unsigned cid = padLayout(k);
    unsigned w = padWidget(factory, cid);
    if (w) return w;
    if (!g_pads[k].name) {
        snprintf(g_pads[k].path, sizeof g_pads[k].path, "/var/opt/nbtdeck/hmideckpad%u.pba", k);
        if (writePadLayout(k)) queuePadLayout(factory, k);
        return 0;
    }
    const unsigned* vt = *reinterpret_cast<const unsigned* const*>(factory);
    reinterpret_cast<void (*)(unsigned, unsigned*)>(vt[7])(factory, &g_pads[k].name);
    w = padWidget(factory, cid);
    static unsigned tries[kMaxPads];
    if (!w && ++tries[k] % 50 == 1) alog("pad %u: layout %u loaded, no widget yet (try %u)", k, cid, tries[k]);
    return w;
}

/* setStates override: like the stock CDr one (0x395580) but with the card's own pad layout. */
void padSetStates(unsigned self, int mainState, int padState) {
    const unsigned* vt = *reinterpret_cast<const unsigned* const*>(self);
    unsigned k = static_cast<unsigned>(padState) - kFirstPad;
    unsigned layout = k < kMaxPads ? padLayout(k) : kStockCid;
    reinterpret_cast<void (*)(unsigned, int, unsigned)>(vt[0x28 / 4])(self, padState, layout);
    reinterpret_cast<void (*)(unsigned, int)>(vt[0x2c / 4])(self, mainState);
}

/* The controller already registered for (main state, pad state), or 0. */
unsigned registeredPad(unsigned mgr, int mainState, unsigned padState) {
    const unsigned* m = reinterpret_cast<const unsigned*>(mgr);
    unsigned header = mgr + 0xc, node = m[5];
    for (unsigned i = 0; researchPtr(node) && node != header && i < 16; i++) {
        const unsigned* w = reinterpret_cast<const unsigned*>(node);
        if (static_cast<int>(w[4]) == mainState) {
            unsigned ih = node + 0x14 + 4, in = reinterpret_cast<const unsigned*>(node + 0x14)[3];
            for (unsigned j = 0; researchPtr(in) && in != ih && j < 64; j++) {
                const unsigned* x = reinterpret_cast<const unsigned*>(in);
                if ((x[4] & 0xffff) == padState) return x[5];
                in = nextTreeNode(in, ih);
            }
        }
        node = nextTreeNode(node, header);
    }
    return 0;
}

unsigned defaultOrder(unsigned* order, unsigned max);

/* Flag file /var/opt/nbtdeck/pad7: the tile order as pad states separated by spaces; 2233.. are new cards. */
unsigned readPadOrder(unsigned* order, unsigned max) {
    int fd = open("/var/opt/nbtdeck/pad7", O_RDONLY);
    if (fd < 0) return defaultOrder(order, max);
    char text[160];
    int len = read(fd, text, sizeof text - 1);
    close(fd);
    text[len > 0 ? len : 0] = 0;
    unsigned n = 0;
    for (char* p = text; n < max;) {
        char* end;
        long v = strtol(p, &end, 10);
        if (end == p) break;
        order[n++] = static_cast<unsigned>(v);
        p = end;
    }
    return n;
}

unsigned cardVariant(unsigned state);
const char* cardApp(unsigned state);

/* A tap on a new card (padClicked, vtable slot 21) opens the app of its content; without it, the stock CDr menu. */
int padClicked(unsigned self) {
    for (unsigned k = 0; k < kMaxPads; k++) {
        if (g_pads[k].ctrl != self) continue;
        const char* app = cardApp(kFirstPad + k);
        alog("card %u tapped -> %s", kFirstPad + k, app);
        if (nbte::openApp(app)) return 1;
    }
    const unsigned* stock = reinterpret_cast<const unsigned*>(0x2abb668);
    return reinterpret_cast<int (*)(unsigned)>(stock[21])(self);
}

/* The vtable of the new cards: the stock CDr one with setStates of this module. A controller registered by an
 * earlier load of the module still points at that module's code, so it gets this table again. */
unsigned* g_padTable;
unsigned padVtable() {
    unsigned*& table = g_padTable;
    if (!table) {
        table = reinterpret_cast<unsigned*>(reinterpret_cast<unsigned (*)(unsigned)>(0x279810)(48 * 4));
        const unsigned* stock = reinterpret_cast<const unsigned*>(0x2abb668 - 8);
        for (int i = 0; i < 48; i++) table[i] = stock[i];
        table[2 + 3] = reinterpret_cast<unsigned>(&padSetStates);
        table[2 + 21] = reinterpret_cast<unsigned>(&padClicked);
    }
    return reinterpret_cast<unsigned>(table + 2);
}

/* On unload: the table outlives this module (heap), so its slots go back to the stock CDr code. A new load points
 * them at its own functions again; until then the new cards behave as stock ones instead of jumping into freed code. */
void unhookPadTable() {
    if (!g_padTable) return;
    const unsigned* stock = reinterpret_cast<const unsigned*>(0x2abb668 - 8);
    g_padTable[2 + 3] = stock[2 + 3];
    g_padTable[2 + 21] = stock[2 + 21];
}

/* A CDr pad controller whose setStates names the card's own layout. */
unsigned newPadController() {
    unsigned ctrl = reinterpret_cast<unsigned (*)(unsigned)>(0x279810)(88);
    reinterpret_cast<void (*)(unsigned)>(0x395b1c)(ctrl);
    *reinterpret_cast<unsigned*>(ctrl) = padVtable();
    return ctrl;
}

/* The home carousel's list (CGfxWidgetScrollAreaHorizontalMainMenu, vtable 0x3792018): focus index at +0xc7c,
 * an index into the pad manager's order of main state 3. Freed copies keep the vtable: the live one is the one whose
 * focus is inside that order. */
unsigned homeOrder(unsigned mgr, const unsigned** begin) {
    const unsigned* m = reinterpret_cast<const unsigned*>(mgr);
    unsigned header = mgr + 0x24, node = m[11];
    for (unsigned i = 0; researchPtr(node) && node != header && i < 16; i++) {
        const unsigned* w = reinterpret_cast<const unsigned*>(node);
        if (static_cast<int>(w[4]) == 3 && researchPtr(w[5]) && w[6] >= w[5]) {
            *begin = reinterpret_cast<const unsigned*>(w[5]);
            return (w[6] - w[5]) / 4;
        }
        node = nextTreeNode(node, header);
    }
    return 0;
}

/* A tilt left or right in see all moves the focused card (stock); leaving see all commits it to the pad manager's
 * order, but not to pad7, which sets the order at the next start. When the live order is the same cards as pad7 in another order, it is written back, so the next start keeps it. */
void saveMovedCards() {
    const unsigned* live = 0;
    unsigned saved[16], n = g_cardMgr ? homeOrder(g_cardMgr, &live) : 0, m = readPadOrder(saved, 16);
    if (!n || n != m || n > 16) return;
    bool moved = false;
    for (unsigned i = 0; i < n; i++) {
        unsigned j = 0;
        while (j < m && saved[j] != live[i]) j++;
        if (j == m) return;   // other cards: the order is not applied yet
        moved |= j != i;
    }
    if (!moved) return;
    char text[160];
    int len = 0;
    for (unsigned i = 0; i < n; i++) len += snprintf(text + len, sizeof text - len, "%u ", live[i]);
    if (writeText("/var/opt/nbtdeck/pad7", text, len)) alog("cards moved: %s", text);
}

/* A knob press on a card opens the state of its main menu entry (0x332220); for a new card that is the stock
 * ConnectedDrive menu. The focused card of the carousel is looked up instead and its app opened. */
bool openFocusedCard() {
    static const unsigned kList[] = {0x3792018};
    static unsigned list;
    const unsigned* order = 0;
    unsigned n = g_cardMgr ? homeOrder(g_cardMgr, &order) : 0;
    if (!n) return false;
    if (!list || *reinterpret_cast<const unsigned*>(list) != kList[0] ||
        *reinterpret_cast<const unsigned*>(list + 0xc7c) >= n) {
        unsigned found[4];
        unsigned count = nbte::findObjects(kList, 1, found, 4);
        list = 0;
        for (unsigned i = 0; i < count && !list; i++)
            if (*reinterpret_cast<const unsigned*>(found[i] + 0xc7c) < n) list = found[i];
        if (!list) return false;
    }
    unsigned focus = *reinterpret_cast<const unsigned*>(list + 0xc7c), k = order[focus] - kFirstPad;
    if (k >= kMaxPads || !g_pads[k].ctrl) return false;
    const char* app = cardApp(order[focus]);
    alog("knob on card %u -> %s", order[focus], app);
    return nbte::openApp(app);
}

/* See all (double MENU on the home screen) of the stock carousel: CGfxWidgetScrollAreaHorizontalMainMenu::relayout
 * (0x19710dc) pins the page to 0 while the overview flag (+0xb31) is set, so a focus on card 7+ is never scrolled
 * to. Two words of it (movne r0, #0; bne) become nops: the overview then pages to the focused card like the normal
 * carousel does. */
void seeAllPaging() {
    static const unsigned kWhere[2] = {0x1971128, 0x197112c};
    static const unsigned kStock[2] = {0x13a00000, 0x1a00002a};
    const unsigned kNop[2] = {0xe320f000, 0xe320f000};
    const unsigned* now = reinterpret_cast<const unsigned*>(kWhere[0]);
    if (now[0] == kNop[0] && now[1] == kNop[1]) return;
    if (now[0] != kStock[0] || now[1] != kStock[1]) { alog("see all: other firmware"); return; }
    alog("see all paging: %d", nbte::remapCodeWords(kWhere[0] & ~0xfffu, kWhere, kNop, 2));
}

/* Registers every new card of the order whose widget is ready, then sets the order. Called again from
 * onStateRequest (HMI thread) while a layout is still being read. */
void addExtraPads(unsigned mgr) {
    static unsigned order[16];
    if (!cardsOn()) return;
    unsigned count = readPadOrder(order, 16);
    if (!count) return;
    unsigned factory = uiFactory();
    if (!factory) return;
    const unsigned* vt = *reinterpret_cast<const unsigned* const*>(mgr);
    bool waiting = false;
    for (unsigned i = 0; i < count; i++) {
        unsigned k = order[i] - kFirstPad;
        if (k >= kMaxPads || g_pads[k].ctrl) continue;
        g_pads[k].ctrl = registeredPad(mgr, 3, order[i]);
        if (g_pads[k].ctrl) {
            *reinterpret_cast<unsigned*>(g_pads[k].ctrl) = padVtable();
            continue;
        }
        if (!extraPadWidget(factory, k)) { waiting = true; continue; }
        alog("pad %u: widget ready, new controller", k);
        g_pads[k].ctrl = newPadController();
        reinterpret_cast<void (*)(unsigned, int, int, unsigned, int)>(vt[2])(mgr, 3, order[i], g_pads[k].ctrl, 1);
        alog("pad %u: state %u registered, layout %u", k, order[i], padLayout(k));
    }
    g_padMgr = waiting ? mgr : 0;
    g_cardMgr = mgr;
    if (waiting) return;
    unsigned vec[3] = {reinterpret_cast<unsigned>(order), reinterpret_cast<unsigned>(order + count),
                       reinterpret_cast<unsigned>(order + count)};
    reinterpret_cast<void (*)(unsigned, int, unsigned*)>(vt[0x40 / 4])(mgr, 3, vec);
    alog("pads: order of %u tiles set", count);
    showCardViews(mgr);
    seeAllPaging();
}

/* Research (T57): the plugin pad views CRhmiPadService (vptr 0x2d7ba18) knows: its map at +0xc (header +0x10)
 * keyed by (app name as a UTF-16 COW string, pad id); value +0x18 the content CID, +0x20 the view. setPadContent
 * is padMgr->vt[0x10](mgr, 3, padState, contentCid, &view) (0x10618a4). */
unsigned g_padService;

/* The pad view of `app`.`id` in the pad service map: the node, or 0. */
unsigned findPadView(unsigned svc, const char* app, unsigned id, bool log) {
    unsigned header = svc + 0x10, node = reinterpret_cast<const unsigned*>(svc)[6];
    for (unsigned i = 0; researchPtr(node) && node != header && i < 64; i++) {
        const unsigned* n = reinterpret_cast<const unsigned*>(node);
        char name[40];
        const unsigned short* u = reinterpret_cast<const unsigned short*>(n[4]);
        unsigned len = researchPtr(n[4]) ? reinterpret_cast<const unsigned*>(n[4])[-3] : 0, j = 0;
        for (; j < len && j < sizeof name - 1; j++) name[j] = static_cast<char>(u[j]);
        name[j] = 0;
        if (log) alog("pad view %s.%u: content %08x view %08x", name, n[5], n[6], n[8]);
        if (app && n[5] == id && !strcmp(name, app)) return node;
        node = nextTreeNode(node, header);
    }
    return 0;
}

/* Shows the plugin pad view `app`.`id` in the card of `padState`, the way setActivePadViewInternal does it for
 * the ConnectedDrive card (0x10618a4): padMgr->vt[0x10](mgr, 3, padState, content, &view). The view is a
 * ref-counted pointer with a virtual base: count at p + offset-to-base (vtable[-3]) + 4; release 0x2803d8. */
bool showPadView(unsigned mgr, unsigned padState, const char* app, unsigned id) {
    unsigned node = g_padService ? findPadView(g_padService, app, id, false) : 0;
    if (!node) { alog("card %u: no pad view %s.%u", padState, app, id); return false; }
    const unsigned* n = reinterpret_cast<const unsigned*>(node);
    unsigned view = n[8];
    if (!view || !n[6]) return false;
    int* base = reinterpret_cast<int*>(view + reinterpret_cast<const int*>(*reinterpret_cast<const unsigned*>(view))[-3]);
    base[1]++;
    const unsigned* vt = *reinterpret_cast<const unsigned* const*>(mgr);
    reinterpret_cast<void (*)(unsigned, int, unsigned, unsigned, unsigned*)>(vt[0x10 / 4])(mgr, 3, padState, n[6], &view);
    reinterpret_cast<void (*)(unsigned*)>(0x2803d8)(&view);
    alog("card %u: shows %s.%u", padState, app, id);
    return true;
}

/* /var/opt/nbtdeck/cards: one line per card, "<padState> <App>.<padId>". */
void showCardViews(unsigned mgr) {
    int fd = open("/var/opt/nbtdeck/cards", O_RDONLY);
    if (fd < 0) return;
    char text[512];
    int len = read(fd, text, sizeof text - 1);
    close(fd);
    text[len > 0 ? len : 0] = 0;
    for (char* p = text; *p;) {
        char* end;
        long state = strtol(p, &end, 10);
        if (end == p) break;
        p = end;
        while (*p == ' ') p++;
        char app[32];
        unsigned k = 0;
        while (*p && *p != '.' && *p != '\n' && k < sizeof app - 1) app[k++] = *p++;
        app[k] = 0;
        if (*p != '.') break;
        long id = strtol(p + 1, &end, 10);
        p = end;
        while (*p && *p != '\n') p++;   // the title field
        while (*p == '\n') p++;
        bool shown = false;                   // a hidden card has no controller: nothing to show it in
        for (unsigned k = 0; k < kMaxPads; k++)
            shown |= g_pads[k].ctrl && kFirstPad + k == static_cast<unsigned>(state);
        if (shown) showPadView(mgr, static_cast<unsigned>(state), app, static_cast<unsigned>(id));
    }
}

/* Navigation card variant "CarPlay" (/var/opt/nbtdeck/nav-variant = "carplay"): while CarPlay is connected
 * (PlayNav's /dev/shmem/playnav/carplay.txt = "on") the stock Navigation card shows PlayNav's CarPlay card; without
 * CarPlay it gets its stock content back (clearTile). Runs on the HMI thread (onStateRequest). */
const unsigned kNavigation = 2157;
const char* const kNavVariantPath = "/var/opt/nbtdeck/nav-variant";
bool g_navCarPlay, g_navShown;
void clearTile(unsigned state);

bool fileSaysOn(const char* path) {
    char text[8];
    return nbte::deckRead(path, text, sizeof text) >= 2 && text[0] == 'o' && text[1] == 'n';
}

void applyNavVariant() {
    if (!g_cardMgr) return;
    bool want = g_navCarPlay && fileSaysOn("/dev/shmem/playnav/carplay.txt");
    if (want == g_navShown) return;
    if (want) {
        g_navShown = showPadView(g_cardMgr, kNavigation, "PlayNav", kRoutePad);
    } else {
        clearTile(kNavigation);
        g_navShown = false;
    }
    alog("navigation card: %s", g_navShown ? "CarPlay" : "stock");
}

void loadNavVariant() {
    char text[16];
    g_navCarPlay = nbte::deckRead(kNavVariantPath, text, sizeof text) >= 7 && !memcmp(text, "carplay", 7);
}

/* NAV and MAP keys open the CarPlay map whenever CarPlay is connected (T57). The stock CHmiCarPlayService
 * (vptr 0x2ae6b78) processHardKey (slot 10, 0x45cb80) opens "maps:" on NAV (key 0x11) only while the phone guides
 * a route (byte +0x8c, set by onModesChanged "device doing turn by turn"); otherwise the native navigation opens.
 * The service gets a copy of its vtable whose slot 10 raises that byte for the call: NAV and MAP then always lead
 * to CarPlay while it is connected (byte +0x60). The copy is on the HMI heap and its address is kept in
 * /dev/shmem/nbtdeck-carplay, so a reloaded Deck finds the service again. */
const unsigned kCarPlayVtable = 0x2ae6b78, kCarPlaySlots = 18, kCarPlayHardKey = 0x45cb80;
const unsigned kKeyNav = 0x11, kMagic = 0x4e425445;
const char* const kCarPlayHookPath = "/dev/shmem/nbtdeck-carplay";
unsigned g_carPlay;          // the service object
bool writeText(const char* path, const char* text, int len);
void hookCarPlayKeys();
unsigned g_mapKey = 0xffff;  // MAP key code, learnt from the log until known

int carPlayHardKey(unsigned self, int key) {
    auto stock = reinterpret_cast<int (*)(unsigned, int)>(kCarPlayHardKey);
    unsigned char* guiding = reinterpret_cast<unsigned char*>(self + 0x8c);
    bool connected = *reinterpret_cast<unsigned char*>(self + 0x60) != 0;
    alog("carplay key %d (connected %d, guiding %d)", key, connected, *guiding);
    if (!connected || (static_cast<unsigned>(key) != kKeyNav && static_cast<unsigned>(key) != g_mapKey))
        return stock(self, key);
    unsigned char was = *guiding;
    *guiding = 1;
    int done = stock(self, kKeyNav);
    *guiding = was;
    return done;
}

unsigned carPlayTable() {
    unsigned* table = reinterpret_cast<unsigned*>(reinterpret_cast<unsigned (*)(unsigned)>(0x279810)(
        (kCarPlaySlots + 3) * 4));
    const unsigned* stock = reinterpret_cast<const unsigned*>(kCarPlayVtable - 8);
    for (unsigned i = 0; i < kCarPlaySlots + 2; i++) table[i] = stock[i];
    table[2 + 10] = reinterpret_cast<unsigned>(&carPlayHardKey);
    table[2 + kCarPlaySlots] = kMagic;
    return reinterpret_cast<unsigned>(table + 2);
}

/* Finds the service (stock vtable, or ours from an earlier load) and gives it a table of this module. */
void hookCarPlayKeys() {
    unsigned svc = 0;
    char text[32];
    int n = nbte::deckRead(kCarPlayHookPath, text, sizeof text - 1);
    if (n > 0) {                              // "pid address": an address from an earlier HMI process is garbage
        text[n] = 0;
        char* rest = text;
        long pid = strtol(text, &rest, 10);
        unsigned old = pid == static_cast<long>(getpid()) ? static_cast<unsigned>(strtol(rest, 0, 16)) : 0;
        unsigned vt = old ? *reinterpret_cast<unsigned*>(old) : 0;
        if (vt && reinterpret_cast<unsigned*>(vt)[kCarPlaySlots] == kMagic) svc = old;
    }
    static unsigned tries;
    if (!svc && nbte::findObjects(&kCarPlayVtable, 1, &svc, 1) != 1) {
        if (!tries++) alog("carplay service: none yet");
        return;
    }
    *reinterpret_cast<unsigned*>(svc) = carPlayTable();
    g_carPlay = svc;
    char line[32];
    int len = snprintf(line, sizeof line, "%d %x\n", static_cast<int>(getpid()), svc);
    writeText(kCarPlayHookPath, line, len);
    alog("carplay keys: hooked %08x", svc);
}

/* On unload: the CarPlay service gets its stock vtable back (ours lives on, but its key slot is this module's). */
void unhookCarPlayKeys() {
    if (!g_carPlay) return;
    *reinterpret_cast<unsigned*>(g_carPlay) = kCarPlayVtable;
    g_carPlay = 0;
}

bool carPlayConnected() {
    return g_carPlay && *reinterpret_cast<unsigned char*>(g_carPlay + 0x60) != 0;
}

// ---- Home cards (T57): order, Hide and the content of the new cards --------------------------------------------------
// /var/opt/nbtdeck/pad7 holds the shown cards in order (pad states); /var/opt/nbtdeck/cards the content and title of
// the new ones. A card missing from pad7 is hidden. The screen writes both; onStateRequest applies them on the HMI
// thread. A new title is in the card's layout, read once per HMI start.
const unsigned kCardRows = 10, kNewCards = 4, kCommState = 2162, kDriveState = 2230;
extern bool g_commApps;
extern unsigned g_drivePad;
void communicationApps(bool on);
struct StockCard { unsigned state; const char* title; };
const StockCard kStockCards[] = {{2156, "Media/Radio"}, {2162, "Communication"}, {2157, "Navigation"},
                                 {2180, "My Vehicle"},  {2181, "Notifications"}, {2230, "ConnectedDrive"}};
// The new cards come from the apps: every card=... line of an installed app's nbtapp.ini is a variant
// (nbte::listCards, sdk nbte_apps.hpp), variants with the same card name make one card. Card k is pad state
// kFirstPad + k; /var/opt/nbtdeck/cards keeps which card had which state, so an app installed later never moves one.
const unsigned kNoVariant = ~0u, kMaxVariants = 16, kCardVariants = 5;
nbte::CardDecl g_decls[kMaxVariants];
unsigned g_declCount;
struct NewCard { const char* name; unsigned count; unsigned variant[kCardVariants]; };   // variant: g_decls index
NewCard g_newCards[kNewCards];
struct CardRow { unsigned state; unsigned variant; bool hidden; };
CardRow g_cards[kCardRows];
unsigned g_cardCount;

/* The pad id of "<App>.<id>". */
unsigned padNumber(const char* pad) {
    while (*pad && *pad != '.') pad++;
    return *pad ? (unsigned)strtol(pad + 1, 0, 10) : 0;
}

const char* stockTitle(unsigned state) {
    for (const StockCard& c : kStockCards)
        if (c.state == state) return c.title;
    return 0;
}

const NewCard* newCard(unsigned state) {
    unsigned k = state - kFirstPad;
    return k < kNewCards && g_newCards[k].count ? &g_newCards[k] : 0;
}

bool isCardState(unsigned state) { return stockTitle(state) || newCard(state); }

/* "<padState> <App>.<padId>" of the cards file names decl d. */
bool cardLineIs(const char* p, unsigned state, const nbte::CardDecl& d) {
    char key[64];
    int n = snprintf(key, sizeof key, "%u %s.%u", state, d.plugin, d.pad);
    return !memcmp(p, key, (size_t)n) && (p[n] == ' ' || p[n] == '\n' || !p[n]);
}

int readCardsFile(char* text, int cap) {
    int fd = open("/var/opt/nbtdeck/cards", O_RDONLY);
    int len = fd < 0 ? 0 : read(fd, text, (size_t)cap - 1);
    if (fd >= 0) close(fd);
    text[len > 0 ? len : 0] = 0;
    return len;
}

/* Card k of variant decl d's card name, by the cards file first, else the first free one; kNewCards when full. */
unsigned cardSlot(const char* text, const nbte::CardDecl& d) {
    for (unsigned k = 0; k < kNewCards; k++)
        if (g_newCards[k].count && !strcmp(g_newCards[k].name, d.card)) return k;
    for (const char* p = text; *p;) {
        char* end;
        unsigned k = (unsigned)strtol(p, &end, 10) - kFirstPad;
        if (end != p && k < kNewCards && !g_newCards[k].count && cardLineIs(p, k + kFirstPad, d)) return k;
        while (*p && *p != '\n') p++;
        while (*p == '\n') p++;
    }
    bool kept[kNewCards] = {};   // a state the cards file gives another card stays that card's
    for (const char* p = text; *p;) {
        unsigned k = (unsigned)strtol(p, 0, 10) - kFirstPad;
        if (k < kNewCards) kept[k] = true;
        while (*p && *p != '\n') p++;
        while (*p == '\n') p++;
    }
    for (int pass = 0; pass < 2; pass++)
        for (unsigned k = 0; k < kNewCards; k++)
            if (!g_newCards[k].count && (pass || !kept[k])) return k;
    return kNewCards;
}

/* The new cards from the installed apps' declarations; call before loadCards. */
void loadNewCards() {
    char text[512];
    readCardsFile(text, sizeof text);
    memset(g_newCards, 0, sizeof g_newCards);
    g_declCount = nbte::listCards(g_decls, kMaxVariants);
    for (int pass = 0; pass < 2; pass++)   // first the cards the file knows, then new ones
        for (unsigned v = 0; v < g_declCount; v++) {
            const nbte::CardDecl& d = g_decls[v];
            unsigned k = cardSlot(text, d);
            if (k == kNewCards) continue;
            bool known = false;
            for (const char* p = text; *p && !known;) {
                known = cardLineIs(p, k + kFirstPad, d);
                while (*p && *p != '\n') p++;
                while (*p == '\n') p++;
            }
            for (unsigned i = 0; i < kNewCards && !known; i++) known = g_newCards[i].count && !strcmp(g_newCards[i].name, d.card);
            if (!pass && !known) continue;
            NewCard& c = g_newCards[k];
            bool have = false;
            for (unsigned i = 0; i < c.count; i++) have |= c.variant[i] == v;
            if (have || c.count == kCardVariants) continue;
            c.name = d.card;
            c.variant[c.count++] = v;
        }
    for (unsigned k = 0; k < kNewCards; k++)
        if (g_newCards[k].count) alog("card %u: %s, %u variant(s)", kFirstPad + k, g_newCards[k].name, g_newCards[k].count);
}

const char* cardApp(unsigned state) {
    unsigned v = cardVariant(state);
    return v == kNoVariant ? "" : g_decls[v].plugin;
}

/* The variant of a new card from the cards file ("<padState> <App>.<padId> ..."), else the first of its type. */
unsigned cardVariant(unsigned state) {
    const NewCard* card = newCard(state);
    if (!card) return kNoVariant;
    char text[512];
    readCardsFile(text, sizeof text);
    for (char* p = text; *p;) {
        for (unsigned i = 0; i < card->count; i++)
            if (cardLineIs(p, state, g_decls[card->variant[i]])) return card->variant[i];
        while (*p && *p != '\n') p++;
        while (*p == '\n') p++;
    }
    return card->variant[0];
}

void saveCards();

void addCard(unsigned state, bool hidden) {
    for (unsigned i = 0; i < g_cardCount; i++)
        if (g_cards[i].state == state) return;
    if (g_cardCount == kCardRows || !isCardState(state)) return;
    g_cards[g_cardCount++] = {state, stockTitle(state) ? 0 : cardVariant(state), hidden};
}

/* The order before the owner chose one (no pad7): Media, Apps, Weather, Navigation, then the other stock cards. */
unsigned defaultOrder(unsigned* order, unsigned max) {
    unsigned n = 0;
    static const char* const kFirst[] = {"Media/Radio", "Apps", "Weather", "Navigation"};
    for (const char* name : kFirst) {
        for (unsigned k = 0; k < kNewCards; k++)
            if (newCard(kFirstPad + k) && !strcmp(g_newCards[k].name, name)) order[n++] = kFirstPad + k;
        for (const StockCard& c : kStockCards)
            if (!strcmp(c.title, name)) order[n++] = c.state;
    }
    for (const StockCard& c : kStockCards) {
        bool placed = false;
        for (unsigned i = 0; i < n; i++) placed = placed || order[i] == c.state;
        if (!placed) order[n++] = c.state;
    }
    return n < max ? n : max;
}

void loadCards() {
    unsigned order[16];
    unsigned n = readPadOrder(order, 16);
    g_cardCount = 0;
    for (unsigned i = 0; i < n; i++) addCard(order[i], false);
    for (const StockCard& c : kStockCards) addCard(c.state, true);
    for (unsigned k = 0; k < kNewCards; k++) addCard(kFirstPad + k, true);
    char text[512];
    readCardsFile(text, sizeof text);
    for (unsigned i = 0; i < g_cardCount; i++) {   // a card new to the cards file gets its line now
        const CardRow& r = g_cards[i];
        bool known = stockTitle(r.state) != 0;
        for (const char* p = text; *p && !known;) {
            known = cardLineIs(p, r.state, g_decls[r.variant]);
            while (*p && *p != '\n') p++;
            while (*p == '\n') p++;
        }
        if (!known) {
            saveCards();
            break;
        }
    }
}

bool writeText(const char* path, const char* text, int len) {
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return false;
    bool ok = write(fd, text, (size_t)len) == len;
    close(fd);
    return ok;
}

void saveCards() {
    char order[160], cards[512];
    int o = 0, c = 0;
    for (unsigned i = 0; i < g_cardCount; i++) {
        const CardRow& r = g_cards[i];
        if (!r.hidden) o += snprintf(order + o, sizeof order - o, "%u ", r.state);
        if (stockTitle(r.state)) continue;
        const nbte::CardDecl& v = g_decls[r.variant];
        c += snprintf(cards + c, sizeof cards - c, "%u %s.%u\n", r.state, v.plugin, v.pad);
    }
    writeText("/var/opt/nbtdeck/pad7", order, o);
    writeText("/var/opt/nbtdeck/cards", cards, c);
    g_cardsDirty = true;
}

// ---- Contents of main menu (T57): one list, a group per card, its variants and Hide as radio rows -----------------
// Groups follow the card order (shown cards first). The stock Navigation and My Vehicle choices are the HMI's own
// CDevPadConfiguration (navi 1 Map / 2 Arrow view, car 1 OBC simplified / 2 OBC): its setters (vtable slots 8 and 6)
// tell the cards. The ConnectedDrive row goes through CRhmiPadService slot 3, as the stock list does.
// Five rows a group: the HMI shows only the first 63 components of a state (10 groups of 1 + 6 lost the last).
const unsigned kGroups = 10, kGroupRows = 5, kGroup0 = 2000, kGroupStep = 32;
const unsigned kPadConfigVtables[] = {0x2a993e8, 0x2a9943c, 0x2a99454};
const unsigned kSetCarPad = 0x2d9940, kSetNaviPad = 0x2d97e4;
const unsigned kSetActivePad = 0x1062aec;   // CRhmiPadService::setActivePad
const unsigned kStockDrivePad = 751;   // the stock ConnectedDrive tile; the apps' declared pads follow it
int onSetActivePad(unsigned service, unsigned pad, unsigned a, unsigned b);
unsigned padService();
void loadDrivePad();
volatile int g_wantNavi, g_wantCar, g_wantDrivePad;   // set by a press, applied on the HMI thread

unsigned padConfig() {
    static unsigned object;
    if (!nbte::objectAlive(object, kPadConfigVtables, 3) && nbte::findObjects(kPadConfigVtables, 3, &object, 1) != 1)
        object = 0;
    return object;
}

/* The stock choice (a pressed one first): 1 or 2, 0 when the HMI is not the known firmware. */
unsigned padContent(bool navi) {
    if (int pending = navi ? g_wantNavi : g_wantCar) return static_cast<unsigned>(pending);   // not applied yet
    unsigned object = padConfig();
    return object ? reinterpret_cast<const unsigned*>(object)[navi ? 0x10 : 0xf] : 0;
}

/* After a restart the HMI picks a pad for ConnectedDrive itself, not always the owner's: the saved choice, the stock
 * tile too, is asked for again once its pad is registered (a few requests after the start). */
unsigned g_driveTries;

void restoreDrivePad() {
    if (g_driveTries > kDriveTries) return;
    g_driveTries++;
    loadDrivePad();
    unsigned service = g_drivePad ? padService() : 0;
    if (!service || !nbte::padServiceNode(service, g_drivePad)) return;
    g_wantDrivePad = static_cast<int>(g_drivePad);
    g_driveTries = kDriveTries + 1;
    alog("ConnectedDrive: pad %u again", g_drivePad);
}

/* Runs on the HMI thread (onStateRequest): the saved pad after a start, or the one pressed since. */
void applyDrivePad() {
    if (*reinterpret_cast<const unsigned*>(kSetActivePad) != 0xe92d4870u) return;   // other firmware
    restoreDrivePad();
    unsigned service = g_wantDrivePad ? padService() : 0;
    unsigned node = service ? nbte::padServiceNode(service, static_cast<unsigned>(g_wantDrivePad)) : 0;
    if (node) onSetActivePad(service, node + 0x10, 0, 0);   // node +0x10: the pad reference (name, id)
    g_wantDrivePad = 0;
}

/* Runs on the HMI thread (onStateRequest): the choices pressed since. */
void applyContents() {
    unsigned object = padConfig();
    const unsigned* vt = object ? *reinterpret_cast<unsigned* const*>(object) : 0;
    typedef void (*SetPad)(unsigned, int);
    if (vt && vt[6] == kSetCarPad && vt[8] == kSetNaviPad) {
        if (g_wantNavi) reinterpret_cast<SetPad>(vt[8])(object, g_wantNavi), alog("navi pad content %d", g_wantNavi);
        if (g_wantCar) reinterpret_cast<SetPad>(vt[6])(object, g_wantCar), alog("car pad content %d", g_wantCar);
    }
    g_wantNavi = g_wantCar = 0;
    applyDrivePad();
}

// ConnectedDrive group: the stock tile and each declared variant; more than fit go to state 520 ("Other cards").
const unsigned kDriveRows = 17, kDriveRow0 = 2400, kOtherCards = ~0u;
extern const unsigned kEventDrive;
unsigned g_driveRowDecl[kGroupRows];   // the g_decls index of each group row (row 0: the stock tile)

unsigned driveOptions(const char** names, unsigned& checked) {
    unsigned n = 0, current = kOtherCards;
    for (unsigned v = 0; v < g_declCount; v++)
        if (g_decls[v].pad == g_drivePad) current = v;
    checked = 0;
    g_driveRowDecl[n] = kOtherCards, names[n++] = "ConnectedDrive";
    bool all = g_declCount <= kGroupRows - 2;   // room for every variant beside the stock row and Hide
    for (unsigned v = 0; v < g_declCount; v++) {
        if (!all && v != current) continue;     // too many: only the shown one, the rest behind "Other cards"
        if (v == current) checked = n;
        g_driveRowDecl[n] = v, names[n++] = g_decls[v].variant;
    }
    if (!all) g_driveRowDecl[n] = kOtherCards, names[n++] = "Other cards";
    return n;
}

/* State 520: the stock tile and every declared variant, the shown one marked (the stock tile when no other is). */
void showDriveList(bmw::PluginApp* app) {
    unsigned shown = kStockDrivePad;
    for (unsigned v = 0; v < g_declCount; v++)
        if (g_decls[v].pad == g_drivePad) shown = g_drivePad;
    for (unsigned r = 0; r < kDriveRows; r++) {
        bool used = r <= g_declCount;
        setVisible(app, kDriveRow0 + r, used);
        if (!used) continue;
        unsigned pad = r ? g_decls[r - 1].pad : kStockDrivePad;
        app->updateModel(kDriveRow0 + 60 + r, r ? g_decls[r - 1].variant : "ConnectedDrive");
        app->updateModel(kDriveRow0 + 40 + r, pad == shown);
    }
}

/* The rows of a card's group: its variants, then Hide; `checked` = the marked row. */
unsigned cardOptions(const CardRow& r, const char** names, unsigned& checked) {
    unsigned n = 0;
    if (r.state == kNavigation) {
        names[n++] = "Map", names[n++] = "Arrow view", names[n++] = "CarPlay map when connected";
        checked = g_navCarPlay ? 2 : padContent(true) == 2;
    } else if (r.state == 2180) {
        names[n++] = "On-board computer simplified", names[n++] = "On-board computer";
        checked = padContent(false) == 2;
    } else if (r.state == kCommState) {
        names[n++] = "Communication", names[n++] = "Apps";
        checked = g_commApps;
    } else if (r.state == kDriveState) {
        n = driveOptions(names, checked);
    } else if (const char* title = stockTitle(r.state)) {
        names[n++] = title, checked = 0;
    } else {
        const NewCard* card = newCard(r.state);
        checked = 0;
        for (unsigned v = 0; card && v < card->count; v++) {
            if (card->variant[v] == r.variant) checked = n;
            names[n++] = g_decls[card->variant[v]].variant;
        }
    }
    names[n] = "Hide";
    if (r.hidden) checked = n;
    return n + 1;
}

const char* cardName(unsigned state) {
    if (const char* title = stockTitle(state)) return title;
    const NewCard* card = newCard(state);
    return card ? card->name : "";
}

void showCards(bmw::PluginApp* app) {
    char seen[64];
    int at = snprintf(seen, sizeof seen, "contents: %u cards, rows", g_cardCount);
    for (unsigned g = 0; g < kGroups; g++) {
        unsigned base = kGroup0 + kGroupStep * g, rows = 0, checked = 0;
        const char* names[kGroupRows + 1];
        if (g < g_cardCount) rows = cardOptions(g_cards[g], names, checked);
        at += snprintf(seen + at, sizeof seen - at, " %u", rows);
        setVisible(app, base, rows != 0);
        if (rows) app->updateModel(base + 1, cardName(g_cards[g].state));
        for (unsigned r = 0; r < kGroupRows; r++) {
            setVisible(app, base + 2 + r, r < rows);
            if (r >= rows) continue;
            app->updateModel(base + 20 + r, names[r]);
            app->updateModel(base + 14 + r, r == checked);
        }
    }
    alog("%s", seen);
    showDriveList(app);
}

/* Row `r` of card `g`'s group pressed: Hide, or the card shown with that variant. */
void pressOption(unsigned g, unsigned r) {
    if (g >= g_cardCount) return;
    CardRow& c = g_cards[g];
    const char* names[kGroupRows + 1];
    unsigned checked, rows = cardOptions(c, names, checked);
    if (r >= rows) return;
    if (c.state == kDriveState && r < rows - 1 && r > 0 && g_driveRowDecl[r] == kOtherCards) {
        openScreen(kEventDrive, 0);
        return;
    }
    c.hidden = r == rows - 1;
    if (!c.hidden && c.state == kNavigation) {
        g_navCarPlay = r == 2;
        if (r < 2) g_wantNavi = static_cast<int>(r + 1);
        writeText(kNavVariantPath, g_navCarPlay ? "carplay\n" : "stock\n", g_navCarPlay ? 8 : 6);
    } else if (!c.hidden && c.state == 2180) {
        g_wantCar = static_cast<int>(r + 1);
    } else if (!c.hidden && c.state == kCommState) {
        if ((r == 1) != g_commApps) communicationApps(r == 1);
        markPadRowsNow();
    } else if (!c.hidden && c.state == kDriveState) {
        g_drivePad = r ? g_decls[g_driveRowDecl[r]].pad : kStockDrivePad;
        g_wantDrivePad = static_cast<int>(g_drivePad);
    } else if (!c.hidden && !stockTitle(c.state)) {
        c.variant = newCard(c.state)->variant[r];
    }
    saveCards();
    alog("contents: %s -> %s", cardName(c.state), names[r]);
}

template <unsigned N> bool onOption(void*, const bmw::Parcel&) {
    pressOption(N / kGroupRows, N % kGroupRows);
    if (g_live) showCards(g_live);
    return true;
}

void addAction(bmw::PluginApp* self, unsigned id, bool (*stub)(void*, const bmw::Parcel&));

/* The handlers of every radio row (N = group * kGroupRows + row), counting down. */
template <unsigned N> struct ContentsHandlers {
    static void add(bmw::PluginApp* self) {
        ContentsHandlers<N - 1>::add(self);
        const unsigned k = N - 1;
        addAction(self, kGroup0 + kGroupStep * (k / kGroupRows) + 8 + k % kGroupRows, &onOption<k>);
    }
};
template <> struct ContentsHandlers<0> {
    static void add(bmw::PluginApp*) {}
};

/* Row `r` of state 520 pressed: that tile becomes the ConnectedDrive card, shown. */
template <unsigned R> bool onDriveRow(void*, const bmw::Parcel&) {
    if (R > g_declCount) return true;
    for (unsigned g = 0; g < g_cardCount; g++)
        if (g_cards[g].state == kDriveState) g_cards[g].hidden = false;
    g_drivePad = R ? g_decls[R - 1].pad : kStockDrivePad;
    g_wantDrivePad = static_cast<int>(g_drivePad);
    saveCards();
    alog("contents: ConnectedDrive -> %s", R ? g_decls[R - 1].variant : "ConnectedDrive");
    if (g_live) showCards(g_live);
    return true;
}

template <unsigned N> struct DriveHandlers {
    static void add(bmw::PluginApp* self) {
        DriveHandlers<N - 1>::add(self);
        addAction(self, kDriveRow0 + 20 + N - 1, &onDriveRow<N - 1>);
    }
};
template <> struct DriveHandlers<0> {
    static void add(bmw::PluginApp*) {}
};

void logPadViews() {
    static const unsigned kService[] = {0x2d7ba18};
    unsigned svc;
    if (nbte::findObjects(kService, 1, &svc, 1) != 1) { alog("pad service: none"); return; }
    g_padService = svc;
    findPadView(svc, 0, 0, true);
}

/* The carousel's own pad manager: its Media card (2156) has a live controller with the stock vtable. A freed
 * manager left in the heap fails this, and walking its maps crashes the HMI. */
bool livePadManager(unsigned mgr) {
    unsigned ctrl = registeredPad(mgr, 3, 2156);
    return researchPtr(ctrl) && *reinterpret_cast<const unsigned*>(ctrl) == 0x2b1e620;
}

void logPadManager() {
    logSparePads();
    static const unsigned kPadManager[] = {0x37872d0};
    unsigned found[4];
    unsigned n = nbte::findObjects(kPadManager, 1, found, 4);
    for (unsigned k = 0; k < n; k++) {
        const unsigned* m = reinterpret_cast<const unsigned*>(found[k]);
        if (m[7] > 64 || m[13] > 64 || !livePadManager(found[k])) continue;   // freed copies stay in the heap
        alog("pad manager %08x: main states %u, orders %u", found[k], m[7], m[13]);
        logPadViews();
        addExtraPads(found[k]);
        unsigned header = found[k] + 0xc, node = m[5];
        for (unsigned i = 0; researchPtr(node) && node != header && i < 16; i++) {
            const unsigned* w = reinterpret_cast<const unsigned*>(node);
            alog(" main state %d", (int)w[4]);
            logPadMap(node + 0x14);
            node = nextTreeNode(node, header);
        }
        header = found[k] + 0x24, node = m[11];
        for (unsigned i = 0; researchPtr(node) && node != header && i < 16; i++) {
            const unsigned* w = reinterpret_cast<const unsigned*>(node);
            char line[160];
            int len = snprintf(line, sizeof line, " order %d:", (int)w[4]);
            const unsigned* p = reinterpret_cast<const unsigned*>(w[5]);
            for (unsigned j = 0; researchPtr(w[5]) && p + j < reinterpret_cast<const unsigned*>(w[6]) && j < 16; j++)
                len += snprintf(line + len, sizeof line - len, " %u", p[j]);
            alog("%s", line);
            node = nextTreeNode(node, header);
        }
        return;   // one carousel: the managers after it are freed copies (their maps crash a walk)
    }
}

static const unsigned kAppsPad = 750;    // the pad of apps/apps-menu (Apps.xml)

/* ID6 Title_Text is a CHmiGfxVariant. Its observable at +12 survives a change of value.
 * Keep the original resource handle in the layout and replace only the live variant's type
 * and payload. The old libstdc++ string ABI uses -1 for a non-shareable representation,
 * so listeners copy the UTF-16 characters and never retain a reference to our buffer. */
struct TitleString {
    unsigned length, capacity;
    int refs;
    unsigned short text[5];
};
TitleString* g_title;
unsigned g_titleObservable;

static const unsigned kVariant = 0x378eaa4, kVariantBase2 = 0x378ead0;      // vtable pointers of CHmiGfxVariant
static const unsigned kResourceType = 0x3858284, kLiteralType = 0x38584e0;  // its value: a resource handle, a string
static const unsigned kTrigger = 0x2107bc;  // CGfxDataObservable::trigger() const, PLT

bool triggerKnown() {
    static const unsigned instructions[] = {0xe28fc636, 0xe28cca24, 0xe5bcf38c};
    return nbte::objectAlive(kTrigger, instructions, 3);
}

/* The one live variant with this type and value (and observable, unless 0), or 0 when there is none or several. */
unsigned* headerVariant(unsigned type, unsigned value, unsigned observable, const char* what) {
    const unsigned match[] = {kVariant, type, value};
    unsigned hits[8];
    unsigned n = nbte::findObjects(match, 3, hits, 8);
    unsigned* found = 0;
    for (unsigned i = 0; i < n; ++i) {
        unsigned* v = reinterpret_cast<unsigned*>(hits[i]);
        if (v == match || v[4] != kVariantBase2 || !v[3] || (v[3] & 3)) continue;   // match: the search key itself
        if (observable && v[3] != observable) continue;
        if (found) {
            alog("%s: ambiguous binding", what);
            return 0;
        }
        found = v;
    }
    if (!found) alog("%s: no binding or other firmware", what);
    return found;
}

void setVariant(unsigned* v, unsigned type, unsigned value) {
    v[1] = type;
    v[2] = value;
    reinterpret_cast<void (*)(unsigned)>(kTrigger)(v[3]);
}

/* The white icon before the title: the firmware's own "apps" picture (START_MAIN_PADS_ENT_APP, 1753) instead of the
 * telephone (START_MAIN_PADS_COM_TITLEBUTTON, 1883). Both are resource handles, only the number changes. */
void appsIcon(bool on) {
    static const unsigned kTelephone = 0x5000075b, kApps = 0x500006d9;
    static unsigned observable;
    if (on == (observable != 0)) return;
    unsigned* icon = headerVariant(kResourceType, on ? kTelephone : kApps, observable, "tile icon");
    observable = on && icon ? icon[3] : 0;
    if (!icon) return;
    setVariant(icon, kResourceType, on ? kApps : kTelephone);
    alog("tile icon: %s", on ? "apps" : "restored");
}

void appsTitle(bool on) {
    if (!triggerKnown()) {
        alog("tile title: other firmware");
        return;
    }
    appsIcon(on);
    if (on == (g_title != 0)) return;
    const unsigned handle = 0x20010610;
    // Scan again on unload in case the layout was destroyed.
    unsigned* title = on ? headerVariant(kResourceType, handle, 0, "tile title")
                         : headerVariant(kLiteralType, reinterpret_cast<unsigned>(g_title->text), g_titleObservable,
                                         "tile title");
    if (!title) return;
    TitleString* old = g_title;
    if (on) {
        const TitleString apps = {4, 4, -1, {'A', 'p', 'p', 's', 0}};
        g_title = static_cast<TitleString*>(malloc(sizeof apps));
        if (!g_title) return;
        *g_title = apps;
        g_titleObservable = title[3];
    } else {
        g_title = 0;
    }
    setVariant(title, on ? kLiteralType : kResourceType, on ? reinterpret_cast<unsigned>(g_title->text) : handle);
    if (old) free(old);
    alog("tile title: %s", on ? "Apps" : "restored");
}

/* A literal title: an old libstdc++ string rep (length, capacity, refs -1 = not shared) and UTF-16 characters. */
TitleString* titleString(const char* utf8) {
    unsigned short text[40];
    unsigned n = 0;
    for (const unsigned char* p = reinterpret_cast<const unsigned char*>(utf8); *p && n < 39;) {
        unsigned c = *p++;
        if (c >= 0xe0 && p[0] && p[1]) c = (c & 0x0f) << 12 | (p[0] & 0x3f) << 6 | (p[1] & 0x3f), p += 2;
        else if (c >= 0xc0 && p[0]) c = (c & 0x1f) << 6 | (p[0] & 0x3f), p += 1;
        text[n++] = static_cast<unsigned short>(c);
    }
    TitleString* t = static_cast<TitleString*>(malloc(12 + 2 * (n + 1)));
    if (!t) return 0;
    t->length = t->capacity = n;
    t->refs = -1;
    for (unsigned i = 0; i < n; i++) t->text[i] = text[i];
    t->text[n] = 0;
    return t;
}

const char* cardName(unsigned state);

/* The titles of the new cards: their layouts carry text id kCardTitleBase + k; each title variant found with it
 * (one per carousel widget) gets the card's name as a literal, like appsTitle; a later change of name swaps it. */
void cardTitles() {
    static TitleString* names[kMaxPads];
    static unsigned* found[kMaxPads][4];
    static unsigned count[kMaxPads], tick;
    if (++tick % 4 != 1 || !triggerKnown()) return;
    for (unsigned k = 0; k < kNewCards; k++) {
        if (!g_pads[k].ctrl) continue;
        char name[48];
        unsigned variant = cardVariant(kFirstPad + k);
        if (variant == kNoVariant) continue;
        nbte::cardTitleNow(g_decls[variant], name, sizeof name);   // its live title, else the card name
        const unsigned match[] = {kVariant, kResourceType, 0x20000000u | (kCardTitleBase + k)};
        unsigned hits[8], n = nbte::findObjects(match, 3, hits, 8);
        bool fresh = false;
        for (unsigned i = 0; i < n && count[k] < 4; i++) {
            unsigned* v = reinterpret_cast<unsigned*>(hits[i]);
            if (v == match || v[4] != kVariantBase2 || !v[3] || (v[3] & 3)) continue;
            found[k][count[k]++] = v, fresh = true;
        }
        bool same = names[k] && names[k]->length == strlen(name);   // ASCII names: a length change is enough
        for (unsigned i = 0; same && i < names[k]->length; i++) same = names[k]->text[i] == (unsigned char)name[i];
        if (same && !fresh) continue;
        TitleString* t = same ? names[k] : titleString(name);
        if (!t) continue;
        unsigned live = 0;
        for (unsigned i = 0; i < count[k]; i++) {
            unsigned* v = found[k][i];
            if (v[0] != kVariant || (v[1] != kResourceType && v[1] != kLiteralType)) continue;
            if (v[1] == kLiteralType && v[2] != reinterpret_cast<unsigned>(names[k] ? names[k]->text : 0) &&
                v[2] != reinterpret_cast<unsigned>(t->text)) continue;
            setVariant(v, kLiteralType, reinterpret_cast<unsigned>(t->text));
            found[k][live++] = v;
        }
        count[k] = live;
        names[k] = t;   // the old string is not freed: a listener may still read it (a few bytes per city change)
        if (fresh || !same) alog("card %u title: %s (%u)", kFirstPad + k, name, live);
    }
}

// ---- Options > Contents of main menu (T56) -------------------------------------------------------------------------
/* A press on a row of the ConnectedDrive list calls CRhmiPadService vtable slot 3 (0x1062aec) with a pad reference
 * (+4 = the pad id), which runs setActivePadViewInternal(service, pad, 1) and stores the choice for the next start.
 * Apps adds the row 751 "ConnectedDrive": the tile then drops the plugin content and draws its own globe. Our
 * Contents of main menu (state 500) replaces the stock list and calls the same slot for its ConnectedDrive rows. */
typedef int (*SetActivePad)(unsigned service, unsigned pad, unsigned a, unsigned b);
const unsigned kSetActivePadSlot = 0x2d7ba18 + 3 * 4;
const unsigned kStockPad = 751, kConnectedDrive = 2230, kCommunication = 2162;
extern const unsigned kEventCards = 63;                 // focusEvent of Deck.xml: the card screen
extern const unsigned kEventDrive = 64;                 // focusEvent of Deck.xml: state 520, every ConnectedDrive tile
bool g_commApps;                                 // Apps' pad in the Communication tile, ConnectedDrive kept
unsigned g_drivePad;                             // the row last picked for ConnectedDrive (0 = not known)
const char* const kDrivePadPath = "/var/opt/nbtdeck/connecteddrive-pad.txt";

void saveText(const char* path, const char* text) {
    mkdir("/var/opt/nbtdeck", 0755);
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return;
    write(fd, text, strlen(text));
    close(fd);
}

void saveTile(const char* name) { saveText(kTilePath, name); }

/* The menu entry (CPadEntryPoint) of a pad's Options row: vtable +0x14 setChecked(bool), +0x28 onSetVisible(bool). */
void padEntry(unsigned service, unsigned padId, unsigned slot, bool on) {
    unsigned node = nbte::padServiceNode(service, padId);
    unsigned entry = node ? reinterpret_cast<const unsigned*>(node)[7] : 0;
    if (!entry) return;
    typedef void (*EntryCall)(unsigned, bool);
    reinterpret_cast<EntryCall>(reinterpret_cast<const unsigned*>(*reinterpret_cast<unsigned*>(entry))[slot])(entry, on);
}

/* The rows follow the switch: Apps leaves the ConnectedDrive list while it is on the Communication tile. The list
 * is one radio group, so the ConnectedDrive choice gets its mark back after the switch's. */
void loadDrivePad() {
    if (g_drivePad) return;
    char text[16];
    int n = nbte::deckRead(kDrivePadPath, text, sizeof text);
    for (int i = 0; i < n && text[i] >= '0' && text[i] <= '9'; i++) g_drivePad = g_drivePad * 10 + text[i] - '0';
    if (g_drivePad == kRoutePad) g_drivePad = kStockPad;   // a choice until 1.6.48
}

void markPadRows(unsigned service) {
    loadDrivePad();
    padEntry(service, kAppsPad, 10, !g_commApps);
    padEntry(service, kRoutePad, 10, false);
    if (g_drivePad) padEntry(service, g_drivePad, 5, true);
}

unsigned padService() {
    static unsigned service;
    if (!nbte::objectAlive(service, nbte::kPadServiceVtables, 3) &&
        nbte::findObjects(nbte::kPadServiceVtables, 3, &service, 1) != 1)
        service = 0;
    return service;
}

void markPadRowsNow() {
    if (unsigned service = padService()) markPadRows(service);
}

/* The tile `state` drops the plugin content it was given: the CHmiPadManager clean-up (vtable +0x14) that
 * setActivePadViewInternal runs at 0x1061b60, and the tile's own controller draws it again. */
void clearTile(unsigned state) {
    unsigned locator = reinterpret_cast<unsigned (*)()>(nbte::kPadServiceLocator)();
    unsigned manager = locator ? reinterpret_cast<const unsigned*>(locator)[2] : 0;
    if (!manager) return;
    typedef void (*ClearPad)(unsigned, unsigned, unsigned);
    reinterpret_cast<ClearPad>(reinterpret_cast<const unsigned*>(*reinterpret_cast<unsigned*>(manager))[5])(manager, 3, state);
    alog("tile %u: plugin content cleared", state);
}

/* Apps on the Communication tile beside the ConnectedDrive choice (on), or the Communication tile back to stock. */
void communicationApps(bool on) {
    unsigned comm = 2;                           // kHomeTiles index of Communication
    if (on) {
        nbte::tileStatePatch(kConnectedDrive, &logLine);
        if (nbte::padShowInTile(kAppsPad, kCommunication, &logLine) != 0) return;
        moveTileTap(g_tile, comm);
        g_tile = comm;
    } else {
        moveTileTap(g_tile, 0);
        g_tile = 0;
        nbte::tileStatePatch(kConnectedDrive, &logLine);
        clearTile(kCommunication);
    }
    g_commApps = on;
    appsTitle(on);
    saveTile(nbte::kHomeTiles[g_tile].name);
    alog("Apps on the Communication tile: %s", on ? "on" : "off");
}

int onSetActivePad(unsigned service, unsigned pad, unsigned a, unsigned b) {
    unsigned id = reinterpret_cast<const unsigned*>(pad)[1];
    alog("options row: pad %u", id);
    int rc = reinterpret_cast<SetActivePad>(kSetActivePad)(service, pad, a, b);
    g_drivePad = id;
    char text[16], saved[16];
    snprintf(text, sizeof text, "%u", id);
    int have = nbte::deckRead(kDrivePadPath, saved, sizeof saved);   // asked for at every start: no needless write
    if (have != static_cast<int>(strlen(text)) || memcmp(saved, text, have)) saveText(kDrivePadPath, text);
    if (id == kStockPad) clearTile(kConnectedDrive);
    markPadRows(service);
    return rc;
}

/* Routes the Options rows through onSetActivePad (on) or back to the stock function (off). */
void hookSetActivePad(bool on) {
    unsigned where = kSetActivePadSlot, now = *reinterpret_cast<const unsigned*>(where);
    unsigned value = on ? reinterpret_cast<unsigned>(&onSetActivePad) : kSetActivePad;
    if (*reinterpret_cast<const unsigned*>(kSetActivePad) != 0xe92d4870u) {
        alog("options hook: other firmware");
        return;
    }
    if (now == value) return;
    alog("options hook: %s -> %d", on ? "on" : "off", nbte::remapCodeWords(where & ~0xfffu, &where, &value, 1));
}

/* The saved tile (a name from nbte::kHomeTiles), moved to at once; a missing or unknown file means ConnectedDrive. */
void loadTile() {
    char text[32];
    g_ownHome = nbte::deckRead(kHomePath, text, sizeof text) >= 2 && text[0] == 'o' && text[1] == 'n';
    if (nbte::deckRead(kTilePath, text, sizeof text) <= 0) return;
    unsigned state = nbte::homeTileState(text);
    for (unsigned i = 1; i < nbte::kHomeTileCount; i++)
        if (nbte::kHomeTiles[i].state == state) g_tile = i;
    if (state == kCommunication) {           // Apps' own pad in Communication, ConnectedDrive kept
        nbte::tileStatePatch(kConnectedDrive, &logLine);
        g_commApps = nbte::padShowInTile(kAppsPad, kCommunication, &logLine) == 0;
        if (g_commApps) moveTileTap(g_tile, g_tile);
        return;
    }
    if (g_tile && nbte::tileStatePatch(state, &logLine) == 0) moveTileTap(g_tile, g_tile);
}

template <unsigned Row> bool onTileRow(void*, const bmw::Parcel&) {
    if (nbte::kHomeTiles[Row].state == kCommunication) {
        communicationApps(true);
    } else {
        if (g_commApps) communicationApps(false);
        if (nbte::tileStatePatch(nbte::kHomeTiles[Row].state, &logLine) != 0) return true;
        moveTileTap(g_tile, Row);
        g_tile = Row;
        saveTile(nbte::kHomeTiles[Row].name);
    }
    markPadRowsNow();
    alog("widget tile -> %s", nbte::kHomeTiles[Row].name);
    if (g_live) showTiles(g_live);
    return true;
}

// ---- Add apps: the knob through a list of blank rows (nbte_deck_window.hpp) --------------------------------------
void goMain(bmw::PluginApp* app) { app->triggerEvent(kEventMain); }

nbte::DeckWindow g_aa = {"aa open", {kAddAppsState, kAddAppsCard, 0}, {kEventAaList, kEventAaCard, 0}, 2, kRingModel,
                         &goMain, 0, &logLine};

bool onAaSelect(void*, const bmw::Parcel& p) { nbte::deckSelect(g_aa, p); return true; }
bool onAaPress(void*, const bmw::Parcel&) { nbte::deckPress(g_aa); return true; }

void aaShown(unsigned level, const bmw::Parcel& p) {
    bool on = false;
    p.readBool(on);
    alog("aa shown %u %d", level, (int)on);
    if (!g_live) return;
    nbte::deckShown(g_aa, g_live, level, on);
    if (on) startPolling(g_live);
}

bool onAaShown(void*, const bmw::Parcel& p) { aaShown(0, p); return true; }
bool onQueueShown(void*, const bmw::Parcel& p) { bool on = false; p.readBool(on); g_queueShown = on; return true; }
bool onAaCardShown(void*, const bmw::Parcel& p) { aaShown(1, p); return true; }

#include "aa_native.hpp"
#include "store_view.hpp"
#include "settings_list.hpp"

void aaNavPoll(bmw::PluginApp* app) {
    if (!g_native) { nbte::deckPoll(g_aa, app); return; }
    nativeRefresh(app);
    nbte::deckPoll(g_aaNative, app);
}

// Back from the tiles lands on the Add apps button, whose preview pane keeps 710 "shown": the main screen taking the
// focus is what tells the window to go.
bool onMainFocus(void*, const bmw::Parcel& p) {
    bool on = false;
    p.readBool(on);
    g_mainFocus = on;
    if (on && g_shownId) g_popupId = g_shownId;  // seen here: no popup for it later
    alog("main focus %d", (int)on);
    showLanguage();
    nbte::deckClose(g_aa);                       // 710 stays "shown": the preview pane still shows it
    nbte::deckClose(g_aaNative);
    if (g_live) { g_native = nbte::deckNativeView(); showNativeButton(g_live); }
    if (g_live) { ensureServer(); g_shown[0] = 0; showStatus(g_live); startPolling(g_live); }
    return true;
}

void addAction(bmw::PluginApp* self, unsigned id, bool (*stub)(void*, const bmw::Parcel&)) {
    bmw::ActionDelegate d;
    d.object = self;
    d.stub = stub;
    self->addHandler(id, d);
}

bool appOnInit(bmw::PluginApp* self) {
    g_live = self;
    g_polling = false;                           // a hot reload keeps the statics, not the posted poll
    addAction(self, kActPair, &onPair);
    addAction(self, kActApprove, &onApprove);
    addAction(self, kActCancelTransfer, &onCancelTransfer);
    addAction(self, kActDeny, &onDeny);
    addAction(self, kActNotifyOpen, &onNotifyOpen);
    addAction(self, 743, &onSettingsPress);
    addAction(self, kActTiles, &onTiles);
    addAction(self, 744, &onSettingsSelect);
    bmw::ActionDelegate settings;
    settings.object = self;
    settings.stub = &onSettingsShown;
    self->addHandler(740, bmw::kHandlerShown, settings);
    addAction(self, kActQueueApprove, &onApprove);
    addAction(self, kActQueueCancel, &onDeny);
    addAction(self, kActQueueRow0 + 0, &onQueueRow<0>);
    addAction(self, kActQueueRow0 + 1, &onQueueRow<1>);
    addAction(self, kActQueueRow0 + 2, &onQueueRow<2>);
    addAction(self, kActQueueRow0 + 3, &onQueueRow<3>);
    addAction(self, kActQueueRow0 + 4, &onQueueRow<4>);
    addAction(self, kActQueueRow0 + 5, &onQueueRow<5>);
    addAction(self, kActQueueRow0 + 6, &onQueueRow<6>);
    addAction(self, kActQueueRow0 + 7, &onQueueRow<7>);
    addAction(self, kActAaPress, &onAaPress);
    addAction(self, kActTile0 + 0, &onTileRow<0>);
    addAction(self, kActTile0 + 1, &onTileRow<1>);
    addAction(self, kActTile0 + 2, &onTileRow<2>);
    addAction(self, kActTile0 + 3, &onTileRow<3>);
    addAction(self, kActTile0 + 4, &onTileRow<4>);
    addAction(self, kActTile0 + 5, &onTileRow<5>);
    ContentsHandlers<kGroups * kGroupRows>::add(self);
    DriveHandlers<kDriveRows>::add(self);
    addAction(self, kActAaSelect, &onAaSelect);
    bmw::ActionDelegate f;
    f.object = self;
    f.stub = &onMainFocus;
    self->addHandler(kMainState, bmw::kHandlerFocus, f);
    bmw::ActionDelegate queue;
    queue.object = self;
    queue.stub = &onQueueShown;
    self->addHandler(kQueueState, bmw::kHandlerShown, queue);
    bmw::ActionDelegate shown;
    shown.object = self;
    shown.stub = &onAaShown;
    self->addHandler(kAddAppsState, bmw::kHandlerShown, shown);
    bmw::ActionDelegate card;
    card.object = self;
    card.stub = &onAaCardShown;
    self->addHandler(kAddAppsCard, bmw::kHandlerShown, card);
    addAction(self, kActNativePress, &onNativePress);
    addAction(self, kActNativeSelect, &onNativeSelect);
    addAction(self, kActNativeCardPress, &onNativeCardPress);
    addAction(self, kActNativeCardSelect, &onNativeSelect);
    bmw::ActionDelegate nativeList;
    nativeList.object = self;
    nativeList.stub = &onNativeShown;
    self->addHandler(kNativeList, bmw::kHandlerShown, nativeList);
    bmw::ActionDelegate nativeCard;
    nativeCard.object = self;
    nativeCard.stub = &onNativeCardShown;
    self->addHandler(kNativeCard, bmw::kHandlerShown, nativeCard);
    bmw::ActionDelegate contents;
    contents.object = self;
    contents.stub = &onContentsShown;
    self->addHandler(kCardsState, bmw::kHandlerShown, contents);
    bool ok = self->onInit();
    nbte::deckFind();
    g_native = nbte::deckNativeView();
    loadStoreView();
    showNativeButton(self);
    showLanguage();
    if (nbte::deckPid()) sendCmd("aa close");   // a new HMI: an Add apps window of the last one must not stay up
    setStatus(self, kStatusIdle, 0);
    loadTile();
    loadNewCards();
    loadCards();
    loadNavVariant();
    hookCarPlayKeys();
    showCards(self);
    appsTitle(nbte::kHomeTiles[g_tile].state == 2162);
    hookStateRequest(true);
    hookSetActivePad(true);
    showTiles(self);
    showText(self, nbte::deckServer().exe[0] ? "id=0\n\nOpen to start the installer\n\n\n\n\n\n\n" : "id=0\n\ndeck-qnx missing\n\n\n\n\n\n");
    logPadService();
    logPadManager();
    retryCards();
    startWatch(self);
    startHomeBack(self);
    startSpellerKeys(self);
    alog("onInit -> %d, server %s", (int)ok, nbte::deckServer().exe[0] ? nbte::deckServer().exe : "(missing)");
    return ok;
}

void appOnError(bmw::PluginApp*, unsigned code, const bmw::BasicString<char>& text) {
    const char* s = text.raw();
    alog("onError %u: %s", code, s ? s : "(null)");
}

void appOnFinalize(bmw::PluginApp* self) {
    alog("onFinalize");
    nbte::vehicle::unsubscribe(self);
    g_live = 0;
    g_queueRows = 99;                            // a hot reload keeps statics but the new screen shows every row
    g_shown[0] = 0;
    // The vtable slot must not point into this plugin once it is unloaded: a later tap would jump into freed code.
    if (g_tile && nbte::tileTap(nbte::kHomeTiles[g_tile].state))
        nbte::tileTapPatch(nbte::kHomeTiles[g_tile].state, 0, &logLine);
    appsTitle(false);
    stopSpellerKeys();
    stopHomeBack();
    hookStateRequest(false);
    hookSetActivePad(false);
    nbte::hmiThreadRemove(&hmiThreadLogLine);
    unhookPadTable();
    unhookCarPlayKeys();
    self->onFinalize();
}

bmw::PluginApp* createApp(bmw::IDispatcher& dispatcher, const char* name, const bmw::Bundle& params,
                          const bmw::Bundle& config) {
    alog("create(%s) Deck " DECK_APP_VERSION, name ? name : "(null)");
    if (g_app) return 0;
    void* mem = ::operator new(bmw::kPluginAppStorage);
    memset(mem, 0, bmw::kPluginAppStorage);
    bmw::PluginApp* app = new (mem) bmw::PluginApp(dispatcher, bmw::BasicString<char>(name ? name : "Deck"), 1, 0,
                                                   bmw::RHMI_INTERFACE_VERSION_1, params, config);
    void** base = *reinterpret_cast<void***>(app);
    memcpy(g_vtbl, base - 2, sizeof g_vtbl);
    g_vtbl[2 + bmw::kSlotOnInit] = reinterpret_cast<void*>(&appOnInit);
    g_vtbl[2 + bmw::kSlotOnError] = reinterpret_cast<void*>(&appOnError);
    g_vtbl[2 + bmw::kSlotOnFinalize] = reinterpret_cast<void*>(&appOnFinalize);
    *reinterpret_cast<void***>(app) = g_vtbl + 2;
    g_app = app;
    return app;
}

void destroyApp(void* app) {
    alog("destroy(%p)", app);
    if (!app) return;
    g_live = 0;
    void** vt = *reinterpret_cast<void***>(app);
    reinterpret_cast<void (*)(void*)>(vt[1])(app);   // deleting destructor
    if (app == g_app) g_app = 0;
}

} // namespace

// Lets the Apps list show this screen (nbte_apps.hpp).
NBTE_OPEN_SCREEN(g_live, 60)

// Home in Apps (T57): the stock section the next request from a plugin event becomes (onStateRequest).
// The store page with tiles asks for a card, the list or Settings (store_view.hpp).
extern "C" __attribute__((visibility("default"))) void nbte_open_card() { openAskedCard(); }

extern "C" __attribute__((visibility("default"))) void nbte_next_state(int state) { g_nextState = state; }

extern "C" __attribute__((visibility("default"))) PluginAppInfo pluginAppInfo = {
    1, 0, "App Installer", "bmwssh", 1, &createApp, &destroyApp
};
