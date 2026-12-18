#!/bin/sh
# macOS only: runs the real app logic, library scan and cover pipeline against a made-up library,
# with a CoreGraphics renderer and a simulated audio player, and writes screenshots of both
# screens (as held: artwork left, menu right) to tests/out/shots/*.png.
set -e
cd "$(dirname "$0")/.."
mkdir -p tests/out
cc -fobjc-arc -g -fsanitize=address,undefined -Wall -Wno-unused-value \
   -DAPP_DIR='"tests/out/data"' -DBOOKS_DIR='"tests/out/audiobooks"' \
   tests/preview.m source/app.c source/ui.c source/util.c source/store.c source/art.c source/plat.c source/stretch.c \
   -framework Cocoa -framework CoreText -lpthread -o tests/out/preview_bin
./tests/out/preview_bin "$@"
