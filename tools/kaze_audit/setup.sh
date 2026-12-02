#!/usr/bin/env bash
# Sets up build/decomp for the Kaze audit tools (docs/hack-notes.md, "Kaze's changes to vanilla gameplay"):
# the SM64 decomp, IDO 5.3 built from its static recompiler, the decomp's game and engine C compiled with
# -O2 the way Kaze built his hack, and Kaze's code disassembled. Docker under Colima only sees the home
# folder, so everything lives in the repo's (ignored) build/decomp. Needs the libdragon-sdk image.
set -euo pipefail
cd "$(dirname "$0")/../.."
root=$PWD
dir=build/decomp
run() { docker run --rm -v "$root/$dir":/d -w /d libdragon-sdk:latest sh -c "$1"; }

[[ -d $dir/.git ]] || git clone --depth 1 https://github.com/n64decomp/sm64.git "$dir"
[[ -x $dir/tools/ido-static-recomp/build/out/cc ]] || run 'make -C tools ido-static-recomp -j8'
[[ -x $dir/tools/textconv ]] || run 'make -s -C tools textconv'

# ingame_menu.c needs the generated text headers.
run 'mkdir -p build/us/include o2/game o2/engine kaze &&
  cpp -P -Wno-trigraphs -D_LANGUAGE_ASSEMBLY -Iinclude -Ibuild/us -Ibuild/us/include -Isrc -I. -DVERSION_US=1 \
      -DF3D_OLD=1 -D_FINALROM=1 -DBUILD_DIR=build/us -o build/us/charmap.txt charmap.txt &&
  tools/textconv build/us/charmap.txt include/text_strings.h.in build/us/include/text_strings.h &&
  tools/textconv charmap_menu.txt include/text_menu_strings.h.in build/us/include/text_menu_strings.h'

# The decomp's flags for IDO, at -O2.
run 'for f in src/game/*.c src/engine/*.c; do d=$(basename $(dirname $f)); n=$(basename $f .c);
  tools/ido-static-recomp/build/out/cc -c -G 0 -O2 -nostdinc -DTARGET_N64 -D_LANGUAGE_C -mips2 -Iinclude \
    -Iinclude/libc -Ibuild/us -Ibuild/us/include -Isrc -I. -DVERSION_US=1 -DF3D_OLD=1 -D_FINALROM=1 \
    -non_shared -Wab,-r4300_mul -Xcpluscomm -Xfullwarn -signed -32 -o o2/$d/$n.o $f &&
  mips64-elf-objdump -dr --no-show-raw-insn o2/$d/$n.o > o2/$d/$n.dis &&
  mips64-elf-objdump -s o2/$d/$n.o > o2/$d/$n.hex; done'

# Kaze's main and engine segments, as the game loads them.
python3 - "$root/baserom.z64" "$dir/kaze" <<'PY'
import sys
rom = open(sys.argv[1], 'rb').read()
open(sys.argv[2] + '/main.bin', 'wb').write(rom[0x1000:0xD2780])
open(sys.argv[2] + '/engine.bin', 'wb').write(rom[0xD2780:0xE2C10])
PY
run 'mips64-elf-objdump -D -b binary -m mips:4300 -EB --adjust-vma=0x80151000 --no-show-raw-insn kaze/main.bin > kaze/main.dis &&
  mips64-elf-objdump -D -b binary -m mips:4300 -EB --adjust-vma=0x80283800 --no-show-raw-insn kaze/engine.bin > kaze/engine.dis'

cd "$dir"
python3 "$root/tools/kaze_audit/symbols.py" . > /dev/null
echo "build/decomp ready: python3 tools/kaze_audit/o2diff.py build/decomp [--semantic] [--functions a,b]"
