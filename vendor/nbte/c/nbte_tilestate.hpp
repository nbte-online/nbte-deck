/* nbte_tilestate.hpp - show plugin widgets (pads) in another home tile than ConnectedDrive.
 *
 * Why: CRhmiPadService in HmiMain3D (the service behind plugin pads) is written for one tile: every call it makes to
 * CHmiPadManager passes the fixed padState 2230, the ConnectedDrive tile. All home tiles have the same RHMITable slot
 * in their pad layouts, so that constant is the only thing that ties plugin pads to ConnectedDrive
 * (docs/connecteddrive-weather.md 18.13).
 *
 * What: in our own process (plugins run inside HmiMain3D) the `movw rN, #state` immediates of the three
 * CHmiPadManager calls (show content, clear, replacement graphic) get the state of the chosen tile. The choice of
 * the pad, the LUM link and Contents of main menu stay on ConnectedDrive: the user still picks the widget there, it
 * is drawn in the chosen tile. Nothing is written to disk: each patched 4 KB code page is copied to a RAM file and
 * mapped over the original (MAP_PRIVATE | MAP_FIXED); the text is a shared file mapping, mprotect gives EACCES.
 * Every site is checked first (a movw with a home tile state); on other firmware nothing is changed. A restart of
 * the HMI drops the patch. Can run at any time: the sites are read when a pad is shown, not cached.
 *
 *   unsigned state = nbte::homeTileState("navigation");   // 0 for an unknown name
 *   nbte::tileStatePatch(state, log);                      // 0 = patched, -1 = other firmware, -2 = remap failed
 *
 * Tiles (padState from CHmiPadManager::registerControllerForPadState, checked in the emulator): media 2156,
 * navigation 2157, communication 2162, myvehicle 2180, notifications 2181, connecteddrive 2230.
 */
#ifndef NBTE_TILESTATE_HPP
#define NBTE_TILESTATE_HPP

#include "qnxmini.h"

namespace nbte {

struct HomeTile {
    const char* name;
    unsigned state;
};

static const HomeTile kHomeTiles[] = {{"connecteddrive", 2230}, {"media", 2156},      {"communication", 2162},
                                      {"navigation", 2157},     {"myvehicle", 2180}, {"notifications", 2181}};
static const unsigned kHomeTileCount = sizeof kHomeTiles / sizeof kHomeTiles[0];

/* CHmiPadManager calls of CRhmiPadService in the ID6 HmiMain3D: setPadContent (vtbl+0x10) and the clean-up
 * (vtbl+0x14) in setActivePadViewInternal, setPadContent in displayReplacementGraphic. */
static const unsigned kTileStateSites[] = {0x10618a0, 0x1061b60, 0x1060730};
static const unsigned kTileStateSiteCount = sizeof kTileStateSites / sizeof kTileStateSites[0];
static const unsigned kTileStatePage = 0x1000;

/* The padState of a tile name ("navigation", "navigation\n"); 0 when the name is not a home tile. */
inline unsigned homeTileState(const char* text) {
    size_t n = 0;
    while (text[n] && text[n] != '\n' && text[n] != '\r' && text[n] != ' ') n++;
    for (unsigned i = 0; i < kHomeTileCount; i++)
        if (strlen(kHomeTiles[i].name) == n && strncmp(kHomeTiles[i].name, text, n) == 0) return kHomeTiles[i].state;
    return 0;
}

inline bool isHomeTileState(unsigned state) {
    for (unsigned i = 0; i < kHomeTileCount; i++)
        if (kHomeTiles[i].state == state) return true;
    return false;
}

/* ARM `movw rd, #imm16` (A1 encoding) with the condition and register of an existing movw. */
inline unsigned tileStateMovw(unsigned word, unsigned imm) {
    return (word & 0xfff0f000u) | ((imm >> 12) << 16) | (imm & 0xfffu);
}

/* True for `movw rN, #s` with s a home tile state: a site the patch may change, patched or not. */
inline bool tileStateSiteOk(unsigned word) {
    if ((word & 0x0ff00000u) != 0x03000000u) return false;
    return isHomeTileState(((word >> 4) & 0xf000u) | (word & 0xfffu));
}

#ifdef QNX_TARGET

/* Copies one code page, sets the sites on it to `state`, maps the copy over the original in one call (other threads
 * never see a hole). The RAM file is unlinked at once: the mapping keeps it alive. */
inline int tileStateRemapPage(unsigned page, unsigned state) {
    static unsigned char copy[kTileStatePage];
    memcpy(copy, reinterpret_cast<void*>(page), kTileStatePage);
    for (unsigned i = 0; i < kTileStateSiteCount; i++) {
        if ((kTileStateSites[i] & ~(kTileStatePage - 1)) != page) continue;
        unsigned word;
        memcpy(&word, copy + (kTileStateSites[i] - page), 4);
        word = tileStateMovw(word, state);
        memcpy(copy + (kTileStateSites[i] - page), &word, 4);
    }
    const char* path = "/dev/shmem/nbte-tilestate.page";
    int fd = open(path, O_RDWR | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) return -1;
    bool written = write(fd, copy, kTileStatePage) == (ssize_t)kTileStatePage;
    void* mapped = written ? mmap(reinterpret_cast<void*>(page), kTileStatePage, QM_PROT_READ | QM_PROT_EXEC,
                                  QM_MAP_PRIVATE | QM_MAP_FIXED, fd, 0) : 0;
    close(fd);
    unlink(path);
    return mapped == reinterpret_cast<void*>(page) ? 0 : -1;
}

/* Plugin widgets go to the tile with padState `state` (kHomeTiles). See the header for the return values. */
inline int tileStatePatch(unsigned state, void (*log)(const char*)) {
    char line[160];
    for (unsigned i = 0; i < kTileStateSiteCount; i++) {
        unsigned word;
        memcpy(&word, reinterpret_cast<void*>(kTileStateSites[i]), 4);
        if (!isHomeTileState(state) || !tileStateSiteOk(word)) {
            snprintf(line, sizeof line, "tilestate: %08x holds %08x: other firmware, widgets stay on ConnectedDrive",
                     kTileStateSites[i], word);
            if (log) log(line);
            return -1;
        }
    }
    unsigned done[kTileStateSiteCount] = {0};
    for (unsigned i = 0; i < kTileStateSiteCount; i++) {
        unsigned page = kTileStateSites[i] & ~(kTileStatePage - 1);
        bool seen = false;
        for (unsigned j = 0; j < i; j++) seen = seen || done[j] == page;
        done[i] = page;
        if (seen) continue;
        if (tileStateRemapPage(page, state)) {
            snprintf(line, sizeof line, "tilestate: remapping %08x failed, errno %d", page, qm_errno);
            if (log) log(line);
            return -2;
        }
    }
    snprintf(line, sizeof line, "tilestate: plugin widgets now go to padState %u", state);
    if (log) log(line);
    return 0;
}

#endif  // QNX_TARGET

}   // namespace nbte

#endif
