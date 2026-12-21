#!/usr/bin/env bash
# Build both ESP32 firmware projects and verify the M0 build requirements:
#
#   1. every C++ file is compiled as C++17 (-std=gnu++17 in effect) and with
#      the required espMqttClient setting (scripts/check_firmware_flags.py);
#   2. projects/keypad and projects/actuator compile and link (no device
#      needed, nothing is uploaded);
#   3. both projects use the same libraries/opengate-core sources: after an
#      edit to a shared source file, each project recompiles it.
#
# Usage: scripts/check-firmware.sh
# Needs PlatformIO Core (`pio`) on PATH and Python 3. Set PIO to use another
# PlatformIO executable.
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$repo_root"

PIO="${PIO:-pio}"
PYTHON="${PYTHON:-python3}"
projects=(keypad actuator)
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
  echo "== Exporting compile database for projects/$project"
  "$PIO" run -d "projects/$project" -t compiledb > "$log_dir/$project-compiledb.log" 2>&1 \
    || { cat "$log_dir/$project-compiledb.log"; exit 1; }
  grep -E '^(PLATFORM:|HARDWARE:| - |\|-- )' "$log_dir/$project-compiledb.log" || true
  flag_args+=("projects/$project/compile_commands.json")
done

echo "== Checking compiler flags"
"$PYTHON" scripts/check_firmware_flags.py "${flag_args[@]}"

for project in "${projects[@]}"; do
  echo "== Building projects/$project"
  "$PIO" run -d "projects/$project"
done

echo "== Editing $shared_source and rebuilding both projects"
cp "$shared_source" "$backup"
printf '\n// check-firmware.sh: temporary edit %s\n' "$(date +%s)" >> "$shared_source"
for project in "${projects[@]}"; do
  log="$log_dir/$project-rebuild.log"
  "$PIO" run -d "projects/$project" > "$log" 2>&1 || { cat "$log"; exit 1; }
  if grep -Eq 'Compiling .*opengate-core.*crc32\.cpp\.o' "$log"; then
    echo "ok: projects/$project recompiled the edited shared source"
  else
    cat "$log"
    echo "FAIL: projects/$project did not recompile $shared_source after it changed" >&2
    exit 1
  fi
done

# Put the source back and leave both build trees matching the repository.
cp "$backup" "$shared_source"
rm -f "$backup"
for project in "${projects[@]}"; do
  "$PIO" run -d "projects/$project" > "$log_dir/$project-final.log" 2>&1 \
    || { cat "$log_dir/$project-final.log"; exit 1; }
  grep -E '^(RAM|Flash):' "$log_dir/$project-final.log" | sed "s/^/projects\/$project  /" || true
done

echo "== Firmware checks passed"
