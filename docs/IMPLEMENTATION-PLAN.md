# IMPLEMENTATION-PLAN.md — OpenGate v1 (v1.14)

## 1. First implementation and future target

The architecture is platform-independent at the MQTT boundary. This plan selects **one concrete implementation** for v1, avoiding parallel implementations of the same role. The requirement documents define behavior and wire contracts; this plan defines build targets, work order and acceptance gates.

| Component | v1 production target | Development/test target | Later target |
| --- | --- | --- | --- |
| MQTT broker | Raspberry Pi 5 | Local broker on macOS/Linux | Same MQTT boundary |
| Keycode Validator | Raspberry Pi 5, independent service | Same application on macOS/Linux | No change required for upstream LoRa |
| Stub Code Manager | Raspberry Pi 5, independent service | Same application on macOS/Linux with synthetic fixtures | Heltec ESP32-S3 + SX1262 (remote-source Code Manager) |
| Stub Logger | Raspberry Pi 5, independent service | Native macOS/Linux, isolated MQTT and JSON Lines file | Future archive/remote upload optional |
| Keypad | ESP32-C3 Super Mini + 3x4 keypad/backlight | Host-run logic and simulated GPIO/MQTT, then firmware | Same role |
| RF Gate Actuator | ESP32-C3 Super Mini + 310 MHz OOK transmitter | Host-run logic and simulated RF/MQTT, then firmware | Same role |

Run the four Pi components on the same Pi 5 in the initial deployment, but under independent processes and with no direct calls or shared application state between roles. Use one decision-producing Validator, one Code Manager, and one physical Actuator per gate area; multiple keypads may use the same area. Multiple independent actuators subscribing to the same open topic would all receive it and are not an intended v1 topology. A second gate requires a separate area. Use a dedicated trusted Wi-Fi/LAN, outbound Internet/NTP access, and a private broker.

The full Heltec manager is **not** a v1 firmware deliverable. The future remote hash index, block retrieval and push, LoRa/SX1262 transport and time updates can be introduced without revising the local Validator credential block/inventory mechanism. Do not add provisional LoRa packet formats or remote source dependencies to the v1 stub.

## 2. Implementation baseline

The project uses **C++17 for all first-party application components, portable libraries and native test harnesses**. The MQTT broker is an off-the-shelf Eclipse Mosquitto instance, not an application to implement. Shell scripts and optional development utilities may be used for orchestration; Python is not a deployed application dependency. PlatformIO's own build-tool dependencies are separate from application runtime dependencies.

