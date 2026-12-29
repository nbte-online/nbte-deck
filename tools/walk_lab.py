#!/usr/bin/env python3
"""walk_lab.py - what tools/press_check.py needs in the emulator to walk App Installer.

  walk_lab.py setup       an older version number in Apps, so its card offers an update
  walk_lab.py remove      the right number again
  walk_lab.py install     a paired device sends HeroSwap and waits for the answer on the screen
  walk_lab.py transfer    a paired device sends the first part of HeroSwap and then nothing more
  walk_lab.py queue       a paired device asks for a queue of eight installs; nothing is sent after it
  walk_lab.py note        an app shows a notification

The requests are the real ones of installer/deck_client.py, from this computer (deck_client.py pair, once).
"""
import argparse
import hashlib
import os
import struct
import sys
import time

APP = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ROOT = os.path.dirname(os.path.dirname(APP))
sys.path[:0] = [os.path.join(APP, "vendor"), os.path.join(ROOT, "installer")]
import deck_client  # noqa: E402
from nbte.emu import guest  # noqa: E402

UNIT = argparse.Namespace(host="127.0.0.1", port=50020, src=os.path.join(ROOT, "packages", "HeroSwap"), name=None,
                          version=None)
APPS_VERSION = "/var/opt/hmi/data/ID5/Plugins/Apps/version.txt"
NOTE = "/dev/shmem/nbte/notify/Weather.txt"
HOLD_S = 120                # longer than the walk needs from the transfer to Cancel


def apps_version(number):
    """Writes the version App Installer reads for Apps."""
    guest.ssh("echo %s > %s" % (number, APPS_VERSION), capture=True)


def setup():
    """Apps one version behind the catalog."""
    apps_version("0.0.1")


def remove():
    """The version that is really there."""
    with open(os.path.join(ROOT, "packages", "Apps", "version.txt"), encoding="utf-8") as source:
        apps_version(source.read().strip())
    guest.ssh("rm -f %s" % NOTE, capture=True)


def install():
    """A whole package; ends when the person at the screen has answered."""
    try:
        deck_client.cmd_install(UNIT)
    except deck_client.DeckError as answer:     # Deny is one of the answers the walk gives
        print(answer)


def transfer():
    """The first part of a package, then silence, as from a phone that went out of range."""
    name, _, blob, _ = deck_client.pack(UNIT.src)
    link = deck_client.session(UNIT)
    link.call(deck_client.BEGIN, struct.pack("<I", len(blob)) + hashlib.sha256(blob).digest() + name.encode())
    for offset in range(0, len(blob) // 2, deck_client.CHUNK):
        link.call(deck_client.DATA, struct.pack("<I", offset) + blob[offset:offset + deck_client.CHUNK])
    time.sleep(HOLD_S)


def queue():
    """Eight rows, as many as the screen has."""
    rows = "".join("install Lab%d Lab %d\n" % (number, number) for number in range(1, 9))
    deck_client.session(UNIT).call(deck_client.QUEUE, rows.encode())


def note():
    """A notification of Weather (sdk/nbte/c/nbte_notify.h)."""
    number = int(time.time()) % 999999999 + 1       # new on every run, within what the header takes
    guest.ssh("mkdir -p %s; { echo %d; echo 'Lab: a note'; } > %s" % (os.path.dirname(NOTE), number, NOTE),
              capture=True)


COMMANDS = {command.__name__: command for command in (setup, remove, install, transfer, queue, note)}

if __name__ == "__main__":
    if len(sys.argv) != 2 or sys.argv[1] not in COMMANDS:
        sys.exit(__doc__)
    COMMANDS[sys.argv[1]]()
