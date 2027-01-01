# opengate
HOA gate control system

- **[Install or update the Raspberry Pi 5](docs/INSTALL-PI5.md)** — one step: `./install.sh`
- **[Install and run the website](docs/INSTALL-WEBSITE.md)** — what it needs from you, staging, production and recovery
- [Architecture](docs/HOA_Gate_Architecture.md)
- [Implementation plan](docs/IMPLEMENTATION-PLAN.md) — v1 hardware targets, work order, tests, and future Heltec migration
- [Stub Logger and diagnostic topics](docs/REQ-ARCHIVE-NODE.md) — configurable MQTT subscriptions, JSON Lines and site tagging
- [MQTT broker](docs/REQ-MQTT-BROKER.md) — Mosquitto system service, shared login, persistence, packet size and TLS choice
- [ESP32 common requirements](docs/REQ-ESP32-COMMON.md) — local provisioning and web interface
- [Bench checklist for the ESP32 platform](docs/M4-BENCH-CHECKLIST.md) — what to verify on a real ESP32-C3 Super Mini
- [Wiring and bench tests for keypad, transmitter and Pi](docs/M5-BENCH-GUIDE.md) — pins, circuits and hardware checks
- [Configuration parameters and defaults](docs/REQ-NODE-CONFIGURATION.md) — complete common, ESP32, Pi 5, per-node and broker settings; required installation values and fixed operating constants
- [HOA credentials and website](docs/REQ-CREDENTIAL-MANAGEMENT.md) — the phases after v1: website, connected Code Manager, LoRa and visitor passes

## Status

Milestones **M0 (contract and build foundation)**, **M1 (local broker and
service/configuration foundation)**, **M2 (credential data plane on the Pi)**,
**M3 (authorization and physical-node logic, simulated on the host)**, **M4
(common ESP32 platform and provisioning)** and **M5 (hardware integration)** of
the [implementation plan](docs/IMPLEMENTATION-PLAN.md) are in place:

* the build, the shared libraries and the shared test fixtures (M0);
* the broker configuration, and an isolated test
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
  [Gate path](#gate-path);
* the ESP32 platform (M4): a new board is set up from a phone, joins Wi-Fi and
  MQTT, serves its web interface, keeps time and takes firmware updates; see
  [ESP32 nodes](#esp32-nodes). The project owner reported on 2026-12-23 that
  its [tests on a real board](docs/M4-BENCH-CHECKLIST.md) all work;
* the hardware drivers (M5): the keypad firmware scans the keys and switches the
  backlight, the actuator firmware plays the RF sequence on its transmit pin;
  see [Keypad and transmitter hardware](#keypad-and-transmitter-hardware).
  The project owner reported on 2026-12-30 that the
  [bench tests](docs/M5-BENCH-GUIDE.md) of keypad, transmitter and Pi have all
  been run and work. The backlight's circuit is still to be changed and moved to
  another pin.

Next is M6, the acceptance test of the whole system on the bench.

Separate from these milestones, [phase 1A of the website](docs/REQ-CREDENTIAL-MANAGEMENT.md)
is written ([web](web/README.md)): administrators manage members and access
codes, members see their own. It runs on a local computer and is tested there.
It is not deployed, has not yet been tried with the real sign-in service, and is
not connected to a gate.

**Bench only. Do not connect this to a gate.** The actuator firmware transmits
when it receives an open command, M6 is not done, and no measured values of the
signal are on record. The only credentials anywhere are two synthetic test codes
that are printed in this repository; do not use the stub Code Manager with a
real gate.

## Repository layout

```text
install.sh                   installs and updates the Raspberry Pi 5 (docs/INSTALL-PI5.md)
CMakeLists.txt               native (macOS / Linux / Pi 5) build and test entry
cmake/                       shared CMake settings (C++17, warnings)
libraries/
  opengate-core/             portable C++17 code, compiled by CMake and by PlatformIO
  opengate-posix/            native adapters for the Pi services and host tests
  opengate-arduino/          shared ESP32 Arduino code: radio, flash, web server, updates
projects/
  validator/ code-manager/ logger/     native services (CMake)
  keypad/ actuator/                    ESP32-C3 firmware (PlatformIO)
  mqtt-broker/                         Mosquitto configuration
  platformio-common.ini                platform, board and library pins for the firmware
  boards/                              ESP32-C3 Super Mini board definition
config/
  examples/                  sample configuration for each program (placeholders only)
  systemd/                   units for the Pi services and the broker drop-in
web/                         the website: Rust for Cloudflare Workers, its own build and tests
tests/
  unit/                      GoogleTest unit tests
  integration/               tests against an isolated Mosquitto broker
  support/                   test helpers (fakes, virtual keypad and actuator, simulated ESP32, test broker, TCP proxy)
  tools/                     the ESP32 web interface on simulated hardware, to look at in a browser
  fixtures/                  canonical blocks and MQTT messages (see its README)
scripts/                     repeatable build and check commands
docs/                        requirements and implementation plan
```

There is one copy of every shared source file. The firmware projects link
`libraries/opengate-core` and `libraries/opengate-arduino` in place; nothing is
copied into them.

## Native build and tests (macOS, Linux, Raspberry Pi 5)

This section is for development. To install the Pi, use `./install.sh`
([guide](docs/INSTALL-PI5.md)); it does all of this itself.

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

`scripts/check-firmware.sh` builds both projects and checks: every C++ file
compiled as C++17, espMqttClient built with
`EMC_ALLOW_NOT_CONNECTED_PUBLISH=0`, the shared libraries compiled from
`libraries/` rather than from a copy, both projects recompiling a shared core
source after it is edited, no AsyncTCP, TLS, Matter or Bluetooth code in the
linked images, and the platform's parts present in them, including the hook
that keeps a new firmware on trial, exactly one role's pin driver in each image,
and in the actuator's the hook that drives the transmit pin LOW in a crash.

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
USB). Check the board and port first. The firmware drives the configured pins as
soon as it starts: check them in the Configuration tab before updating a board
or connecting hardware ([bench guide](docs/M5-BENCH-GUIDE.md)).

**Build date.** `projects/pio_build_date.py` writes the build day and the Git
commit into each firmware. The commit is part of the version shown by the node
(`0.1.0 (43fe8a5c1d)`, with `+` for local changes). The day is the limit of the
node's clock: an ESP32 starts at 1970 after a power cut, and a time before the
firmware was built cannot be right, so the node waits for NTP. Build on a
computer with a correct clock.

## ESP32 nodes

What M4 implements, and where ([REQ-ESP32-COMMON](docs/REQ-ESP32-COMMON.md)):

| Part | Code |
| --- | --- |
| The node as a whole: setup, operation, update, restart, serial commands | `opengate/esp32_node.h` |
| Wi-Fi: ranking, connection attempts, roaming, setup and recovery access point | `opengate/wifi_networks.h`, `opengate/station_manager.h` |
| Configuration in flash; the form behind the Configuration tab | `opengate/config_store.h`, `opengate/config_form.h` |
| Web interface: login, API, page | `opengate/web_app.h`, `opengate/web_page.h` |
| Clock that is not ready before the firmware's build date | `opengate/build_date_clock.h` |
| The ESP32 behind it: radio, NVS, HTTP server, mDNS, NTP, update, watchdog | `opengate/arduino/*.h` |

Everything except the last row is portable and runs in the host tests on a
simulated ESP32. The firmwares contain the same code; each adds its role, see
[Keypad and transmitter hardware](#keypad-and-transmitter-hardware).

### Setting up a board

1. Flash the firmware over USB (above). A board without a configuration opens
   the Wi-Fi network `OpenGate-<device ID>`, protected by the password
   `12345678`. Everyone in range who knows that password can configure the
   board, so do this in a controlled place.
2. Join the network with a phone or computer and open `http://192.168.1.1/`.
   The phone may complain that there is no Internet; stay connected. If the
   computer is also in another 192.168.1.x network, disconnect it there first.
3. In **Wi-Fi Scan**, choose the network; in **Configuration**, fill in the
   rest. The MQTT broker is the Raspberry Pi's name with `.local`, for example
   `opengate-pi5.local`; `install.sh` and `sudo scripts/check-pi-services.sh`
   print it. The administrator password for this page and the update password are
   yours to choose, and both are needed. Save.
4. The board restarts and joins the network. The page is now at
   `http://<mdns_name>.local/`, with the administrator password. **Overview**
   lists everything that still keeps the node from operating.

A board that has no Wi-Fi for two minutes opens the setup network again,
protected by the setup password from its configuration, keeps the
configuration and goes on trying. It closes the network when Wi-Fi is back.

If the serial console says that the stored configuration cannot be read, the
board stays out of service, without any network, and tries again by itself. It
does not offer a new setup, because it may well be configured. If that does not
end after a restart or a power cycle, the flash is probably defective. As a
last resort `pio run -d projects/<role> -t erase` over USB deletes everything;
install the firmware again and set the board up as new.

On the serial console (USB, 115200 baud) type `help` for the commands:

| Command | Effect |
| --- | --- |
| `status` | Version, Wi-Fi, and what keeps the node from operating |
| `setup` | Setup network until the next restart, for example to change the Wi-Fi |
| `reset-credentials` | Forgets the administrator password and sets the setup password back to `12345678`; keeps the rest. Asks for confirmation. The board stays in setup until a new administrator password is saved. |
| `restart` | Restarts; also leaves setup |

The configuration, with its passwords, is stored unencrypted in the board's
flash. Whoever has the board can read them. The page and the updates are not
encrypted either; they belong in the private network only
([REQ-MQTT-BROKER](docs/REQ-MQTT-BROKER.md) §6).

### Update over the network

A node in normal operation accepts a firmware from Arduino's `espota.py`, which
PlatformIO installs with the framework. The address is on the Overview and in
`status`. For the keypad, from the repository root:

```sh
pio run -d projects/keypad
read -rs OTA_PASSWORD   # type the node's update password, then Enter
python3 ~/.platformio/packages/framework-arduinoespressif32/tools/espota.py \
  --ip <address> --port 3232 --auth "$OTA_PASSWORD" --progress \
  --file projects/keypad/.pio/build/esp32c3_supermini/firmware.bin
```

The computer must accept an incoming TCP connection from the node, which may
need a firewall permission. The node stops operating while it installs, then
restarts with its configuration. The new firmware is on trial for 30 seconds:
if it crashes or loses power before that, or cannot use the stored
configuration, for example because it is the actuator's firmware on a keypad,
the previous one starts again.

### Web interface preview

The page can be tried without a board. This runs the node's real logic, web API
and page on simulated hardware, on 127.0.0.1 only:

```sh
cmake --build build/host --target opengate-ui-preview
build/host/tests/opengate-ui-preview                                  # a new board
build/host/tests/opengate-ui-preview --configured --role actuator     # a configured one
```

Then open `http://127.0.0.1:8080/`. The program prints the passwords of its
simulated networks and administrator, and forgets everything when it ends.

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

The hardware is behind small interfaces, which the tests implement with
simulated switches and a simulated transmitter and the firmware with its pin
drivers (next section).

**One request opens at most once.** The open command takes its ID and its
five-second lifetime from the keypad event, so handling an event twice gives the
same command, and the Actuator records an ID before it starts RF. Nothing is
queued for a later connection: a lost connection ends the keypad's wait, drops
undelivered commands and stops a running RF sequence for good.

**The code stays in the event.** Feedback, commands, audit records, diagnostics
and service logs never contain a submitted code; the tests check this.

## Keypad and transmitter hardware

What M5 implements, and where. Wiring, pins and the tests on real hardware are
in the [bench guide](docs/M5-BENCH-GUIDE.md).

| Part | Code |
| --- | --- |
| Scanning and debouncing beside the main loop | `opengate/key_reader.h` |
| The keypad as a node's role: keys, light, out of service | `opengate/keypad_role.h` |
| RF schedule in the form the chip's pulse peripheral plays | `opengate/rf_symbols.h` |
| Playing a sequence and supervising it | `opengate/rf_player.h` |
| The actuator as a node's role | `opengate/actuator_role.h` |
| Pins of the keypad: open-drain rows, pull-ups, backlight, 2 ms timer | `projects/keypad/src/gpio_keypad.cpp` |
| Transmit pin and pulse peripheral (RMT) | `projects/actuator/src/rmt_pulses.cpp` |

**Keys.** A timer with its own high-priority task reads every key each 8 ms, so
a web request or a reconnect in the main loop loses no key. The Overview shows
the longest time between two scans, and never which keys were pressed.

**RF.** The complete sequence is in the chip's pulse memory before it starts.
Software cannot stretch or repeat a pulse, and the sequence ends LOW by itself.
Outside a sequence the pin is an ordinary output at LOW. A sequence with the
wrong length, one that does not end, or a pin that is HIGH when it should be LOW
puts the actuator into `fault` until it is restarted. Before the firmware has
read a valid configuration nothing drives the pin, so a pull-down resistor at
the transmitter is required.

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
| Mosquitto broker and libmosquitto | system package; verified with 2.0.18 and 2.0.21 | `install.sh` | EPL-2.0 / EDL-1.0 |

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

**Size.** The keypad firmware takes about 1,294 KB of flash, the actuator
firmware 1,310 KB, 66 % of a slot, and each up to 43 KB of static RAM. The flash table (`min_spiffs.csv`) gives the firmware two slots of 1,966 KB, so that
an update can be written while the old firmware runs. The default table's slots
of 1,310 KB would be nearly full, and an update over the network cannot change
the table, so this is settled before the first board is flashed.

**Matter and Bluetooth.** An early image with only the MQTT client was 1,091 KB. Compiled as
C++17, our code expects `std::string` functions from libstdc++, but the linker
found copies in the SDK's precompiled Matter library first and pulled in Matter,
Bluetooth and mDNS with them. `projects/pio_libstdcxx_first.py` links libstdc++
ahead of the SDK libraries, and `scripts/check_firmware_link.py` fails if Matter
or the Bluetooth stack reappear.

### What has been verified

Results of 2026-12-29. "CI" is the GitHub Actions workflow in
`.github/workflows/ci.yml`, which repeats these checks on every pull request
and reports tool versions and results as annotations on the run.

| Check | Where | Result |
| --- | --- | --- |
| Native build with warnings as errors | Linux x86-64: Ubuntu 24.04, GCC 13.3.0 and Clang 18.1.3 | Clean |
| All CTest entries: 405 unit tests, 71 integration tests against Mosquitto 2.0.18 (12 lifecycle tests through each of libmosquitto and espMqttClient, 1 for a slow TCP handshake, 1 for an unknown broker name, 5 broker, 7 Logger, 17 credential data plane, 16 gate path; 5 of the last two groups use the real service programs), program and build checks | Linux x86-64: Ubuntu 24.04, GCC 13.3.0 | 487 of 487 pass |
| All unit tests and the gate path integration tests under AddressSanitizer and UndefinedBehaviorSanitizer | Linux x86-64: GCC 13.3.0 | Nothing reported |
| MQTT client, ESP32 node and key reader unit tests and all integration tests under ThreadSanitizer | Linux x86-64: GCC 13.3.0 | No data race reported |
| Fixtures, independent check | `scripts/check_fixtures.py`, Python standard library | 327 checks pass |
| ESP32 web interface in a browser, from first setup to a changed configuration, phone and desktop size | `opengate-ui-preview` (simulated hardware) with Chromium; a one-time scripted check, not part of the repository | Works |
| ESP32 platform code in Espressif's ESP32-C3 emulator: configuration in NVS, web server, restart, update over the network, wrong update password, return to the previous firmware after a crash, watchdog | QEMU, with a simulated radio because the emulator has none; a one-time check with the M4 code, not part of the repository | Works |
| Pin drivers in the same emulator: key scans while the main loop is blocked for 3 s, an RF sequence that never ends, a crash | QEMU, which has no pins and no pulse peripheral, so no waveform; a one-time check, not part of the repository | A scan at least every 9 ms; fault after 430 ms; restarts |
| Storage and mDNS calls in the same emulator: blank, stored and erased configuration, storage that was not initialized, two configurations of the largest size rewritten again and again, repeated registration of the name | QEMU; a one-time check, not part of the repository | As the node expects |
| Broker by its `.local` name in the same emulator with a real network connection to Avahi and Mosquitto: lookup, a name that does not exist, the broker's machine changing its address | QEMU with a simulated Ethernet port in place of Wi-Fi; a one-time check, not part of the repository | Address found within 8 ms; a missing name reported after 7 s while the main loop never paused longer than 1.5 ms; connected again 0.5 s after the loss was noticed |
| `install.sh`: first installation with all tests, installing again, an interrupted installation, a new password, an invalid configuration, a changed broker configuration; then refused login, killed services and broker, persistence, a client in a second network namespace that finds the broker by name before and after a change of the Pi's address | CI, Linux arm64 under systemd: Debian 13, which Raspberry Pi OS is based on (GCC 14.2.0, Mosquitto 2.0.21), and Ubuntu 24.04 (`scripts/test-pi-install.sh`) | All checks pass (2026-12-30) |
| ESP32 platform on a real ESP32-C3 Super Mini: the [M4 checklist](docs/M4-BENCH-CHECKLIST.md) | Reported by the project owner on 2026-12-23, without measured values | All work |
| Keypad, transmitter and the services on a Raspberry Pi 5: the [M5 bench guide](docs/M5-BENCH-GUIDE.md) | Reported by the project owner on 2026-12-30, without measured values | All work; the backlight not yet with its final circuit and pin |
| All CTest entries | CI, Linux arm64 as on the Pi 5: Ubuntu 24.04, GCC 13.3.0, Mosquitto 2.0.18 | 487 of 487 pass |
| All CTest entries; on macOS without the espMqttClient host tests, which are Linux only | CI, Linux x86-64 with newer tools (GCC 15.2.0, Mosquitto 2.0.22), and macOS on Apple silicon | Run for every pull request; see its annotations |
| Website: 50 Rust tests of its rules with SQLite; 8 tests of the built Worker with a local D1 database and a test sign-in service, in Chromium | Linux x86-64 and CI | Pass (2027-01-01) |
| Website with Cloudflare and Descope themselves | Needs the owner's accounts; see [INSTALL-WEBSITE.md](docs/INSTALL-WEBSITE.md) §5 | Open |
| Firmware: keypad and actuator compile, link and fit for the ESP32-C3, C++17 in effect for all 113 C++ files of each; no AsyncTCP, TLS, Matter or Bluetooth stack in the images; the platform's parts and one pin driver present | CI: PlatformIO Core 6.2.0 with the pinned platform and libraries above | Pass |

The arm64 run is on a hosted Linux machine, not on a Raspberry Pi 5.

Not on record yet: measured values from the bench, such as scan and blink times,
the timing of the transmit pin and the transmitter's frequency; the backlight
with its final circuit on GPIO 4; and the acceptance test of the whole system
(M6).