* **Pi 5 / host:** Raspberry Pi OS 64-bit; C++17 for the Validator, stub Code Manager and stub Logger, with the same sources compiled natively on macOS and Linux for development. Use libmosquitto behind a common MQTT interface. Use CMake for the native build and CTest with a pinned C++ unit-test framework (GoogleTest recommended). CMake generates the selected native build system (e.g. Make); an optional Makefile may wrap common CMake commands but must not maintain a second independent source/dependency list. Deploy independent systemd services with local JSON configuration as in [REQ-NODE-CONFIGURATION.md](REQ-NODE-CONFIGURATION.md).
* **Broker:** Eclipse Mosquitto, MQTT 3.1.1, private listener on TCP 1883 run as a systemd system service, one shared site login, no per-node ACLs. Host development uses the same protocol/broker with isolated test configuration. Retained status/inventory support plus persistence across normal broker restarts; do not use retained events, feedback, credential provisions, open commands, results, audit decisions or diagnostic records. Use a 4096-byte maximum packet size; the largest message (a maximum-size compact inventory) is about 3,645 bytes as a packet. No offline application command queues; clean/nonpersistent operational sessions as specified in the node documents. Provision one real broker endpoint for v1; do not interpret endpoint lists as permission to use independently writable brokers. The broker service, login, persistence, packet limit and the no-TLS v1 choice are specified in [REQ-MQTT-BROKER.md](REQ-MQTT-BROKER.md).
* **ESP32:** Arduino framework for both ESP32-C3 Super Mini firmwares (not a standalone ESP-IDF project). Use Visual Studio Code with the PlatformIO IDE extension, the Espressif32 PlatformIO platform and `framework = arduino`. Each MCU application is its own PlatformIO project with `platformio.ini`, a C++ `src/main.cpp` containing `setup()` and `loop()`, and its verified board environment. Use Arduino platform services for Wi-Fi, scanning, mDNS, HTTP, time synchronization, persistent configuration (Preferences/NVS), watchdog and authenticated OTA. The RF adapter may use Arduino-ESP32's underlying Espressif timing peripherals (e.g. RMT) where necessary to meet the RF timing requirements without blocking. Such adapter code does not change the application framework or leak chip-specific dependencies into the portable core.
* **Common MQTT adapter session lifecycle (native and Arduino):** A connection generation starts on successful MQTT connection. Track connection, subscription acknowledgements and clock readiness reliably, independently of the bounded application-message queue. On observed Wi-Fi/MQTT disconnect invalidate the generation immediately; discard its queued incoming deliveries, partial message assemblies and pending outgoing publications (including unacknowledged QoS 1 publications). Do not retain old work for the next connection. Reject publishes while disconnected. On reconnect establish a new generation and restore subscriptions; process only deliveries from the active generation, and enable authorization/submission/actuation only when the role's required subscriptions are active and its other readiness checks pass. Publish fresh current status, state and inventory as required by the role, not cached outgoing packets. A disconnect within the same device boot does not reset the Actuator's consumed-ID store. QoS 1 retransmissions within a live session retain their original payload/IDs/times.
* **Native MQTT adapter:** Apply the common lifecycle to libmosquitto. Do not rely on the broker's clean-session flag to discard the client's own pending QoS 1 outbox. Reinitialize or recreate the client after disconnect as needed, restore callbacks, login, will and subscriptions, and prevent any previous-generation pending application publication from being transmitted after reconnect. Test deliberately losing a connection before PUBACK arrives. As implemented in M1: the lifecycle is one portable class (`ManagedMqttClient` in `opengate-core`) over a small transport interface, shared by both adapters; the libmosquitto transport creates a new client for every connection attempt, so an old outbox cannot survive. libmosquitto does not expose the DUP flag of incoming messages, so `dup` is always false on the Pi (no v1 rule depends on it), and it refuses a keepalive below 5 seconds.
* **JSON:** Use **nlohmann/json** (MIT, header only), pinned at `3.12.0` for host and firmware, only through the `opengate/json.h` wrapper in `opengate-core`. The wrapper never throws, limits input size and nesting depth, and rejects duplicate member names, which the wire and configuration rules call malformed; nlohmann/json alone silently keeps the last duplicate, so the wrapper detects duplicates in the parser callback. Use the order-preserving object type so logged records keep their published member order.
* **Arduino MQTT adapter:** Use **espMqttClient** (bertmelis/espMqttClient, MIT), pinned at `1.7.3` in each MCU project's `lib_deps` (`bertmelis/espMqttClient@1.7.3`). Its manifest requires AsyncTCP (LGPL-3.0) and it always compiles its asynchronous transport, so PlatformIO installs and compiles AsyncTCP even when only the synchronous class is used; pin it as well (`ESP32Async/AsyncTCP@3.6.1`) and confirm in M1 that none of it is linked. M1 result: with the adapter linked, the compiled AsyncTCP object still left a static initializer and its queue in the image although nothing calls it; `projects/pio_no_asynctcp.py` therefore leaves `AsyncTCP.cpp` and `espMqttClientAsync.cpp` out of the build, and `scripts/check_firmware_link.py` checks every linked image's map for AsyncTCP code. It meets the requirements: MQTT 3.1.1, QoS 1 publication and subscription, LWT, clean sessions (default), incoming `qos`/`dup`/`retain` flags, and payloads of any size delivered in chunks. PubSubClient alone is unsuitable because it publishes at QoS 0 only. A host test against Mosquitto 2.0.18 (2026-12-20) confirmed QoS 1 grant and delivery, the retain flag on a retained delivery, a 6000-byte retained payload reassembled from 5 chunks, and a retained LWT on abrupt loss. Use it as follows:
  * Use the synchronous `espMqttClient` class with its internal FreeRTOS task (the default on ESP32), not `espMqttClientAsync` (extra AsyncTCP dependency) or `espMqttClientSecure` (no TLS in v1; see [REQ-MQTT-BROKER.md](REQ-MQTT-BROKER.md) §6). Its blocking TCP connect runs on that task, not in the keypad/RF/watchdog loop.
  * **Required:** build with `-D EMC_MAX_TOPIC_LENGTH=192`. The library's buffer for an incoming topic defaults to 128 bytes; an inventory topic with a 64-character area and node_id is 159 bytes.
  * **Required:** build with `-D EMC_ALLOW_NOT_CONNECTED_PUBLISH=0` so a publish while not connected fails (returns 0) instead of being queued.
  * **Required:** call `clearQueue(true)` in the `onDisconnect` callback. Otherwise the library keeps unacknowledged QoS 1 publications and sends them after the next connect, even with a clean session, which would violate the no-offline-queue and no-replay rules. Both behaviors were reproduced and the two settings verified in the host test.
  * Callbacks (`onMessage`, `onConnect`, `onDisconnect`, ...) run on the library's task. The adapter must not touch application state from them: copy topic, payload, flags and connection generation into a bounded FreeRTOS queue (or equivalent) and process them in the main loop. Drop and count application messages when the queue is full; never block the callback. Maintain reliable synchronized adapter lifecycle state (disconnect, reconnect, subscription acknowledgement) outside that lossy queue, so queue saturation cannot hide a disconnect or make an earlier generation's message eligible for processing. The main loop checks that state before processing and before RF admission; on observed loss it applies the role's disconnect/abort rules. Publishing from the main loop is safe (the library guards its outbox with a semaphore).
  * Reassemble chunked payloads using the callback's `index` and `total`. Reject and count any message whose `total` exceeds the adapter's bounded inbound limit (at least 1024 bytes; ESP32 roles only receive keypad feedback and open commands). Pass `retain` and `dup` to the portable core unchanged.
  * The library does not reconnect by itself. The adapter drives `connect()` with nonblocking backoff and walks the configured broker candidates with `setServer()`. Topic, payload, credential and will buffers passed to the library must outlive the client (it stores pointers). Set the will to the node's retained `offline` status at QoS 1.
  * The library also compiles natively on Linux, so adapter logic can be exercised on the host against Mosquitto in M1. M1 does this in `tests/integration` (same library release, same required settings, a thread in place of the library's task). The Linux port does not notice a closed socket by itself, so there a lost connection is detected by the keepalive; the tests use a 1-second keepalive. On-target build and runtime tests on the ESP32-C3 remain required in M0/M1 before firmware integration (Arduino core version, memory use, behavior under Wi-Fi loss).
  * **Fallback:** if espMqttClient fails on-target verification, use the ESP-IDF `esp-mqtt` client bundled with Arduino-ESP32 behind the same adapter interface; it has not been evaluated yet. Do not silently downgrade QoS or weaken the retained-command rejection and offline-queue rules to fit a library.
* **Versions and language standard:** Pin compatible versions of PlatformIO's Espressif32 platform, Arduino-ESP32 framework/toolchain, third-party libraries, native build dependencies and broker in checked-in manifests/setup instructions. Require C++17 in CMake targets (`CMAKE_CXX_STANDARD=17`, required, with no compiler extensions in portable code) and explicitly configure the PlatformIO environments to use C++17 (e.g. remove the older default `-std` flag using `build_unflags` and set `-std=gnu++17` in `build_flags`). M0 found that with `platformio/espressif32` 8.0.0 `build_unflags` does not remove the framework's own `-std=gnu++2b`/`-std=gnu++2a` flags, which follow `build_flags`; `projects/pio_cxx17.py` therefore puts `-std=gnu++17` last on every C++ compile command, and `scripts/check_firmware_flags.py` checks the standard in effect. The verified versions are listed in the README. Verify actual compiler flags and a compile-time C++17 check on both targets; do not rely on tool defaults. Select a framework/toolchain combination compatible with C++17. Do not guess exact SDK/library versions or production pin assignments. Confirm the correct ESP32-C3 Super Mini board profile, flash/USB settings and GPIO availability and pin the verified board environment; a custom board definition is acceptable if required. The Heltec ESP32-S3 board environment and LoRa stack are added only when its manager enters scope.

### 2.1. Repository structure: shared libraries and independent projects

Use a monorepo, with a single copy of shared source code and a separate project directory for each deployable component. Do not copy library sources into MCU project directories or maintain a separate host implementation. The planned structure is:

```text
opengate/
  README.md
  CMakeLists.txt                    # root native/host build and test entry
  opengate.code-workspace           # VS Code workspace, optional convenience
  docs/
  libraries/
    opengate-core/
      CMakeLists.txt                # portable library target
      library.json                  # PlatformIO package manifest
      include/opengate/             # public interfaces, models, role headers
      src/                          # portable protocol and role logic
    opengate-posix/
      CMakeLists.txt                # native platform adapter library
      include/opengate/posix/
      src/                          # libmosquitto, files, clock, service helpers
    opengate-arduino/
      library.json                  # shared ESP32 Arduino library
      include/opengate/arduino/
      src/                          # Wi-Fi, HTTP UI, NVS, MQTT, time, OTA
  projects/
    keypad/
      platformio.ini
      src/                          # keypad hardware adapter / composition
        main.cpp
    actuator/
      platformio.ini
      src/                          # RF hardware adapter / composition
        main.cpp
    validator/
      CMakeLists.txt
      src/main.cpp                  # Validator service entry / composition
    code-manager/
      CMakeLists.txt
      src/main.cpp                  # stub Manager service entry / composition
    logger/
      CMakeLists.txt
      src/main.cpp                  # configurable JSON Lines logger
    mqtt-broker/
      mosquitto.conf.example        # reference deployment file; no secrets
  config/
    examples/                       # placeholder-only node JSON files
    systemd/                        # installation units
  tests/
    fixtures/                       # canonical wire messages, block bytes/hashes
    unit/                           # C++ tests of shared libraries and logic
    integration/                    # isolated broker, C++ virtual node harnesses
    CMakeLists.txt
  scripts/                          # repeatable build/test/install commands
```

The future Heltec firmware becomes another project (e.g. `projects/code-manager-heltec/` with its own `platformio.ini`). Keep the v1 Pi stub as a host development/reference fixture; the future deployment must still have only one authoritative manager per area. The Heltec can reuse the portable Code Manager logic and Arduino platform library; upstream LoRa and remote-source functionality belong in the future manager module/adapters.

### 2.2. Library and dependency boundaries

* `opengate-core`: shared protocol types, parsing/serialization, credential encoding/validation, CRC/Base64/SHA interfaces or portable implementations, inventory comparison, state machines, configuration schema, command admission, replay-store abstraction and RF schedule building. Place the portable role-specific logic in separate modules within this library so each executable/firmware uses only the roles it needs. Avoid platform-specific headers, filesystem paths, real network clients, GPIOs, Arduino classes, `String`, direct wall-clock access and OS threading in public core interfaces. Use standard C++17 types, explicit errors and bounded resource usage suitable for MCU builds; do not require exceptions or filesystem support in portable code. Implement each wire encoding and validation rule once. Share test vectors across all builds.
* `opengate-posix`: wraps native transport (libmosquitto), file-backed config/storage, clocks and native service lifecycle. Used by the three Pi application projects and host integration harnesses. These services do not directly call each other or share domain state; MQTT remains the only inter-node operational communication.
* `opengate-arduino`: common ESP32 Arduino platform services and three-tab provisioning UI. Encapsulate Arduino-specific MQTT, Wi-Fi, time, NVS, HTTP, OTA and watchdog code; each MCU's electrical drivers remain in its project if not reusable. Both MCU projects depend on this library and `opengate-core`. Board-specific pins and settings are managed through the existing configuration requirements rather than fixed in source.
* Both platform libraries depend on the portable core, never the reverse; neither platform library depends on the other. Projects choose the platform adapters and role modules at composition time. Inject a wall clock, monotonic clock, ID generator, MQTT interface, durable storage and GPIO/RF output wherever relevant. Use UTC integer milliseconds for wire timestamps and monotonic durations locally. V1 assumes synchronized clocks: Pi and host services treat the OS wall clock as valid (time sync is OS-managed) and need no synchronization check; an ESP32-C3/S3 node treats its RTC-backed wall clock as not ready while it reads earlier than the build date of the running firmware (the RTC has no battery and starts at 1970 after a power cut), and as valid from then on ([REQ-ESP32-COMMON.md](REQ-ESP32-COMMON.md) §6).
* Share portable JSON and digest/CRC implementations where practical; if platform-backed primitives differ, keep one core contract and verify identical behavior using the same cross-platform fixtures. Do not bring POSIX-only dependencies into MCU builds. Pin external dependency versions, document their licenses, and avoid duplicate or vendored copies of first-party shared sources.

### 2.3. Build and development workflow

**Native (macOS/Linux/Raspberry Pi 5):** root CMake imports the portable and POSIX libraries once using `add_subdirectory` and links them to independent native executables, unit tests and integration harnesses. It must not require Arduino, PlatformIO or attached hardware to build. A developer can build a single component target or all host components. Standard root-level commands to implement and document:

```sh
cmake -S . -B build/host -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON
cmake --build build/host --parallel
ctest --test-dir build/host --output-on-failure
```

For the Pi installation use the same root native build in Release mode and install only the production services and appropriate example/config files. `install.sh` does this in one step, after running all tests ([INSTALL-PI5.md](INSTALL-PI5.md)). Configure the integration suite to start/stop an isolated local broker, not a deployed broker.

**MCU (VS Code + PlatformIO):** open `projects/keypad` or `projects/actuator` directly as a PlatformIO project in VS Code; a multi-root workspace may expose both projects, native sources and shared libraries without merging the firmware targets. Each project declares its own board environment and includes both in-repository libraries as local linked dependencies using `lib_deps`. Prefer PlatformIO's `symlink://` package mechanism, referencing the original library directories using relative paths or a supported project-directory variable (no developer-specific absolute paths). Each PlatformIO library has a `library.json` manifest with name/version and standard `include/` and `src/` directories. CMake and PlatformIO compile the same core source files. Validate the local links, including rebuilding after a core edit from either MCU project, early in M0.

Illustrative fragment from an MCU project (not a complete, tested board configuration):

```ini
[env:esp32c3_supermini]
platform = espressif32
framework = arduino
; Select and pin the verified board ID/platform version in M0.
; Configure C++17 build flags for the selected toolchain.
lib_deps =
    symlink://../../libraries/opengate-core
    symlink://../../libraries/opengate-arduino
; Pin the chosen Arduino MQTT and any other external dependencies.
```

Run build-only commands independently of connected devices (from the repository root):

```sh
pio run -d projects/keypad
pio run -d projects/actuator
```

Open the relevant PlatformIO project and use Build, Upload, and Serial Monitor in VS Code, or the equivalent CLI instructions (e.g. `pio run -d projects/keypad -t upload` for an explicitly selected, connected keypad). Verify board and port before uploading; do not automatically flash or energize an actuator as part of a normal build or test. Verify serial settings and monitor command on the actual boards. Runtime provisioning remains through the shared configuration UI, not build flags.

Implementation references: [PlatformIO library packaging](https://docs.platformio.org/en/latest/librarymanager/creating.html), [local linked packages](https://docs.platformio.org/en/latest/core/userguide/pkg/cmd_install.html#local-folder), [build flags](https://docs.platformio.org/en/latest/projectconf/sections/env/options/build/build_flags.html), and [PubSubClient's publish limitations](https://github.com/knolleary/pubsubclient#limitations).

Keep generated native build directories, PlatformIO `.pio/` directories, per-developer editor settings, local configuration/secrets and device-specific upload-port overrides out of version control. Provide checked-in, path-portable workspace/build settings, not machine-specific paths. Document the exact commands and versions in the README during M0. The directory tree and command examples specify the desired implementation deliverables; they are not claims that the code or builds already exist.

## 3. Implementation milestones (in dependency order)

### M0 — Contract and build foundation

* Freeze the architecture and node requirement documents, including [REQ-ARCHIVE-NODE.md](REQ-ARCHIVE-NODE.md), and [REQ-NODE-CONFIGURATION.md](REQ-NODE-CONFIGURATION.md) for the first build. Mark deferred features explicitly; do not invent undocumented wire fields or change the meaning of an existing topic.
* Before implementing affected portions, settle remaining protocol details. Duplicate-code matching (Validator §4) and actuator state values and transitions (Actuator §4.4) are now specified. The broker configuration is specified in [REQ-MQTT-BROKER.md](REQ-MQTT-BROKER.md). These are specification tasks, not reasons to postpone unrelated pure-logic work.
* Set up repeatable macOS/Linux C++17 development instructions; create root CMake/CTest build, portable library targets, three native application targets, and separate Arduino/PlatformIO MCU project skeletons. Verify C++17 compiler settings, local linked-library builds after a shared-source edit, board/toolchain selection and Arduino MQTT library capabilities. Document supported platforms and exact dependency versions after verification.
* Implement common fixture files with canonical block 0 bytes, empty block, CRC/SHA values, valid and invalid event/feedback/open/result/inventory messages and timestamp-boundary examples taken from requirements. Use only synthetic codes, RF disabled.

**Exit:** clean checkout runs the CMake/CTest host test entry point on macOS and Linux (or clearly report an untested host); both Arduino/PlatformIO project skeletons compile in C++17 using the same local core sources, and fixture validity is independently checked. Report any unobtainable toolchain as a blocker; no upload or connected hardware required for this gate. No production dependencies on real credentials, network or hardware.

### M1 — Local broker and service/configuration foundation

* Run an isolated Mosquitto broker for integration tests with a generated test password and a temporary state directory. Configure production listener access, the shared non-anonymous login and persistence. Restrict tests to loopback/isolated test network; never connect automated tests to deployed equipment.
* Implement a common C++ configuration model and validation, portable MQTT interface and native libmosquitto adapter, Pi file config reader, logging with secret redaction, clock/readiness, status/LWT and reconnect lifecycle. Validate the Arduino MQTT adapter against the same message constraints, using a supported test environment or target bench if necessary, without gate hardware. Test the shared configuration model natively; no web UI or physical keypad/RF prerequisites yet.
* Test authenticated connections, refused anonymous and wrong-password connections, the logger's configured subscriptions and credential-topic exclusions, a maximum-size inventory within the 4096-byte packet limit, MQTT QoS/retention, reconnect behavior, and no delivery of stale operational messages from an offline application queue. Exercise both adapters' common lifecycle: disconnect before PUBACK, publish while disconnected, reconnect with newly established subscriptions, discard old queued incoming deliveries and partial assemblies, and saturate the application queue while changing connection state. Confirm that lifecycle loss cannot be masked and no prior-generation unacknowledged publication is sent in the new generation.

* Implement the native stub Logger per [REQ-ARCHIVE-NODE.md](REQ-ARCHIVE-NODE.md): configurable subscription filters, local JSON Lines output, missing-site enrichment and safe failure/reconnect behavior. Test with synthetic object messages and diagnostic publications, including no valid wall clock. Implement the shared diagnostic message/publisher helper (one logical boot record per boot after first connect, optional error/recovery records) for Pi services and the portable node logic.

**Exit:** broker harness, configuration and Logger unit/integration tests pass; sample Pi service files, broker install instructions and repeatable startup/shutdown documented.

### M2 — Credential data plane (Pi)

* Implement packed-entry encoding/decoding, CRC/Base64/validation and inventory SHA-256 behavior from [REQ-KEYCODE-VALIDATOR.md](REQ-KEYCODE-VALIDATOR.md) §§2–3.
* Implement Validator durable atomic local blocks and startup recovery, Code Manager desired fixture table and comparison/repair, timed and post-update inventory reports.
* Run both real Pi credential applications on host with the local broker. Exercise both startup orders, missed updates, corrupt blocks, nonzero stale indices, duplicate repairs, manager offline, service and broker restarts. Assert consistency between reported hashes and active local bytes; no authorization from corrupt/empty data.

* As implemented in M2: the entry, block, message, table and both role modules are portable code in `opengate-core`; only the block files are in `opengate-posix`. Choices the requirements leave open:
  * **Block files.** One file per provisioned block in `data_dir`: `block-NN.bin`, 208 bytes (marker `OGB1`, the 200 block bytes, their CRC-32 most significant byte first), replaced by writing a temporary file, syncing it, renaming it over the old file and syncing the directory.
  * **Data directory guard.** The Validator creates the last component of `data_dir` when missing, holds an exclusive lock on it while running, and records its area and node ID in `owner.json`; with another identity it refuses to start (exit status 78) and changes nothing ([REQ-NODE-CONFIGURATION.md](REQ-NODE-CONFIGURATION.md) §3.3: no accidental reuse across areas, no automatic deletion or copying).
  * **Faulty stored block.** It is left on disk, treated as empty and reported at every start until a block for that index is next received. At such an index even bytes equal to the active (empty) block are committed once, so that storage again holds the active block; Validator §3.2 step 2 otherwise applies unchanged.
  * **Post-install report.** Sent 1000 ms after the first change since the last report, within the specified 5000 ms, so that a burst of repairs gives one report. A report that could not be handed to the MQTT library is tried again after 1000 ms.
  * **Refused subscription.** If the broker refuses either of the Validator's subscriptions (blocks, and since M3 keypad events) it publishes no inventory and accepts no code on that connection.
  * **`update_id`.** 128 random bits from the operating system, as 32 hexadecimal digits.

**Exit:** fixture table reconciles automatically in either startup order; cached valid blocks survive restart; all credential-plane unit and integration tests pass.

### M3 — Authorization and physical-node logic (host simulation)

* Complete Validator event validation, deterministic lookup, correlated feedback, credential-free audit and original-event-derived five-second command contract. Run the stub Logger with configured audit/command/result/diagnostic filters; assert expected JSON Lines, site tagging, exclusion of raw credentials and unaffected authorization with logger offline or unwritable.
* Implement portable Keypad state machine, debounce and feedback/LED scheduler as in [REQ-KEYPAD-ESP32.md](REQ-KEYPAD-ESP32.md), and Actuator command parser, freshness/in-RAM deduplication with the issued-before-boot guard, state/result logic, and RF schedule builder as in [REQ-GATE-ACTUATOR.md](REQ-GATE-ACTUATOR.md).
* Wire virtual keypad and actuator to the same broker through test adapters invoking the actual portable logic, not independent reimplementations of the state machines. Simulate output and inject clocks; preserve QoS, non-retention and clean sessions. Cover wrong codes, valid code, leading zeroes, multi-key/overlength entry, trailing #, delayed/mismatched/duplicate feedback, boundary timeouts, malformed/stale/duplicate/busy open commands, restart and persistence failures, disconnect/abort. Verify at most one simulated RF schedule per eligible logical request within a single actuator boot and no RF schedule for invalid requests. Across reboot verify the existing time/boot guards under synchronized clocks, not persistence of command IDs. Exercise two keypads in one area and cross-area isolation.

* As implemented in M3: all three roles are portable code in `opengate-core` (`validator_decisions`, `keypad_matrix`, `backlight`, `keypad_node`, `rf_schedule`, `consumed_ids`, `actuator_node`, and the shared wire contracts in `gate_messages`). The virtual nodes in `tests/support` only add simulated switches, RF and clocks. Choices the requirements leave open:
  * **Loop order.** `KeypadNode::poll()` and `ActuatorNode::poll()` are complete main-loop turns, so the specified order (due timeouts, then the key, then feedback) is part of the portable logic and not left to each firmware.
  * **Command after feedback.** The Validator publishes feedback, open command and audit record in that order. If the deadline passes or the connection ends between the first two, the command is withheld for good; the keypad may then show the accepted pattern although the gate does not open. This is accepted: the RF link is one-way, so the pattern is best effort in any case.
  * **Audit reason.** A code that is not 4-6 digits makes the event malformed (`malformed_event`); `invalid_code` means a well-formed code without a match.
  * **Several keys.** Overlap is judged on debounced scans. Two keys down for less than 30 ms during fast typing are not an error; from 30 ms they are. A gap of more than 30 ms between scans restarts the debounce time.
  * **`*` without an entry** gives the ordinary key pulse.
  * **Actuator hardware fault.** Latched until restart. A new command is still checked and consumed in the normal order and is then answered with status `fault`, reason `hardware_fault`; one `hardware_fault` diagnostic is published. Unusable RF settings have the same effect.
  * **RF finished, connection already lost.** If a sequence played to its end before the loss was noticed, it counts as completed: no `rf_aborted` diagnostic, and no result on the next connection.
  * **IDs of refused commands.** Only commands that pass every time guard are recorded. Malformed, retained and stale ones do not use up consumed-ID capacity.

**Mandatory M3 replay, freshness and reconnect tests** (use injected UTC/monotonic clocks, simulated RF and an isolated broker; no additional startup holdoff or hardware RTC required):
 
| Case | Expected behavior |
| --- | --- |
| Same logical command delivered repeatedly, including QoS 1 DUP flag variants | Exactly one simulated RF sequence; original ID and timestamps unchanged; duplicate deliveries do not start RF. |
| Wi-Fi loss/roaming or MQTT reconnect within the same boot, then duplicate delivery | Consumed-ID store retained; no second RF sequence. A genuinely fresh new ID may execute after the new subscription is active and all readiness/time checks pass. |
| Disconnect before PUBACK; reconnect; attempt publish while disconnected | Previously queued/unacknowledged outgoing commands, keypad events, feedback and results are not retransmitted in the new generation; disconnected publication fails. |
| Pending incoming command/feedback or partial assembly from an old connection; queue full on disconnect | Invalidate old generation, discard old work; disconnect is observed even when the application queue is full; do not start RF or accept old feedback. |
| Connection lost after command consumption but before RF start, or during RF | No new RF on reconnect; abort any in-progress sequence, force output LOW and never resume. No `aborted` result is published later; one `rf_aborted` diagnostic is published on the next connection (Actuator §4.4). |
| Actuator reboot (power cycle, software reboot, OTA) | Empty RAM consumed-ID store; no flash writes or resumed sequence. Reject pre-boot/stale commands using Actuator §4.3 time guards with consistent synchronized clocks; do not assume persisted ID history. |
| Clock unavailable after reboot (earlier than the firmware's build date) | Do not transmit. Once clock is valid and the subscription is active, evaluate new commands normally under the existing freshness/boot guards; no added fixed ten-second delay. |
| Exact freshness boundaries | With other checks passing, accept at age 4999 ms (5000 ms lifetime), reject at age 5000 ms/expiry equality; permit future skew 1000 ms, reject 1001 ms; reject an issued time one millisecond below the boot guard and allow equality at that guard. |
| A new command rejected while RF busy; retry after RF completes | ID was consumed on busy rejection; retry cannot open later. |
| Consumed-ID capacity reached; pruning | No younger record evicted; reject when full; prune only after expiry plus the specified grace period with valid clock. |

**Exit:** all mandatory corresponding host tests pass; an end-to-end host test submits the synthetic credentials and confirms feedback, command, credential-free audit, simulated RF completion and subscribed log records; rejected attempts produce no simulated RF. Time-based tests use fake clocks rather than real 30-minute waits.

### M4 — Common ESP32 platform and provisioning

* Bring up the shared Arduino/PlatformIO library for ESP32-C3: configuration NVS, station connection, ranked Wi-Fi scanning, broker failover, NTP, mDNS, watchdog, authenticated OTA, HTTP interface and common boot/fault diagnostic publication.
* Deliver first-boot/recovery SoftAP at `http://192.168.1.1/`, plus normal station UI at `http://<mdns_name>.local/` with Overview, Wi-Fi Scan and Configuration tabs. Follow [REQ-ESP32-COMMON.md](REQ-ESP32-COMMON.md) and [REQ-NODE-CONFIGURATION.md](REQ-NODE-CONFIGURATION.md) including protected setup, recovery, save/reboot, validation and secret handling. Do not add a web gate-open action.
* Native CMake/CTest tests cover configuration/state logic; use PlatformIO to build both independent Arduino firmware projects against the same portable core. On a real ESP32-C3 Super Mini verify provisioning from blank flash, AP scan, persistence, wrong Wi-Fi recovery, mDNS page, reset/reconnect, OTA and watchdog.

* As implemented in M4: the whole node is portable code in `opengate-core` (`esp32_node` with `station_manager`, `wifi_networks`, `config_store`, `config_form`, `web_app`, `web_page` and `build_date_clock`), and `opengate-arduino` only implements its small interfaces with the ESP32's radio, flash, web server, mDNS, NTP, update and watchdog functions. The host tests run the same node code with a simulated radio, flash and updater. Fixed values are in [REQ-NODE-CONFIGURATION.md](REQ-NODE-CONFIGURATION.md) §6.2. Choices the requirements leave open:
  * **No hardware roles yet.** Both firmwares join Wi-Fi and MQTT with their own identity and subscriptions, and publish status and diagnostics, but configure no GPIO, scan no keys and cannot transmit. The Overview says so and the node never reports itself ready. An actuator publishes no `actuator/state`. M5 replaces this placeholder by `KeypadNode` and `ActuatorNode` with their drivers.
  * **Access point and station IP never coexist.** The recovery access point is stopped before a station address is used, and the station pauses while someone uses the recovery page, because a connection attempt can move the access point to another channel.
  * **Forced setup** (serial command) lasts until the next restart and is not stored.
  * **Storage.** Two copies in NVS with generation and checksum, written alternately and read back; the newest valid one counts. An interrupted save leaves the old configuration. Saving an unchanged configuration writes nothing. NVS is not encrypted: someone with the board in hand can read the passwords out of the flash.
  * **After `reset-credentials`** the node stays in setup until a new administrator password is saved.
  * **Web page.** Everything is in the firmware, with a strict content security policy. Requests are answered by the main loop, one at a time; a slow or stuck browser holds up other browsers for a few seconds but never the main loop.
  * **Update.** ArduinoOTA's protocol (`espota`), started only when the node agrees: station mode, role idle. The node closes its MQTT session and forces its outputs safe before the first byte is written, and restarts afterwards. The transfer is authenticated but not encrypted, like all v1 traffic on the private network.
  * **Trial start and rollback**, and the larger application slots, as in [REQ-ESP32-COMMON.md](REQ-ESP32-COMMON.md) §5.
  * **Diagnostics.** `boot` (with reset reason and firmware version), `clock_ready` when the clock became ready after the start, `wifi_recovered` after a recovery access point, `update_failed`.
* Hardware checks for the exit are listed step by step in [M4-BENCH-CHECKLIST.md](M4-BENCH-CHECKLIST.md). On 2026-12-23 the project owner reported that they all work on real hardware.

**Exit:** a blank ESP32 can be configured without modifying or rebuilding firmware; same UI is accessible after commissioning; valid configuration survives power cycling; invalid/recovery/OTA conditions do not cause unintended actuation. Report hardware results separately from native tests.

### M5 — Hardware integration

* Record actual board revisions, pin availability and wiring in board/profile documentation. Confirm safe idle levels, electrical compatibility and power supplies before driving attached hardware. Assign all eight keypad/backlight pins and one RF TX pin through the UI. The role-specific requirements govern GPIO use. The setup form is pre-filled with the site's pins ([REQ-NODE-CONFIGURATION.md](REQ-NODE-CONFIGURATION.md) §3); the installer confirms or changes them.
* Keypad: use non-blocking matrix driver and backlight adapter with the portable state machine. Measure scan/debounce and blink patterns, including during network reconnection and web scanning.
* Actuator: use timing peripheral/driver with portable schedule, in-RAM consumed-ID store with the issued-before-boot guard (no flash writes), safe LOW during boot/reset/recovery, no retry/resume on crash or disconnect. Validate timing with logic analyzer or oscilloscope; default RF schedule is 330000 µs. Verify the actual transmitter frequency and receiver compatibility. Initial tests use an isolated bench with no live gate connected; no automatic gate actuation during firmware start/update.
* Pi 5: install and start Mosquitto plus Validator, Manager and Logger systemd services using real installation config (synthetic codes in a test deployment only); verify persistence, time synchronization and automatic recovery after restart.

* As implemented in M5: the roles are portable code in `opengate-core` (`keypad_role` with `key_reader`, `actuator_role` with `rf_player` and `rf_symbols`), tested on the host with the whole node and simulated pins. Each firmware project adds only its pin driver: `projects/keypad/src/gpio_keypad` and `projects/actuator/src/rmt_pulses`. Choices the requirements leave open:
  * **Key scanning beside the main loop.** A 2 ms timer in its own high-priority task scans one row per step (every key each 8 ms) and debounces; the main loop fetches the key presses. Web requests, Wi-Fi scans and reconnects in the main loop cannot delay it. Rows are open-drain outputs, columns use the chip's pull-ups.
  * **Keypad out of service.** In setup, recovery, during an update and before a restart the rows are released, keys have no effect (now or later) and the backlight is OFF. In operation it is steadily ON as specified, also without Wi-Fi or broker.
  * **RF from the pulse peripheral (RMT).** The whole sequence is loaded into the chip's pulse memory before it starts, in 1 µs steps, so its timing does not depend on software, and it ends LOW by itself. The pin is connected to the peripheral only during a sequence and is a plain output at LOW otherwise.
  * **RF supervision.** A sequence that ends more than 1 ms early, takes 100 ms longer than scheduled (also when that is only noticed afterwards), does not start, or leaves the pin HIGH is a hardware fault: pin LOW, `fault` until the next restart.
  * **Loss of the connection.** Whatever ends it (Wi-Fi, a new address, the broker, setup, an update, a restart), the RF output is cut first and the command counted as aborted; only then does the cleanup of the network and MQTT begin, which can take time.
  * **Recovery of the common platform.** Added after a review: a recovery access point that does not stop, storage that cannot be read, an update request that expires, a failed mDNS registration and an address change while associated are each handled without a restart ([REQ-ESP32-COMMON.md](REQ-ESP32-COMMON.md) §§2–5). One limit remains outside our code: if the chip's storage partition itself has no usable structure, the Arduino core erases it before our firmware starts, and the device then really is empty.
  * **Restart and crash.** Before a planned restart the pin is LOW. A crash or watchdog reset drives it LOW before the crash report is printed. Nothing is resumed. While the chip starts, and on a board without a valid configuration, the pin is not driven; the external pull-down resistor on DATA keeps it LOW and is required ([M5-BENCH-GUIDE.md](M5-BENCH-GUIDE.md) §2).
  * **Limits.** `tx_gpio` only on pins that nothing pulls or drives HIGH while the chip starts; a sequence of at most 1.5 s, so that every valid configuration fits into the pulse memory ([REQ-NODE-CONFIGURATION.md](REQ-NODE-CONFIGURATION.md) §6.2).
  * **Broker by name.** Requested after the first bench tests: the nodes reach the broker by the Pi's mDNS name, and the broker listens on all addresses, so no address is fixed. The lookup is the network stack's one-shot multicast query, on the MQTT library's own task (`BrokerClient` in `opengate/arduino/esp_mqtt_transport.h`). The framework's lookup was replaced because it hides a missing name behind a timeout.
  * **Overview.** Counters for entries, keys, transmissions and faults, the longest time between key scans, the longest pause of the main loop, and the measured length of the last sequence. Never which keys were pressed.
  * **Pi services.** `scripts/check-pi-services.sh` checks an installation and, on request, kills and restarts everything. CI runs the documented installation under systemd on Linux arm64 (`scripts/test-pi-install.sh`). This showed that a service with an invalid configuration was restarted forever; the units no longer check it in `ExecStartPre`, where systemd ignores the exit status that prevents a restart.
* Wiring, electrical checks and the tests for the exit are in [M5-BENCH-GUIDE.md](M5-BENCH-GUIDE.md). On 2026-12-30 the project owner reported that all of them have been run and work, without measured values. **M5 is closed on this report.** Carried over: the backlight's circuit is still to be changed and its pin moved from GPIO 8 to GPIO 4, and the measured values are to be recorded with the M6 results.

**Exit:** both PlatformIO firmware builds, documented electrical checks and hardware requirement tests pass on actual devices; Pi CMake-built services operate reliably on target. Unmeasured RF/electrical behaviors remain open, not claimed as verified.

### M6 — Integrated bench acceptance and handoff

* On the dedicated test network use the Pi 5 and two ESP32-C3 Super Minis together. Exercise accepted/rejected input, two-second feedback, expiry and duplicate suppression, correct RF timing, credential recovery and node/broker outage/reboot. Confirm logger append/restart, site tagging, subscribed boot/error/decision records without credentials, status/diagnostics and configuration recovery, with no physical actuation in failure cases. Test on an isolated receiver or equivalent RF bench before any live gate receiver test.
* Capture test results, firmware/build identifiers, versions, known limitations and logs with secrets removed. Supply install/provision/recovery instructions and independent command-line instructions for CMake/CTest unit tests, ephemeral broker integration tests, PlatformIO firmware builds, deliberate VS Code/PlatformIO upload and serial monitoring, and hardware checks.
* A real HOA installation requires replacement of synthetic fixture credentials with an appropriate production credential source, confirmation of RF configuration, and supervised commissioning under the gate operator's safety requirements. V1 stub is a development/bench system, not a production credential source. Do not enable a live gate merely because simulated software tests pass.

**Exit:** all automated host and target build tests pass, bench checks completed or explicitly marked blocked, and all mandatory per-node tests accounted for. Final live commissioning is separate from coding-agent completion.

## 4. Coding agent execution and reporting

Each milestone should be a reviewable change with implementation, tests, and any necessary documentation updates in the same branch/PR. Run affected unit and integration tests after each milestone and the entire available suite before handoff. Report actual commands, pass/fail counts, skips and why; distinguish host logic tests, real broker tests, compiled firmware, hardware checks and supervised live commissioning. Never report hardware behavior as tested based only on simulation or compilation. If hardware, a selected board pinout or a required SDK is unavailable, finish and verify independent host work, list the blocker and leave the relevant hardware exit gate open.

## 5. Explicitly deferred

Future Heltec ESP32-S3/SX1262 Code Manager (remote partial-SHA index, block transfer, LoRa transport, ordering and revocation policy); LoRa time sync and offline clock policy; packet signing; QR/ALPR/admin, advanced archive/upload/retention tooling and state aggregation services not needed for the keypad-to-actuator v1 path; production credential management and live deployment. These are not hidden requirements for v1.
