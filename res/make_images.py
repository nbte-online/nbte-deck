#!/usr/bin/env python3
"""Build Deck_ALL_Images.zip (Deck.manifest ImageDBFile): the site's app icons as <ImageID>.png for the native
Add apps lists (addapps_view=native). The pictures come from build/aa_images (tests/aa_images.c), which draws them
from src/aa_icons.h exactly as the Add apps renderer does; ImageID = index in AA_ICONS + 1 (aa_icon_image).
In the monorepo the same icons go to ../apps-menu/res/app_icons.zip too: the Apps plugin shows the window in its own
lists and needs them in its own ImageDB at the same ids (its public repository builds from that copy).
The "App Installer" row in ConnectedDrive gets its icon as Weather's: ENTRY_ICON, drawn by nbte.lineicon.
Usage: python3 res/make_images.py [builddir]   (default: build/; build/aa_images must exist)
"""
import os
import shutil
import subprocess
import sys
import tempfile
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "vendor"))   # the nbte package (vendor/nbte -> sdk/nbte)
from nbte import lineicon  # noqa: E402

ENTRY_ICON = 59001          # imageIdModel 2499 in Deck.xml: past the site icons (ImageID = index in AA_ICONS + 1)
SWAP_RB = True              # the plugin image path shows red and blue exchanged (white icon: no visible change)


def main():
    """Draw the icons and write the archive."""
    build = sys.argv[1] if len(sys.argv) > 1 else os.path.join(HERE, "..", "build")
    path = os.path.join(build, "Deck_ALL_Images.zip")
    with tempfile.TemporaryDirectory() as folder:
        subprocess.run([os.path.join(build, "aa_images"), folder], check=True, stdout=subprocess.DEVNULL)
        names = sorted(os.listdir(folder), key=lambda name: int(name.split(".")[0]))
        with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED) as archive:
            for name in names:
                archive.write(os.path.join(folder, name), name)
            archive.writestr("%d.png" % ENTRY_ICON, lineicon.icon_png("installer", swap_rb=SWAP_RB))
    apps_copy = os.path.join(HERE, "..", "..", "apps-menu", "res", "app_icons.zip")
    if os.path.isdir(os.path.dirname(apps_copy)) and not same_icons(path, apps_copy):
        shutil.copyfile(path, apps_copy)
        print("updated %s" % apps_copy)
    print("wrote %s (%d icons)" % (path, len(names)))


def same_icons(first, second):
    """True when both archives hold the same pictures under the same names (the zip's own dates aside)."""
    if not os.path.exists(second):
        return False
    with zipfile.ZipFile(first) as a, zipfile.ZipFile(second) as b:
        return sorted((i.filename, i.CRC) for i in a.infolist()) == sorted((i.filename, i.CRC) for i in b.infolist())


if __name__ == "__main__":
    main()
