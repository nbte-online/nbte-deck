#!/usr/bin/env python3
"""deck_client.py - PC side of the App Installer (apps/deck): pair with the head unit, install / remove / roll back
HMI plug-in apps over the car Wi-Fi. Protocol: apps/deck/src/ndk_proto.h. Python 3 stdlib only.

    deck_client.py pair     [--host IP] [--name "My Mac"]   open "Pair new device" on the iDrive screen first
    deck_client.py info     [--host IP]                         installed apps, versions, backups
    deck_client.py install  APP_DIR_OR_PKG [--host IP]           e.g. ../packages/RCDash
    deck_client.py remove   APP [--host IP]
    deck_client.py rollback APP [--host IP]
    deck_client.py unpair   [--host IP]
    deck_client.py pack     APP_DIR OUT.pkg [--name N] [--version V]
    deck_client.py devices                                       paired head units on this computer
    deck_client.py --serial PORT relay-wifi SSID PASS            ESP32 relay (Deck/esp32/deck_relay): join car Wi-Fi
    deck_client.py --serial PORT relay-status
  --serial PORT: talk through the ESP32 USB relay instead of this computer's Wi-Fi (e.g. /dev/cu.usbserial-0001,
  /dev/ttyUSB0, COM5 - Windows needs pyserial). Pairing keys are per head unit (host:port), so a device paired over
  Wi-Fi works over the relay too.

Every install / remove / rollback waits for Approve on the iDrive screen. Pairing: both screens show a 6-digit code;
press Approve on the iDrive only if they are the same. Keys live in ~/.config/nbtdeck/devices.json (mode 600).
--host default: 172.16.224.1 (head unit Wi-Fi AP uap0; on ENET use 169.254.199.119); --port default 50020.
"""
import argparse
import errno
import hashlib
import hmac
import json
import os
import re
import socket
import stat
import struct
import sys
import time

PORT = 50020
DEFAULT_HOST = "172.16.224.1"          # head unit on its own Wi-Fi AP (uap0); ENET: 169.254.199.119
HDR, MAC = 20, 16
CHUNK = 1024
MAX_PKG = 32 * 1024 * 1024                    # Deck >= 1.4.1 (older ones: 16 MiB)

PAIR_REQ, PAIR_POLL, HELLO = 0x01, 0x02, 0x03
INFO, BEGIN, DATA, COMMIT, STATUS, REMOVE, ROLLBACK, UNPAIR = 0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17
REMOVE_BUSY = 180          # seconds Deck may be silent after Approve: an app takes its changes back (before_remove)
HEROES, HERO_READ = 0x18, 0x19                 # read-only hero pictures, Deck >= 1.3.0
LOGS, LOG_READ = 0x1A, 0x1B                    # Diag logs, Deck >= 1.4.0 with the Diag app installed
RESTART = 0x1C                                 # Deck >= 1.4.0 ("can restart" in INFO): asks, then restarts the unit
QUEUE = 0x1D                                   # Deck >= 1.5.0 ("can queue"): one list ticked on the screen, one Approve
ENGLOGS, ENGLOG_READ, ENGLOG_DONE = 0x1F, 0x20, 0x21      # Deck >= 1.6.52: engine logs sent by the owner from the car
OK, NOT_ALLOWED, BUSY, PENDING, DENIED, UNKNOWN_CLIENT = 0, 1, 2, 3, 4, 5
BAD_NAME, TOO_BIG, BAD_REQUEST, BAD_PACKAGE, FAILED, BAD_MAC, REPLAY, NO_SESSION = 6, 7, 8, 9, 10, 11, 12, 13
STATUS_NAMES = {0: "ok", 1: "not allowed", 2: "busy", 3: "pending", 4: "denied", 5: "not paired", 6: "bad name",
                7: "too big", 8: "bad request", 9: "bad package", 10: "failed", 11: "bad mac", 12: "replay",
                13: "no session"}

CONFIG = os.path.join(os.path.expanduser("~"), ".config", "nbtdeck", "devices.json")


class DeckError(Exception):
    """Any expected failure of a Deck exchange: no answer, refused, bad reply."""
    pass


# ---- X25519 (RFC 7748), plain integers -------------------------------------------------------------------------
P25519 = 2 ** 255 - 19


