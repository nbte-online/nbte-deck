// Part of deck_app.cpp. Settings uses the same ImageDB and two columns as native Add apps.
#include "aa_icons.h"

nbte::DeckList g_settings = {{742}, {}, {}, {}, 0};
bool g_settingsShown;

int settingsImage(const char* name) {
    for (unsigned i = 0; i < sizeof AA_ICONS / sizeof AA_ICONS[0]; ++i)
        if (!strcmp(AA_ICONS[i].id, name)) return (int)i + 1;
    return 0;
}

void refreshSettings(bmw::PluginApp* app) {
    if (!g_settingsShown) return;
    const bool ru = !strcmp(nbte::hmiLanguage(), "ru");
    const char* devices = strstr(g_shown, "\ndevices=");
    devices = devices ? devices + sizeof "\ndevices=" - 1 : "-";
    const bool online = strstr(g_shown, "\nonline=") != 0;
    const char* line = strchr(g_shown, '\n');
    line = line ? line + 1 : "";
    const bool pairing = !strncmp(line, "Pairing open", 12);
    if (!*line || *line == '\n') line = ru ? "Нет связи" : "Unavailable";

    NbteDeckRow rows[9] = {};
    static const char* const icons[] = {"_pair", "_devices", "_tile", "_menu",
                                        "_store", "_status", "_howto", "_forget"};
    for (unsigned i = 0; i < 8; ++i) rows[i].image = settingsImage(icons[i]);
    const char* pair = ru ? "Подключить устройство" : "Pair new device";
    if (pairing) pair = ru ? "Сопряжение открыто: начните на устройстве" : "Pairing open: pair on device";
    snprintf(rows[0].text, NBTE_DECK_ROW_TEXT, "%s", pair);
    snprintf(rows[1].text, NBTE_DECK_ROW_TEXT, "%s: %.*s", ru ? "Сопряжённые устройства" : "Paired devices",
             (int)strcspn(devices, "\n"), devices);
    snprintf(rows[2].text, NBTE_DECK_ROW_TEXT, "%s: %s", ru ? "Карточка виджетов" : "Widgets card",
             kTileTitles[g_tile]);
    snprintf(rows[3].text, NBTE_DECK_ROW_TEXT, "%s", ru ? "Содержимое главного меню" : "Contents of main menu");
    const char* view = ru ? "Вид магазина: список" : "App store view: list";
    if (g_storeTiles && tilesCanOpen()) view = ru ? "Вид магазина: плитка" : "App store view: tiles";
    else if (g_storeTiles) view = ru ? "Вид магазина: плитка (нужен Browser)" : "App store view: tiles (needs Browser)";
    snprintf(rows[4].text, NBTE_DECK_ROW_TEXT, "%s", view);
    // the daemon's line 1 without its details ("Ready - car Wi-Fi, UDP 50020" -> "Ready"): the full line is on Status
    int shown = (int)strcspn(line, "\n");
    const char* dash = strstr(line, " - ");
    if (dash && dash - line < shown) shown = (int)(dash - line);
    snprintf(rows[5].text, NBTE_DECK_ROW_TEXT, "%s: %.*s%s", ru ? "Состояние" : "Status", shown, line,
             online ? (ru ? ", в сети" : ", online") : "");
    snprintf(rows[6].text, NBTE_DECK_ROW_TEXT, "%s", ru ? "Как пользоваться" : "How to");
    const long now = (long)time(0);
    const char* forget = ru ? "Забыть все устройства" : "Forget all devices";
    if (g_forgetArmed && now - g_forgetArmed < 5)
        forget = ru ? "Ещё раз за 5 с: отключить ВСЕ" : "Press again in 5 s: unpair ALL";
    else if (now < g_forgotUntil)
        forget = ru ? "Все устройства отключены" : "All devices unpaired";
    snprintf(rows[7].text, NBTE_DECK_ROW_TEXT, "%s", forget);
    snprintf(rows[8].text, NBTE_DECK_ROW_TEXT, "%s", kStatusIdle);

    nbte::DeckListLevel& level = g_settings.level[0];
    if (nbte::deckListSame(level, rows, 9)) return;
    memcpy(level.rows, rows, sizeof rows);
    level.count = 9;
    nbte::deckListSend(g_settings, app, 0);
}

bool onSettingsShown(void*, const bmw::Parcel& p) {
    p.readBool(g_settingsShown);
    g_forgetArmed = 0;
    if (g_settingsShown && g_live) {
        // Clear focus here. The HMI draws the real rows on the next poll.
        g_settings.level[0].count = 0;
        nbte::deckListSend(g_settings, g_live, 0);
        startPolling(g_live);
    }
    return true;
}

bool onSettingsSelect(void*, const bmw::Parcel&) { return true; }

bool onSettingsPress(void* self, const bmw::Parcel& p) {
    const unsigned char* d = p.getRawData();
    const unsigned n = p.size();
    if (!g_live || !g_settingsShown || !d || n < 6) return true;
    const unsigned row = (unsigned)d[n - 4] << 24 | (unsigned)d[n - 3] << 16 | (unsigned)d[n - 2] << 8 | d[n - 1];
    switch (row) {
    case 0: return onPair(self, p);
    case 2: g_live->triggerEvent(747); break;
    case 3: openContents(0); break;
    case 4: switchStoreView(); refreshSettings(g_live); break;
    case 5: g_live->triggerEvent(748); break;
    case 6: g_live->triggerEvent(749); break;
    case 7:
        onForget(self, p);
        refreshSettings(g_live);
        startPolling(g_live);
        break;
    }
    return true;
}
