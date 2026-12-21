# opengate
HOA gate control system

- [Architecture](docs/HOA_Gate_Architecture.md)
- [Implementation plan](docs/IMPLEMENTATION-PLAN.md) — v1 hardware targets, work order, tests, and future Heltec migration
- [Stub Logger and diagnostic topics](docs/REQ-ARCHIVE-NODE.md) — configurable MQTT subscriptions, JSON Lines and site tagging
- [MQTT broker](docs/REQ-MQTT-BROKER.md) — Mosquitto system service, shared login, persistence, packet size and TLS choice
- [ESP32 common requirements](docs/REQ-ESP32-COMMON.md) — local provisioning and web interface
- [Configuration parameters and defaults](docs/REQ-NODE-CONFIGURATION.md) — complete common, ESP32, Pi 5, per-node and broker settings; required installation values and fixed operating constants

## Status

Milestone **M0 (contract and build foundation)** of the
[implementation plan](docs/IMPLEMENTATION-PLAN.md) is in place: the build, the
shared libraries, skeletons of all five programs and the shared test fixtures.
**Nothing operates a gate yet.** The three Pi services exit with "not
implemented yet", and the two firmware skeletons only print a version banner:
they join no network, configure no GPIO and cannot transmit.

## Repository layout

```text
CMakeLists.txt               native (macOS / Linux / Pi 5) build and test entry
cmake/                       shared CMake settings (C++17, warnings)
libraries/
  opengate-core/             portable C++17 code, compiled by CMake and by PlatformIO
  opengate-posix/            native adapters for the Pi services and host tests
  opengate-arduino/          shared ESP32 Arduino code
projects/
  validator/ code-manager/ logger/     native services (CMake)
  keypad/ actuator/                    ESP32-C3 firmware (PlatformIO)
  platformio-common.ini                platform, board and library pins for both firmwares
  boards/                              ESP32-C3 Super Mini board definition
tests/
  unit/                      GoogleTest unit tests
  fixtures/                  canonical blocks and MQTT messages (see its README)
scripts/                     repeatable build and check commands
docs/                        requirements and implementation plan
```

There is one copy of every shared source file. The firmware projects link
`libraries/opengate-core` and `libraries/opengate-arduino` in place; nothing is
copied into them. The later directories in the plan (`projects/mqtt-broker`,
`config/`, `tests/integration`) arrive with M1.

## Native build and tests (macOS, Linux, Raspberry Pi 5)

You need a C++17 compiler (GCC or Clang), CMake 3.19 or later and network
access on the first configure, which downloads the pinned GoogleTest release.
Python 3.8 or later is optional: with it CTest also runs the independent
fixture check, without it that one test is reported as skipped. No Arduino
tools, broker or hardware are needed.

| System | Install |
| --- | --- |
| macOS | `xcode-select --install`, then `brew install cmake` |
| Debian, Ubuntu, Raspberry Pi OS | `sudo apt install build-essential cmake python3` |

From the repository root:

```sh
cmake -S . -B build/host -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON
cmake --build build/host --parallel
ctest --test-dir build/host --output-on-failure
```

`scripts/build-host.sh` runs the same three commands. To build one program,
name its target, for example `cmake --build build/host --target opengate-validator`.
The programs are `opengate-validator`, `opengate-code-manager` and
`opengate-logger`; each accepts `--version` and `--help`.

To configure without network access, unpack GoogleTest 1.18.0 yourself and add
`-DFETCHCONTENT_SOURCE_DIR_GOOGLETEST=/path/to/googletest-1.18.0`.

All first-party native code is compiled as strict C++17 (`-std=c++17`, compiler
extensions off). The `build.compile_flags` test reads the compile commands
CMake produced and fails if any first-party file was compiled another way.

## ESP32 firmware builds (keypad and actuator)

