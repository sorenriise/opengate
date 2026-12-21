#!/usr/bin/env bash
# Configure, build and test the native (macOS / Linux / Raspberry Pi) targets.
# A thin wrapper around the documented CMake commands; it keeps no source or
# dependency list of its own.
#
# Usage: scripts/build-host.sh [extra cmake configure arguments]
#   BUILD_DIR   build directory (default: build/host)
#   BUILD_TYPE  CMake build type (default: Debug)
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
build_dir="${BUILD_DIR:-$repo_root/build/host}"
build_type="${BUILD_TYPE:-Debug}"

cmake -S "$repo_root" -B "$build_dir" -DCMAKE_BUILD_TYPE="$build_type" -DBUILD_TESTING=ON "$@"
cmake --build "$build_dir" --parallel
ctest --test-dir "$build_dir" --output-on-failure
