# IMPLEMENTATION-PLAN.md — OpenGate v1 (v1.0)

## 1. First implementation and future target

The architecture is platform-independent at the MQTT boundary. This plan selects **one concrete implementation** for v1, avoiding parallel implementations of the same role. The requirement documents define behavior and wire contracts; this plan defines build targets, work order and acceptance gates.

| Component | v1 production target | Development/test target | Later target |
| --- | --- | --- | --- |
| MQTT broker | Raspberry Pi 5 | Local broker on macOS/Linux | Same MQTT boundary |
| Keycode Validator | Raspberry Pi 5, independent service | Same application on macOS/Linux | No change required for upstream LoRa |
| Stub Code Manager | Raspberry Pi 5, independent service | Same application on macOS/Linux with synthetic fixtures | Heltec ESP32-S3 + SX1262 (remote-source Code Manager) |
| Keypad | ESP32-C3 Super Mini + 3x4 keypad/backlight | Host-run logic and simulated GPIO/MQTT, then firmware | Same role |
| RF Gate Actuator | ESP32-C3 Super Mini + 310 MHz OOK transmitter | Host-run logic and simulated RF/MQTT, then firmware | Same role |

Run the three Pi components on the same Pi 5 in the initial deployment, but under independent processes and with no direct calls or shared application state between roles. Use one decision-producing Validator, one Code Manager, and one physical Actuator per gate area; multiple keypads may use the same area. Multiple independent actuators subscribing to the same open topic would all receive it and are not an intended v1 topology. A second gate requires a separate area. Use a dedicated trusted Wi-Fi/LAN, outbound Internet/NTP access, and a private broker.

The full Heltec manager is **not** a v1 firmware deliverable. The future remote hash index, block retrieval and push, LoRa/SX1262 transport and time updates can be introduced without revising the local Validator credential block/inventory mechanism. Do not add provisional LoRa packet formats or remote source dependencies to the v1 stub.

## 2. Proposed implementation baseline

These are recommended engineering defaults for the first coding pass, not constraints of the MQTT architecture. Confirm before starting implementation; if the project owner chooses an alternative, update this section and use one consistent stack.

* **Pi 5:** Raspberry Pi OS 64-bit; Python 3 for the Validator and stub Manager; Paho MQTT client; stdlib JSON, hashlib, zlib, time and filesystem facilities; pytest. Independent systemd services with local JSON configuration as in [REQ-NODE-CONFIGURATION.md](REQ-NODE-CONFIGURATION.md).
* **Broker:** Eclipse Mosquitto, MQTT 3.1.1, private listener on TCP 1883, authenticated per-node accounts and ACLs. Host development uses the same protocol/broker with isolated test configuration. Retained status/inventory support plus persistence across normal broker restarts; do not use retained events, feedback, credential provisions, open commands or results. Test a JSON payload of at least 4096 bytes plus topic/protocol overhead; use a default packet limit of at least 16 KiB. No offline application command queues; clean/nonpersistent operational sessions as specified in the node documents. Provision one real broker endpoint for v1; do not interpret endpoint lists as permission to use independently writable brokers.
* **ESP32:** C++17 application logic, ESP-IDF build system and SDK, board target `esp32c3` for both v1 firmwares. Use SDK platform services for Wi-Fi, mDNS, HTTP, NTP, NVS, watchdog, OTA and MQTT transport with QoS 1 support, and a verified hardware timing peripheral (e.g. RMT) for RF. Shared portable C++ logic with no ESP SDK headers in domain/state modules. Use CMake and CTest (or a pinned C++ test framework) for native tests. Use an `esp32s3` build target only when the future Heltec manager enters scope.
* **Versions:** Pin the selected tested SDK, compiler, Pi/Python dependencies and broker version in checked-in setup/build instructions and dependency manifests. Do not specify unverified exact SDK versions or GPIO defaults; confirm supported board revisions and available pins during the hardware stage.

Suggested repository layout (adapt only if a clearer existing structure develops):

```
docs/                       # requirements, this plan
firmware/
  common/                   # shared ESP provisioning UI, platform adapters
  core/                     # portable C++ state and protocol logic
  keypad/                   # ESP-IDF application and board profile
  actuator/                 # ESP-IDF application and board profile
pi/
  common/                   # config, clock, MQTT helpers
  validator/
  code_manager/
config/
  examples/                 # synthetic/placeholder-only node files
  broker/                   # reference listener and ACL configuration
  systemd/                  # installation units
tests/
  fixtures/                 # canonical messages, block bytes/hashes
  unit/                     # Python and C++ host tests
  integration/              # ephemeral broker, virtual node harnesses
scripts/                    # repeatable setup/build/test commands
```

