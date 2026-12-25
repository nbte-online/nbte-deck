// store_view.hpp - part of deck_app.cpp: Add apps as a page of tiles (res/store.html) shown by the Browser app.
//
// The owner picks it in Settings, "App store view". It needs Browser and its engine; without them, and by default,
// Add apps is the native list. The page only shows the catalog: a tile, "Options" and "Restart iDrive" (it opens
// the native list, which has that row) come back here through nbte_open_card(), so Install, Update and Remove stay on
// the native card with its question.
//
// ids shared with Deck.xml: button 717 (kTilesButton in aa_native.hpp, raAction 718), focusEvent 719 -> 740 (Settings).

const unsigned kActTiles = 718, kEventSettings = 719;
const char* const kStoreViewPath = "/var/opt/nbtdeck/store-view.txt";
const char* const kCardPath = "/dev/shmem/browser/card";    // written by Browser's web server, one name

bool g_storeTiles;                                  // the owner chose tiles

void loadStoreView() {
    char text[8];
    g_storeTiles = nbte::deckRead(kStoreViewPath, text, sizeof text) > 0 && !strncmp(text, "tiles", 5);
}

bool tilesCanOpen() {
    return nbte::appInstalled("Browser") && access("/var/opt/browser-wk/engine.conf", 0) == 0;
}

void switchStoreView() {
    g_storeTiles = !g_storeTiles;
    saveText(kStoreViewPath, g_storeTiles ? "tiles" : "list");
    if (g_live) showNativeButton(g_live);
}

void openTiles() {
    g_cardAsked = false;
    ensureServer();
    nbte::deckWriteLanguage();
    sendCmd("aa catalog");
    const bool opened = nbte::openWebApp("Deck");
    alog("store page %s", opened ? "opened" : "did not open: the list instead");
    if (!opened && g_live) g_live->triggerEvent(kEventNativeList);
}

bool onTiles(void*, const bmw::Parcel&) { openTiles(); return true; }

// aa_nav "open:NAME" of the native window: Back on a card that a tile opened, else Open on an app's card
bool openFromCard(const char* name) {
    if (!strcmp(name, "@grid")) { openTiles(); return true; }
    return nbte::openApp(name);
}

// Browser calls it on the HMI thread when the page asks for a card
void openAskedCard() {
    static char command[64];
    char name[40];
    if (!g_live || nbte::deckRead(kCardPath, name, sizeof name) <= 0) return;
    alog("store page asks for %s", name);
    g_cardAsked = false;
    if (!strcmp(name, "@settings")) { g_live->triggerEvent(kEventSettings); return; }
    if (!strcmp(name, "@list")) { g_live->triggerEvent(kEventNativeList); return; }
    ensureServer();
    nbte::deckClose(g_aaNative);
    g_cardAsked = true;
    snprintf(command, sizeof command, "aa open store:%s native", name);
    const char* const usual = g_aaNative.openCmd;
    g_aaNative.openCmd = command;
    nbte::deckOpen(g_aaNative);
    g_aaNative.openCmd = usual;
    // the HMI drops an event that aims at the card before its parent, the list, was on the screen once: the list
    // opens first and nativeShown() goes on to the card
    g_live->triggerEvent(kEventNativeList);
}
