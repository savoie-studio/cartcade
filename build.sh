#!/usr/bin/env bash
# Builds every system core to WebAssembly in player/cores/<system>.wasm.
#
# Needs Zig 0.17.1, from the `ziglang` Python package. If it is missing,
# this script installs it into .tools/venv inside the project (no global
# install). Usage: ./build.sh [core ...]   (default: all cores)
set -euo pipefail
cd "$(dirname "$0")"

VENV=.tools/venv
ZIG_VERSION=0.17.1
if [ ! -x "$VENV/bin/python" ]; then
  echo "Creating $VENV ..." >&2
  python3 -m venv "$VENV"
fi
if ! "$VENV/bin/python" -c 'import ziglang' >/dev/null 2>&1; then
  echo "Installing ziglang==$ZIG_VERSION into $VENV ..." >&2
  "$VENV/bin/pip" install -q "ziglang==$ZIG_VERSION"
fi
ZIG=("$VENV/bin/python" -m ziglang)

# The functions every core exports (see cores/common/emu_core.h).
EXPORTS=(
  emu_info emu_error
  emu_bios_buffer emu_load_bios emu_rom_buffer emu_load_rom
  emu_reset emu_set_input emu_run_frame
  emu_video_buffer emu_video_width emu_video_height emu_video_pitch
  emu_audio_buffer emu_audio_frames
  emu_audio_channel_count emu_audio_channel_name emu_audio_channel_volume
  emu_save_ram emu_save_ram_size
  emu_state_max_size emu_state_buffer emu_state_save emu_state_load
  emu_notes
)
EXPORT_FLAGS=()
for name in "${EXPORTS[@]}"; do EXPORT_FLAGS+=("-Wl,--export=$name"); done

# The cores to build: those named, else every folder in cores/.
CORES=("$@")
if [ ${#CORES[@]} -eq 0 ]; then
  for dir in cores/*/; do
    name=$(basename "$dir")
    [ "$name" = common ] && continue
    CORES+=("$name")
  done
fi

mkdir -p player/cores
echo "Zig $("${ZIG[@]}" version)"
for core in "${CORES[@]}"; do
  dir="cores/$core"
  out="player/cores/$core.wasm"

  # Per-core settings (optional cores/<core>/core.conf, a bash fragment):
  #   HOSTED=1    link the C library (wasm32-wasi reactor) instead of
  #               building freestanding; the module must still import nothing
  #   SOURCES=()  source files relative to the core folder (default: *.c)
  #   CFLAGS=()   extra compiler flags, e.g. for imported code
  #   EXTRA_EXPORTS=()  more functions to export, e.g. for test tools
  #   INITIAL_MEMORY=n  starting wasm memory in bytes (multiple of 65536),
  #               for cores whose static data needs more than the default
  #   STATE_LAYOUT=(source tag=struct ...)  the structs in its save states
  #               (tools/write_state_layout.mjs)
  HOSTED=0
  SOURCES=()
  CFLAGS=()
  EXTRA_EXPORTS=()
  INITIAL_MEMORY=4194304
  STATE_LAYOUT=()
  if [ -f "$dir/core.conf" ]; then
    # shellcheck disable=SC1090
    source "$dir/core.conf"
  fi
  # The list of what its save states hold, written before it is compiled in.
  if [ ${#STATE_LAYOUT[@]} -gt 0 ]; then
    [ "$HOSTED" = 1 ] && LAYOUT_TARGET=wasm32-wasi || LAYOUT_TARGET=wasm32-freestanding
    node tools/write_state_layout.mjs "$dir" "${STATE_LAYOUT[0]}" "$LAYOUT_TARGET" \
      "${STATE_LAYOUT[@]:1}"
  fi
  if [ ${#SOURCES[@]} -eq 0 ]; then
    SRC_PATHS=("$dir"/*.c)
  else
    SRC_PATHS=()
    for s in "${SOURCES[@]}"; do SRC_PATHS+=("$dir/$s"); done
  fi

  if [ "$HOSTED" = 1 ]; then
    TARGET_FLAGS=(-target wasm32-wasi -mexec-model=reactor -DEMU_HOSTED=1 -Wl,--export=_initialize)
    LIBS=(-lm)
  else
    TARGET_FLAGS=(-target wasm32-freestanding -nostdlib -fno-builtin)
    LIBS=()
  fi

  "${ZIG[@]}" cc \
    "${TARGET_FLAGS[@]}" \
    -O2 -std=c11 -Wall -Wextra -Werror \
    ${CFLAGS[@]+"${CFLAGS[@]}"} \
    -Wl,--no-entry -Wl,--strip-all \
    -Wl,--initial-memory="$INITIAL_MEMORY" \
    -Wl,--max-memory=268435456 \
    -Wl,--stack=1048576 \
    -Wl,--export-memory \
    "${EXPORT_FLAGS[@]}" \
    ${EXTRA_EXPORTS[@]+$(printf -- '-Wl,--export=%s ' "${EXTRA_EXPORTS[@]}")} \
    -o "$out" \
    cores/common/emu_common.c "${SRC_PATHS[@]}" ${LIBS[@]+"${LIBS[@]}"}

  # The player gives a core no imports, so a module that needs any (for
  # example WASI file or clock functions pulled in by libc) must fail here.
  node -e '
    const m = new WebAssembly.Module(require("fs").readFileSync(process.argv[1]));
    const imports = WebAssembly.Module.imports(m);
    if (imports.length) {
      console.error("error: " + process.argv[1] + " imports " +
        imports.map(i => i.module + "." + i.name).join(", "));
      process.exit(1);
    }' "$out"
  echo "Built $out ($(wc -c < "$out" | tr -d ' ') bytes)"
done

# What the player needs to know about each built core before a game loads.
node tools/write_core_manifest.mjs

# The single-file player: player/ (separated files) packed with every built
# core into dist/MULTI_EMU.html, which opens straight from disk.
node tools/build_single_player.mjs
