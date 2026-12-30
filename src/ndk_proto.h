/* ndk_proto.h - App Installer wire protocol "NDK1" (UDP, one request -> one response). The client is
 * installer/deck_client.py (PC/phone on the car Wi-Fi, or through the ESP32 relay).
 *
 * Packet (little-endian):  0 "NDK1" | 4 type u8 | 5 status u8 | 6 len u16 | 8 client_id[8] | 16 seq u32 |
 *                          20 payload[len] | mac[16] (authenticated types only)
 * mac = HMAC-SHA256(key, nonce[16] || packet up to the mac)[:16]. Responses echo type|0x80, client_id and seq.
 *
 * Pairing (Bluetooth-style numeric comparison, nothing to type, no shared default password):
 *   the user presses "Pair new device" on the iDrive screen (opens a 2 min window), then
 *   C->H PAIR_REQ   payload cpub[32] | name             (no mac)
 *   H->C PAIR_CHAL  payload hpub[32]                    (no mac; status NOT_ALLOWED outside the window)
 *   both: shared = X25519(own secret, other pub)
 *         key  = SHA256("NDK1 key"  || shared || cpub || hpub || client_id)
 *         code = u32be(SHA256("NDK1 code" || shared || cpub || hpub)[0..4]) % 1000000   (6 digits)
 *   iDrive shows "Pair <name>? code 123 456", the client shows the same code; the user presses Approve only if equal.
 *   C->H PAIR_POLL  (mac with key, nonce = hpub[0..16]) until status OK / DENIED.
 * Session:
 *   C->H HELLO (no mac) -> H->C CHALLENGE payload nonce[16] (fresh random per HELLO); then every request carries a
 *   mac over that nonce and a seq strictly greater than the previous one (replays are refused). Responses are
 *   mac'd the same way, so the client knows the answer comes from the paired head unit.
 * Installing: BEGIN size u32 | sha256[32] | name  ->  DATA offset u32 | bytes (<= 1024)  ->  COMMIT
 *   -> request id; nothing is installed until the user presses Approve on the iDrive screen. STATUS id polls it.
 *   REMOVE name / ROLLBACK name: also confirmed on the screen. Package format: see deck.c (pkg_*), packer in the client.
 * RESTART (Deck >= 1.4.0) -> request id; after Approve on the screen STATUS says OK and ~3 s later the head unit
 *   restarts (restart_cmd in deck.conf, default "OnOffDSICommander appreset"). INFO then lists "can restart".
 * QUEUE (Deck >= 1.5.0, INFO "can queue"): lines "install|update|remove|rollback NAME [title]" (<= 8) -> request id;
 *   the screen lists them with a tick each, the user unticks what they do not want and presses Approve once. STATUS
 *   then says OK "keep 0 2 ..." (the ticked rows); for the next 30 min those actions from the same client run without
 *   a second Approve (each used up once). Deny -> DENIED, nothing approved.
 * NBTFoundry packages (Deck >= 1.4.0, INFO "can nbtf"): BEGIN/DATA/COMMIT of an NDKNBT1 package (see deck.c),
 *   installed by NBT Manager's own launcher after Approve; INFO lists "nbtf manager" and "nbtf app ID VERSION".
 * Hero pictures (read-only, Deck >= 1.3.0; the website shows the car's current "My Vehicle" picture to its owner):
 *   HEROES offset u32           -> total u32 | text from offset (<= 1024 bytes); the text has one line per hero:
 *                                  "brand theme CHASSIS sha256hex size"; offset 0 scans the HMI tree again
 *   HERO_READ offset u32 | "brand/theme/CHASSIS"  -> total u32 | bytes of that hero PNG from offset (<= 1024)
 * Add apps (Deck >= 1.6.0, INFO "can catalog"; T42, D13): the car's own screen lists the paired account's catalog.
 *   CATALOG offset u32 | total u32 | text (<= 1024 a chunk, total < 8 KB) -> OK. Text lines (TAB-separated):
 *   "account LABEL", "app ID NAME SUMMARY INSTALLED|- LATEST", optionally "error TEXT". The car asks for it in the
 *   online sync header "X-Want: catalog"; "X-Want: install ID" asks the account to install ID now: that one install
 *   from a "web:" client within 10 min runs without a second Approve (Install was pressed in the car).
 */
#ifndef NDK_PROTO_H
#define NDK_PROTO_H

#define NDK_PORT 50020                 /* car Wi-Fi (uap0) pf allows UDP inbound 49512..65535 */
#define NDK_HDR 20
#define NDK_MAC 16
#define NDK_MAX_PAYLOAD 1100
#define NDK_DATA_CHUNK 1024
#define NDK_MAX_PKG (32u * 1024u * 1024u)

enum {
    NDK_PAIR_REQ = 0x01, NDK_PAIR_POLL = 0x02, NDK_HELLO = 0x03,
    NDK_INFO = 0x10, NDK_BEGIN = 0x11, NDK_DATA = 0x12, NDK_COMMIT = 0x13, NDK_STATUS = 0x14,
    NDK_REMOVE = 0x15, NDK_ROLLBACK = 0x16, NDK_UNPAIR = 0x17, NDK_HEROES = 0x18, NDK_HERO_READ = 0x19,
    NDK_LOGS = 0x1A, NDK_LOG_READ = 0x1B,  /* Diag logs (Deck >= 1.4.0, only while the Diag app is installed) */
    NDK_RESTART = 0x1C,                    /* Deck >= 1.4.0: ask on the screen, then restart the head unit */
    NDK_QUEUE = 0x1D,                      /* Deck >= 1.5.0: a list of actions, ticked / unticked on the screen */
    NDK_CATALOG = 0x1E,                    /* Deck >= 1.6.0: the account's catalog for the car's Add apps screen */
    /* Deck >= 1.6.52: engine logs their owner sent from the car (Engine Monitor, "Send to nbte.online") */
    NDK_ENGLOGS = 0x1F, NDK_ENGLOG_READ = 0x20, NDK_ENGLOG_DONE = 0x21,
    NDK_RESPONSE = 0x80
};

enum {
    NDK_OK = 0, NDK_NOT_ALLOWED = 1, NDK_BUSY = 2, NDK_PENDING = 3, NDK_DENIED = 4, NDK_UNKNOWN_CLIENT = 5,
    NDK_BAD_NAME = 6, NDK_TOO_BIG = 7, NDK_BAD_REQUEST = 8, NDK_BAD_PACKAGE = 9, NDK_FAILED = 10,
    NDK_BAD_MAC = 11, NDK_REPLAY = 12, NDK_NO_SESSION = 13
};

#endif