Both platform implementations must test against common wire fixtures, not invent platform-specific variants. Share firmware modules between the two ESP32s; the Pi services may share helpers but not each other's domain state. Inject a wall clock, monotonic clock, ID generator, MQTT interface, durable storage and GPIO/RF output wherever relevant; keep business logic independent of drivers, threads and real time. Use UTC integer milliseconds for wire timestamps and monotonic durations locally.

## 3. Implementation milestones (in dependency order)

### M0 — Contract and build foundation

* Freeze the six node/architecture requirement documents and [REQ-NODE-CONFIGURATION.md](REQ-NODE-CONFIGURATION.md) for the first build. Mark deferred features explicitly; do not invent undocumented wire fields or change the meaning of an existing topic.
* Before implementing affected portions, settle remaining protocol details (exact audit record fields and treatment of submitted codes, deterministic duplicate-code matching, actuator/state exact values and transitions). Add a dedicated broker requirements document or extend the architecture with a normative per-role ACL matrix, listener configuration and restart semantics if needed; the baseline in §2 is the deployment starting point. These are specification tasks, not reasons to postpone unrelated pure-logic work.
* Set up repeatable macOS/Linux development instructions; build/test shell entry points, Python environment and native C++ target. Document supported platforms and exact dependency versions after verification.
* Implement common fixture files with canonical block 0 bytes, empty block, CRC/SHA values, valid and invalid event/feedback/open/result/inventory messages and timestamp-boundary examples taken from requirements. Use only synthetic codes, RF disabled.

**Exit:** clean checkout runs the host test entry point on macOS and Linux (or clearly report an untested host); fixture validity independently checked. No production dependencies on real credentials, network or hardware.

### M1 — Local broker and service/configuration foundation

* Run an isolated Mosquitto broker for integration tests with generated test credentials, explicit per-area/per-role ACLs and a temporary state directory. Configure production listener access, non-anonymous accounts and persistence. Restrict tests to loopback/isolated test network; never connect automated tests to deployed equipment.
* Implement the Pi file config parser, logging with secret redaction, clock/readiness, status/LWT and reconnect lifecycle. Implement the portable ESP configuration model with native host validation tests; no web UI or hardware prerequisites yet.
* Test authenticated connections, denied anonymous/cross-area/unauthorized publication, per-validator inventory ownership, 4096-byte inventory, MQTT QoS/retention, reconnect behavior, and no delivery of stale operational messages from an offline application queue.

**Exit:** broker harness and configuration tests pass; sample Pi service files, broker install instructions and repeatable startup/shutdown documented.

### M2 — Credential data plane (Pi)

* Implement packed-entry encoding/decoding, CRC/Base64/validation and inventory SHA-256 behavior from [REQ-KEYCODE-VALIDATOR.md](REQ-KEYCODE-VALIDATOR.md) §§2–3.
* Implement Validator durable atomic local blocks and startup recovery, Code Manager desired fixture table and comparison/repair, timed and post-update inventory reports.
* Run both real Pi applications on host with the local broker. Exercise both startup orders, missed updates, corrupt blocks, nonzero stale indices, duplicate repairs, manager offline, service and broker restarts. Assert consistency between reported hashes and active local bytes; no authorization from corrupt/empty data.

**Exit:** fixture table reconciles automatically in either startup order; cached valid blocks survive restart; all credential-plane unit and integration tests pass.

### M3 — Authorization and physical-node logic (host simulation)

* Complete Validator event validation, deterministic lookup, correlated feedback, audit and original-event-derived five-second command contract.
* Implement portable Keypad state machine, debounce and feedback/LED scheduler as in [REQ-KEYPAD-ESP32.md](REQ-KEYPAD-ESP32.md), and Actuator command parser, freshness/durable deduplication, state/result logic, and RF schedule builder as in [REQ-GATE-ACTUATOR.md](REQ-GATE-ACTUATOR.md).
* Wire virtual keypad and actuator to the same broker through test adapters invoking the actual portable logic, not independent reimplementations of the state machines. Simulate output and inject clocks; preserve QoS, non-retention and clean sessions. Cover wrong codes, valid code, leading zeroes, multi-key/overlength entry, trailing #, delayed/mismatched/duplicate feedback, boundary timeouts, malformed/stale/duplicate/busy open commands, restart and persistence failures, disconnect/abort. Verify one simulated RF schedule at most per eligible request and no RF schedule for invalid requests. Exercise two keypads in one area and cross-area isolation.

**Exit:** all mandatory corresponding host tests pass; an end-to-end host test submits the synthetic credentials and confirms feedback, command, audit and simulated RF completion; rejected attempts produce no simulated RF. Time-based tests use fake clocks rather than real 30-minute waits.

