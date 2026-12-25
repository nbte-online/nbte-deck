// speller_keys.hpp - part of deck_app.cpp: a USB keyboard types into the stock text fields of iDrive (NBT-143).
//
// While a text field is on screen (nbte_speller.hpp says so) the reader process keyboard-qnx runs; its keys come
// through a pipe and go into the field the way the knob's letters do. When the field closes, or the HMI locks it
// because the car moves, the reader is stopped and the USB port is left alone. Off until deck.conf says usb_keyboard=1
// (read at the HMI start): without it neither the field nor the event queue is touched. Typed text is never logged.

#include "speller_key.h"

const unsigned kKeysTickMs = 100;                // how late a typed letter may appear
const unsigned kKeysFailures = 3;                // the reader ended by itself so often: USB is not available
bmw::PluginApp* g_keysApp;                       // the app the loop is posted on
bool g_keysTried, g_keysHooked;
int g_keysPipe = -1, g_keysPid;
unsigned g_keysFailed;
PollRunnable g_keysLoop;
void* g_keysVtbl[5];

/* On the HMI thread, before it takes its next event. */
void onKeysIdle(void*) {
    nbte::spellerRun();
}

void stopReader() {
    int status;
    if (g_keysPipe >= 0) close(g_keysPipe);
    g_keysPipe = -1;
    if (g_keysPid <= 0) return;
    kill(g_keysPid, 15);                         // SIGTERM
    waitpid(g_keysPid, &status, QM_WNOHANG);     // mostly too early; HmiMain3D reaps its children itself
    g_keysPid = 0;
}

void startReader() {
    char program[220], log[64], parent[16];
    int ends[2];
    snprintf(program, sizeof program, "%s/Deck/keyboard-qnx", nbte::deckServer().plugins);
    nbte::deckPath(log, sizeof log, "keyboard.log");
    snprintf(parent, sizeof parent, "%d", (int)getpid());
    if (pipe(ends)) {
        g_keysFailed++;
        return;
    }
    int null = open("/dev/null", O_RDWR), out = open(log, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    int files[3] = {null, ends[1], out >= 0 ? out : null};
    qm_inheritance child;
    memset(&child, 0, sizeof child);
    child.flags = QM_SPAWN_SETGROUP | QM_SPAWN_SETSIGDEF | QM_SPAWN_SETSIGMASK;
    child.pgroup = QM_SPAWN_NEWPGROUP;
    child.sigdefault[0] = child.sigdefault[1] = ~0ul;
    char path[] = "PATH=/proc/boot:/bin:/usr/bin", libraries[] = "LD_LIBRARY_PATH=/proc/boot:/lib:/usr/lib";
    char *arguments[] = {program, parent, 0}, *environment[] = {path, libraries, 0};
    g_keysPid = spawn(program, 3, files, &child, arguments, environment);
    close(ends[1]);                              // the reader holds the only one, so its end is seen as end of file
    if (out >= 0) close(out);
    if (null >= 0) close(null);
    g_keysPipe = ends[0];
    fcntl(g_keysPipe, F_SETFL, O_NONBLOCK);
    if (g_keysPid > 0) return;
    alog("keyboard reader did not start, errno %d", qm_errno);
    g_keysFailed++;
    stopReader();
}

/* Everything the reader has sent since the last tick. */
void passKeys() {
    char record[SPELLER_KEY_SIZE + 1] = "";
    int got, passed = 0;
    while ((got = read(g_keysPipe, record, SPELLER_KEY_SIZE)) == SPELLER_KEY_SIZE)
        passed += nbte::spellerType(record);
    memset(record, 0, sizeof record);
    if (passed) nbte::controllerWake();
    if (got) return;                             // nothing more for now; 0 is the end of the reader
    g_keysFailed++;
    alog("keyboard reader ended by itself (%u), see keyboard.log", g_keysFailed);
    stopReader();
}

void keysRun(void*) {
    bmw::PluginApp* app = g_live;
    if (!app || app != g_keysApp) return;
    if (!g_keysTried && nbte::controllerReady()) {
        g_keysTried = true;
        g_keysHooked = patchController() == 0 && nbte::spellerInstall(&logLine);
    }
    if (g_keysHooked) {
        const bool wanted = nbte::spellerReady();
        if (wanted && g_keysPipe < 0 && g_keysFailed < kKeysFailures) startReader();
        if (!wanted && g_keysPipe >= 0) stopReader();
        if (g_keysPipe >= 0) passKeys();
    }
    app->post(reinterpret_cast<bmw::Runnable*>(&g_keysLoop), kKeysTickMs);
}

void startSpellerKeys(bmw::PluginApp* app) {
    if (g_keysApp == app || !confOn("usb_keyboard", false)) return;
    g_keysApp = app;
    g_keysTried = g_keysHooked = false;
    g_keysFailed = 0;
    g_keysVtbl[2] = g_keysVtbl[3] = reinterpret_cast<void*>(&runnableNoop);
    g_keysVtbl[4] = reinterpret_cast<void*>(&keysRun);
    g_keysLoop.vptr = g_keysVtbl + 2;
    app->post(reinterpret_cast<bmw::Runnable*>(&g_keysLoop), kKeysTickMs);
    alog("a USB keyboard types into the text fields");
}

/* In finalize, before the event queue is given back. */
void stopSpellerKeys() {
    if (g_keysHooked) nbte::spellerRemove(&logLine);
    stopReader();
    g_keysHooked = false;
    g_keysApp = 0;
}
