#!/bin/sh
# install.sh DEST - copies MD-Link's adapter code into DEST (a game's adapter folder), for the game's builds.
# The games never commit these copies (their .gitignore lists them): MD-Link is the only place they live.
set -e
SRC=$(cd "$(dirname "$0")/.." && pwd)
DEST=${1:?usage: install.sh DEST}
mkdir -p "$DEST"
for f in bridge.c bridge.h chan.c chan.h npl_sec.c npl_sec.h npl_ota.c npl_ota.h linetest.c linetest.h npsm.c npsm.h npsm_proto.h lsn.c lsn.h p2p.c p2p.h; do
  cp "$SRC/$f" "$DEST/$f"
done
for d in link pico radio wiring firmware; do
  rm -rf "$DEST/$d"; cp -R "$SRC/$d" "$DEST/$d"
done
echo "MD-Link $(git -C "$SRC" rev-parse --short HEAD 2>/dev/null || echo '?') -> $DEST"
