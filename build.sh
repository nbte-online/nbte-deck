#!/usr/bin/env bash
# Build Deck ("App Installer"): the QNX daemon (deck-qnx), the HMI screen plugin (libDeck.so -> Deck), stage the
# plugin folder. Host builds for tests: build/deck-host (daemon), build/crypto_host (test vectors).
#   ./build.sh [OUT_DIR]      default OUT_DIR ../../packages/Deck
#   python3 tests/test_deck.py -v
set -euo pipefail
cd "$(dirname "$0")"
source vendor/nbte/c/qnx-build.sh
mkdir -p build
qnx_exe build/deck-qnx src/deck.c src/ndk_crypto.c vendor/netlink/nl_core.c
HOSTCC=(cc -std=c11 -D_DEFAULT_SOURCE -D_DARWIN_C_SOURCE -Wall -Wextra -Werror -I vendor/nbte/c -I src)
"${HOSTCC[@]}" src/deck.c src/ndk_crypto.c vendor/netlink/nl_core.c -o build/deck-host
"${HOSTCC[@]}" tests/crypto_host.c src/ndk_crypto.c -o build/crypto_host
build/crypto_host > /dev/null || { build/crypto_host; echo "crypto test vectors FAILED"; exit 1; }
echo "built build/deck-host, build/crypto_host (test vectors ok)"
OUT=${1:-../../packages/Deck}
qnx_plugin build/Deck libDeck.so src/deck_app.cpp
mkdir -p "$OUT"
cp build/Deck build/deck-qnx res/Deck.xml res/Deck.manifest res/nbtapp.ini res/deck.conf "$OUT/"
sed -n 's/^#define DECK_VERSION "\(.*\)"/\1/p' src/deck.c > "$OUT/version.txt"
chmod 755 "$OUT/Deck" "$OUT/deck-qnx"
echo "staged in $OUT"