def x25519(scalar: bytes, point: bytes) -> bytes:
    """X25519 scalar multiplication (RFC 7748) in pure Python, for the pairing key exchange."""
    k = bytearray(scalar)
    k[0] &= 248
    k[31] = (k[31] & 127) | 64
    k = int.from_bytes(k, "little")
    u = int.from_bytes(point, "little") & ((1 << 255) - 1)
    x1, x2, z2, x3, z3, swap = u, 1, 0, u, 1, 0
    for t in range(254, -1, -1):
        bit = (k >> t) & 1
        swap ^= bit
        if swap:
            x2, x3, z2, z3 = x3, x2, z3, z2
        swap = bit
        a, b = (x2 + z2) % P25519, (x2 - z2) % P25519
        aa, bb = a * a % P25519, b * b % P25519
        e = (aa - bb) % P25519
        c, d = (x3 + z3) % P25519, (x3 - z3) % P25519
        da, cb = d * a % P25519, c * b % P25519
        x3 = (da + cb) ** 2 % P25519
        z3 = x1 * (da - cb) ** 2 % P25519
        x2 = aa * bb % P25519
        z2 = e * (aa + 121665 * e) % P25519
    if swap:
        x2, z2 = x3, z3
    return (x2 * pow(z2, P25519 - 2, P25519) % P25519).to_bytes(32, "little")


BASE = (9).to_bytes(32, "little")


def derive(shared, cpub, hpub, client_id):
    key = hashlib.sha256(b"NDK1 key" + shared + cpub + hpub + client_id).digest()
    h = hashlib.sha256(b"NDK1 code" + shared + cpub + hpub).digest()
    return key, int.from_bytes(h[:4], "big") % 1000000


def mac16(key, nonce, data):
    return hmac.new(key, nonce + data, hashlib.sha256).digest()[:MAC]


# ---- transport -----------------------------------------------------------------------------------------------
class Udp:
    """Deck transport over UDP straight to the head unit (ENET cable or car Wi-Fi)."""
    def __init__(self, host, port, timeout=0.7):
        self.addr = (host, port)
        self.s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.s.settimeout(timeout)

    def __del__(self):
        try:
            self.s.close()
        except Exception:  # noqa: BLE001 - interpreter shutdown
            pass

    def exchange(self, pkt, match, tries):
        """Sends pkt up to `tries` times and returns the first reply that match() accepts."""
        for _ in range(tries):
            self.s.sendto(pkt, self.addr)
            end = time.time() + self.s.gettimeout()
            while time.time() < end:
                try:
                    data, _ = self.s.recvfrom(4096)
                except socket.timeout:
                    break
                if match(data):
                    return data
        raise DeckError("no answer from %s:%d (car Wi-Fi connected? App Installer screen open?)" % self.addr)


SLIP_END, SLIP_ESC, SLIP_ESC_END, SLIP_ESC_ESC = 0xC0, 0xDB, 0xDC, 0xDD
RELAY_BAUD = 921600


def slip_encode(kind, data):
    """One SLIP frame: END, the kind byte(s) and data with END/ESC escaped, END."""
    out = bytearray([SLIP_END])
    for b in kind + data:
        if b == SLIP_END:
            out += bytes([SLIP_ESC, SLIP_ESC_END])
        elif b == SLIP_ESC:
            out += bytes([SLIP_ESC, SLIP_ESC_ESC])
        else:
            out.append(b)
    out.append(SLIP_END)
    return bytes(out)


class SlipDecoder:
    """Turns a serial byte stream from the ESP32 relay back into SLIP frames."""
    def __init__(self):
        self.buf, self.esc = bytearray(), False

    def feed(self, data):
        """bytes in -> list of complete frames"""
        frames = []
        for b in data:
            if b == SLIP_END:
                if self.buf:
                    frames.append(bytes(self.buf))
                self.buf, self.esc = bytearray(), False
            elif self.esc:
                self.esc = False
                self.buf.append(SLIP_END if b == SLIP_ESC_END else SLIP_ESC if b == SLIP_ESC_ESC else b)
            elif b == SLIP_ESC:
                self.esc = True
            elif len(self.buf) < 4096:
                self.buf.append(b)
        return frames


