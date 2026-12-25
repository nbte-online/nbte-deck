// aa_native.hpp - part of deck_app.cpp: the Add apps screen in iDrive's own lists (deck.conf addapps_view=native).
//
// The default since Deck 1.6.32 (the overlay, addapps-qnx drawing over state 710, stays for addapps_view=overlay|list).
// Opened with "aa open native", deck-qnx starts no renderer, the main screen shows button 715 instead of 688, and
// the window's rows, which deck-qnx writes (nbte_deck_rows.h), go into list 721 (state 720) and, for a card, list 726
// (state 725) through the SDK's nbte_deck_list.hpp, the same code the Apps plugin uses. Open, Back, close and aa_nav
// go through nbte::DeckWindow.
//
// ids shared with Deck.xml: button 715 (hmiAction 716 -> 720), list 721 (raListModel 722, press raAction 723,
// selectAction 724), list 726 (raListModel 727, press 728, selectAction 729), focusEvents 730 -> 720, 731 -> 725.
// nbte_deck_list.hpp: included at the top of deck_app.cpp (this file sits in its anonymous namespace)

const unsigned kOverlayButton = 688, kNativeButton = 715;
const unsigned kTilesButton = 717; // the third variant of the same button, see store_view.hpp
const unsigned kNativeList = 720, kNativeCard = 725, kNativeListModel = 722, kNativeCardModel = 727;
const unsigned kActNativePress = 723, kActNativeSelect = 724, kActNativeCardPress = 728, kActNativeCardSelect = 729;
const unsigned kEventNativeList = 730, kEventNativeCard = 731;

// "aa open native": deck-qnx starts no renderer for this opening, whatever its own conf says
bool openFromCard(const char* name);              // store_view.hpp, as the next two
extern bool g_storeTiles;
bool tilesCanOpen();

nbte::DeckWindow g_aaNative = {"aa open native", {kNativeList, kNativeCard, 0},
                               {kEventNativeList, kEventNativeCard, 0}, 2, 0, &goMain, &openFromCard, &logLine, true};
nbte::DeckList g_aaRows = {{kNativeListModel, kNativeCardModel, 0}};

bool g_cardAsked;                                // the store page asked for a card: open it once the list is shown

void showNativeButton(bmw::PluginApp* app) {
    setVisible(app, kOverlayButton, !g_native);
    const bool tiles = g_native && g_storeTiles && tilesCanOpen();
    setVisible(app, kNativeButton, g_native && !tiles);
    setVisible(app, kTilesButton, tiles);
}

void nativeRefresh(bmw::PluginApp* app) {
    if (g_native) nbte::deckListRefresh(g_aaRows, g_aaNative, app);
}

bool onNativeSelect(void*, const bmw::Parcel& p) { nbte::deckSelect(g_aaNative, p); return true; }
bool onNativePress(void*, const bmw::Parcel& p) { nbte::deckListPress(g_aaRows, g_aaNative, 0, p); return true; }
bool onNativeCardPress(void*, const bmw::Parcel& p) { nbte::deckListPress(g_aaRows, g_aaNative, 1, p); return true; }

void nativeShown(unsigned level, const bmw::Parcel& p) {
    bool on = false;
    p.readBool(on);
    alog("native shown %u %d", level, (int)on);
    if (!g_live) return;
    nbte::deckListShown(g_aaRows, g_aaNative, g_live, level, on);
    if (on) startPolling(g_live);
    if (on && level == 0 && g_cardAsked) {
        g_cardAsked = false;
        g_live->triggerEvent(kEventNativeCard);
    }
}

bool onNativeShown(void*, const bmw::Parcel& p) { nativeShown(0, p); return true; }
bool onNativeCardShown(void*, const bmw::Parcel& p) { nativeShown(1, p); return true; }
