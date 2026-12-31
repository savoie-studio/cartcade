#!/usr/bin/env bash
# Builds every core and runs every test. Exits nonzero on any failure.
#
# The groups of tests run side by side and all finish, even after a failure;
# each one's output is shown whole, in a fixed order.
#
#   tests/run_all.sh [--gb-roms <folder>] [--gba-roms <folder>] [--nes-roms <folder>]
#
# The Game Boy checks that need test ROMs run only when the unpacked
# game-boy-test-roms collection is available (by default
# ../test-roms/gb/extracted; https://github.com/c-sp/game-boy-test-roms).
# The GBA ones need jsmolka's gba-tests (by default ../test-roms/gba/src;
# https://github.com/jsmolka/gba-tests), and the NES ones nes-test-roms
# (../test-roms/nes/extracted; https://github.com/christopherpow/nes-test-roms).
# The SNES and GBA timing programs are looked for in ../test-roms/snes and
# ../test-roms/gba (see snes_test_roms.mjs and gba_timing_roms.mjs).
set -euo pipefail
cd "$(dirname "$0")/.."

GBROMS=../test-roms/gb/extracted
GBAROMS=../test-roms/gba/src
NESROMS=../test-roms/nes/extracted
while [ $# -gt 0 ]; do
  case "$1" in
    --gb-roms) GBROMS=$2; shift 2 ;;
    --gba-roms) GBAROMS=$2; shift 2 ;;
    --nes-roms) NESROMS=$2; shift 2 ;;
    *) echo "unknown option $1" >&2; exit 2 ;;
  esac
done

# Node 26 can hang while exiting if one of its background compilers is waiting
# for a garbage collection, so every test compiles on its main thread.
node() { command node --no-concurrent-recompilation --no-concurrent-sparkplug "$@"; }

# Each group of tests has its own folder here, $ROMS inside the group.
WORK=$(mktemp -d)

# Ends a program and everything it started, so stopping this script leaves no
# test or browser behind.
end_tree() {
  local child
  for child in $(pgrep -P "$1"); do end_tree "$child"; done
  kill "$1" 2>/dev/null || true
}
NAMES=(); PIDS=()
clean_up() {
  local pid
  for pid in ${PIDS[@]+"${PIDS[@]}"}; do [ -z "$pid" ] || end_tree "$pid"; done
  rm -rf "$WORK"
}
trap clean_up EXIT
trap 'exit 130' INT TERM

# in_parts <parts> <test> [options]: runs a test's shares side by side.
in_parts() {
  local n=$1 i pid bad=0 pids=(); shift
  for ((i = 0; i < n; i++)); do node "$@" --share=$i/$n > "$ROMS/part$i.log" 2>&1 & pids+=($!); done
  for pid in "${pids[@]}"; do wait "$pid" || bad=1; done
  for ((i = 0; i < n; i++)); do cat "$ROMS/part$i.log"; done
  return $bad
}

# Controller input, and the sound path on its way out.
sound() {
  echo "== Version"
  node tests/version.mjs
  echo "== Controller input"
  node tests/input.mjs
  echo "== Sound output"
  node tests/audio.mjs
  node tests/sound.mjs
}

# The made-up system the player itself is tested with.
test_system() {
  echo "== Test system: core contract"
  node tests/core_contract.mjs player/cores/test.wasm | tail -1
  echo "== Test system: core contract with its optional BIOS"
  printf 'TBIO test BIOS for MULTI_EMU checks' > "$ROMS/test.bios"
  node tests/core_contract.mjs player/cores/test.wasm --bios "$ROMS/test.bios" | tail -1
  node tests/bios_load.mjs player/cores/test.wasm
}

