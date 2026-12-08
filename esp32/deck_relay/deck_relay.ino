// deck_relay.ino - USB cable -> car Wi-Fi bridge for the App Installer (Deck). For PCs/phones that cannot (or should
// not) join the car hotspot themselves: the ESP32 joins it, deck_client.py talks to the ESP32 over USB serial.
//
//   PC  --USB serial, SLIP frames-->  ESP32  --Wi-Fi STA, UDP-->  head unit uap0 172.16.224.1:50020 (deck-qnx)
//
// The relay is dumb on purpose: NDK1 packets are authenticated end to end (X25519 pairing + HMAC between the PC and
// the head unit, approved on the iDrive screen), so the ESP32 holds no keys and cannot install anything by itself.
// The only secret it keeps is the car Wi-Fi password (NVS, set over USB).
//
// Serial link: 921600 8N1 (CDC or CP2102 - both fine), SLIP framing (RFC 1055: END 0xC0, ESC 0xDB, 0xDC/0xDD).
// Frame payload, first byte = kind:
//   'D' + NDK1 datagram       PC -> ESP: send to HU;  ESP -> PC: datagram received from HU
//   'C' + text command        PC -> ESP: "wifi SSID PASS" | "host IP" | "port N" | "status" | "reset"
//   'R' + text reply          ESP -> PC: answer to 'C' ("ok ..." / "err ...")
// Anything outside frames is ignored, so boot messages from the ROM do not confuse the client.
//
// Board: any ESP32 with Wi-Fi (ESP32, S3, C3). Arduino core 3.x, no extra libraries.
// PC side: python3 deck_client.py --serial /dev/cu.usbserial-XXXX wifi "<SSID>" "<PASS>"   (once)
//          python3 deck_client.py --serial /dev/cu.usbserial-XXXX pair | install DIR | ...
#include <WiFi.h>
#include <WiFiUdp.h>
#include <Preferences.h>

#define RELAY_VERSION "1.0.0"
#define SERIAL_BAUD 921600
#define DEFAULT_HOST "172.16.224.1"
#define DEFAULT_PORT 50020
#define MAX_FRAME 1600                  // NDK1 max: 20 header + 1100 payload + 16 mac, plus room

static const uint8_t SLIP_END = 0xC0, SLIP_ESC = 0xDB, SLIP_ESC_END = 0xDC, SLIP_ESC_ESC = 0xDD;

static Preferences g_prefs;
static WiFiUDP g_udp;
static String g_ssid, g_pass, g_host;
static uint16_t g_port;
static IPAddress g_hostIp;
static bool g_udpOpen;
static uint8_t g_rx[MAX_FRAME];
static size_t g_rxLen;
static bool g_rxEsc, g_rxOverflow;
static uint32_t g_toHu, g_fromHu, g_dropped;

// ---- SLIP out --------------------------------------------------------------------------------------------------
static void slipPut(uint8_t b) {
    if (b == SLIP_END) { Serial.write(SLIP_ESC); Serial.write(SLIP_ESC_END); }
    else if (b == SLIP_ESC) { Serial.write(SLIP_ESC); Serial.write(SLIP_ESC_ESC); }
    else Serial.write(b);
}

static void sendFrame(char kind, const uint8_t* data, size_t n) {
    Serial.write(SLIP_END);
    slipPut((uint8_t)kind);
    for (size_t i = 0; i < n; i++) slipPut(data[i]);
    Serial.write(SLIP_END);
}

static void reply(const String& text) { sendFrame('R', (const uint8_t*)text.c_str(), text.length()); }

// ---- Wi-Fi -----------------------------------------------------------------------------------------------------
static void startWifi() {
    WiFi.disconnect(true);
    g_udpOpen = false;
    if (!g_ssid.length()) return;
    WiFi.mode(WIFI_STA);
    WiFi.setAutoReconnect(true);
    WiFi.begin(g_ssid.c_str(), g_pass.c_str());
}

static void loadConfig() {
    g_prefs.begin("deckrelay", true);
    g_ssid = g_prefs.getString("ssid", "");
    g_pass = g_prefs.getString("pass", "");
    g_host = g_prefs.getString("host", DEFAULT_HOST);
    g_port = g_prefs.getUShort("port", DEFAULT_PORT);
    g_prefs.end();
    if (!g_hostIp.fromString(g_host)) { g_host = DEFAULT_HOST; g_hostIp.fromString(g_host); }
}

static void saveString(const char* key, const String& v) {
    g_prefs.begin("deckrelay", false);
    g_prefs.putString(key, v);
    g_prefs.end();
}

static String statusText() {
    String s = "ok relay " RELAY_VERSION " wifi=";
    s += WiFi.status() == WL_CONNECTED ? "up" : (g_ssid.length() ? "connecting" : "not-set");
    if (g_ssid.length()) { s += " ssid="; s += g_ssid; }
    if (WiFi.status() == WL_CONNECTED) { s += " ip="; s += WiFi.localIP().toString(); s += " rssi="; s += WiFi.RSSI(); }
    s += " hu="; s += g_host; s += ":"; s += g_port;
    s += " tx="; s += g_toHu; s += " rx="; s += g_fromHu; s += " drop="; s += g_dropped;
    return s;
}