### M4 — Common ESP32 platform and provisioning

* Bring up the shared SDK layer for ESP32-C3: configuration NVS, station connection, ranked Wi-Fi scanning, broker failover, NTP, mDNS, watchdog, authenticated OTA and HTTP interface.
* Deliver first-boot/recovery SoftAP at `http://192.168.1.1/`, plus normal station UI at `http://<mdns_name>.local/` with Overview, Wi-Fi Scan and Configuration tabs. Follow [REQ-ESP32-COMMON.md](REQ-ESP32-COMMON.md) and [REQ-NODE-CONFIGURATION.md](REQ-NODE-CONFIGURATION.md) including protected setup, recovery, save/reboot, validation and secret handling. Do not add a web gate-open action.
* Native tests cover configuration/state logic; build both target firmware applications. On a real ESP32-C3 Super Mini verify provisioning from blank flash, AP scan, persistence, wrong Wi-Fi recovery, mDNS page, reset/reconnect, OTA and watchdog.

**Exit:** a blank ESP32 can be configured without modifying or rebuilding firmware; same UI is accessible after commissioning; valid configuration survives power cycling; invalid/recovery/OTA conditions do not cause unintended actuation. Report hardware results separately from native tests.

### M5 — Hardware integration

* Record actual board revisions, pin availability and wiring in board/profile documentation. Confirm safe idle levels, electrical compatibility and power supplies before driving attached hardware. Assign all eight keypad/backlight pins and one RF TX pin through the UI. The role-specific requirements govern GPIO use; do not guess production pins.
* Keypad: use non-blocking matrix driver and backlight adapter with the portable state machine. Measure scan/debounce and blink patterns, including during network reconnection and web scanning.
* Actuator: use timing peripheral/driver with portable schedule, durable consumed-ID storage, safe LOW during boot/reset/recovery, no retry/resume on crash or disconnect. Validate timing with logic analyzer or oscilloscope; default RF schedule is 330000 µs. Verify the actual transmitter frequency and receiver compatibility. Initial tests use an isolated bench with no live gate connected; no automatic gate actuation during firmware start/update.
* Pi 5: install and start Mosquitto plus Validator and Manager systemd services using real installation config (synthetic codes in a test deployment only); verify persistence, time synchronization and automatic recovery after restart.

**Exit:** firmware builds, documented electrical checks and hardware requirement tests pass on actual devices; Pi services operate reliably on target. Unmeasured RF/electrical behaviors remain open, not claimed as verified.

### M6 — Integrated bench acceptance and handoff

* On the dedicated test network use the Pi 5 and two ESP32-C3 Super Minis together. Exercise accepted/rejected input, two-second feedback, expiry and duplicate suppression, correct RF timing, credential recovery and node/broker outage/reboot. Confirm status/diagnostics and configuration recovery, with no physical actuation in failure cases. Test on an isolated receiver or equivalent RF bench before any live gate receiver test.
* Capture test results, firmware/build identifiers, versions, known limitations and logs with secrets removed. Supply install/provision/recovery instructions and independent command-line instructions for unit tests, ephemeral broker integration tests, firmware builds and hardware checks.
* A real HOA installation requires replacement of synthetic fixture credentials with an appropriate production credential source, confirmation of RF configuration, and supervised commissioning under the gate operator's safety requirements. V1 stub is a development/bench system, not a production credential source. Do not enable a live gate merely because simulated software tests pass.

**Exit:** all automated host and target build tests pass, bench checks completed or explicitly marked blocked, and all mandatory per-node tests accounted for. Final live commissioning is separate from coding-agent completion.

## 4. Coding agent execution and reporting

Each milestone should be a reviewable change with implementation, tests, and any necessary documentation updates in the same branch/PR. Run affected unit and integration tests after each milestone and the entire available suite before handoff. Report actual commands, pass/fail counts, skips and why; distinguish host logic tests, real broker tests, compiled firmware, hardware checks and supervised live commissioning. Never report hardware behavior as tested based only on simulation or compilation. If hardware, a selected board pinout or a required SDK is unavailable, finish and verify independent host work, list the blocker and leave the relevant hardware exit gate open.

## 5. Explicitly deferred

Future Heltec ESP32-S3/SX1262 Code Manager (remote partial-SHA index, block transfer, LoRa transport, ordering and revocation policy); LoRa time sync and offline clock policy; packet signing; QR/ALPR/admin/observer or state aggregation services not needed for the keypad-to-actuator v1 path; production credential management and live deployment. These are not hidden requirements for v1.
