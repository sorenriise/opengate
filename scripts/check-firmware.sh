#!/usr/bin/env bash
# Build the ESP32 firmware projects and verify the build requirements:
#
#   1. every C++ file is compiled as C++17 (-std=gnu++17 in effect) and with
#      the required espMqttClient setting (scripts/check_firmware_flags.py);
#   2. projects/keypad, projects/actuator and the build-only MQTT adapter
#      link check (tests/firmware/mqtt-adapter) compile and link (no device
#      needed, nothing is uploaded);
#   3. all projects use the same libraries/opengate-core sources: after an
#      edit to a shared source file, each project recompiles it;
#   4. no AsyncTCP code is in any linked image, and the MQTT adapter is in
#      the link check's image (scripts/check_firmware_link.py).
#
# Usage: scripts/check-firmware.sh
# Needs PlatformIO Core (`pio`) on PATH and Python 3. Set PIO to use another
# PlatformIO executable.
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$repo_root"

PIO="${PIO:-pio}"
PYTHON="${PYTHON:-python3}"
projects=(projects/keypad projects/actuator tests/firmware/mqtt-adapter)
build_env="esp32c3_supermini"
shared_source="libraries/opengate-core/src/crc32.cpp"
log_dir="$(mktemp -d)"
backup="$log_dir/shared-source.orig"

restore() {
  if [ -f "$backup" ]; then
    cp "$backup" "$shared_source"
  fi
  rm -rf "$log_dir"
}
trap restore EXIT

echo "== PlatformIO: $("$PIO" --version)"

# The compile database lists the exact command for every source file, so the
# flags are checked first: a wrong flag is then reported plainly instead of as
# a compile error.
flag_args=()
for project in "${projects[@]}"; do
  echo "== Exporting compile database for $project"
  "$PIO" run -d "$project" -t compiledb > "$log_dir/${project//\//-}-compiledb.log" 2>&1 \
    || { cat "$log_dir/${project//\//-}-compiledb.log"; exit 1; }
  grep -E '^(PLATFORM:|HARDWARE:| - |\|-- )' "$log_dir/${project//\//-}-compiledb.log" || true
  flag_args+=("$project/compile_commands.json")
done

echo "== Checking compiler flags"
"$PYTHON" scripts/check_firmware_flags.py "${flag_args[@]}"

for project in "${projects[@]}"; do
  echo "== Building $project"
  "$PIO" run -d "$project"
done

echo "== Editing $shared_source and rebuilding every project"
cp "$shared_source" "$backup"
printf '\n// check-firmware.sh: temporary edit %s\n' "$(date +%s)" >> "$shared_source"
for project in "${projects[@]}"; do
  log="$log_dir/${project//\//-}-rebuild.log"
  "$PIO" run -d "$project" > "$log" 2>&1 || { cat "$log"; exit 1; }
  if grep -Eq 'Compiling .*opengate-core.*crc32\.cpp\.o' "$log"; then
    echo "ok: $project recompiled the edited shared source"
  else
    cat "$log"
    echo "FAIL: $project did not recompile $shared_source after it changed" >&2
    exit 1
  fi
done

# Put the source back and leave both build trees matching the repository.
cp "$backup" "$shared_source"
rm -f "$backup"
for project in "${projects[@]}"; do
  "$PIO" run -d "$project" > "$log_dir/${project//\//-}-final.log" 2>&1 \
    || { cat "$log_dir/${project//\//-}-final.log"; exit 1; }
  grep -E '^(RAM|Flash):' "$log_dir/${project//\//-}-final.log" | sed "s|^|$project  |" || true
done

echo "== Checking the linked images"
for project in "${projects[@]}"; do
  map="$project/.pio/build/$build_env/firmware.map"
  if [ "$project" = "tests/firmware/mqtt-adapter" ]; then
    "$PYTHON" scripts/check_firmware_link.py --require-adapter "$map"
  else
    "$PYTHON" scripts/check_firmware_link.py "$map"
  fi
done

echo "== Firmware checks passed"