// "wifi SSID PASS": SSID/PASS may be quoted ("My Car" "p w") so spaces survive
static bool nextWord(const String& line, int& pos, String& out) {
    while (pos < (int)line.length() && line[pos] == ' ') pos++;
    if (pos >= (int)line.length()) return false;
    out = "";
    if (line[pos] == '"') {
        pos++;
        while (pos < (int)line.length() && line[pos] != '"') out += line[pos++];
        if (pos < (int)line.length()) pos++;
    } else {
        while (pos < (int)line.length() && line[pos] != ' ') out += line[pos++];
    }
    return true;
}

static void command(const uint8_t* data, size_t n) {
    String line;
    for (size_t i = 0; i < n; i++) line += (char)data[i];
    int pos = 0;
    String cmd, a, b;
    if (!nextWord(line, pos, cmd)) { reply("err empty"); return; }
    if (cmd == "status") { reply(statusText()); return; }
    if (cmd == "wifi") {
        if (!nextWord(line, pos, a)) { reply("err usage: wifi SSID PASS"); return; }
        if (!nextWord(line, pos, b)) b = "";
        g_ssid = a; g_pass = b;
        saveString("ssid", g_ssid); saveString("pass", g_pass);
        startWifi();
        reply("ok wifi set, connecting to " + g_ssid);
        return;
    }
    if (cmd == "host") {
        IPAddress ip;
        if (!nextWord(line, pos, a) || !ip.fromString(a)) { reply("err usage: host IP"); return; }
        g_host = a; g_hostIp = ip;
        saveString("host", g_host);
        reply("ok host " + g_host);
        return;
    }
    if (cmd == "port") {
        long p = nextWord(line, pos, a) ? a.toInt() : 0;
        if (p < 1 || p > 65535) { reply("err usage: port N"); return; }
        g_port = (uint16_t)p;
        g_prefs.begin("deckrelay", false); g_prefs.putUShort("port", g_port); g_prefs.end();
        reply("ok port " + String(g_port));
        return;
    }
    if (cmd == "reset") {
        g_prefs.begin("deckrelay", false); g_prefs.clear(); g_prefs.end();
        loadConfig();
        startWifi();
        reply("ok settings cleared");
        return;
    }
    reply("err unknown command " + cmd);
}

static void datagramToHu(const uint8_t* data, size_t n) {
    if (WiFi.status() != WL_CONNECTED || !g_udpOpen) { g_dropped++; return; }   // the client retries by itself
    if (n < 4 || memcmp(data, "NDK1", 4) != 0) { g_dropped++; return; }        // only our protocol goes out
    g_udp.beginPacket(g_hostIp, g_port);
    g_udp.write(data, n);
    if (g_udp.endPacket()) g_toHu++; else g_dropped++;
}

static void frameDone() {
    if (g_rxOverflow || g_rxLen == 0) { if (g_rxOverflow) g_dropped++; }
    else if (g_rx[0] == 'D') datagramToHu(g_rx + 1, g_rxLen - 1);
    else if (g_rx[0] == 'C') command(g_rx + 1, g_rxLen - 1);
    g_rxLen = 0; g_rxEsc = false; g_rxOverflow = false;
}

static void serialIn() {
    while (Serial.available() > 0) {
        uint8_t b = (uint8_t)Serial.read();
        if (b == SLIP_END) { frameDone(); continue; }
        if (g_rxEsc) {
            g_rxEsc = false;
            b = b == SLIP_ESC_END ? SLIP_END : b == SLIP_ESC_ESC ? SLIP_ESC : b;
        } else if (b == SLIP_ESC) { g_rxEsc = true; continue; }
        if (g_rxLen < sizeof g_rx) g_rx[g_rxLen++] = b; else g_rxOverflow = true;
    }
}

static void udpIn() {
    if (!g_udpOpen) return;
    static uint8_t buf[MAX_FRAME];
    int n;
    while ((n = g_udp.parsePacket()) > 0) {
        bool fromHu = g_udp.remoteIP() == g_hostIp && g_udp.remotePort() == g_port;
        int got = g_udp.read(buf, sizeof buf);
        if (!fromHu || got < 4 || memcmp(buf, "NDK1", 4) != 0) { g_dropped++; continue; }
        g_fromHu++;
        sendFrame('D', buf, (size_t)got);
    }
}

void setup() {
    Serial.setRxBufferSize(4096);
    Serial.begin(SERIAL_BAUD);
    loadConfig();
    startWifi();
}

void loop() {
    serialIn();
    bool up = WiFi.status() == WL_CONNECTED;
    if (up && !g_udpOpen) g_udpOpen = g_udp.begin(0);          // any local port; the HU answers to it
    if (!up && g_udpOpen) { g_udp.stop(); g_udpOpen = false; }
    udpIn();
    delay(1);
}
