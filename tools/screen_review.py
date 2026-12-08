#!/usr/bin/env python3
"""screen_review - the App Installer (Deck) screen in the emulator on one picture: idle, then pairing open.

Emulator only. The screen is reached through the menus (the app has no idle poll to open it itself), so the path
below is by position: English HMI and the plugin set of this repository. No device is paired or forgotten.

  screen_review.py                 the sheet in work/deck-screen.png
  screen_review.py --out FILE.png
  screen_review.py --check GOLDEN.png   compare with an earlier sheet; exit status 1 and the new one in work/
"""
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(os.path.dirname(HERE)))
sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "vendor"))

from nbte.emu import screens                                                # noqa: E402

APP_INSTALLER = ("m", 4, 5, 0)             # main menu > My Vehicle > Apps > App Installer
PAGES = [
    ("idle", APP_INSTALLER, (screens.TOP,)),
    ("lower half", None, ("wheel:down", "wheel:down", "wheel:down", "wheel:down")),
]

if __name__ == "__main__":
    screens.menu_review_main(sys.argv[1:], PAGES, "deck-screen", os.path.join(ROOT, "work"))
