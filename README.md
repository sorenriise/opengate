# opengate
HOA gate control system

- [Architecture](docs/HOA_Gate_Architecture.md)
- [Implementation plan](docs/IMPLEMENTATION-PLAN.md) — v1 hardware targets, work order, tests, and future Heltec migration
- [Stub Logger and diagnostic topics](docs/REQ-ARCHIVE-NODE.md) — configurable MQTT subscriptions, JSON Lines and site tagging
- [MQTT broker](docs/REQ-MQTT-BROKER.md) — Mosquitto system service, shared login, persistence, packet size and TLS choice
- [ESP32 common requirements](docs/REQ-ESP32-COMMON.md) — local provisioning and web interface
- [Configuration parameters and defaults](docs/REQ-NODE-CONFIGURATION.md) — complete common, ESP32, Pi 5, per-node and broker settings; required installation values and fixed operating constants

## Status

Milestones **M0 (contract and build foundation)**, **M1 (local broker and
service/configuration foundation)**, **M2 (credential data plane on the Pi)**
and **M3 (authorization and physical-node logic, simulated on the host)** of the
[implementation plan](docs/IMPLEMENTATION-PLAN.md) are in place:

* the build, the shared libraries and the shared test fixtures (M0);
* the broker configuration with install instructions, and an isolated test
  broker ([projects/mqtt-broker](projects/mqtt-broker/README.md));
* one configuration model with validation for all five programs, sample files
  and systemd units ([config](config/README.md));
* the MQTT client used by every program: one portable session lifecycle over
  libmosquitto on the Pi and over espMqttClient on the ESP32;
* the stub Logger, a working service that writes selected MQTT messages to a
  JSON Lines file, and the shared diagnostic publisher;
