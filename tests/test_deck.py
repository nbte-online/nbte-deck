#!/usr/bin/env python3
"""test_deck.py - end-to-end App Installer test on the host: the real daemon (build/deck-host) in temp dirs, the real
client (installer/deck_client.py), the iDrive screen emulated by reading screen.txt and writing the cmd file.

    python3 tests/test_deck.py -v          (after ./build.sh)
"""
import contextlib
import hashlib
import io
import os
import random
import re
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time
import unittest
import xml.etree.ElementTree as ET

HERE = os.path.dirname(os.path.abspath(__file__))
DECK = os.path.dirname(HERE)
sys.path.insert(0, os.path.join(DECK, "vendor"))   # vendor/deck_client.py -> installer/deck_client.py
import deck_client as dc  # noqa: E402

DAEMON = os.path.join(DECK, "build", "deck-host")


class SettingsTest(unittest.TestCase):
    def test_native_settings_screen(self):
        xml = ET.parse(os.path.join(DECK, "res", "Deck.xml"))
        self.assertEqual(len(xml.findall(".//hmiState[@id='740']")), 1)
        states = xml.find("pluginApp/hmiStates")
        main = states.find("hmiState[@id='650']/components")
        buttons = {b.get("id") for b in main.findall("button")}
        self.assertEqual(buttons, {"687", "681", "682", "679", "688", "715", "717", "683", "745"})
        settings = states.find("hmiState[@id='740']")
        self.assertEqual(settings.get("parentId"), "650")
        rows = settings.find("components/list")
        self.assertEqual(rows.attrib, {"id": "741", "model": "742", "action": "743", "selectAction": "744"})
        self.assertEqual(rows.find("properties/property[@id='6']").get("value"), "64,700")


class Screen:
    """the HMI side: reads screen.txt, writes cmd (as deck_app.cpp does)"""

    def __init__(self, state):
        self.state = state

    def text(self):
        try:
            with open(os.path.join(self.state, "screen.txt")) as f:
                return f.read()
        except FileNotFoundError:
            return ""

    def pending_id(self, timeout=60):
        end = time.time() + timeout
        while time.time() < end:
            first = self.text().split("\n", 1)[0]
            if first.startswith("id=") and first != "id=0":
                return int(first[3:])
            time.sleep(0.05)
        raise AssertionError("no pending request on the screen: %r" % self.text())

    def cmd(self, line):
        p = os.path.join(self.state, "cmd")
        end = time.time() + 5
        while os.path.exists(p) and time.time() < end:   # previous command not taken yet
            time.sleep(0.05)
        with open(p, "w") as f:
            f.write(line + "\n")

    def decide_later(self, approve=True, check=None):
        """approve/deny the next pending request from a thread; check(screen_text) runs first"""
        result = {}

        def run():
            try:
                rid = self.pending_id()
                result["text"] = self.text()
                if check:
                    check(result["text"])
                self.cmd(("approve %d" if approve else "deny %d") % rid)
            except BaseException as e:  # noqa: BLE001 - reported by the test
                result["error"] = e

        t = threading.Thread(target=run, daemon=True)
        t.start()
        return t, result


class FakeRelay:
    """Python twin of esp32/deck_relay: a pty plays the USB serial line, frames go to the daemon over UDP"""

    def __init__(self, port):
        import pty
        import tty
        self.master, slave = pty.openpty()
        tty.setraw(slave)
        self.path = os.ttyname(slave)
        self._slave = slave
        self.hu = ("127.0.0.1", port)
        self.udp = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.udp.bind(("127.0.0.1", 0))
        self.udp.settimeout(0.05)
        self.stop = False
        self.counts = {"tx": 0, "rx": 0}
        self.t = threading.Thread(target=self.run, daemon=True)
        self.t.start()

    def send(self, kind, data):
        os.write(self.master, dc.slip_encode(kind, data))

    def run(self):
        import select
        dec = dc.SlipDecoder()
        while not self.stop:
            r, _, _ = select.select([self.master], [], [], 0.02)
            if r:
                for f in dec.feed(os.read(self.master, 4096)):
                    if f[:1] == b"D" and f[1:5] == b"NDK1":
                        self.udp.sendto(f[1:], self.hu)
                        self.counts["tx"] += 1
                    elif f[:1] == b"C":
                        self.send(b"R", b"ok relay fake wifi=up hu=%s:%d tx=%d" % (
                            self.hu[0].encode(), self.hu[1], self.counts["tx"]))
            try:
                data, addr = self.udp.recvfrom(4096)
                if addr == self.hu:
                    self.counts["rx"] += 1
                    self.send(b"D", data)
            except socket.timeout:
                pass

    def close(self):
        self.stop = True
        self.t.join(2)
        self.udp.close()
        os.close(self.master)
        os.close(self._slave)


class KeepAliveSite(threading.Thread):
    """The website's sync endpoint in small: answers every sync at once with an empty reply and keeps the connection,
    but closes each connection without an answer after `per_connection` syncs, as a proxy may at any moment."""

    def __init__(self, per_connection):
        super().__init__(daemon=True)
        self.per_connection = per_connection
        self.served = []                # syncs answered on each connection
        self.gaps = []                  # seconds from a reply to the next sync on the same connection
        self.sock = socket.socket()
        self.sock.bind(("127.0.0.1", 0))
        self.sock.listen(4)
        self.port = self.sock.getsockname()[1]
        self.start()

    def run(self):
        while True:
            try:
                conn, _ = self.sock.accept()
            except OSError:
                return
            with conn:
                self.served.append(0)
                self.answer(conn)

    def answer(self, conn):
        """serve one connection until its share of syncs is used up"""
        replied = None
        while conn.recv(4096):
            if replied:
                self.gaps.append(time.time() - replied)
            if self.served[-1] == self.per_connection:
                return                  # closed in the middle of a sync
            time.sleep(0.02)
            self.served[-1] += 1
            conn.sendall(b"HTTP/1.1 200 OK\r\ncontent-length: 0\r\nConnection: keep-alive\r\n\r\n")
            replied = time.time()

    def close(self):
        self.sock.close()


def free_udp_port():
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.bind(("127.0.0.1", 0))
    port = s.getsockname()[1]
    s.close()
    return port


