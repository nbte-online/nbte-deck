// deck_app.cpp - libDeck.so: "App Installer" screen in iDrive (My Vehicle -> Vehicle Info) for NBT Evo.
//
// The screen for the deck-qnx daemon next to this library (deck.c): installs HMI apps sent from a paired phone/PC over
// the car Wi-Fi. Everything the daemon wants to do (pair a device, install, remove, roll back) waits here for the
// user: the request and the pairing code show on the screen, Approve / Deny answer it. Opening the screen starts the
// daemon if it is not running (detached, own process group; it exits by itself after 30 idle minutes).
//
// Daemon <-> screen: /dev/shmem/nbtdeck/screen.txt ("id=N" + 7 lines, N = pending request or 0) and
// /dev/shmem/nbtdeck/cmd (this library writes: pair | approve N | deny N | forget).
// Approve sends the id of the request that is ON the screen (from the text last shown), never a newer one.
//
// ids shared with Deck.xml:
//   hmiState 650  main: lines 2..4 (raDataModel 612..614, labels 672..674; an empty line is hidden), Approve (602)
//                 and Deny (603), both shown only while a request waits, Pair new device (raAction 601), Status
//                 (hmiAction 606 -> 670), How to (hmiAction 605 -> 660), Forget all devices (604, press twice),
//                 version line (raDataModel 618)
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
//                 same code the Apps plugin uses for its "aa open apps" window).
//   hmiState 580  Widget tile (Deck >= 1.6.4, T57): main screen button 689 (hmiAction 609); one button per home tile
//                 (571..576, raAction 581..586, text in raDataModel 591..596, "(*)" = chosen). A press moves plugin
//                 widgets to that tile (sdk nbte_tilestate.hpp) and saves the name in /var/opt/nbtdeck/widget-tile.txt;
//                 onInit moves them again after an HMI start.
// Log: /dev/shmem/deck-app.log
#include "qnxmini.h"
#include "bmw_pluginapp.hpp"
#include "nbte_apps.hpp"
#include "nbte_deck_window.hpp"
#include "nbte_tilestate.hpp"

#define DECK_APP_VERSION "1.6.4"

