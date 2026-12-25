// home_back.hpp - part of deck_app.cpp: BACK on the home screen opens the list of running apps (T71).
//
// The stock HMI walks its screen history with BACK, from the home screen too; with an empty history the key does
// nothing there. Only that dead press is taken: the key is seen, never swallowed (nbte_controller.hpp), and when the
// HMI has asked for no state within kBackWaitTicks, Apps opens and its window gets "aa open running". Any other key
// in between drops the press. Off until /var/opt/nbtdeck/home-back.txt says "on" (read at the HMI start): without it
// the HMI's event queue is not touched.

const char* const kHomeBackPath = "/var/opt/nbtdeck/home-back.txt";
const int kHomeFromHistory = 3;                  // the home screen as BACK asks for it (the MENU key asks for 1)
const unsigned kBackTickMs = 200, kBackWaitTicks = 3;
const unsigned kRunningWaitTicks = 25;           // Apps' window opens within 5 s or the press is forgotten
bool g_homeBackHooked;
volatile unsigned g_stateRequests;               // counted by the requestState hook
volatile unsigned g_backArmed, g_backRequests;   // a press waits, and the count at that moment
unsigned g_backTicks, g_runningWait;
PollRunnable g_backLoop;
void* g_backVtbl[5];
bmw::PluginApp* g_backApp;                       // the app the loop is posted on
extern bmw::PluginApp* g_keysApp;                // speller_keys.hpp shares the hook of the event queue
void onKeysIdle(void*);

/* No request yet (0): the HMI starts on the home screen without one. */
bool homeState(int state) { return !state || state == kMainMenu || state == kHomeFromHistory; }

/* On the HMI thread, before the HMI handles the key itself. */
void onHomeKey(unsigned key, unsigned pressed) {
    if (!pressed) return;
    g_backRequests = g_stateRequests;
    g_backArmed = key == nbte::kKeyBack && homeState(g_lastState);
}

/* One hook of the HMI's event queue for both users, each only when it is switched on. */
int patchController() {
    return nbte::controllerPatch(g_backApp ? &onHomeKey : 0, &logLine, g_keysApp ? &onKeysIdle : 0);
}

/* Apps shows its list first and Running opens over it, as a press on its row does. */
void openRunning() {
    static char model[8192];                     // the mode line comes after the catalog
    int n = nbte::deckRead("/dev/shmem/addapps.txt", model, sizeof model - 1);
    model[n > 0 ? n : 0] = 0;
    if (!strstr(model, "mode\tapps\n")) {
        g_runningWait--;
        return;
    }
    g_runningWait = 0;
    bool sent = sendCmd(nbte::deckNativeView() ? "aa open running native" : "aa open running");
    alog("BACK on the home screen -> running apps, sent %d", (int)sent);
}

void homeBackRun(void*) {
    bmw::PluginApp* app = g_live;
    if (!app || app != g_backApp) return;
    if (!g_homeBackHooked && nbte::controllerReady())
        g_homeBackHooked = patchController() != -2;
    if (g_runningWait) openRunning();
    if (!g_backArmed) {
        g_backTicks = 0;
    } else if (g_stateRequests != g_backRequests) {
        g_backArmed = 0;
    } else if (++g_backTicks >= kBackWaitTicks) {
        g_backArmed = 0;
        if (nbte::openApp("Apps")) g_runningWait = kRunningWaitTicks;
    }
    app->post(reinterpret_cast<bmw::Runnable*>(&g_backLoop), kBackTickMs);
}

void startHomeBack(bmw::PluginApp* app) {
    char text[8];
    int n = nbte::deckRead(kHomeBackPath, text, sizeof text);
    if (g_backApp == app || n < 2 || strncmp(text, "on", 2)) return;
    g_backApp = app;
    g_homeBackHooked = false;
    g_backArmed = g_runningWait = 0;
    g_backVtbl[2] = g_backVtbl[3] = reinterpret_cast<void*>(&runnableNoop);
    g_backVtbl[4] = reinterpret_cast<void*>(&homeBackRun);
    g_backLoop.vptr = g_backVtbl + 2;
    app->post(reinterpret_cast<bmw::Runnable*>(&g_backLoop), kBackTickMs);
    alog("BACK on the home screen opens the running apps");
}

/* In finalize: the keys go back to the HMI alone, and the next load of the plugin starts anew. */
void stopHomeBack() {
    nbte::controllerUnpatch();
    g_backApp = 0;
}
