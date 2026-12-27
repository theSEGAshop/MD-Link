#!/bin/sh
# builds out/rom.bin with SGDK 2.11 (GDK=its folder) and m68k-elf-gcc on the PATH; pads and checksums it
set -e
cd "$(dirname "$0")"; : "${GDK:?set GDK to the SGDK folder}"
python3 tools/gen_art.py
make -f "$GDK/makefile.gen" GDK="$GDK" LIBGCC="$GDK/lib/libgcc.a" EXTRA_FLAGS=-DNP_LINKDBG release
python3 tools/pad_rom.py out/rom.bin md-link-test.bin