Both firmwares target the ESP32-C3 Super Mini with the Arduino framework and
are built with [PlatformIO](https://platformio.org/). Install either the
PlatformIO IDE extension for VS Code or PlatformIO Core:

```sh
python3 -m pip install platformio==6.2.0
```

Build without a connected device (from the repository root); the first build
downloads the pinned platform, toolchain and libraries:

```sh
pio run -d projects/keypad
pio run -d projects/actuator
```

In VS Code, open `projects/keypad` or `projects/actuator` as a PlatformIO
project, or open `opengate.code-workspace` to see both next to the native
sources.

`scripts/check-firmware.sh` builds both projects and then checks what M0
requires: every C++ file compiled with `-std=gnu++17`, espMqttClient built with
`EMC_ALLOW_NOT_CONNECTED_PUBLISH=0`, the shared libraries compiled from
`libraries/` rather than from a copy, and both projects recompiling a shared
core source after it is edited.

Uploading is always a deliberate, separate step, for one explicitly chosen
board: `pio run -d projects/keypad -t upload --upload-port <port>`, then
`pio device monitor -d projects/keypad` (115200 baud over the board's native
USB). Check the board and port first. The M0 skeletons have not been run on
hardware.

## Test fixtures

`tests/fixtures` holds the canonical credential blocks, well-formed and
malformed MQTT messages, and timestamp-boundary cases from the requirements.
See [tests/fixtures/README.md](tests/fixtures/README.md). Check them at any
time with:

```sh
python3 scripts/check_fixtures.py
```

## Versions

Pinned in the repository:

| Component | Version | Pinned in | License |
| --- | --- | --- | --- |
| C++ standard | C++17 (`-std=c++17` native, `-std=gnu++17` firmware) | `cmake/OpengateDefaults.cmake`, `projects/platformio-common.ini` | |
| GoogleTest | 1.18.0, archive SHA-256 pinned | `tests/CMakeLists.txt` | BSD-3-Clause |
| PlatformIO Core | 6.2.0 | this README, `.github/workflows/ci.yml` | Apache-2.0 |
| PlatformIO platform | `platformio/espressif32` 8.0.0 (Arduino-ESP32 3.3.12, ESP-IDF 5.5, RISC-V GCC 14.2.0) | `projects/platformio-common.ini` | Apache-2.0; framework LGPL-2.1 |
| Board | `esp32c3_supermini`: ESP32-C3, 4 MB flash, native USB serial | `projects/boards/esp32c3_supermini.json` | |
| espMqttClient | 1.7.3 | `projects/platformio-common.ini` | MIT |
| AsyncTCP | 3.6.1 (required by espMqttClient's manifest; see below) | `projects/platformio-common.ini` | LGPL-3.0 |

Not used yet and therefore not pinned: Mosquitto and libmosquitto (M1; the
broker configuration was checked on Mosquitto 2.0.18).

**AsyncTCP.** espMqttClient always compiles its asynchronous transport, so
PlatformIO installs and compiles AsyncTCP even though OpenGate uses only the
synchronous client. None of AsyncTCP is linked into the M0 skeletons. Recheck
this when the MQTT adapter is written in M1, because AsyncTCP is LGPL-3.0.

**Flash budget.** The skeleton firmware already uses about 940 KB of the
default 1,310 KB application slot (72 %); that is the Arduino-ESP32 3.3 base,
before any OpenGate code. Wi-Fi, MQTT, the web interface and OTA arrive in M4,
which may need a different partition table. This is tracked for M4, not solved
here.

### What has been verified

| Check | Where | Result |
| --- | --- | --- |
| Native build and all 44 tests, from a clean checkout | Linux x86-64 (Ubuntu 24.04), GCC 13.3.0 and Clang 18.1.3, CMake 3.28.3, Python 3.13 | Pass (2026-12-21) |
| Native build and tests | macOS and Linux arm64 | Run by CI on every pull request (`.github/workflows/ci.yml`) |
| Fixtures, independent check | `scripts/check_fixtures.py`, Python standard library | Pass, 296 checks |
| Both firmware projects compile and link as C++17 from the shared sources; rebuild after a shared-source edit | Linux x86-64, PlatformIO Core 6.2.0, Arduino-ESP32 3.3.12, RISC-V GCC 14.2.0 (20260121), espMqttClient 1.7.3, AsyncTCP 3.6.1 | Pass (2026-12-21), using the pioarduino 55.03.312 build of the same framework and toolchain, because the PlatformIO registry was not reachable from the build machine |
| Both firmware projects with the pinned `platformio/espressif32` 8.0.0 | Linux x86-64 | Run by CI on every pull request |

Not verified by this milestone: anything on real hardware (board definition,
USB serial, flash settings, GPIO availability), and any MQTT, Wi-Fi or RF
behavior.