namespace {

const unsigned kMainState = 650;
const unsigned kActPair = 601, kActApprove = 602, kActDeny = 603, kActForget = 604;
const unsigned kLineModel0 = 611, kLineCount = 7, kStatusModel = 618;
const unsigned kMainLabel0 = 672, kFirstMainLine = 1, kMainLines = 3;   // labels of lines 2..4 on the main screen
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
unsigned g_shownId;                              // pending request id in the text on the screen now
long g_forgetArmed;
long g_statusUntil;
bool g_pairStatus;                               // the status line says "Pairing open" (cleared when the daemon closes the window)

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

void pollRun(void*) {
    bmw::PluginApp* app = g_live;
    if (!app) { g_polling = false; return; }
    showStatus(app);
    aaNavPoll(app);
    if (++g_polls < kMaxPolls) app->post(reinterpret_cast<bmw::Runnable*>(&g_poll), kPollMs);
    else g_polling = false;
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
    if (!g_forgetArmed || now - g_forgetArmed > 5) {
        g_forgetArmed = now;
        setStatus(g_live, "Again in 5 s = unpair ALL", 5);
        return true;
    }
    g_forgetArmed = 0;
    ensureServer();
    if (sendCmd("forget")) setStatus(g_live, "All devices unpaired", 6);
    return true;
}

// ---- Widget tile: the home tile that shows plugin widgets (nbte_tilestate.hpp) ------------------------------------
const unsigned kActTile0 = 581, kTileModel0 = 591;
const char* const kTilePath = "/var/opt/nbtdeck/widget-tile.txt";
const char* const kTileTitles[nbte::kHomeTileCount] = {"ConnectedDrive", "Media/Radio", "Communication",
                                                       "Navigation",     "My Vehicle",  "Notifications"};
unsigned g_tile;                                 // index in nbte::kHomeTiles; 0 = ConnectedDrive, the stock place

void showTiles(bmw::PluginApp* app) {
    char row[48];
    for (unsigned i = 0; i < nbte::kHomeTileCount; i++) {
        snprintf(row, sizeof row, "%s %s", i == g_tile ? "(*)" : "( )", kTileTitles[i]);
        app->updateModel(kTileModel0 + i, row);
    }
}

/* The saved tile (a name from nbte::kHomeTiles), moved to at once; a missing or unknown file means ConnectedDrive. */
void loadTile() {
    char text[32];
    if (nbte::deckRead(kTilePath, text, sizeof text) <= 0) return;
    unsigned state = nbte::homeTileState(text);
    for (unsigned i = 1; i < nbte::kHomeTileCount; i++)
        if (nbte::kHomeTiles[i].state == state) g_tile = i;
    if (g_tile) nbte::tileStatePatch(state, &logLine);
}

template <unsigned Row> bool onTileRow(void*, const bmw::Parcel&) {
    if (nbte::tileStatePatch(nbte::kHomeTiles[Row].state, &logLine) != 0) return true;
    g_tile = Row;
    mkdir("/var/opt/nbtdeck", 0755);
    int fd = open(kTilePath, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) {
        write(fd, nbte::kHomeTiles[Row].name, strlen(nbte::kHomeTiles[Row].name));
        close(fd);
    }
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
bool onAaCardShown(void*, const bmw::Parcel& p) { aaShown(1, p); return true; }

void aaNavPoll(bmw::PluginApp* app) { nbte::deckPoll(g_aa, app); }

// Back from the tiles lands on the Add apps button, whose preview pane keeps 710 "shown": the main screen taking the
// focus is what tells the window to go.
bool onMainFocus(void*, const bmw::Parcel&) {
    alog("main focus");
    nbte::deckClose(g_aa);                       // 710 stays "shown": the preview pane still shows it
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
    addAction(self, kActPair, &onPair);
    addAction(self, kActApprove, &onApprove);
    addAction(self, kActDeny, &onDeny);
    addAction(self, kActForget, &onForget);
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
    addAction(self, kActAaSelect, &onAaSelect);
    bmw::ActionDelegate f;
    f.object = self;
    f.stub = &onMainFocus;
    self->addHandler(kMainState, bmw::kHandlerFocus, f);
    bmw::ActionDelegate shown;
    shown.object = self;
    shown.stub = &onAaShown;
    self->addHandler(kAddAppsState, bmw::kHandlerShown, shown);
    bmw::ActionDelegate card;
    card.object = self;
    card.stub = &onAaCardShown;
    self->addHandler(kAddAppsCard, bmw::kHandlerShown, card);
    bool ok = self->onInit();
    nbte::deckFind();
    if (nbte::deckPid()) sendCmd("aa close");   // a new HMI: an Add apps window of the last one must not stay up
    setStatus(self, kStatusIdle, 0);
    loadTile();
    showTiles(self);
    showText(self, nbte::deckServer().exe[0] ? "id=0\n\nOpen to start the installer\n\n\n\n\n\n\n" : "id=0\n\ndeck-qnx missing\n\n\n\n\n\n");
    alog("onInit -> %d, server %s", (int)ok, nbte::deckServer().exe[0] ? nbte::deckServer().exe : "(missing)");
    return ok;
}

void appOnError(bmw::PluginApp*, unsigned code, const bmw::BasicString<char>& text) {
    const char* s = text.raw();
    alog("onError %u: %s", code, s ? s : "(null)");
}

void appOnFinalize(bmw::PluginApp* self) {
    alog("onFinalize");
    g_live = 0;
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

extern "C" __attribute__((visibility("default"))) PluginAppInfo pluginAppInfo = {
    1, 0, "App Installer", "bmwssh", 1, &createApp, &destroyApp
};