class DeckTest(unittest.TestCase):
    def setUp(self):
        if not os.path.exists(DAEMON):
            self.skipTest("build first: ./build.sh")
        self.tmp = tempfile.mkdtemp(prefix="decktest.")
        self.state, self.data, self.plugins = (os.path.join(self.tmp, n) for n in ("state", "data", "plugins"))
        os.makedirs(self.plugins)
        self.port = free_udp_port()
        self.hero_ro = os.path.join(self.tmp, "ro")
        os.environ["DECK_HERO_ROOT"] = self.hero_ro
        self.log = open(os.path.join(self.tmp, "daemon.stderr"), "w")
        self.proc = subprocess.Popen([DAEMON, "serve", "--state", self.state, "--data", self.data,
                                      "--plugins", self.plugins, "--port", str(self.port)],
                                     stdout=self.log, stderr=self.log)
        self.screen = Screen(self.state)
        end = time.time() + 5
        while not self.screen.text() and time.time() < end:
            time.sleep(0.05)
        dc.CONFIG = os.path.join(self.tmp, "client", "devices.json")

    def tearDown(self):
        self.proc.terminate()
        self.proc.wait(5)
        self.log.close()
        if getattr(self, "_outcome", None) and not self._ok():
            print("\n--- deck.log ---\n" + open(os.path.join(self.state, "deck.log")).read()[-3000:])
        shutil.rmtree(self.tmp, ignore_errors=True)

    def _ok(self):
        res = self._outcome.result
        return not any(t is self for t, _ in getattr(res, "errors", []) + getattr(res, "failures", []))

    # ---- helpers ----
    def client(self, *args):
        out = io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(out):
            rc = dc.main(["--host", "127.0.0.1", "--port", str(self.port)] + list(args))
        return rc, out.getvalue()

    def pair(self):
        self.screen.cmd("pair")
        time.sleep(0.4)
        codes = {}

        def check(text):
            codes["screen"] = text

        t, res = self.screen.decide_later(True, check)
        rc, out = self.client("pair", "--name", "test-mac")
        t.join(5)
        self.assertEqual(rc, 0, out)
        code = out.split("Code:")[1].split("\n")[0].strip()
        self.assertIn("CODE  %s" % code, codes["screen"], "screen and client must show the same code")
        return out

    def make_app(self, name, version, extra=b""):
        d = os.path.join(self.tmp, "src", version, name)          # folder name = app name, as in packages/
        os.makedirs(os.path.join(d, "res"), exist_ok=True)
        with open(os.path.join(d, name), "wb") as f:
            f.write(b"\x7fELF fake plugin " + version.encode() + extra)
        os.chmod(os.path.join(d, name), 0o755)
        with open(os.path.join(d, "res", name + ".xml"), "w") as f:
            f.write("<app version='%s'/>" % version)
        with open(os.path.join(d, "version.txt"), "w") as f:
            f.write(version + "\n")
        return d

    def installed_version(self, name):
        p = os.path.join(self.plugins, name, "version.txt")
        return open(p).read().strip() if os.path.exists(p) else None

    def install(self, app_dir, approve=True):
        t, res = self.screen.decide_later(approve)
        rc, out = self.client("install", app_dir)
        t.join(5)
        self.assertNotIn("error", res)
        return rc, out

    def raw_session(self):
        cid, key = dc.device_for("127.0.0.1", self.port)
        link = dc.Link(dc.Udp("127.0.0.1", self.port), cid)
        link.hello(key)
        return link

    # ---- tests ----
    def test_screen_device_count(self):
        self.pair()
        for _ in range(40):
            if "devices=1" in self.screen.text().splitlines():
                return
            time.sleep(0.05)
        self.fail("screen.txt did not report one paired device")

    def test_pair_refused_outside_window(self):
        rc, out = self.client("pair", "--name", "intruder")
        self.assertEqual(rc, 1)
        self.assertIn("not allowed", out)
        self.assertFalse(os.path.exists(os.path.join(self.data, "clients.txt")))

    def test_pair_denied(self):
        self.screen.cmd("pair")
        time.sleep(0.4)
        t, res = self.screen.decide_later(False)
        rc, out = self.client("pair", "--name", "x")
        t.join(5)
        self.assertEqual(rc, 1, out)
        self.assertIn("denied", out)
        rc, out = self.client("info")
        self.assertIn("not paired", out)

    def test_unpaired_client_cannot_do_anything(self):
        self.pair()
        link = dc.Link(dc.Udp("127.0.0.1", self.port), os.urandom(8))
        st, body = link.request(dc.HELLO)
        self.assertEqual(st, dc.UNKNOWN_CLIENT)
        st, body = link.request(dc.INFO, b"", os.urandom(32), os.urandom(16))
        self.assertEqual(st, dc.UNKNOWN_CLIENT)

    def test_bad_mac_and_replay(self):
        self.pair()
        link = self.raw_session()
        st, _ = link.request(dc.INFO, b"", os.urandom(32), link.nonce)          # wrong key
        self.assertEqual(st, dc.BAD_MAC)
        st, _ = link.call(dc.INFO)
        self.assertEqual(st, dc.OK)
        st, _ = link.request(dc.INFO, b"", link.key, link.nonce, seq=link.seq - 1 if link.seq > 1 else 0)
        self.assertEqual(st, dc.REPLAY)
        old_nonce = link.nonce
        link.hello(link.key)                                                       # new session: old nonce dead
        st, _ = link.request(dc.INFO, b"", link.key, old_nonce, seq=100)
        self.assertEqual(st, dc.BAD_MAC)

    def test_an_app_takes_its_changes_back_before_it_is_removed(self):
        self.pair()
        app, mark = self.make_app("TestApp", "1.0"), os.path.join(self.tmp, "undone.txt")
        with open(os.path.join(app, "nbtapp.ini"), "w") as f:
            f.write("title=Test\nbefore_remove=undo-qnx restore\n")
        undo = os.path.join(app, "undo-qnx")
        installed = os.path.join(self.plugins, "TestApp")
        for code, kept in ((1, True), (0, False)):
            with open(undo, "w") as f:
                f.write("#!/bin/sh\necho $1 > '%s'\nexit %d\n" % (mark, code))
            os.chmod(undo, 0o755)
            rc, out = self.install(app)
            self.assertEqual(rc, 0, out)
            t, _ = self.screen.decide_later(True)
            rc, out = self.client("remove", "TestApp")
            t.join(5)
            with open(mark) as f:
                self.assertEqual(f.read(), "restore\n")
            os.unlink(mark)
            self.assertEqual((rc != 0, os.path.exists(installed)), (kept, kept), out)
            self.assertEqual("could not undo its changes" in out, kept, out)

    def test_install_update_rollback_remove(self):
        self.pair()
        v1 = self.make_app("TestApp", "1.0")
        rc, out = self.install(v1)
        self.assertEqual(rc, 0, out)
        self.assertIn("Installed TestApp 1.0", out)
        self.assertEqual(self.installed_version("TestApp"), "1.0")
        exe = os.path.join(self.plugins, "TestApp", "TestApp")
        self.assertTrue(os.access(exe, os.X_OK), "executable bit kept")
        self.assertEqual(open(exe, "rb").read(), open(os.path.join(v1, "TestApp"), "rb").read())
        self.assertEqual(open(os.path.join(self.plugins, "TestApp", "res", "TestApp.xml")).read(),
                         "<app version='1.0'/>")
        self.assertFalse(os.path.exists(os.path.join(self.data, "incoming.pkg")))

        rc, out = self.install(self.make_app("TestApp", "2.0", os.urandom(5000)))
        self.assertEqual(rc, 0, out)
        self.assertEqual(self.installed_version("TestApp"), "2.0")
        rc, out = self.client("info")
        self.assertIn("app TestApp 2.0 backups=1", out)

        t, _ = self.screen.decide_later(True)
        rc, out = self.client("rollback", "TestApp")
        t.join(5)
        self.assertEqual(rc, 0, out)
        self.assertEqual(self.installed_version("TestApp"), "1.0")
        self.assertTrue(os.access(exe, os.X_OK))

        t, _ = self.screen.decide_later(True)
        rc, out = self.client("remove", "TestApp")
        t.join(5)
        self.assertEqual(rc, 0, out)
        self.assertFalse(os.path.exists(os.path.join(self.plugins, "TestApp")))
        rc, out = self.client("info")
        self.assertNotIn("app TestApp", out)
        backups = os.listdir(os.path.join(self.data, "backup"))
        self.assertTrue(backups and all(b.startswith("TestApp.") for b in backups), backups)
        self.assertIn("gone TestApp backups=%d" % len(backups), out)   # removed, but Roll back can bring it back

        t, _ = self.screen.decide_later(True)
        rc, out = self.client("rollback", "TestApp")
        t.join(5)
        self.assertEqual(rc, 0, out)
        self.assertEqual(self.installed_version("TestApp"), "1.0")     # the version that was removed comes back
        self.assertTrue(os.access(exe, os.X_OK))
        rc, out = self.client("info")
        self.assertIn("app TestApp 1.0", out)
        self.assertNotIn("gone TestApp", out)

    def test_update_keeps_files_the_app_made(self):
        # NetLink keeps the chosen internet path in setup.conf next to itself: an update must not reset it
        self.pair()
        rc, out = self.install(self.make_app("TestApp", "1.0"))
        self.assertEqual(rc, 0, out)
        nested = []
        for folder in ("backups/history", "res"):
            directory = os.path.join(self.plugins, "TestApp", folder)
            os.makedirs(directory, exist_ok=True)
            nested.append(os.path.join(directory, "owner.txt"))
            with open(nested[-1], "w") as f:
                f.write("saved")
        own = os.path.join(self.plugins, "TestApp", "setup.conf")
        with open(own, "w") as f:
            f.write("path=esp-usb\n")
        with open(os.path.join(self.plugins, "TestApp", "version.txt"), "w") as f:
            f.write("edited")                                            # a file the package ships: the new one wins
        rc, out = self.install(self.make_app("TestApp", "2.0", os.urandom(100)))
        self.assertEqual(rc, 0, out)
        self.assertEqual(self.installed_version("TestApp"), "2.0")
        for path in nested:
            with open(path) as f:
                self.assertEqual(f.read(), "saved")
        with open(os.path.join(self.plugins, "TestApp", "res", "TestApp.xml")) as f:
            self.assertIn("2.0", f.read())
        self.assertEqual(open(own).read(), "path=esp-usb\n")

    def test_info_lists_our_apps_first(self):
        # many stock plugin folders: INFO is one packet, our apps (nbtapp.ini) must not be the ones cut off
        for i in range(60):
            os.makedirs(os.path.join(self.plugins, "StockPlugin%02d" % i))
        os.makedirs(os.path.join(self.plugins, "Apps"))
        for n, v in (("nbtapp.ini", "provides=apps-menu\n"), ("version.txt", "0.2.0\n")):
            with open(os.path.join(self.plugins, "Apps", n), "w") as f:
                f.write(v)
        self.pair()
        rc, out = self.client("info")
        self.assertEqual(rc, 0, out)
        self.assertIn("app Apps 0.2.0 backups=0", out)
        self.assertIn("app StockPlugin", out)                       # the rest still listed while there is room

    def test_info_has_fresh_fuel_and_mileage_only(self):
        shared = os.path.join(os.path.dirname(self.state), "nbte")
        os.makedirs(shared)
        path = os.path.join(shared, "vehicle")

        def publish(age):
            with open(path, "w") as f:
                f.write("v=1 seq=3 t=%d fuel=46 range=542 odometer=-1\n" % (time.time() - age))
        self.pair()
        publish(10)
        out = self.client("info")[1]
        self.assertIn("fuel 46\nrange 542\n", out)
        self.assertNotIn("odometer", out)                           # the car never sent it
        publish(600)
        self.assertNotIn("fuel", self.client("info")[1])

    def test_pairing_hides_the_web_code_status(self):
        self.screen.cmd("pair")
        time.sleep(0.4)
        self.assertIn("Pairing open", self.screen.text())
        self.pair()
        end = time.time() + 3
        while "Pairing open" in self.screen.text() and time.time() < end:
            time.sleep(0.05)
        self.assertNotIn("Pairing open", self.screen.text())
        self.assertNotIn("Web code", self.screen.text())

    def fake_loader(self, status):
        """A stand-in for hudsend in the Deck folder: writes its arguments down and ends with the given status."""
        calls = os.path.join(self.tmp, "loads")
        tool = os.path.join(self.plugins, "Deck", "hudsend")
        os.makedirs(os.path.dirname(tool), exist_ok=True)
        with open(tool, "w") as f:
            f.write("#!/bin/sh\necho \"$@\" >> '%s'\nexit %d\n" % (calls, status))
        os.chmod(tool, 0o755)
        return calls

    def test_new_app_is_loaded_without_a_restart(self):
        """hot_load=1: a new app is loaded by the running HMI; its update, and a load that failed, need a restart."""
        self.pair()
        calls = self.fake_loader(0)
        self.restart_daemon("hot_load=1\n")
        rc, out = self.install(self.make_app("TestApp", "1.0"))
        self.assertEqual(rc, 0, out)
        self.assertIn("ready to use", out)
        self.assertEqual(open(calls).read().split(), ["-f", "CF", "1:C32:000101" + b"TestApp".hex() + "0001"])
        rc, out = self.install(self.make_app("TestApp", "1.1"))
        self.assertIn("restart iDrive", out)
        self.fake_loader(3)
        rc, out = self.install(self.make_app("Other", "1.0"))
        self.assertIn("restart iDrive", out)
        self.assertEqual(len(open(calls).read().splitlines()), 2, "the update was not loaded")

    def test_loading_is_off_by_default(self):
        self.pair()
        calls = self.fake_loader(0)
        rc, out = self.install(self.make_app("TestApp", "1.0"))
        self.assertIn("restart iDrive", out)
        self.assertFalse(os.path.exists(calls))

    def test_denied_install_changes_nothing(self):
        self.pair()
        self.install(self.make_app("TestApp", "1.0"))
        before = self.installed_version("TestApp")
        rc, out = self.install(self.make_app("TestApp", "9.9"), approve=False)
        self.assertEqual(rc, 1)
        self.assertIn("denied", out)
        self.assertEqual(self.installed_version("TestApp"), before)

    def test_backups_pruned_to_three(self):
        self.pair()
        for v in ("1", "2", "3", "4", "5", "6"):
            rc, out = self.install(self.make_app("TestApp", v))
            self.assertEqual(rc, 0, out)
        self.assertEqual(self.installed_version("TestApp"), "6")
        backups = sorted(os.listdir(os.path.join(self.data, "backup")))
        self.assertEqual(len(backups), 3, backups)
        kept = sorted(open(os.path.join(self.data, "backup", b, "version.txt")).read().strip() for b in backups)
        self.assertEqual(kept, ["3", "4", "5"])

    def _send_raw_package(self, blob, name):
        link = self.raw_session()
        st, body = link.call(dc.BEGIN, struct.pack("<I", len(blob)) + hashlib.sha256(blob).digest() + name.encode())
        self.assertEqual(st, dc.OK, body)
        for off in range(0, len(blob), dc.CHUNK):
            st, body = link.call(dc.DATA, struct.pack("<I", off) + blob[off:off + dc.CHUNK])
            self.assertEqual(st, dc.OK, body)
        return link.call(dc.COMMIT)

    def _entry(self, path, data, mode=0, sha=None):
        pb = path.encode()
        return struct.pack("<HHI", len(pb), mode, len(data)) + (sha or hashlib.sha256(data).digest()) + pb + data

    def _pkg(self, name, entries):
        return (b"NDKPKG1\n" + name.encode().ljust(32, b"\0") + b"1".ljust(16, b"\0")
                + struct.pack("<I", len(entries)) + b"".join(entries))

    def test_hostile_packages_refused(self):
        self.pair()
        cases = {
            "../escape": self._pkg("Evil", [self._entry("../escape", b"x")]),
            "absolute": self._pkg("Evil", [self._entry("/etc/passwd", b"x")]),
            "hidden": self._pkg("Evil", [self._entry("a/.hidden", b"x")]),
            "dotdot inside": self._pkg("Evil", [self._entry("a/../../b", b"x")]),
            "bad sha": self._pkg("Evil", [self._entry("ok", b"x", sha=bytes(32))]),
            "duplicate": self._pkg("Evil", [self._entry("ok", b"x"), self._entry("ok", b"y")]),
            "trailing": self._pkg("Evil", [self._entry("ok", b"x")]) + b"junk",
            "name with slash": self._pkg("Ev/il", [self._entry("ok", b"x")]),
        }
        for what, blob in cases.items():
            with self.subTest(what):
                st, body = self._send_raw_package(blob, "Evil")
                self.assertEqual(st, dc.BAD_PACKAGE, (what, body))
        self.assertEqual(os.listdir(self.plugins), [])
        # nothing was ever put on the screen:
        self.assertTrue(self.screen.text().startswith("id=0\n"))

    def test_translations_keep_conversions(self):
        """aa_lang.c: a Russian format takes the same arguments in the same order as its English one"""
        src = open(os.path.join(DECK, "src", "aa_lang.c"), encoding="utf-8").read()
        pairs = re.findall(r'\{\s*"((?:[^"\\]|\\.)*)",\s*"((?:[^"\\]|\\.)*)"\s*\}', src)
        self.assertGreater(len(pairs), 50)
        conv = re.compile(r"%l?[sd]")
        for en, ru in pairs:
            self.assertEqual(conv.findall(en), conv.findall(ru), en)
        self.assertEqual(len({en for en, _ in pairs}), len(pairs), "an English text twice")

    def test_transfer_timers(self):
        exe = os.path.join(self.tmp, "timers")
        subprocess.run(["cc", "-std=c11", "-D_DEFAULT_SOURCE", "-D_DARWIN_C_SOURCE", "-Ivendor/nbte/c", "-Isrc",
                        "tests/transfer_host.c", "src/aa_ctl.c", "src/aa_home.c", "src/aa_lang.c", "src/aa_model.c",
                        "src/aa_procs.c", "src/ndk_crypto.c",
                        "vendor/netlink/nl_core.c", "-o", exe], cwd=DECK, check=True)
        subprocess.run([exe], cwd=self.tmp, check=True)

    def test_app_installer_states(self):
        """The App Installer's lists, cards and buttons (tests/aa_ctl_host.c), the ones build.sh checks too."""
        exe = os.path.join(self.tmp, "aa_ctl")
        subprocess.run(["cc", "-std=c11", "-D_DEFAULT_SOURCE", "-D_DARWIN_C_SOURCE", "-Ivendor/nbte/c", "-Isrc",
                        "tests/aa_ctl_host.c", "src/aa_ctl.c", "src/aa_home.c", "src/aa_ui.c", "src/aa_model.c",
                        "src/aa_lang.c", "src/aa_procs.c", "vendor/nbte/c/nbte_ttf.c", "vendor/nbte/c/nbte_draw.c",
                        "-lm", "-o", exe], cwd=DECK, check=True)
        done = subprocess.run([exe], cwd=self.tmp, capture_output=True, text=True)
        self.assertEqual(done.returncode, 0, done.stdout + done.stderr)

    def test_speller_keys(self):
        exe = os.path.join(self.tmp, "speller_keys")
        subprocess.run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-Ivendor/nbte/c", "-Isrc",
                        "tests/speller_key_host.c", "-o", exe], cwd=DECK, check=True)
        subprocess.run([exe], cwd=self.tmp, check=True)

    def test_cancel_transfer(self):
        self.pair()
        link = self.raw_session()
        st, _ = link.call(dc.BEGIN, struct.pack("<I", 100) + bytes(32) + b"TestApp")
        self.assertEqual(st, dc.OK)
        self.assertEqual(link.call(dc.DATA, bytes(4) + b"abc")[0], dc.OK)
        end = time.time() + 5
        while "Receiving: 3%" not in self.screen.text() and time.time() < end:
            time.sleep(0.05)
        transfer = int(self.screen.text().split("transfer=", 1)[1].splitlines()[0])
        self.screen.cmd("cancel %d" % (transfer + 1))
        end = time.time() + 5
        while os.path.exists(os.path.join(self.state, "cmd")) and time.time() < end:
            time.sleep(0.05)
        self.assertEqual(link.call(dc.DATA, bytes(4) + b"def")[0], dc.OK)
        self.screen.cmd("cancel %d" % transfer)
        end = time.time() + 5
        while "Receiving:" in self.screen.text() and time.time() < end:
            time.sleep(0.05)
        self.assertNotIn("Receiving:", self.screen.text())
        self.assertFalse(os.path.exists(os.path.join(self.data, "incoming.pkg")))
        self.assertNotEqual(link.call(dc.DATA, bytes(4) + b"late")[0], dc.OK)
        self.assertEqual(os.listdir(self.plugins), [])

    def test_sha_mismatch_in_transfer(self):
        self.pair()
        link = self.raw_session()
        _, _, blob, _ = dc.pack(self.make_app("TestApp", "1.0"))
        st, _ = link.call(dc.BEGIN, struct.pack("<I", len(blob)) + bytes(32) + b"TestApp")
        self.assertEqual(st, dc.OK)
        for off in range(0, len(blob), dc.CHUNK):
            link.call(dc.DATA, struct.pack("<I", off) + blob[off:off + dc.CHUNK])
        st, body = link.call(dc.COMMIT)
        self.assertEqual(st, dc.BAD_PACKAGE, body)
        self.assertEqual(os.listdir(self.plugins), [])

    def test_lossy_network(self):
        """drop 30% of datagrams both ways: retransmits + cached answers still give a correct install"""
        self.pair()
        real = dc.Udp.exchange
        rnd = random.Random(7)

        def lossy(self_, pkt, match, tries):
            for _ in range(tries * 3):
                if rnd.random() > 0.3:
                    self_.s.sendto(pkt, self_.addr)
                try:
                    data, _ = self_.s.recvfrom(4096)
                    while not match(data):
                        data, _ = self_.s.recvfrom(4096)
                    if rnd.random() > 0.3:
                        return data
                except socket.timeout:
                    pass
            raise dc.DeckError("lossy: gave up")

        dc.Udp.exchange = lossy
        real_init = dc.Udp.__init__
        dc.Udp.__init__ = lambda self_, h, p, timeout=0.1: real_init(self_, h, p, timeout)
        try:
            app = self.make_app("TestApp", "1.0", os.urandom(20000))
            rc, out = self.install(app)
        finally:
            dc.Udp.exchange = real
            dc.Udp.__init__ = real_init
        self.assertEqual(rc, 0, out)
        self.assertEqual(open(os.path.join(self.plugins, "TestApp", "TestApp"), "rb").read(),
                         open(os.path.join(app, "TestApp"), "rb").read())

    def test_heroes_list_and_read(self):
        pics = {}
        for brand, theme, ch, name in (("bmw", "id6l", "F36", "id6hero_f36.png"), ("bmw", "id6d", "f36", "x.png"),
                                       ("bmwm", "id6l", "G30", "id6_main_g30_hero.png")):
            d = os.path.join(self.hero_ro, brand, theme, "assetDB", "Domains", "Main", "Heroes", "hero_myvehicle_" + ch)
            os.makedirs(d)
            data = b"\x89PNG\r\n\x1a\n" + os.urandom(3000 if ch == "G30" else 100)
            with open(os.path.join(d, name), "wb") as f:
                f.write(data)
            with open(os.path.join(d, "widget.pbw"), "wb") as f:
                f.write(b"not a png")
            pics[(brand, theme, ch.upper())] = data
        self.pair()
        link = self.raw_session()
        rows = dc.heroes(link)
        self.assertEqual(sorted((r["brand"], r["theme"], r["chassis"]) for r in rows), sorted(pics))
        for r in rows:
            data = pics[(r["brand"], r["theme"], r["chassis"])]
            self.assertEqual(r["sha256"], hashlib.sha256(data).hexdigest())
            self.assertEqual(r["size"], len(data))
            self.assertEqual(dc.hero_read(link, r["brand"], r["theme"], r["chassis"]), data)
        st, body = link.call(dc.HERO_READ, struct.pack("<I", 0) + b"bmw/id6l/../etc")
        self.assertEqual(st, dc.BAD_NAME, body)
        st, body = link.call(dc.HERO_READ, struct.pack("<I", 0) + b"bmw/id6l/E90")
        self.assertEqual(st, dc.FAILED, body)
        unpaired = dc.Link(dc.Udp("127.0.0.1", self.port), b"\x01" * 8)
        st, _ = unpaired.request(dc.HEROES, struct.pack("<I", 0), b"\x00" * 32, b"\x00" * 16)
        self.assertEqual(st, dc.UNKNOWN_CLIENT)

    def test_diag_logs_only_with_diag_and_only_listed_files(self):
        self.pair()
        link = self.raw_session()
        st, body = link.call(dc.LOGS, struct.pack("<I", 0))
        self.assertEqual(st, dc.NOT_ALLOWED, body)                       # no Diag app: no logs at all
        nl = os.path.join(self.plugins, "NetLink")
        os.makedirs(nl)
        big = "".join("line %05d\n" % i for i in range(40000))         # 440 KB
        for name, text in (("netlink.log", big), ("wifi.txt", "ssid only\n"), ("cloud.txt", "box=1\nkey=2\n"),
                           ("api_key.txt", "x"), ("lib.so", "x"), ("netlink.conf", "retry=60\n")):
            with open(os.path.join(nl, name), "w") as f:
                f.write(text)
        os.makedirs(os.path.join(nl, "sub.log"))                          # a directory is never served
        diag = os.path.join(self.plugins, "Diag")
        os.makedirs(diag)
        with open(os.path.join(diag, "nbtapp.ini"), "w") as f:
            f.write("title=Diag\n")
        with open(os.path.join(diag, "diag.conf"), "w") as f:
            f.write("root=%s/\nroot=/etc\nroot=%s/../data\n" % (nl, nl))
        with open(os.path.join(diag, "diag.sh"), "w") as f:
            f.write('mkdir -p "$1"; echo "uptime ok" > "$1/snapshot.txt"\n')
        names = {os.path.basename(r["path"]) for r in dc.logs(link)}
        self.assertEqual(names, {"netlink.log", "wifi.txt", "netlink.conf"})
        end = time.time() + 5                                               # diag.sh runs detached
        while time.time() < end and "snapshot.txt" not in names:
            time.sleep(0.2)
            names = {os.path.basename(r["path"]) for r in dc.logs(link)}
        self.assertIn("snapshot.txt", names)
        got = dc.log_read(link, os.path.join(nl, "netlink.log"), limit=64 * 1024, window=4)
        self.assertEqual(got["size"], len(big))
        self.assertTrue(big.endswith(got["text"]))
        self.assertTrue(64 * 1024 <= len(got["text"]) < 64 * 1024 + 1024)
        self.assertEqual(dc.log_read(link, os.path.join(nl, "wifi.txt"))["text"], "ssid only\n")
        for bad in (os.path.join(nl, "cloud.txt"), os.path.join(nl, "../NetLink/wifi.txt"), "/etc/passwd",
                    os.path.join(self.data, "clients.txt")):
            st, body = link.call(dc.LOG_READ, struct.pack("<I", 0) + bad.encode())
            self.assertEqual(st, dc.BAD_NAME, (bad, body))

    def test_engine_logs_sent_by_the_owner(self):
        self.pair()
        link = self.raw_session()
        self.assertEqual(dc.engine_logs(link), [])                          # no Engine Monitor on the car
        logs = os.path.join(os.path.dirname(self.data), "enginemon", "logs")
        send = os.path.join(logs, "send")
        os.makedirs(send)
        name, text = "engine-20261230-101500.csv", "seconds,marker\n" + "1.0,\n" * 3000
        for where, nm in ((send, name), (send, "clients.txt"), (send, "engine-x.csv"), (logs, "engine-20261230-090000.csv")):
            with open(os.path.join(where, nm), "w") as f:
                f.write(text)
        self.assertEqual(dc.engine_logs(link), [{"name": name, "size": len(text)}])
        self.assertEqual(dc.engine_log_read(link, name, window=4).decode(), text)
        for bad in ("clients.txt", "../engine-20261230-090000.csv", "engine-20261230-1015000.csv", ""):
            st, body = link.call(dc.ENGLOG_READ, struct.pack("<I", 0) + bad.encode())
            self.assertEqual(st, dc.BAD_NAME, (bad, body))
        with self.assertRaises(dc.DeckError):
            dc.engine_log_done(link, name, 5)                               # not the whole file: it stays
        self.assertTrue(os.path.exists(os.path.join(send, name)))
        dc.engine_log_done(link, name, len(text))
        dc.engine_log_done(link, name, len(text))                           # repeated after a lost answer
        self.assertEqual(dc.engine_logs(link), [])
        with open(os.path.join(logs, "sent", name)) as f:
            self.assertEqual(f.read(), text)

    def restart_daemon(self, conf):
        """stop the daemon, write state/deck.conf, start it again (the pairing is kept in data/)"""
        self.proc.terminate()
        self.proc.wait(5)
        with open(os.path.join(self.state, "deck.conf"), "w") as f:
            f.write(conf)
        os.unlink(os.path.join(self.state, "screen.txt"))
        self.proc = subprocess.Popen([DAEMON, "serve", "--state", self.state, "--data", self.data,
                                      "--plugins", self.plugins, "--port", str(self.port)],
                                     stdout=self.log, stderr=self.log)
        end = time.time() + 5
        while not self.screen.text() and time.time() < end:
            time.sleep(0.05)

    def test_syncs_share_a_connection_and_survive_its_end(self):
        site = KeepAliveSite(per_connection=5)
        self.addCleanup(site.close)
        self.restart_daemon("cloud_host=127.0.0.1\ncloud_port=%d\n" % site.port)
        end = time.time() + 10
        while len(site.served) < 4 and time.time() < end:
            time.sleep(0.05)
        self.assertGreaterEqual(len(site.served), 4, "a closed connection must be replaced at once")
        self.assertEqual(site.served[:3], [5, 5, 5])
        self.assertLess(sorted(site.gaps)[len(site.gaps) // 2], 0.1, "no pause between two syncs")
        with open(os.path.join(self.state, "deck.log")) as f:
            self.assertNotIn("offline", f.read())

    def test_restart_asks_then_runs_the_command(self):
        self.pair()
        mark = os.path.join(self.tmp, "restarted")
        self.restart_daemon("restart_cmd=echo yes > %s\n" % mark)
        rc, out = self.client("info")
        self.assertIn("can restart", out)
        t, res = self.screen.decide_later(False)
        rc, out = self.client("restart")
        t.join(5)
        self.assertEqual(rc, 1, out)
        self.assertIn("Restart the head unit now?", res["text"])
        time.sleep(4)
        self.assertFalse(os.path.exists(mark), "denied: nothing runs")
        t, res = self.screen.decide_later(True)
        rc, out = self.client("restart")
        t.join(5)
        self.assertEqual(rc, 0, out)
        end = time.time() + 8
        while not os.path.exists(mark) and time.time() < end:
            time.sleep(0.1)
        self.assertTrue(os.path.exists(mark), "approved: the restart command ran")

    def test_queue_ticked_on_screen_then_runs_without_second_approve(self):
        self.pair()
        rc, out = self.client("info")
        self.assertIn("can queue", out)
        a1, b1 = self.make_app("Alpha", "1.0.0"), self.make_app("Beta", "1.0.0")
        link = self.raw_session()
        st, body = link.call(dc.QUEUE, b"install Alpha Alpha App\ninstall Beta\nremove Gone\n", tries=2)
        self.assertEqual(st, dc.OK, body)
        rid = self.screen.pending_id()
        text = self.screen.text()
        self.assertIn("q=3\n1|Install Alpha App\n1|Install Beta\n1|Remove Gone\n", text)
        self.screen.cmd("qtoggle %d 1" % rid)                 # untick Beta
        end = time.time() + 5
        while "0|Install Beta" not in self.screen.text() and time.time() < end:
            time.sleep(0.05)
        self.assertIn("0|Install Beta", self.screen.text())
        self.screen.cmd("approve %d" % rid)
        end = time.time() + 5
        while True:
            st, body = link.call(dc.STATUS, struct.pack("<I", rid), tries=2)
            if st != dc.PENDING or time.time() > end:
                break
            time.sleep(0.1)
        self.assertEqual((st, body), (dc.OK, b"keep 0 2"))
        rc, out = self.client("install", a1)                  # ticked: no second Approve on the screen
        self.assertEqual(rc, 0, out)
        self.assertEqual(self.installed_version("Alpha"), "1.0.0")
        t, res = self.screen.decide_later(False)              # unticked: asks again (denied here)
        rc, out = self.client("install", b1)
        t.join(5)
        self.assertEqual(rc, 1, out)
        self.assertIsNone(self.installed_version("Beta"))
        self.assertIn("Install Beta", res["text"])

    def test_queue_denied_approves_nothing(self):
        self.pair()
        a1 = self.make_app("Alpha", "1.0.0")
        link = self.raw_session()
        st, body = link.call(dc.QUEUE, b"install Alpha\n", tries=2)
        self.assertEqual(st, dc.OK)
        rid = self.screen.pending_id()
        self.screen.cmd("deny %d" % rid)
        end = time.time() + 5
        while True:
            st, body = link.call(dc.STATUS, struct.pack("<I", rid), tries=2)
            if st != dc.PENDING or time.time() > end:
                break
            time.sleep(0.1)
        self.assertEqual(st, dc.DENIED)
        t, res = self.screen.decide_later(False)
        rc, out = self.client("install", a1)
        t.join(5)
        self.assertEqual(rc, 1, out)
        self.assertIsNone(self.installed_version("Alpha"))
        st, body = self.raw_session().call(dc.QUEUE, b"explode Alpha\n", tries=2)   # new session after install
        self.assertEqual(st, dc.BAD_REQUEST)

    def _fake_release(self, launcher, tamper=False):
        """an NBTRLS3-shaped release: header, manifest, signature bytes, the launcher first, one more component"""
        other = b"gui bytes"
        sha = hashlib.sha256(b"not the launcher" if tamper else launcher).hexdigest()
        man = ("version=0.40.1\nsequence=40001\nplatform=qnx65-armv7\ncompat=nbt-evo-dev\nlauncher_size=%d\n"
               "launcher_sha256=%s\ngui_size=%d\ngui_sha256=%s\n" % (len(launcher), sha, len(other),
                                                                     hashlib.sha256(other).hexdigest())).encode()
        sig = b"S" * 384
        return b"NBTRLS3\n" + struct.pack(">II", len(man), len(sig)) + man + sig + launcher + other

    def _nbtf_launchers(self, root):
        """fake NBT Manager launchers (shell): bootstrap installs the provisioning one into root/manager"""
        prov = ("#!/bin/sh\n[ \"$1\" = --provision-app ] || exit 2\ncat > %s/provision.stdin\n"
                "echo \"$@\" > %s/provision.args\nmkdir -p %s/apps/$2 %s/state/$2\n"
                "echo version=1.0.1 > %s/state/$2/installed\n"
                "echo PROVISIONED\n" % (self.tmp, self.tmp, root, root, root))
        with open(os.path.join(self.tmp, "prov.sh"), "w") as f:
            f.write(prov)
        boot = ("#!/bin/sh\n[ \"$1\" = --bootstrap-manager ] || exit 2\ncat > %s/bootstrap.stdin\n"
                "echo \"$@\" > %s/bootstrap.args\nmkdir -p %s/manager\ncp %s/prov.sh %s/manager/nbt-manager-launcher\n"
                "chmod 755 %s/manager/nbt-manager-launcher\necho checking...\necho INSTALLED\n"
                % (self.tmp, self.tmp, root, self.tmp, root, root))
        return boot.encode()

    def _send_nbtf(self, blob, name, approve=True):
        path = os.path.join(self.tmp, name + ".ndknbt")
        with open(path, "wb") as f:
            f.write(blob)
        t, res = self.screen.decide_later(approve)
        rc, out = self.client("install", path)
        t.join(5)
        self.assertNotIn("error", res)
        return rc, out, res.get("text", "")

    def test_nbtf_manager_then_app_through_their_launcher(self):
        self.pair()
        root = os.path.join(self.tmp, "nbtm")
        self.restart_daemon("nbtf_root=%s\n" % root)
        key = b"-----BEGIN PUBLIC KEY-----\nfake\n-----END PUBLIC KEY-----\n"
        app = b"NBTPKG app bytes" * 100
        # an application before NBT Manager: refused, nothing run
        rc, out, _ = self._send_nbtf(dc.pack_nbtf(dc.NBTF_APP, "drive-view", "1.0.1", "nbt_6.5_armv7", key, app),
                                     "drive-view")
        self.assertEqual(rc, 1)
        self.assertIn("install NBT Manager first", out)
        # a release whose launcher does not match its manifest: refused before anything runs
        boot = self._nbtf_launchers(root)
        bad = dc.pack_nbtf(dc.NBTF_MANAGER, "manager", "0.40.1", "nbt-evo-dev", key, self._fake_release(boot, True))
        rc, out, _ = self._send_nbtf(bad, "manager")
        self.assertEqual(rc, 1)
        self.assertIn("does not match the release manifest", out)
        self.assertFalse(os.path.exists(os.path.join(self.tmp, "bootstrap.args")))
        # NBT Manager: the launcher from the release runs with key + release on stdin
        rel = self._fake_release(boot)
        rc, out, screen = self._send_nbtf(dc.pack_nbtf(dc.NBTF_MANAGER, "manager", "0.40.1", "nbt-evo-dev", key, rel),
                                          "manager")
        self.assertEqual(rc, 0, out)
        self.assertIn("Install NBT Manager (NBTFoundry)", screen)
        self.assertIn("Installed NBT Manager 0.40.1", out)
        args = open(os.path.join(self.tmp, "bootstrap.args")).read().split()
        self.assertEqual(args, ["--bootstrap-manager", str(len(key)), str(len(rel)), "nbt-evo-dev",
                                hashlib.sha256(rel).hexdigest()])
        self.assertEqual(open(os.path.join(self.tmp, "bootstrap.stdin"), "rb").read(), key + rel)
        # then the application, with the installed launcher
        rc, out, screen = self._send_nbtf(dc.pack_nbtf(dc.NBTF_APP, "drive-view", "1.0.1", "nbt_6.5_armv7", key, app),
                                          "drive-view")
        self.assertEqual(rc, 0, out)
        args = open(os.path.join(self.tmp, "provision.args")).read().split()
        self.assertEqual(args, ["--provision-app", "drive-view", "nbt_6.5_armv7", str(len(key)), str(len(app)),
                                hashlib.sha256(app).hexdigest()])
        self.assertEqual(open(os.path.join(self.tmp, "provision.stdin"), "rb").read(), key + app)
        rc, out = self.client("info")
        self.assertIn("nbtf manager\n", out)
        self.assertIn("nbtf app drive-view 1.0.1\n", out)
        self.assertFalse(os.path.exists(os.path.join(self.data, "nbtf")), "staging removed")

    def test_unpair_and_forget(self):
        self.pair()
        rc, out = self.client("unpair")
        self.assertEqual(rc, 0, out)
        rc, out = self.client("info")
        self.assertIn("not paired", out)
        self.pair()
        self.screen.cmd("forget")
        time.sleep(0.5)
        link = dc.Link(dc.Udp("127.0.0.1", self.port), dc.device_for("127.0.0.1", self.port)[0])
        st, _ = link.request(dc.HELLO)
        self.assertEqual(st, dc.UNKNOWN_CLIENT)

    def test_slip_roundtrip(self):
        dec = dc.SlipDecoder()
        data = bytes(range(256)) * 3 + b"\xc0\xdb\xc0"
        frames = dec.feed(b"boot noise" + dc.slip_encode(b"D", data)[:100])
        frames += dec.feed(dc.slip_encode(b"D", data)[100:] + dc.slip_encode(b"C", b"status"))
        self.assertEqual(frames[-2:], [b"D" + data, b"Cstatus"])

    def test_install_through_serial_relay(self):
        """paired over Wi-Fi, then status + install + info through the USB relay with the same key"""
        self.pair()
        relay = FakeRelay(self.port)
        try:
            rc, out = self.client("--serial", relay.path, "relay-status")
            self.assertEqual(rc, 0, out)
            self.assertIn("wifi=up", out)
            app = self.make_app("TestApp", "2.0", os.urandom(30000))
            t, res = self.screen.decide_later(True)
            rc, out = self.client("--serial", relay.path, "install", app)
            t.join(5)
            self.assertEqual(rc, 0, out)
            self.assertEqual(self.installed_version("TestApp"), "2.0")
            self.assertEqual(open(os.path.join(self.plugins, "TestApp", "TestApp"), "rb").read(),
                             open(os.path.join(app, "TestApp"), "rb").read())
            self.assertGreater(relay.counts["tx"], 30)
            rc, out = self.client("--serial", relay.path, "info")
            self.assertEqual(rc, 0, out)
            self.assertIn("TestApp", out)
        finally:
            relay.close()

    def test_pairing_survives_restart(self):
        self.pair()
        self.proc.terminate()
        self.proc.wait(5)
        self.proc = subprocess.Popen([DAEMON, "serve", "--state", self.state, "--data", self.data,
                                      "--plugins", self.plugins, "--port", str(self.port)],
                                     stdout=self.log, stderr=self.log)
        time.sleep(0.5)
        rc, out = self.client("info")
        self.assertEqual(rc, 0, out)
        self.assertRegex(out, r"deck \d+\.\d+\.\d+")


class AddAppsScreen(unittest.TestCase):
    """the Add apps renderer's drawing (build/addapps_preview) and the generated icon table"""

    MODEL = ("account\towner\napp\tDeck\tApp Installer\tapps\t1.6.0\t1.6.0\napp\tWeather\tWeather\tforecast\t-\t0.4.1\n"
             "app\tzeta\tZeta\tsomeone else's\t1.0\t1.1\nview\tlist\nsel\t1\nbutton\t0\nprogress\t-1\nrestart\t1\n")

    def setUp(self):
        if not os.path.exists(os.path.join(DECK, "build", "addapps_preview")):
            self.skipTest("build first: ./build.sh")

    def draw(self, model):
        """the PNG bytes of one model"""
        with tempfile.TemporaryDirectory() as tmp:
            src, out = os.path.join(tmp, "m.txt"), os.path.join(tmp, "o.png")
            with open(src, "w") as f:
                f.write(model)
            subprocess.run([os.path.join(DECK, "build", "addapps_preview"), src, out], check=True)
            with open(out, "rb") as f:
                return f.read()

    def test_grid_by_default_list_on_request(self):
        grid, listed = self.draw(self.MODEL), self.draw(self.MODEL + "layout\tlist\n")
        self.assertTrue(grid.startswith(b"\x89PNG") and listed.startswith(b"\x89PNG"))
        self.assertNotEqual(grid, listed)
        self.assertEqual(self.draw(self.MODEL + "layout\tgrid\n"), grid)

    def test_attention_badge_and_reason(self):
        """The reason only changes the card. The count changes the update badge in the grid."""
        base = "account\towner\napp\tWeather\tWeather\tforecast\t1.0\t1.1\t0\t0"
        grid = "\nmode\tapps\nview\tlist\nsel\t1\n"
        card = grid.replace("list", "card")
        first = base + "\t99\tSetup"
        second = base + "\t99\tCheck permissions"
        self.assertNotEqual(self.draw(base + grid), self.draw(first + grid))
        self.assertEqual(self.draw(first + grid), self.draw(second + grid))
        self.assertNotEqual(self.draw(first + card), self.draw(second + card))

    def test_icon_table_matches_the_site(self):
        sys.path.insert(0, os.path.join(DECK, "tools"))
        import gen_icons
        with open(gen_icons.DEFAULT_JS, encoding="utf-8") as f:
            apps = gen_icons.read_apps(f.read())
        with open(os.path.join(DECK, "src", "aa_icons.h"), encoding="utf-8") as f:
            header = f.read()
        self.assertEqual(header, gen_icons.render(gen_icons.keep_numbers(apps + gen_icons.EXTRA, header)),
                         "src/aa_icons.h is stale: run python3 tools/gen_icons.py")
        with open(os.path.join(DECK, "res", "store-icons.js"), encoding="utf-8") as f:
            self.assertEqual(f.read(), gen_icons.render_page(apps), "res/store-icons.js is stale: the same tool")

    def test_new_icon_goes_to_the_end_of_the_table(self):
        """An icon's place is its ImageID: Apps and App Installer of different releases share the numbers."""
        sys.path.insert(0, os.path.join(DECK, "tools"))
        import gen_icons
        header = '    {"Deck", 0x1, 0x2, X},\n    {"_store", 0x1, 0x2, X},\n'
        icons = [("Deck",), ("NewApp",), ("_store",)]
        self.assertEqual(gen_icons.keep_numbers(icons, header), [("Deck",), ("_store",), ("NewApp",)])


if __name__ == "__main__":
    unittest.main()
