#!/usr/bin/env bash
# Build Deck ("App Installer"): the QNX daemon (deck-qnx), the HMI screen plugin (libDeck.so -> Deck), stage the
# plugin folder; addapps-qnx is the "Add apps" renderer (T42), keyboard-qnx reads a USB keyboard (NBT-143).
# Host builds for tests: build/deck-host (daemon), build/crypto_host (test vectors), build/aa_ctl_host (Add apps
# state), build/speller_key_host (keyboard keys), build/addapps_preview (the Add apps screen into a PNG).
#   ./build.sh [OUT_DIR]      default OUT_DIR ../../packages/Deck
#   python3 tests/test_deck.py -v
set -euo pipefail
cd "$(dirname "$0")"
source vendor/nbte/c/qnx-build.sh
mkdir -p build
qnx_exe build/deck-qnx src/deck.c src/aa_ctl.c src/aa_home.c src/aa_lang.c src/aa_model.c src/aa_procs.c src/ndk_crypto.c \
    vendor/netlink/nl_core.c
qnx_exe build/addapps-qnx src/addapps.c src/aa_ui.c src/aa_model.c src/aa_lang.c vendor/nbte/c/nbte_screen.c \
    vendor/nbte/c/nbte_ttf.c vendor/nbte/c/nbte_draw.c vendor/nbte/c/nbte_overlay.c vendor/nbte/c/nbte_touch.c
qnx_exe build/keyboard-qnx src/keyboard.c vendor/nbte/c/nbte_keyboard.c vendor/nbte/c/nbte_keys.c
HOSTCC=(cc -std=c11 -D_DEFAULT_SOURCE -D_DARWIN_C_SOURCE -Wall -Wextra -Werror -I vendor/nbte/c -I src)
"${HOSTCC[@]}" src/deck.c src/aa_ctl.c src/aa_home.c src/aa_lang.c src/aa_model.c src/aa_procs.c src/ndk_crypto.c \
    vendor/netlink/nl_core.c -o build/deck-host
"${HOSTCC[@]}" tests/addapps_preview.c src/aa_ui.c src/aa_model.c src/aa_lang.c vendor/nbte/c/nbte_ttf.c \
    vendor/nbte/c/nbte_draw.c -o build/addapps_preview
"${HOSTCC[@]}" tests/aa_images.c src/aa_ui.c src/aa_model.c src/aa_lang.c vendor/nbte/c/nbte_ttf.c \
    vendor/nbte/c/nbte_draw.c -o build/aa_images
"${HOSTCC[@]}" tests/crypto_host.c src/ndk_crypto.c -o build/crypto_host
"${HOSTCC[@]}" tests/speller_key_host.c -o build/speller_key_host
build/speller_key_host > /dev/null
build/crypto_host > /dev/null || { build/crypto_host; echo "crypto test vectors FAILED"; exit 1; }
"${HOSTCC[@]}" tests/aa_ctl_host.c src/aa_ctl.c src/aa_home.c src/aa_ui.c src/aa_model.c src/aa_lang.c \
    src/aa_procs.c vendor/nbte/c/nbte_ttf.c vendor/nbte/c/nbte_draw.c -o build/aa_ctl_host
build/aa_ctl_host > /dev/null || { build/aa_ctl_host; echo "Add apps state test FAILED"; exit 1; }
echo "built build/deck-host, build/crypto_host (test vectors ok)"
vendor/hudsend/build.sh > /dev/null
OUT=${1:-../../packages/Deck}
qnx_plugin build/Deck libDeck.so src/deck_app.cpp
mkdir -p "$OUT"
cp res/deck.conf "$OUT/deck.defaults.conf"
python3 res/make_texts.py build >/dev/null
python3 res/make_images.py build >/dev/null
if ! [[ build -ef "$OUT" ]]; then
    cp build/Deck build/deck-qnx build/addapps-qnx build/keyboard-qnx \
       build/Deck_ALL_Texts.zip build/Deck_ALL_Images.zip "$OUT/"
fi
cp vendor/hudsend/build/hudsend res/Deck.xml res/Deck.manifest res/nbtapp.ini res/store.html res/store.css res/store.js res/store-icons.js "$OUT/"
sed -n 's/^#define DECK_VERSION "\(.*\)"/\1/p' src/deck.c > "$OUT/version.txt"
chmod 755 "$OUT/Deck" "$OUT/deck-qnx" "$OUT/addapps-qnx" "$OUT/keyboard-qnx" "$OUT/hudsend"
echo "staged in $OUT"