# The NES core, and what the player keeps, on made-up cartridges.
nes_contract() {
  echo "== NES: save-state coverage"
  python3 tests/nes_state_coverage.py

  echo
  echo "== NES: core contract on synthetic cartridges"
  node tests/nes_synthetic_roms.mjs "$ROMS" >/dev/null
  for rom in "$ROMS"/*.nes; do
    printf '%-22s ' "$(basename "$rom" .nes)"
    node tests/core_contract.mjs player/cores/nes.wasm "$rom" | tail -1
  done
  echo
  echo "== NES: Famicom Disk System"
  node tests/disk_system.mjs "$ROMS"
  node tests/core_contract.mjs player/cores/nes.wasm "$ROMS/made.fds" \
    --bios "$ROMS/made.bios" | tail -1

  echo
  echo "== Player: save states tagged with their game"
  node tests/state_tag.mjs player/cores/test.wasm
  node tests/state_tag.mjs player/cores/nes.wasm "$ROMS/synthetic-mmc1.nes"

  echo "== Player: quicker controls"
  in_parts 6 tests/run_ahead.mjs

  echo "== Player: ZIP reader"
  node tests/rom_zip.mjs
  node tests/library_scan.mjs
  python3 tests/box_art.py
  node tests/backup.mjs
  node tests/clock.mjs
  node tests/accessories.mjs
  node tests/features.mjs
  node tests/own.mjs
  node tests/capture.mjs
  node tests/cartridges.mjs

  echo "== Cheats: codes, value search, NES core"
  node tests/cheats.mjs player/cores/nes.wasm "$ROMS/synthetic-mmc1.nes"
}

# The player in a real browser, muted and without controllers.
browser() {
  echo "== Player: in a browser (skipped without Chrome)"
  node tests/input_taps.mjs
  node tests/screen.mjs
  node tests/player_e2e.mjs
}

# The NES against public test programs and measured timing.
nes_programs() {
  echo "== NES: serial EEPROM (Bandai X24C01)"
  node tests/nes_eeprom.mjs player/cores/nes.wasm | tail -1

  echo
  echo "== NES: cartridges that hold several games, and the Namco 163's loudness"
  node tests/nes_boards.mjs player/cores/nes.wasm

  echo
  echo "== NES: timing"
  node tests/nes_timing.mjs
  echo
  if [ -d "$NESROMS" ]; then
    echo "== NES: public test programs (known failures shown)"
    in_parts 8 tests/nes_test_roms.mjs "$NESROMS" --quiet
  else
    echo "== NES: public test programs skipped (no folder at $NESROMS)"
  fi
}

# Game Boy, Game Boy Color and Super Game Boy.
game_boy() {
  echo "== Game Boy: save-state coverage"
  python3 tests/gb_state_coverage.py

  echo
  echo "== Game Boy Color: copies to the picture memory"
  node tests/gb_copy.mjs

  echo
  if [ -d "$GBROMS" ]; then
    echo "== Game Boy: core contract"
    for rom in blargg/cpu_instrs/cpu_instrs.gb cgb-acid2/cgb-acid2.gbc \
               mooneye-test-suite/emulator-only/mbc1/ram_256kb.gb rtc3test/rtc3test.gb \
               mooneye-test-suite/emulator-only/mbc2/ram.gb; do
      printf '%-58s ' "$rom"
      node tests/core_contract.mjs player/cores/gb.wasm "$GBROMS/$rom" | tail -1
    done
    echo
    echo "== Game Boy: cheats"
    node tests/cheats.mjs player/cores/gb.wasm \
      "$GBROMS/mooneye-test-suite/emulator-only/mbc1/ram_256kb.gb" \
      player/cores/gb.wasm "$GBROMS/cgb-acid2/cgb-acid2.gbc" | tail -n +2
    echo
    echo "== Game Boy: consoles and boot files"
    node tests/gb_models.mjs "$GBROMS" --boot ../BIOS
    echo
    echo "== Game Boy: test-ROM suites (failures shown)"
    node tests/gb_test_roms.mjs "$GBROMS" --quiet | tail -25
  else
    echo "== Game Boy: contract and test ROMs skipped (no test-ROM folder at $GBROMS)"
  fi
}

# Game Boy Advance.
game_boy_advance() {
  echo "== Game Boy Advance: save-state coverage"
  python3 tests/gba_state_coverage.py
  node tests/gba_repeat.mjs
  node tests/gba_carts.mjs
  node tests/gba_sleep.mjs

  echo
  if [ -d "$GBAROMS" ]; then
    echo "== Game Boy Advance: core contract"
    for rom in save/flash128.gba save/sram.gba arm/arm.gba; do
      printf '%-58s ' "$rom"
      node tests/core_contract.mjs player/cores/gba.wasm "$GBAROMS/$rom" | tail -1
    done
    echo
    echo "== Game Boy Advance: cheats"
    node tests/cheats.mjs player/cores/gba.wasm "$GBAROMS/arm/arm.gba" | tail -n +2
    echo
    echo "== Game Boy Advance: test ROMs"
    node tests/gba_test_roms.mjs "$GBAROMS"
  else
    echo "== Game Boy Advance: contract and test ROMs skipped (no test-ROM folder at $GBAROMS)"
  fi
  echo
  echo "== Game Boy Advance: timing programs"
  in_parts 4 tests/gba_timing_roms.mjs
  if [ -f ../BIOS/gba/gba_bios.bin ]; then
    in_parts 8 tests/gba_timing_roms.mjs --bios ../BIOS/gba/gba_bios.bin
  fi
}

# Super Nintendo.
super_nintendo() {
  echo "== Super Nintendo: save-state coverage"
  python3 tests/snes_state_coverage.py

  echo
  echo "== Super Nintendo: test cartridge and core contract"
  node tests/snes_synthetic_rom.mjs
  node tests/snes_boards.mjs player/cores/snes.wasm
  node tests/snes_timing.mjs
  node tests/snes_draw.mjs
  node tests/overclock_rules.mjs
  python3 tests/snes_gauss.py
  echo
  echo "== Super Nintendo: public test programs"
  in_parts 8 tests/snes_test_roms.mjs
}

# Nintendo 64.
nintendo_64() {
  echo "== Nintendo 64: save-state coverage"
  python3 tests/n64_state_coverage.py
  echo
  echo "== Nintendo 64: test cartridge, core contract and cheats"
  node tests/n64_synthetic_rom.mjs
  node tests/n64_gbpak.mjs
  node tests/n64_save.mjs
  node tests/n64_sound.mjs
  node tests/n64_draw.mjs
  node tests/n64_overclock.mjs
  node tests/n64_whole_fields.mjs
  node tests/n64_synthetic_rom.mjs --rom "$ROMS/synthetic.z64"
  node tests/core_contract.mjs player/cores/n64.wasm "$ROMS/synthetic.z64" | tail -1
  node tests/cheats.mjs player/cores/n64.wasm "$ROMS/synthetic.z64" | tail -n +2
  echo
  echo "== Nintendo 64: public test programs"
  in_parts 8 tests/n64_test_roms.mjs
  node tests/n64_systemtest.mjs
}

# Virtual Boy.
virtual_boy() {
  echo "== Virtual Boy: save-state coverage"
  python3 tests/vb_state_coverage.py
  echo
  echo "== Virtual Boy: test cartridge, core contract and cheats"
  node tests/vb_synthetic_rom.mjs
  node tests/vb_synthetic_rom.mjs --rom "$ROMS/synthetic.vb"
  node tests/core_contract.mjs player/cores/vb.wasm "$ROMS/synthetic.vb" | tail -1
  node tests/cheats.mjs player/cores/vb.wasm "$ROMS/synthetic.vb" | tail -n +2
}

# Game & Watch.
game_and_watch() {
  echo "== Game & Watch: save-state coverage"
  python3 tests/gw_state_coverage.py
  echo
  echo "== Game & Watch: test programs, picture, core contract and cheats"
  node tests/gw_synthetic_rom.mjs
  node tests/gw_picture.mjs
  for chip in sm5a sm510 sm511; do
    node tests/gw_synthetic_rom.mjs --rom $chip "$ROMS/$chip.bin"
    node tests/core_contract.mjs player/cores/gw.wasm "$ROMS/$chip.bin" | tail -1
    node tests/cheats.mjs player/cores/gw.wasm "$ROMS/$chip.bin" | tail -n +2
  done
}

# Pokémon Mini.
pokemon_mini() {
  echo "== Pokémon Mini: save-state coverage"
  python3 tests/pm_state_coverage.py
  echo
  echo "== Pokémon Mini: test cartridge, core contract and cheats"
  node tests/pm_synthetic_rom.mjs
  node tests/pm_synthetic_rom.mjs --rom "$ROMS/synthetic.min"
  node tests/pm_synthetic_rom.mjs --bios "$ROMS/made.bios"
  node tests/core_contract.mjs player/cores/pm.wasm "$ROMS/synthetic.min" | tail -1
  node tests/core_contract.mjs player/cores/pm.wasm "$ROMS/synthetic.min" \
    --bios "$ROMS/made.bios" | tail -1
  node tests/cheats.mjs player/cores/pm.wasm "$ROMS/synthetic.min" | tail -n +2
}

# Two consoles on a link cable, and a printer.
link_cable() {
  echo "== Link cable"
  node tests/link.mjs | tail -1
  node tests/printer.mjs | tail -1
}

# Builds rearranged copies of the cores to load earlier states in.
old_states() {
  echo "== Save states from earlier versions and in changed cores"
  node tests/state_history.mjs
}

# start <group>: runs a group beside the others, its output kept for later. On
# a computer with few processors it waits for the group first, as tests that
# go by the clock need room.
CORES=$(getconf _NPROCESSORS_ONLN)
start() {
  mkdir "$WORK/$1"
  # TMPDIR: what the tests put aside, such as browser profiles, goes there too.
  (trap - EXIT INT TERM; ROMS="$WORK/$1"; export TMPDIR="$ROMS"; "$1") > "$WORK/$1.log" 2>&1 &
  NAMES+=("$1"); PIDS+=($!)
  if [ "$CORES" -lt 8 ]; then wait $! || true; fi
}

./build.sh

ALL=(sound test_system nes_contract browser nes_programs game_boy game_boy_advance
  super_nintendo nintendo_64 virtual_boy
  game_and_watch pokemon_mini link_cable old_states)
for group in "${ALL[@]}"; do start "$group"; done

# Every group finishes and shows its output, in the order above.
FAILED=()
for i in "${!NAMES[@]}"; do
  ok=1
  wait "${PIDS[$i]}" || ok=0
  PIDS[$i]=                 # finished: nothing left to end
  echo
  cat "$WORK/${NAMES[$i]}.log"
  if [ $ok = 0 ]; then
    FAILED+=("${NAMES[$i]}")
    echo "FAILED: the group ${NAMES[$i]} stopped here."
  fi
done
echo
if [ ${#FAILED[@]} -gt 0 ]; then
  echo "Failed: ${FAILED[*]} ($SECONDS seconds)"
  exit 1
fi
echo "All tests passed ($SECONDS seconds)."
