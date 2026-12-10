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
// Log: /dev/shmem/deck-app.log
#include "qnxmini.h"
#include "bmw_pluginapp.hpp"
#include "nbte_apps.hpp"

#define DECK_APP_VERSION "1.2.2"

namespace {

const unsigned kMainState = 650;
const unsigned kActPair = 601, kActApprove = 602, kActDeny = 603, kActForget = 604;
const unsigned kLineModel0 = 611, kLineCount = 7, kStatusModel = 618;
const unsigned kMainLabel0 = 672, kFirstMainLine = 1, kMainLines = 3;   // labels of lines 2..4 on the main screen
const unsigned kApproveButton = 681, kDenyButton = 682;
const char* const kStateDir = "/dev/shmem/nbtdeck";
const char* const kLogPath = "/dev/shmem/deck-app.log";
const unsigned kPollMs = 250;
const unsigned kMaxPolls = 4 * 60 * 30;          // keep refreshing for 30 minutes after the screen was last focused
const char* const kStatusIdle = "App Installer " DECK_APP_VERSION;

bmw::PluginApp* g_app;
bmw::PluginApp* g_live;
void* g_vtbl[2 + bmw::kVtblSlots];
char g_server[256];
char g_conf[256];
char g_plugins[256];
bool g_polling;
unsigned g_polls;
char g_shown[1024];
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

int readText(const char* path, char* buf, int cap) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    int n = (int)read(fd, buf, (size_t)cap - 1);
    close(fd);
    if (n < 0) n = 0;
    buf[n] = 0;
    return n;
}

void statePath(char* dst, size_t n, const char* name) { snprintf(dst, n, "%s/%s", kStateDir, name); }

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
}

bool findServer() {
    static const char* const roots[] = {"/var/opt/hmi/data/ID5/Plugins", "/opt/hmi/ID5/data/rw/Plugins",
                                        "/opt/hmi/ID5/data/ro/Plugins", "/fs/sda0/opt/hmi/ID5/data/rw/Plugins", 0};
    for (int i = 0; roots[i]; i++) {
        snprintf(g_server, sizeof g_server, "%s/Deck/deck-qnx", roots[i]);
        if (access(g_server, F_OK) == 0) {
            snprintf(g_conf, sizeof g_conf, "%s/Deck/deck.conf", roots[i]);
            snprintf(g_plugins, sizeof g_plugins, "%s", roots[i]);   // apps go next to Deck itself
            return true;
        }
    }
    g_server[0] = 0;
    return false;
}

int serverPid() {                                // pid of a live daemon, 0 if none
    char path[128], buf[32];
    statePath(path, sizeof path, "deck.pid");
    if (readText(path, buf, sizeof buf) <= 0) return 0;
    int pid = (int)strtol(buf, 0, 10);
    return pid > 0 && kill(pid, 0) == 0 ? pid : 0;
}

void showStatus(bmw::PluginApp* app) {
    char path[128], text[1024];
    if (!g_server[0] && !findServer()) {
        showText(app, "id=0\n\ndeck-qnx missing\nReinstall Deck over SSH\n\n\n\n\n");
        return;
    }
    if (g_statusUntil && (long)time(0) > g_statusUntil) setStatus(app, kStatusIdle, 0);
    if (!serverPid()) { showText(app, "id=0\n\nInstaller not running\nLeave and reopen this screen\n\n\n\n\n"); return; }
    statePath(path, sizeof path, "screen.txt");
    int n = readText(path, text, sizeof text);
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

void pollRun(void*) {
    bmw::PluginApp* app = g_live;
    if (!app) { g_polling = false; return; }
    showStatus(app);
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

// Start the daemon directly (no shell; system() fails inside HmiMain3D): stdio on /dev/null, own process group,
// default signal dispositions and an empty mask, so it outlives the screen and ignores HMI's signal setup.
int spawnServer() {
    int nullfd = open("/dev/null", O_RDWR);
    if (nullfd < 0) { alog("open /dev/null failed, errno %d", qm_errno); return -1; }
    int fdmap[3] = {nullfd, nullfd, nullfd};
    struct qm_inheritance inh;
    memset(&inh, 0, sizeof inh);
    inh.flags = QM_SPAWN_SETGROUP | QM_SPAWN_SETSIGDEF | QM_SPAWN_SETSIGMASK;
    inh.pgroup = QM_SPAWN_NEWPGROUP;
    inh.sigdefault[0] = inh.sigdefault[1] = ~0ul;
    char arg0[] = "deck-qnx", arg1[] = "serve", arg2[] = "--conf", arg4[] = "--plugins";
    char* argv[] = {arg0, arg1, arg2, g_conf, arg4, g_plugins, 0};
    char env0[] = "PATH=/proc/boot:/bin:/usr/bin:/sbin:/usr/sbin";
    char env1[] = "LD_LIBRARY_PATH=/proc/boot:/lib:/usr/lib";
    char* envp[] = {env0, env1, 0};
    int pid = spawn(g_server, 3, fdmap, &inh, argv, envp);
    int err = qm_errno;
    close(nullfd);
    alog("spawn(%s serve) -> %d", g_server, pid);
    if (pid <= 0) alog("spawn errno %d", err);
    return pid;
}

void ensureServer() {
    if (!g_server[0] && !findServer()) return;
    if (serverPid()) return;
    mkdir(kStateDir, 0777);
    spawnServer();
}

bool sendCmd(const char* cmd) {
    char path[128];
    statePath(path, sizeof path, "cmd");
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd < 0) { alog("cmd %s: open errno %d", cmd, qm_errno); return false; }
    char line[64];
    int n = snprintf(line, sizeof line, "%s\n", cmd);
    bool ok = write(fd, line, (size_t)n) == n;
    close(fd);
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

bool onMainFocus(void*, const bmw::Parcel&) {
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
    bmw::ActionDelegate f;
    f.object = self;
    f.stub = &onMainFocus;
    self->addHandler(kMainState, bmw::kHandlerFocus, f);
    bool ok = self->onInit();
    findServer();
    setStatus(self, kStatusIdle, 0);
    showText(self, g_server[0] ? "id=0\n\nOpen to start the installer\n\n\n\n\n\n\n" : "id=0\n\ndeck-qnx missing\n\n\n\n\n\n");
    alog("onInit -> %d, server %s", (int)ok, g_server[0] ? g_server : "(missing)");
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
