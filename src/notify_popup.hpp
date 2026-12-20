// Part of deck_app.cpp (T34.4, Deck >= 1.6.38): pop-ups of other apps. Any app or script writes
// /dev/shmem/nbte/notify/<App>.txt (sdk nbte_notify.h, Python nbte.notify, `nbte notify APP TEXT`); watchRun calls
// notifyScan every 2 s, which opens popup 754 (popupEvent 753) once per new seq: the app's folder name (raDataModel
// 751), its text (752) and a button Open <App> (758, raAction 750 -> nbte::openApp). The Back key closes it.
// Seqs already there at Deck's first scan count as seen, so an HMI restart brings no old pop-up back.
// deck.conf notify_popup=0 turns it off.
#include "nbte_notify.h"

const unsigned kNotifyEvent = 753, kNotifyAppModel = 751, kNotifyTextModel = 752, kNotifyButtonModel = 758;
const unsigned kActNotifyOpen = 750;
enum { kNotifyApps = 24, kNotifyName = 32 };

struct NotifySeen {
    char app[kNotifyName];
    unsigned seq;
};
NotifySeen g_notifySeen[kNotifyApps];
unsigned g_notifyCount;
bool g_notifyScanned;                            // the first scan is done: what it found counts as seen
bool g_notifyOn = true;
char g_notifyOpen[kNotifyName];                  // the app of the pop-up last opened

/* the seq last seen for an app, a new slot (seq 0) when it is new; 0 when the table is full */
unsigned* notifySlot(const char* app) {
    for (unsigned i = 0; i < g_notifyCount; ++i)
        if (!strcmp(g_notifySeen[i].app, app)) return &g_notifySeen[i].seq;
    if (g_notifyCount >= kNotifyApps) return 0;
    NotifySeen& slot = g_notifySeen[g_notifyCount++];
    snprintf(slot.app, sizeof slot.app, "%s", app);
    slot.seq = 0;
    return &slot.seq;
}

void notifyShow(bmw::PluginApp* app, const char* folder, unsigned seq, const char* text) {
    char button[kNotifyName + 8];
    snprintf(g_notifyOpen, sizeof g_notifyOpen, "%s", folder);
    snprintf(button, sizeof button, "Open %s", folder);
    app->updateModel(kNotifyAppModel, folder);
    app->updateModel(kNotifyTextModel, text);
    app->updateModel(kNotifyButtonModel, button);
    app->triggerEvent(kNotifyEvent);
    alog("notify %s %u: %s", folder, seq, text);
}

/* One look at the notification folder: at most one pop-up per call, the next one comes with the next scan. */
void notifyScan(bmw::PluginApp* app) {
    DIR* dir = opendir(NBTE_NOTIFY_DIR);
    if (!dir) { g_notifyScanned = true; return; }
    for (void* entry; (entry = readdir(dir)) != 0;) {
        const char* name = qm_dirent_name(entry);
        const size_t n = strlen(name);
        if (n < 5 || n - 4 >= kNotifyName || strcmp(name + n - 4, ".txt")) continue;
        char folder[kNotifyName];
        memcpy(folder, name, n - 4);
        folder[n - 4] = 0;
        unsigned seq = 0;
        char text[NBTE_NOTIFY_TEXT + 1];
        if (nbte_notify_read(folder, &seq, text, sizeof text) || !seq) continue;
        unsigned* seen = notifySlot(folder);
        if (!seen || *seen == seq) continue;
        *seen = seq;
        if (g_notifyScanned && g_notifyOn) {
            notifyShow(app, folder, seq, text);
            break;
        }
    }
    closedir(dir);
    g_notifyScanned = true;
}

bool onNotifyOpen(void*, const bmw::Parcel&) {
    if (g_notifyOpen[0] && !nbte::openApp(g_notifyOpen)) alog("notify: %s has no screen to open", g_notifyOpen);
    return true;
}