class _PosixPort:
    def __init__(self, path, baud):
        import termios
        self.fd = os.open(path, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
        try:
            attr = termios.tcgetattr(self.fd)
            attr[0] = 0                                           # iflag: raw
            attr[1] = 0                                           # oflag
            attr[2] = termios.CS8 | termios.CREAD | termios.CLOCAL
            attr[3] = 0                                           # lflag: no echo, no canonical mode
            attr[6][termios.VMIN], attr[6][termios.VTIME] = 0, 0
            speed = getattr(termios, "B%d" % baud, None)
            if speed is not None:
                attr[4] = attr[5] = speed
            termios.tcsetattr(self.fd, termios.TCSANOW, attr)
            if speed is None and sys.platform == "darwin":       # macOS: speeds above 230400 only via IOSSIOSPEED
                import fcntl
                try:
                    fcntl.ioctl(self.fd, 0x80085402 if struct.calcsize("P") == 8 else 0x80045402, struct.pack("L", baud))
                except OSError as e:
                    if e.errno != errno.ENOTTY:                   # a pty (tests) has no speed; real UARTs do
                        raise
            termios.tcflush(self.fd, termios.TCIOFLUSH)
        except Exception:
            os.close(self.fd)
            raise

    def write(self, data):
        import select
        while data:
            try:
                n = os.write(self.fd, data)
                data = data[n:]
            except BlockingIOError:
                select.select([], [self.fd], [], 0.5)

    def read(self, timeout):
        import select
        r, _, _ = select.select([self.fd], [], [], max(0.0, timeout))
        if not r:
            return b""
        try:
            return os.read(self.fd, 4096)
        except (BlockingIOError, InterruptedError):
            return b""
        except OSError as e:
            if e.errno == errno.EAGAIN:
                return b""
            raise

    def close(self):                                              # idempotent: __del__ may run after close()
        fd, self.fd = self.fd, -1
        if fd >= 0:
            os.close(fd)


class _PySerialPort:
    def __init__(self, path, baud):
        try:
            import serial  # noqa: PLC0415 - optional, Windows only
        except ImportError:
            raise DeckError("--serial on this system needs pyserial:  python -m pip install pyserial")
        self.p = serial.Serial(path, baud, timeout=0)

    def write(self, data):
        self.p.write(data)

    def read(self, timeout):
        self.p.timeout = max(0.0, timeout)
        return self.p.read(max(1, self.p.in_waiting))

    def close(self):
        self.p.close()


def relay_reply_check(raw):
    """b'text *XX' -> ('text', True/False by the XOR checksum); no ' *XX' tail -> (text, None): either older firmware
    or a reply cut short on the USB link (seen on macOS: everything after the first 64-byte USB packet lost)"""
    t = raw.decode("utf-8", "replace")
    m = re.search(r" \*([0-9A-F]{2})$", t)
    if not m:
        return t, None
    body = raw[:-4]
    x = 0
    for b in body:
        x ^= b
    return body.decode("utf-8", "replace"), x == int(m.group(1), 16)


class SerialRelay:
    """same exchange() as Udp, through the ESP32 relay: SLIP 'D' frames carry NDK1 datagrams, 'C'/'R' are relay
    commands. host/port only name the head unit for the key store; the relay has its own target (relay-status)."""

    def __init__(self, path, host=None, port=None, timeout=0.7, baud=RELAY_BAUD):
        try:
            self.port = _PosixPort(path, baud) if os.name == "posix" else _PySerialPort(path, baud)
        except OSError as e:
            raise DeckError("cannot open %s: %s" % (path, e.strerror or e))
        self.path, self.timeout, self.dec, self.queue = path, timeout, SlipDecoder(), []

    def close(self):
        if getattr(self, "port", None) is not None:
            self.port.close()

    def __del__(self):
        try:
            self.close()
        except Exception:  # noqa: BLE001 - interpreter shutdown / failed open
            pass

    def _frames(self, end):
        while True:
            while self.queue:
                yield self.queue.pop(0)
            left = end - time.time()
            if left <= 0:
                return
            self.queue.extend(self.dec.feed(self.port.read(min(left, 0.1))))

    def exchange(self, pkt, match, tries):
        """Sends pkt to the head unit through the ESP32 relay and returns the first matching reply."""
        for _ in range(tries):
            self.port.write(slip_encode(b"D", pkt))
            for f in self._frames(time.time() + self.timeout):
                if f[:1] == b"D" and match(f[1:]):
                    return f[1:]
        raise DeckError("no answer through the relay on %s (relay-status: Wi-Fi up? App Installer screen open?)"
                        % self.path)

    def command(self, text, timeout=3.0, tries=4):
        """one relay command -> its reply text. nbt_esp32 >= 1.0.1 ends replies with ' *XX' (XOR checksum); a reply
        that is damaged or has no tail is asked for again. Only if no try ever brings a tail (firmware 1.0.0) the
        longest plain reply is taken. Commands are idempotent (status, set a value), so repeating them is safe."""
        damaged, plain = None, None
        for _ in range(tries):
            self.queue.clear()
            self.port.write(slip_encode(b"C", text.encode()))
            for f in self._frames(time.time() + timeout):
                if f[:1] != b"R":
                    continue
                body, ok = relay_reply_check(f[1:])
                if ok:
                    return body
                if ok is None:
                    plain = body if plain is None or len(body) > len(plain) else plain
                else:
                    damaged = body
                break
            else:
                break                                                   # no reply at all: do not repeat
            time.sleep(0.05)
        if plain is not None and damaged is None:
            return plain
        if damaged is not None or plain is not None:
            raise DeckError("relay on %s answers with damaged replies (cable? baud?): %r"
                            % (self.path, damaged if damaged is not None else plain))
        raise DeckError("relay on %s does not answer (deck_relay flashed? right port?)" % self.path)


class Link:
    """one request -> one response; mac'd when key/nonce are set"""

    def __init__(self, transport, client_id):
        self.t = transport
        self.client_id = client_id
        self.seq = 0
        self.key = None
        self.nonce = None

    def request(self, ptype, payload=b"", key=None, nonce=None, tries=8, seq=None):
        """Builds one NDK1 packet (header, client id, sequence, payload, MAC when keyed) and returns (status, body)."""
        if seq is None:
            self.seq += 1
            seq = self.seq
        pkt = b"NDK1" + struct.pack("<BBH", ptype, 0, len(payload)) + self.client_id + struct.pack("<I", seq) + payload
        if key is not None:
            pkt += mac16(key, nonce, pkt)

        def match(d):
            return (len(d) >= HDR and d[:4] == b"NDK1" and d[4] == (ptype | 0x80) and d[8:16] == self.client_id
                    and struct.unpack("<I", d[16:20])[0] == seq)

        d = self.t.exchange(pkt, match, tries)
        status, n = d[5], struct.unpack("<H", d[6:8])[0]
        body = d[HDR:HDR + n]
        authed = len(d) == HDR + n + MAC and key is not None and hmac.compare_digest(
            d[HDR + n:], mac16(key, nonce, d[:HDR + n]))
        if len(d) not in (HDR + n, HDR + n + MAC):
            raise DeckError("malformed answer")
        if key is not None and not authed and status in (OK, PENDING):
            raise DeckError("answer is not signed by the paired head unit - refused")
        return status, body

    def hello(self, key, tries=8):
        """Starts an authenticated session: gets the server nonce and resets the sequence."""
        st, body = self.request(HELLO, tries=tries)
        if st != OK or len(body) != 16:
            raise DeckError("HELLO: %s %s" % (STATUS_NAMES.get(st, st), body.decode("ascii", "replace")))
        self.key, self.nonce = key, body
        self.seq = 0

    def call(self, ptype, payload=b"", tries=8):
        return self.request(ptype, payload, self.key, self.nonce, tries)


def _slices(link, ptype, tail, window):
    """total u32 | chunk replies (HEROES / HERO_READ) -> the whole bytes; window = requests per round trip"""
    return _slices_from(link, ptype, tail, window)[0]


def _slices_from(link, ptype, tail, window, limit=0):
    """-> (bytes, total, start): with limit only the last ~limit bytes (start = where they begin in the file)"""
    def one(off):
        return link.call(ptype, struct.pack("<I", off) + tail)

    def many(offs):
        if window > 1 and hasattr(link, "call_many"):
            return link.call_many(ptype, [struct.pack("<I", o) + tail for o in offs])
        return [one(o) for o in offs]

    st, body = one(0)
    if st != OK or len(body) < 4:
        raise DeckError("%s: %s" % (STATUS_NAMES.get(st, st), body.decode("ascii", "replace")))
    total = struct.unpack("<I", body[:4])[0]
    if total > 8 * 1024 * 1024:
        raise DeckError("answer too big")
    step = len(body) - 4 or 1024
    start = 0
    parts = {0: body[4:]}
    if limit and total > limit:
        start = (total - limit) // step * step
        parts = {}
        offs = list(range(start, total, step))
    else:
        offs = list(range(step, total, step))
    for i in range(0, len(offs), max(1, window)):
        chunk = offs[i:i + max(1, window)]
        for off, (st, b) in zip(chunk, many(chunk)):
            if st != OK or len(b) < 4:
                raise DeckError("%s @%d: %s" % (STATUS_NAMES.get(st, st), off, b.decode("ascii", "replace")))
            parts[off] = b[4:]
    data = b"".join(parts[o] for o in sorted(parts))
    if len(data) != total - start:
        raise DeckError("short answer: %d of %d bytes" % (len(data), total - start))
    return data, total, start


def heroes(link, window=1):
    """The car's "My Vehicle" pictures: [{brand, theme, chassis, sha256, size}] (Deck >= 1.3.0)."""
    out = []
    for line in _slices(link, HEROES, b"", window).decode("ascii", "replace").splitlines():
        w = line.split()
        if len(w) == 5 and w[4].isdigit() and len(w[3]) == 64:
            out.append({"brand": w[0], "theme": w[1], "chassis": w[2], "sha256": w[3], "size": int(w[4])})
    return out


def hero_read(link, brand, theme, chassis, window=1):
    """PNG bytes of one hero picture as it is on the car now."""
    return _slices(link, HERO_READ, ("%s/%s/%s" % (brand, theme, chassis)).encode(), window)


def logs(link, window=1):
    """Diag: [{path, size}] of the log files Deck may serve (Deck >= 1.4.0 and the Diag app on the car).
    Asking also refreshes Diag's snapshot.txt on the car (ready a few seconds later)."""
    out = []
    for line in _slices(link, LOGS, b"", window).decode("utf-8", "replace").splitlines():
        w = line.split(" ", 1)
        if len(w) == 2 and w[0].isdigit() and w[1].startswith("/"):
            out.append({"path": w[1], "size": int(w[0])})
    return out


def log_read(link, path, limit=256 * 1024, window=1):
    """The last ~limit bytes of one listed log -> {"text", "size", "start"} (start > 0: the head was cut)."""
    data, total, start = _slices_from(link, LOG_READ, path.encode("ascii", "replace"), window, limit)
    return {"text": data.decode("utf-8", "replace"), "size": total, "start": start}


def engine_logs(link, window=1):
    """[{name, size}] of the engine logs their owner sent from the car (Engine Monitor), not taken yet."""
    out = []
    for line in _slices(link, ENGLOGS, b"", window).decode("ascii", "replace").splitlines():
        size, _, name = line.partition(" ")
        if size.isdigit() and name:
            out.append({"name": name, "size": int(size)})
    return out


def engine_log_read(link, name, window=1):
    """The whole engine log as bytes."""
    return _slices(link, ENGLOG_READ, name.encode("ascii", "replace"), window)


def engine_log_done(link, name, size):
    """Tells the car this log is stored: Deck moves it out of the folder of logs to send."""
    st, body = link.call(ENGLOG_DONE, struct.pack("<I", size) + name.encode("ascii", "replace"))
    if st != OK:
        raise DeckError("%s: %s" % (STATUS_NAMES.get(st, st), body.decode("ascii", "replace")))


# ---- config --------------------------------------------------------------------------------------------------
def load_devices():
    """Paired head units from the config file ({host:port: client id and key}), empty when none."""
    try:
        with open(CONFIG) as f:
            return json.load(f)
    except FileNotFoundError:
        return {}


def save_devices(devs):
    """Writes the paired head units atomically, readable by the owner only."""
    os.makedirs(os.path.dirname(CONFIG), mode=0o700, exist_ok=True)
    tmp = CONFIG + ".tmp"
    fd = os.open(tmp, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600)
    with os.fdopen(fd, "w") as f:
        json.dump(devs, f, indent=1)
    os.replace(tmp, CONFIG)


def device_for(host, port):
    """(client id, key) of the head unit at host:port; DeckError when it is not paired."""
    d = load_devices().get("%s:%d" % (host, port))
    if not d:
        raise DeckError("not paired with %s:%d - run: deck_client.py pair --host %s" % (host, port, host))
    return bytes.fromhex(d["client_id"]), bytes.fromhex(d["key"])


def session(a):
    """An authenticated Link to the head unit named in the arguments."""
    cid, key = device_for(a.host, a.port)
    link = Link(make_transport(a), cid)
    link.hello(key)
    return link


def make_transport(a):
    if getattr(a, "serial", None):
        return SerialRelay(a.serial, a.host, a.port)
    return Udp(a.host, a.port)


# ---- package -------------------------------------------------------------------------------------------------
def _valid_rel(p):
    parts = p.split("/")
    ok = all(c and c[0] != "." and all(ch.isalnum() and ch.isascii() or ch in "._-" for ch in c) for c in parts)
    return ok and 0 < len(p) <= 96


def _read(path, mode="rb"):
    with open(path, mode) as f:
        return f.read()


def pack(app_dir, name=None, version=None):
    """Packs an app folder into one install blob; returns (name, version, blob, file count)."""
    app_dir = os.path.abspath(app_dir)
    name = name or os.path.basename(app_dir.rstrip("/"))
    if not (1 <= len(name) <= 32 and all(c.isascii() and (c.isalnum() or c in "_-") for c in name)):
        raise DeckError("app name %r: 1-32 letters, digits, _ -" % name)
    if version is None:
        vf = os.path.join(app_dir, "version.txt")
        version = _read(vf, "r").strip() if os.path.exists(vf) else time.strftime("%Y%m%d")
    entries = []
    for root, dirs, files in os.walk(app_dir):
        dirs[:] = sorted(d for d in dirs if not d.startswith("."))
        for fn in sorted(files):
            if fn.startswith("."):
                continue
            full = os.path.join(root, fn)
            rel = os.path.relpath(full, app_dir).replace(os.sep, "/")
            if not _valid_rel(rel):
                raise DeckError("file name not allowed in a package: %s" % rel)
            data = _read(full)
            mode = 1 if os.stat(full).st_mode & stat.S_IXUSR else 0
            entries.append((rel, mode, data))
    if not entries or len(entries) > 128:
        raise DeckError("package needs 1..128 files, found %d" % len(entries))
    out = bytearray(b"NDKPKG1\n" + name.encode().ljust(32, b"\0") + version.encode()[:16].ljust(16, b"\0"))
    out += struct.pack("<I", len(entries))
    for rel, mode, data in entries:
        pb = rel.encode()
        out += struct.pack("<HHI", len(pb), mode, len(data)) + hashlib.sha256(data).digest() + pb + data
    if len(out) > MAX_PKG:
        raise DeckError("package %d bytes > %d MB" % (len(out), MAX_PKG >> 20))
    return name, version, bytes(out), len(entries)


NBTF_MANAGER, NBTF_APP = 1, 2


def pack_nbtf(kind, app_id, version, compat, key, payload):
    """An NDKNBT1 package (Deck >= 1.4.0, "can nbtf"): an NBTFoundry release (.nbtr, kind 1) or application (.nbt,
    kind 2) with the public key NBT Manager's launcher verifies it against. Deck runs that launcher after Approve."""
    def field(v, n):
        b = v.encode("ascii")
        if not b or len(b) > n:
            raise DeckError("NDKNBT1 field too long: %r" % v)
        return b.ljust(n, b"\0")
    if kind not in (NBTF_MANAGER, NBTF_APP) or not key or not payload:
        raise DeckError("bad NDKNBT1 package")
    return (b"NDKNBT1\n" + bytes([kind]) + field(app_id, 32) + field(version, 16) + field(compat, 32)
            + struct.pack("<II", len(key), len(payload)) + key + payload)


def read_pkg_name(blob):
    if blob[:8] == b"NDKNBT1\n" and len(blob) > 97:
        return blob[9:41].rstrip(b"\0").decode(), blob[41:57].rstrip(b"\0").decode()
    if blob[:8] != b"NDKPKG1\n" or len(blob) < 60:
        raise DeckError("not an NDK package")
    return blob[8:40].rstrip(b"\0").decode(), blob[40:56].rstrip(b"\0").decode()


# ---- output hooks: the CLI prints; a GUI (nbt_installer.py) replaces these three ---------------------------------
def say(*args, **kw):
    print(*args, **kw)


def progress(done, total):
    """Prints upload progress on one terminal line, not on every chunk."""
    if done == total or done // CHUNK % 64 == 1:
        sys.stdout.write("\r  sent %d / %d" % (done, total))
        sys.stdout.flush()
        if done == total:
            sys.stdout.write("\r")


def show_code(code):
    print("\n    Code: %s\n" % code)
    print("Check that the iDrive screen shows the SAME code, then press Approve there.")


# ---- commands ------------------------------------------------------------------------------------------------
def wait_decision(link, req_id, what, busy=0):
    """Waits up to 150 s for the person to press Approve or Decline on the iDrive screen. busy: seconds more during
    which Deck may not answer at all (an NBT Manager launcher runs after Approve and Deck waits for it)."""
    say("%s: press Approve on the iDrive screen (App Installer) ..." % what)
    end = time.time() + 150 + busy
    while time.time() < end:
        try:
            st, body = link.call(STATUS, struct.pack("<I", req_id))
        except DeckError as e:
            if not busy or "answer" not in str(e):
                raise
            time.sleep(2)
            continue
        if st != PENDING:
            text = body.decode("ascii", "replace")
            if st == OK:
                say(text)
                return 0
            raise DeckError("%s: %s" % (STATUS_NAMES.get(st, st), text))
        time.sleep(1)
    raise DeckError("no decision on the iDrive screen")


def cmd_pair(a):
    """Pairs with a head unit: key exchange, a code to compare with the iDrive screen, approval, key saved locally."""
    secret = os.urandom(32)
    cpub = x25519(secret, BASE)
    cid = os.urandom(8)
    link = Link(make_transport(a), cid)
    st, body = link.request(PAIR_REQ, cpub + a.name.encode("ascii", "replace")[:24])
    if st != OK or len(body) != 32:
        raise DeckError("pairing refused: %s - %s" % (STATUS_NAMES.get(st, st), body.decode("ascii", "replace")))
    hpub = body
    shared = x25519(secret, hpub)
    if shared == bytes(32):
        raise DeckError("bad head unit key")
    key, code = derive(shared, cpub, hpub, cid)
    show_code("%03d %03d" % (code // 1000, code % 1000))
    end = time.time() + 150
    while time.time() < end:
        time.sleep(1)
        st, body = link.request(PAIR_POLL, b"", key, hpub[:16])
        if st == PENDING:
            continue
        if st == OK:
            devs = load_devices()
            devs["%s:%d" % (a.host, a.port)] = {"client_id": cid.hex(), "key": key.hex(), "name": a.name,
                                                 "paired": time.strftime("%Y-%m-%d %H:%M")}
            save_devices(devs)
            say("Paired. Key saved in %s" % CONFIG)
            return 0
        raise DeckError("pairing: %s" % body.decode("ascii", "replace"))
    raise DeckError("pairing: no decision on the iDrive screen")


def cmd_info(a):
    """Prints Deck's version and the installed apps."""
    st, body = session(a).call(INFO)
    if st != OK:
        raise DeckError(STATUS_NAMES.get(st, st))
    say(body.decode("ascii", "replace"), end="")
    return 0


def cmd_install(a):
    """Sends an app (folder or packed file) to the head unit and waits for approval and the result."""
    if os.path.isdir(a.src):
        name, version, blob, count = pack(a.src, a.name, a.version)
    else:
        blob = _read(a.src)
        (name, version), count = read_pkg_name(blob), None
    sha = hashlib.sha256(blob).digest()
    files = "" if count is None else "%d files, " % count   # a packed file does not say how many it holds
    say("%s %s: %d bytes, %ssha256 %s" % (name, version, len(blob), files, sha.hex()[:16]))
    link = session(a)
    st, body = link.call(BEGIN, struct.pack("<I", len(blob)) + sha + name.encode())
    if st != OK:
        raise DeckError("BEGIN: %s - %s" % (STATUS_NAMES.get(st, st), body.decode("ascii", "replace")))
    t0 = time.time()
    for off in range(0, len(blob), CHUNK):
        st, body = link.call(DATA, struct.pack("<I", off) + blob[off:off + CHUNK], tries=12)
        if st != OK:
            raise DeckError("DATA @%d: %s - %s" % (off, STATUS_NAMES.get(st, st), body.decode("ascii", "replace")))
        progress(min(off + CHUNK, len(blob)), len(blob))
    say("  sent %d / %d in %.1fs" % (len(blob), len(blob), time.time() - t0))
    st, body = link.call(COMMIT, tries=40)      # Deck hashes the whole package first: ~30 s for big ones on a slow unit
    if st != OK or len(body) != 4:
        raise DeckError("COMMIT: %s - %s" % (STATUS_NAMES.get(st, st), body.decode("ascii", "replace")))
    return wait_decision(link, struct.unpack("<I", body)[0], "Install %s %s" % (name, version),
                         busy=330 if blob[:8] == b"NDKNBT1\n" else 0)


def cmd_restart(a):
    """Asks on the iDrive screen to restart the head unit (Deck >= 1.4.0); it restarts ~3 s after Approve."""
    link = session(a)
    st, body = link.call(RESTART)
    if st != OK or len(body) != 4:
        raise DeckError("RESTART: %s - %s" % (STATUS_NAMES.get(st, st), body.decode("ascii", "replace")))
    return wait_decision(link, struct.unpack("<I", body)[0], "Restart the head unit")


def cmd_remove_or_rollback(a, ptype, what):
    """Asks Deck to remove an app or roll it back, then waits for approval."""
    link = session(a)
    st, body = link.call(ptype, a.app.encode())
    if st != OK or len(body) != 4:
        raise DeckError("%s: %s - %s" % (what, STATUS_NAMES.get(st, st), body.decode("ascii", "replace")))
    return wait_decision(link, struct.unpack("<I", body)[0], "%s %s" % (what, a.app),
                         busy=REMOVE_BUSY if ptype == REMOVE else 0)


def cmd_unpair(a):
    """Unpairs from the head unit and forgets it locally."""
    st, body = session(a).call(UNPAIR)
    devs = load_devices()
    devs.pop("%s:%d" % (a.host, a.port), None)
    save_devices(devs)
    say("unpaired (%s)" % STATUS_NAMES.get(st, st))
    return 0


def cmd_pack(a):
    """Packs an app folder into a file without sending it."""
    name, version, blob, count = pack(a.app_dir, a.name, a.version)
    with open(a.out, "wb") as f:
        f.write(blob)
    say("%s: %s %s, %d files, %d bytes" % (a.out, name, version, count, len(blob)))
    return 0


def _relay_quote(v):
    if '"' in v:
        raise DeckError('the relay cannot take a double quote (") in SSID/password')
    return '"%s"' % v


def cmd_relay(a):
    """Commands for the ESP32 relay itself: status, join a Wi-Fi."""
    if not a.serial:
        raise DeckError("relay commands need --serial PORT")
    r = SerialRelay(a.serial)
    if a.cmd == "relay-wifi":
        say(r.command("wifi %s %s" % (_relay_quote(a.ssid), _relay_quote(a.password))))
        for _ in range(20):                                       # up to ~20 s for the join
            st = r.command("status")
            if "wifi=up" in st:
                break
            time.sleep(1)
    else:
        st = r.command("status")
    say(st)
    return 0 if st.startswith("ok") else 1


def cmd_devices(_a):
    for k, v in sorted(load_devices().items()):
        say("%-24s %s (paired %s)" % (k, v.get("name", ""), v.get("paired", "?")))
    return 0


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--host", default=os.environ.get("NBTDECK_HOST", DEFAULT_HOST))
    ap.add_argument("--port", type=int, default=PORT)
    ap.add_argument("--serial", metavar="PORT", default=os.environ.get("NBTDECK_SERIAL"),
                    help="use the ESP32 USB relay on this serial port")
    sub = ap.add_subparsers(dest="cmd", required=True)
    p = sub.add_parser("pair")
    p.add_argument("--name", default=(socket.gethostname().split(".")[0] or "computer")[:24])
    sub.add_parser("info")
    p = sub.add_parser("install")
    p.add_argument("src")
    p.add_argument("--name")
    p.add_argument("--version")
    for c in ("remove", "rollback"):
        sub.add_parser(c).add_argument("app")
    sub.add_parser("unpair")
    sub.add_parser("restart")
    p = sub.add_parser("pack")
    p.add_argument("app_dir")
    p.add_argument("out")
    p.add_argument("--name")
    p.add_argument("--version")
    sub.add_parser("devices")
    p = sub.add_parser("relay-wifi")
    p.add_argument("ssid")
    p.add_argument("password")
    sub.add_parser("relay-status")
    a = ap.parse_args(argv)
    try:
        if a.cmd == "pair":
            return cmd_pair(a)
        if a.cmd == "info":
            return cmd_info(a)
        if a.cmd == "install":
            return cmd_install(a)
        if a.cmd == "remove":
            return cmd_remove_or_rollback(a, REMOVE, "Remove")
        if a.cmd == "rollback":
            return cmd_remove_or_rollback(a, ROLLBACK, "Roll back")
        if a.cmd == "unpair":
            return cmd_unpair(a)
        if a.cmd == "restart":
            return cmd_restart(a)
        if a.cmd == "pack":
            return cmd_pack(a)
        if a.cmd in ("relay-wifi", "relay-status"):
            return cmd_relay(a)
        return cmd_devices(a)
    except DeckError as e:
        print("error: %s" % e, file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