* the credential data plane (M2): the packed code entries and 200-byte blocks,
  the block and inventory messages, the Validator's durable block table and
  its inventory reports, and the stub Code Manager, which publishes the two
  synthetic test codes and repairs whatever a Validator reports differently.
  Both are working services; see [Credential data plane](#credential-data-plane);
* the path from a key press to an RF sequence (M3): the Validator's decisions,
  feedback, open commands and audit records, and the complete keypad and
  actuator logic as portable code, tested together through a real broker; see
  [Gate path](#gate-path).

**No hardware operates a gate yet.** The Validator is a working service and
publishes real open commands, but the keypad and actuator logic so far runs only
in the tests, with simulated keys and simulated RF. The two firmware skeletons
only print a version banner: they join no network, configure no GPIO and cannot
transmit (M4 and M5). The only credentials anywhere are the two published
synthetic test codes; do not use the stub Code Manager with a real gate.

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
  mqtt-broker/                         Mosquitto configuration and install steps
  platformio-common.ini                platform, board and library pins for the firmware
  boards/                              ESP32-C3 Super Mini board definition
config/
  examples/                  sample configuration for each program (placeholders only)
  systemd/                   sample units for the Pi services and the broker drop-in
tests/
  unit/                      GoogleTest unit tests
  integration/               tests against an isolated Mosquitto broker
  firmware/mqtt-adapter/     build-only ESP32-C3 link check of the MQTT adapter
  support/                   test helpers (fakes, virtual keypad and actuator, test broker, TCP proxy)
  fixtures/                  canonical blocks and MQTT messages (see its README)
scripts/                     repeatable build and check commands
docs/                        requirements and implementation plan
```

There is one copy of every shared source file. The firmware projects link
`libraries/opengate-core` and `libraries/opengate-arduino` in place; nothing is
copied into them.

## Native build and tests (macOS, Linux, Raspberry Pi 5)

You need a C++17 compiler (GCC or Clang), CMake 3.19 or later, the Mosquitto
client library (libmosquitto) and network access on the first configure, which
downloads the pinned GoogleTest, nlohmann/json and, on Linux, espMqttClient
releases. The Mosquitto broker is needed for the integration tests only;
without it they are reported as skipped. Python 3.8 or later is optional: with
it CTest also runs the independent fixture check. No Arduino tools or hardware
are needed.

| System | Install |
| --- | --- |
| macOS | `xcode-select --install`, then `brew install cmake mosquitto` |
| Debian, Ubuntu, Raspberry Pi OS | `sudo apt install build-essential cmake python3 libmosquitto-dev mosquitto mosquitto-clients` |

On Debian and Ubuntu the `mosquitto` package also starts a system broker. The
tests never use it; stop it with `sudo systemctl disable --now mosquitto` if
you do not want it on a development machine.

From the repository root:

```sh
cmake -S . -B build/host -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON
cmake --build build/host --parallel
ctest --test-dir build/host --output-on-failure
```

`scripts/build-host.sh` runs the same three commands. To build one program,
name its target, for example `cmake --build build/host --target opengate-validator`.
The programs are `opengate-validator`, `opengate-code-manager` and
`opengate-logger`; each accepts `--config <path>`, `--check-config`,
`--version` and `--help` (see [config/README.md](config/README.md)).

To configure without network access, unpack the pinned releases yourself and
add `-DFETCHCONTENT_SOURCE_DIR_GOOGLETEST=/path/to/googletest-1.18.0`,
`-DFETCHCONTENT_SOURCE_DIR_NLOHMANN_JSON=/path/to/json` and
`-DFETCHCONTENT_SOURCE_DIR_ESPMQTTCLIENT=/path/to/espMqttClient` (or
`-DOPENGATE_TEST_ESPMQTTCLIENT=OFF`).

### Integration tests and the test broker

`ctest -R integration` runs the tests in `tests/integration`. They start their
own Mosquitto broker with `scripts/test-broker.sh`: it listens on 127.0.0.1
only, on a free port, with a password generated for the run and all files in a
temporary directory. Its settings come from
`projects/mqtt-broker/mosquitto.conf.example`, so the tests exercise the
production configuration. The tests connect to nothing else and never to
deployed equipment.

They cover the broker settings (login, persistence, packet limit), the stub
Logger, the credential data plane with the Validator and the Code Manager (in
the test process and as the real programs), the gate path with virtual keypads
and actuators, and the MQTT client's lifecycle
through both transports: libmosquitto,
and on Linux also espMqttClient, the library the ESP32 firmware uses. A small
TCP proxy in the tests cuts and stalls connections to produce the loss cases
(disconnect before PUBACK, publish while disconnected, reconnect with new
subscriptions, a full queue during a connection change).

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

`scripts/check-firmware.sh` builds both projects and
`tests/firmware/mqtt-adapter`, and checks: every C++ file compiled as C++17,
espMqttClient built with `EMC_ALLOW_NOT_CONNECTED_PUBLISH=0`, the shared
libraries compiled from `libraries/` rather than from a copy, every project
recompiling a shared core source after it is edited, and no AsyncTCP code in
any linked image.

`tests/firmware/mqtt-adapter` is a build-only project, never flashed. It links
the configuration model, the MQTT session logic and the espMqttClient
transport into an ESP32-C3 image the way the keypad and actuator will in
M4/M5, so the build proves that this code compiles and links for the target
and shows what the image contains. The adapter's behavior is tested on the
host against a real broker.

**C++17 on the ESP32.** The Arduino-ESP32 framework passes its own
`-std=gnu++2b` and `-std=gnu++2a` flags, and on this platform `build_unflags`
does not remove them, so the usual `build_flags = -std=gnu++17` leaves the
firmware compiled as C++20. `projects/pio_cxx17.py` therefore puts
`-std=gnu++17` last on every C++ compile command, where GCC obeys it. The
check script reads the real compile commands to confirm it, and
`libraries/opengate-arduino` fails to compile if `__cplusplus` is not C++17.

Uploading is always a deliberate, separate step, for one explicitly chosen
board: `pio run -d projects/keypad -t upload --upload-port <port>`, then
`pio device monitor -d projects/keypad` (115200 baud over the board's native
USB). Check the board and port first. Nothing has been run on hardware yet.

## Test fixtures

`tests/fixtures` holds the canonical credential blocks, well-formed and
malformed MQTT messages, and timestamp-boundary cases from the requirements.
See [tests/fixtures/README.md](tests/fixtures/README.md). Check them at any
time with:

```sh
python3 scripts/check_fixtures.py
```

## Credential data plane

What M2 implements, and where
([REQ-KEYCODE-VALIDATOR](docs/REQ-KEYCODE-VALIDATOR.md) §2 and §3,
[REQ-CODE-MANAGER](docs/REQ-CODE-MANAGER.md)):

| Part | Code |
| --- | --- |
| Packed entries, blocks, code matching | `opengate/credential.h` |
| Block and inventory messages (parse, validate, serialize) | `opengate/credential_messages.h` |
| The Validator's 50-block table: recovery, install, lookup | `opengate/credential_table.h` |
| Block acceptance and the inventory schedule | `opengate/validator_credentials.h` |
| Desired table, Block 0 push, comparison and repair | `opengate/code_manager.h` |
| Block files on the Pi | `opengate/posix/file_block_store.h` |
| The two services | `projects/validator`, `projects/code-manager` |

All of it except the block files is portable code in `opengate-core`, so the
future Heltec Code Manager can use the same logic.

**Storage.** The Validator keeps one 208-byte file per provisioned block in its
`data_dir`: `block-NN.bin` holds a 4-byte marker, the 200 block bytes and their
CRC-32. A replacement is written to a temporary file, synced, renamed over the
old file, and the directory is synced, so a power failure leaves the complete
old block or the complete new one. On start, a missing file is an empty block;
a file that fails its size, marker or checksum test, or holds a malformed
entry, is treated as empty, reported in the service log and as a
`storage_fault` diagnostic record, and never used to match a code. The file is
left in place and overwritten when the Code Manager next sends that block.

The directory also holds a `lock` file, so two processes cannot use it at once,
and `owner.json` with the area and Validator ID it belongs to. A Validator
configured with another identity refuses to start on that directory (exit
status 78) and changes nothing in it, so blocks stored for one area are never
used in another.

**Reconciliation.** The Validator publishes its 50 block hashes, retained, as
soon as it is connected and subscribed, every 30 minutes, and about one second
after it installs a block (the requirement is within five seconds; waiting a
moment lets a burst of repairs produce one report). The Code Manager publishes
Block 0 once per connection and, for every inventory, one complete block for
each index that differs, including an all-zero block for an index that should
be empty. It keeps no record of what a Validator has; only the next inventory
says so. Either program may start first, and blocks already stored keep
working while the Code Manager or the broker is away.

## Gate path

What M3 implements, and where
([REQ-KEYCODE-VALIDATOR](docs/REQ-KEYCODE-VALIDATOR.md) §4 and §5,
[REQ-KEYPAD-ESP32](docs/REQ-KEYPAD-ESP32.md),
[REQ-GATE-ACTUATOR](docs/REQ-GATE-ACTUATOR.md)):

| Part | Code |
| --- | --- |
| Event, feedback, open command, result, state and audit messages | `opengate/gate_messages.h` |
| The Validator's decision on a keypad event | `opengate/validator_decisions.h` |
| Matrix scanning and debouncing; backlight patterns | `opengate/keypad_matrix.h`, `opengate/backlight.h` |
| Digit entry, submission and the two-second feedback window | `opengate/keypad_node.h` |
| RF schedule (OOK frame timing) | `opengate/rf_schedule.h` |
| Command guards, consumed IDs, RF supervision, state and results | `opengate/actuator_node.h`, `opengate/consumed_ids.h` |

The hardware is behind three small interfaces: `KeypadPins` (rows and columns),
the backlight level, and `RfTransmitter`. The tests implement them with
simulated switches and a simulated transmitter; the firmware will implement them
with GPIO and a timing peripheral in M5.

**One request opens at most once.** The open command takes its ID and its
five-second lifetime from the keypad event, so handling an event twice gives the
same command, and the Actuator records an ID before it starts RF. Nothing is
queued for a later connection: a lost connection ends the keypad's wait, drops
undelivered commands and stops a running RF sequence for good.

**The code stays in the event.** Feedback, commands, audit records, diagnostics
and service logs never contain a submitted code; the tests check this.

## Versions

Pinned in the repository:

| Component | Version | Pinned in | License |
| --- | --- | --- | --- |
| C++ standard | C++17 (`-std=c++17` native, `-std=gnu++17` firmware) | `cmake/OpengateDefaults.cmake`, `projects/pio_cxx17.py` | |
| GoogleTest | 1.18.0, archive SHA-256 pinned | `tests/CMakeLists.txt` | BSD-3-Clause |
| PlatformIO Core | 6.2.0 | this README, `.github/workflows/ci.yml` | Apache-2.0 |
| PlatformIO platform | `platformio/espressif32` 8.0.0 (Arduino-ESP32 3.3.12, RISC-V GCC 14.2.0+20260121, esptool 5.4.0) | `projects/platformio-common.ini` | Apache-2.0; framework LGPL-2.1 |
| Board | `esp32c3_supermini`: ESP32-C3, 4 MB flash, native USB serial | `projects/boards/esp32c3_supermini.json` | |
| nlohmann/json | 3.12.0, archive SHA-256 pinned (host); release `include.zip` (firmware) | `libraries/opengate-core/CMakeLists.txt`, `projects/platformio-common.ini` | MIT |
| espMqttClient | 1.7.3 (firmware; host tests pin the same commit) | `projects/platformio-common.ini`, `tests/CMakeLists.txt` | MIT |
| AsyncTCP | 3.6.1 (required by espMqttClient's manifest; not compiled, see below) | `projects/platformio-common.ini` | LGPL-3.0 |
| Mosquitto broker and libmosquitto | system package; verified with 2.0.18 | install instructions | EPL-2.0 / EDL-1.0 |

**JSON.** All JSON goes through `opengate/json.h`, a small wrapper around
nlohmann/json that never throws, limits input size and nesting depth, and
rejects a document in which an object repeats a member name. nlohmann/json on
its own silently keeps the last duplicate; the wrapper detects duplicates in
the parser callback. Member order is preserved, so a logged record keeps the
order it was published in.

**AsyncTCP.** espMqttClient's manifest requires AsyncTCP for its asynchronous
client, so PlatformIO installs it, but OpenGate uses only the synchronous
client. A linked test image showed that compiling AsyncTCP is enough to leave
a little of it in the firmware (a static initializer and its queue, a few
hundred bytes) even though nothing calls it. `projects/pio_no_asynctcp.py`
therefore leaves `AsyncTCP.cpp` and `espMqttClientAsync.cpp` out of the build,
and `scripts/check_firmware_link.py` reads each image's linker map and fails
if any AsyncTCP code or data is in it.

**libmosquitto.** The native transport cannot report the MQTT DUP flag of an
incoming message, because libmosquitto does not expose it; `dup` is always
false on the Pi. No v1 rule depends on it. libmosquitto also refuses a
keepalive below 5 seconds, so smaller values are raised to 5.

**Size.** The keypad and actuator skeletons are about 263 KB each, 20 % of the
default 1,310 KB application slot, with about 13 KB of RAM. The MQTT adapter
link-check image, which adds the configuration model, JSON and the MQTT client
with the TCP/IP stack, is about 504 KB (38 % of that slot) and 20 KB of RAM. It
does not start Wi-Fi, so the real firmwares will be larger.

**Matter and Bluetooth.** As first built, that image was 1,091 KB. Compiled as
C++17, our code expects `std::string` functions from libstdc++, but the linker
found copies in the SDK's precompiled Matter library first and pulled in Matter,
Bluetooth and mDNS with them. `projects/pio_libstdcxx_first.py` links libstdc++
ahead of the SDK libraries, and `scripts/check_firmware_link.py` fails if Matter
or the Bluetooth stack reappear.

### What has been verified

Results of 2026-12-22. "CI" is the GitHub Actions workflow in
`.github/workflows/ci.yml`, which repeats these checks on every pull request
and reports tool versions and results as annotations on the run.

| Check | Where | Result |
| --- | --- | --- |
| Native build with warnings as errors | Linux x86-64: Ubuntu 24.04, GCC 13.3.0 and Clang 18.1.3 | Clean |
| All CTest entries: 279 unit tests, 67 integration tests against Mosquitto 2.0.18 (11 lifecycle tests through each of libmosquitto and espMqttClient, 1 for a slow TCP handshake, 5 broker, 6 Logger, 17 credential data plane, 16 gate path; 5 of the last two groups use the real service programs), program and build checks | Linux x86-64: Ubuntu 24.04, GCC 13.3.0 | 357 of 357 pass |
| All unit tests and the gate path integration tests under AddressSanitizer and UndefinedBehaviorSanitizer | Linux x86-64: GCC 13.3.0 | Nothing reported |
| Gate path integration tests under ThreadSanitizer | Linux x86-64: GCC 13.3.0 | No data race reported |
| Fixtures, independent check | `scripts/check_fixtures.py`, Python standard library | 327 checks pass |
| All CTest entries | CI, Linux x86-64: GCC 15.2.0, CMake 4.5.1, Mosquitto 2.0.22 | 277 of 277 pass |
| All CTest entries | CI, Linux arm64 as on the Pi 5: Ubuntu 24.04, GCC 13.3.0, Mosquitto 2.0.18 | 277 of 277 pass |
| All CTest entries except the espMqttClient host tests (Linux only) | CI, macOS on Apple silicon: Apple clang 21.0.0, Mosquitto 2.1.4 | 266 of 266 pass (1 of them skips itself) |
| Firmware: keypad, actuator and the MQTT adapter link check compile and link for the ESP32-C3, C++17 in effect for all 74 C++ files of each; no AsyncTCP, Matter or Bluetooth stack in any image; adapter present in the link-check image | CI: PlatformIO Core 6.2.0 with the pinned platform and libraries above | Pass |

A Raspberry Pi 5 itself has not been used yet; the arm64 run is on a hosted
Linux machine.

Not verified yet: anything on real hardware (board definition, USB serial,
flash settings, GPIO availability, the MQTT adapter's behavior on the ESP32-C3
under Wi-Fi loss and its memory use), installation on a Raspberry Pi 5 (broker
service, systemd units), and any Wi-Fi or RF behavior.
