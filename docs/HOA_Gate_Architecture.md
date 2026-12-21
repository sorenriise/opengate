# HOA Gate Access Architecture (v1.14)

## 1\. Purpose & Scope

This document defines the pure, broker-centric architecture for an HOA gate access system. It establishes the communication contracts, node roles, decoupling rules, and failure behavior so a coding agent can implement individual modules independently from companion requirement specs.

All node types listed below represent **example modular roles** in the architecture—new inputs, processors/validators, actuators, and observers can be added or removed without modifying existing nodes. Nodes may be deployed physically on microcontrollers (such as ESP32s) or as virtual/software nodes running on a host (such as a Raspberry Pi).

The concrete v1 deployment and coding milestones are specified in [IMPLEMENTATION-PLAN.md](IMPLEMENTATION-PLAN.md): Raspberry Pi 5 hosts the MQTT broker, Validator, stub Code Manager and stub Logger as independent services; ESP32-C3 Super Mini boards host the Keypad and Actuator. Future Code Manager hardware is Heltec ESP32-S3 with SX1262. Platform flexibility below describes the architecture, not additional v1 implementation targets. V1 has one physical Actuator, one decision-producing Validator, and one Code Manager per gate area.

---

## 2\. Architectural Roles (Example Nodes)

* **Central Broker (Raspberry Pi):** Hosts the MQTT message broker as a system service and requires the shared site login; v1 does not separate topics per node at the broker. Routes messages across decoupled nodes without embedding domain-specific business logic inside the broker itself.  
* **Input Nodes (Producers):** Independent devices or services that capture raw access observations and publish events—unaware of policy, storage, or gate hardware.  
  * *Examples:* Keypad ESP32, QR Scanner ESP32, License Plate Recognition (ALPR) camera node.  
* **Intermediate Validator & Policy / Management Nodes (Processors & Configurators):** Decoupled nodes that sit between event producers and command consumers—or manage dynamic rule/credential sets—by subscribing to events/state and publishing authorization outcomes or configuration updates over MQTT. Any such node may run as an ESP32 or as a virtual service on the Raspberry Pi.  
  * *Example — Keycode Validator Node (ESP32 or Pi virtual node):* Subscribes to keypad events (`hoa/gate/+/keypad/event`), evaluates whether a submitted code is valid (against active codes, schedules, or rules), and publishes an authorization/open decision (`hoa/gate/+/actuator/cmd/open` or a policy decision topic).  
  * *Example — Code / Credential Management Node (ESP32 or Pi virtual node):* Maintains and updates the set of valid keycodes (or passes/plates) and publishes updates or snapshots (e.g., `hoa/gate/+/auth/codes/block`) so validators or policy services stay current without tight coupling. The manager owns reconciliation against the desired credential blocks; validators report the hashes of their installed blocks but do not retrieve credentials from upstream sources.  
* **Actuator Node (Command Consumer):** Subscribes to open commands delivered by the broker and triggers the physical gate relay/signal after checking command validity, freshness and duplicate delivery—unaware of how the user authenticated or which node approved the request. It performs no additional application-level authorization.  
  * *Example:* Gate Actuator ESP32 (or Pi-attached relay controller).  
* **Observer & Persistence Nodes (Fan-Out Consumers):** Passive subscribers that leverage MQTT pub/sub fan-out to record history or maintain live system state without coupling to input, validator, or actuator nodes.  
  * *Logger / Archive Node (v1 Pi stub):* Subscribes to configured authorized JSON topics (e.g., `hoa/gate/main/audit/keycode`, `hoa/gate/main/actuator/cmd/open`, `hoa/gate/main/actuator/result`, `hoa/gate/main/log/+`) and appends one JSON object per line, adding its configured `site` only when absent. No raw credential inputs, block updates or inventory digests. Best-effort, local append-only logging; no tamper-evident or exactly-once guarantee. See [REQ-ARCHIVE-NODE.md](REQ-ARCHIVE-NODE.md).  
  * *Example — State Update / Shadow Node:* Subscribes to node health, gate position/contact sensors, and actuator confirmations to maintain a single current-state view (gate open/closed, last opened timestamp, and online/offline status).

---

## 3\. Core Design Principles

* **Single-function decoupling:** Every node performs one operational role and interacts with other nodes exclusively through MQTT topics—no peer-to-peer calls, direct RPC, or cross-node awareness. Local configuration and diagnostics are administrative interfaces, not inter-node communication or additional gate command interfaces.  
* **Runtime flexibility (ESP32 or virtual Pi node):** Any processor, validator, management, or observer role can be implemented as an ESP32 node or a virtual node/container/service on the Raspberry Pi as long as it honors the MQTT topic and payload contracts.  
* **Thin producers, modular policy/validation:** Input nodes report *what was observed*; validation and credential management live in dedicated nodes or services rather than being hardcoded into input or actuator firmware.  
* **Credential synchronization boundary:** The Code Manager is the authority for the desired credential table for its area. It is solely responsible for obtaining upstream changes (future remote index of partial SHA values and changed-block downloads), publishing complete replacement blocks, and reconciling validator inventories. The validator is a consumer of provisions, not a replica of the remote source: it validates against its locally installed, independently updated blocks and publishes an inventory of their actual hashes. It does not wait on an upstream index or a whole-table snapshot. Remote retrieval, index encoding, and LoRa transport are out of scope for v1.  
* **Native MQTT fan-out:** Multiple consumers (validators, archiving, state update, monitoring) receive the same events independently via topic subscriptions—no separate per-consumer queues required.  
* **Explicit state vs. command separation:** Observations, policy updates, health and diagnostics belong on `.../event`, `.../auth/...`, `.../state`, `.../status`, `.../audit/...` or `.../log/...` topics; physical actions belong exclusively on `.../cmd/...` topics.  
* **v1 trust boundary:** The deployment uses a closed, dedicated system Wi-Fi/LAN with only commissioned trusted nodes and a private MQTT broker; outbound Internet access for NTP is permitted. Do not expose the broker to public or guest networks. Any trusted node allowed to publish to the open-command topic may request actuation. The Actuator does not verify credentials, a publisher allowlist, a signature, or a separate authorization token. The broker requires a shared site login but does not enforce role/topic separation; each node follows its role's topic contract. Neither is a second authorization decision at the Actuator. MQTT runs without TLS on this private network. Compromise of a trusted command publisher, malicious command forgery, and application-level message signing/authentication are outside the v1 threat model. Future versions may add signed packets for integrity/authenticity without moving credential policy into the Actuator.  
* **Fail-safe posture:** Disconnects, malformed payloads, unknown codes, or expired commands must never default to opening the gate. A persisted, integrity-checked credential block remains usable until replaced by a valid authorized block; the absence of the manager or an inventory mismatch does not itself invalidate it. Reconciliation is eventual, not a guarantee of instantaneous revocation.

---

## 4\. MQTT Topic & Payload Contracts

All nodes share a consistent topic namespace (`hoa/gate/<area>/...`). For v1, deployments assume Internet access and NTP-synchronized UTC wall clocks for both physical and virtual nodes. All present MQTT wall-clock fields (`timestamp`, `issued_at`, `expires_at`, `last_opened_at`, etc.) are JSON integers representing Unix epoch milliseconds (UTC). Local elapsed-time logic uses a monotonic clock. V1 assumes these clocks are synchronized. Future LoRa-based time distribution is out of scope for v1; it must preserve these timestamp semantics. Receivers ignore unknown additional JSON members in MQTT messages ([REQ-NODE-CONFIGURATION.md](REQ-NODE-CONFIGURATION.md) §6.1).

The node-specific requirements define the detailed wire contracts. [REQ-KEYCODE-VALIDATOR.md](REQ-KEYCODE-VALIDATOR.md) §§2–3 are normative for credential entry encoding, full-block payloads, local activation, and inventory reconciliation:

* **Input Events (Producers → Fan-Out Consumers):**  
  * `hoa/gate/main/keypad/event` — `{ event_id, timestamp, node_id, type: "keypad", code }`, QoS 1, not retained; see [REQ-KEYPAD-ESP32.md](REQ-KEYPAD-ESP32.md) §5.  
  * `hoa/gate/main/keypad/feedback` — Validator → keypad, `{ event_id, node_id, status, reason, timestamp }`, QoS 1, not retained. Echo the originating keypad ID/event ID; keypad accepts only a correlated response within two seconds and rejects stale/duplicate messages according to Keypad §3.3. Feedback is a credential decision, not confirmed gate motion.  
  * `hoa/gate/main/qr/event` — `{ event_id, timestamp, node_id, type: "qr", token }`  
  * `hoa/gate/main/alpr/event` — `{ event_id, timestamp, node_id, type: "alpr", plate, confidence }`  
* **Credential & Rule Management (Manager ↔ Validators):**  
  * `hoa/gate/main/auth/codes/block` — Manager → validators, complete replacement of one 200-byte block; `{ update_id, timestamp, source_node_id, version, block_index, encoding, payload_200b, checksum }`, QoS 1, not retained. Each valid block is independently and atomically installed. See Validator §§2–3 for format and checks.  
  * `hoa/gate/main/auth/codes/inventory/<validator_id>` — Validator → manager, `{ timestamp, validator_id, block_sha256 }`, QoS 1, retained; the array contains exactly 50 full SHA-256 digests, in block-index order. Report on connect/reconnect, every 30 minutes, and after actual changes as specified in Validator §3. The manager compares the report to its desired table and republishes mismatching blocks, including explicit zero blocks when necessary.  
  * The retained inventory describes the last reported local state, not current connectivity or proof of synchronization. The earlier single-block bootstrap `auth/codes/state` is no longer used; there is no required global snapshot metadata or `auth/codes/update` alias.  
* **Open Commands (Trusted command producer → Actuator + Observers):**  
  * `hoa/gate/main/actuator/cmd/open` — `{ cmd_id, issued_at, expires_at, source_event_id, validator_id, reason }`, QoS 1, not retained; the command, freshness and duplicate-delivery rules in [REQ-GATE-ACTUATOR.md](REQ-GATE-ACTUATOR.md) §4 are normative. A retry keeps its logical request ID and original expiration.  
  * `hoa/gate/main/actuator/result` — `{ cmd_id, source_event_id, timestamp, status, reason }`, QoS 1, not retained; correlated outcome as defined in the Actuator spec. Result messages do not authorize actions.  
* **Audit & diagnostics (not retained, QoS 1):**  
  * `hoa/gate/main/audit/keycode` — credential-free Validator decision record; see [REQ-KEYCODE-VALIDATOR.md](REQ-KEYCODE-VALIDATOR.md) §5.  
  * `hoa/gate/main/log/<node_id>` — structured operational diagnostic objects (boot, errors, recovery, etc.), publishable by each node on its own topic. `timestamp` may be omitted if UTC time is unavailable; see [REQ-ARCHIVE-NODE.md](REQ-ARCHIVE-NODE.md) §5. The logger subscribes only as configured; it adds its configured `site` to the persisted JSON object if absent.  
* **System State & Health (`retain: true`):**  
  * `hoa/gate/main/<node>/status` — LWT/heartbeat (`online` / `offline`) for both physical ESP32s and virtual Pi nodes  
  * `hoa/gate/main/actuator/state` — Actuator operational state, JSON `{ state, cmd_id, reason, timestamp }` with `state` one of `idle`, `transmitting`, `not_ready`, `fault`; see [REQ-GATE-ACTUATOR.md](REQ-GATE-ACTUATOR.md) §4.4  
  * `hoa/gate/main/gate/position` — Physical gate sensor state (`open` / `closed`, if fitted)  
  * `hoa/gate/main/system/state` — Published by the State Update node with current gate status, `last_opened_at`, and aggregated node health

---

## 5\. End-to-End Message Flow

1. **Credential/code management (asynchronous):** A Code Management node (ESP32 or Pi virtual node) publishes complete blocks on `hoa/gate/main/auth/codes/block` on initial provisioning and desired-data changes. Validators independently install verified blocks and report actual inventories on `.../auth/codes/inventory/<validator_id>`. The manager compares the inventories to its desired table and pushes only mismatching blocks for reconciliation. The validator does not block authorization while inventories are being reconciled.  
2. **Event capture:** An input node (e.g., Keypad ESP32, QR ESP32, or ALPR node) publishes an observation event to its `.../event` topic.  
3. **Parallel fan-out:**  
   * Relevant validator/policy nodes (e.g., Keycode Validator on an ESP32 or Pi) subscribe to the event topic and evaluate validity. V1 uses a single decision-producing Keycode Validator for each area, which publishes correlated feedback to the originating keypad; other credential inventory replicas may exist but do not independently decide the same keypad event.  
   * The Logger independently logs the credential-free Validator decision if subscribed to `audit/keycode`; it does not subscribe to the raw keypad credential event.  
4. **Command & execution:** If the event is valid and fresh, the validator publishes an open command using the original event ID and timestamp to `hoa/gate/main/actuator/cmd/open`. Other trusted command producers may use the same contract.  
   * The Gate Actuator checks format and freshness and records `cmd_id` as consumed (in RAM) before starting transmission; no further authorization is performed. It rejects duplicate, expired, retained or busy commands and publishes state and correlated results.  
   * The Logger logs the command and outcome when their topics are included in its configured subscriptions. Logging availability does not affect authorization or actuation.  
5. **State aggregation:** The State Update Node consumes sensor, actuator, and LWT updates (across physical and virtual nodes) to publish the authoritative current snapshot to `hoa/gate/main/system/state`.

---

## 6\. Testing & Verification Strategy

* **Mandatory agent responsibility:** Coding agents implementing any node or service in this architecture **must implement and execute** appropriate automated unit and integration tests as part of their implementation—not leave testing as an afterthought or manual-only step.  
* **Pure logic & state unit tests:** Isolate domain/state logic (code validation, rule updates/revocations, command expiration/deduplication, state aggregation, payload parsing) from hardware/MQTT transport code so it can be unit-tested deterministically on a host machine with injectable clocks/IDs. Include explicit fail-safe tests for malformed payloads, invalid/expired codes, stale/duplicate commands, and broker/input disconnects.  
* **MQTT & multi-node integration tests:** Test nodes against an isolated/ephemeral local MQTT broker over the documented topic/payload contracts to verify end-to-end fan-out across independent producers, validators, actuators, and observers (archiving and state updates), including reconnect and retained-message behavior.  
* **Bench / hardware checks:** Separate hardware-specific checks (relay pulse timing, pin/sensor/scanner/camera I/O, Wi-Fi drops, broker login) for targeted bench verification while keeping host unit and local broker integration tests fast and repeatable.

---

## 7\. Reliability, Security & Agent Handoff Rules

* **Identity & topic roles:** Each physical or virtual node uses a unique `client_id` and the shared site broker login. The broker requires the shared site login but does not separate topics by node or role in v1 ([REQ-MQTT-BROKER.md](REQ-MQTT-BROKER.md) §2); each node publishes and subscribes only to the topics its specification defines. The role contracts are (e.g., input nodes publish to their authorized `.../event` and own `.../status` topics; keypads subscribe to their area's `.../keypad/feedback`; only the configured decision-producing validator role publishes keypad feedback; a code management node publishes credential blocks and its own status and subscribes to its area's validator inventories; each validator subscribes to events and credential blocks and publishes to its own inventory and status, keypad feedback, audit, and `.../cmd/open` topics; actuator nodes subscribe only to `.../cmd/open` and publish to `.../actuator/state`, `.../actuator/result`, their own `.../status` and their own `.../log/<node_id>`). Trusted command producer roles may publish to `.../actuator/cmd/open`; no fixed list of validator IDs is maintained by the Actuator.  
* **Diagnostic and logger topics:** Each application node may write `hoa/gate/<area>/log/<node_id>` for its own configured identity (the Logger uses local diagnostics for its own failures). The Logger reads only selected authorized, credential-free topics and may publish its own status; it cannot publish commands, feedback, credential provisions, inventories or other nodes' diagnostics. Raw keypad/QR/ALPR inputs and the `auth/#` subtree are excluded from logger subscriptions. See [REQ-ARCHIVE-NODE.md](REQ-ARCHIVE-NODE.md).  
* **Credential topics:** Only the configured manager publishes credential blocks for its area. Each validator publishes only to its own `auth/codes/inventory/<validator_id>` topic, and only the area's manager consumes inventories. These are role rules followed by each node, not broker-enforced permissions, under the trusted-network model. Do not archive credential block contents or inventory digests into ordinary audit logs.  
* **Replay & stale-command protection:** Open commands are transient (QoS 1, non-retained; no offline command queue). They expire within 5 seconds of their original logical request time. Record consumed command IDs in RAM before a physical action so redelivery cannot repeat a command within the same boot, including across Wi-Fi/MQTT reconnects. On reboot the ID store is empty; use the existing command expiry and issued-before-boot time guards (Actuator §4.3) with valid synchronized UTC. Do not claim unconditional cross-reboot ID deduplication or add a fixed startup holdoff. Use the normative validation, retention, restart, busy and failure rules in Actuator §4. This is operational duplicate/freshness protection under the trusted-node and synchronized-clock assumptions, not security against forged commands or deliberate replay with new IDs or timestamps.  
* **Non-blocking & resilient operation:** ESP32 nodes must handle Wi-Fi/MQTT reconnects non-blockingly without stalling local watchdogs; virtual Pi nodes must handle broker restarts cleanly, re-subscribe automatically, and sync retained state. Both MQTT adapters invalidate the old connection generation on disconnect, discard its pending incoming and outgoing application messages (including unacknowledged QoS 1 messages), and restore subscriptions before enabling time-dependent operational processing. See Implementation Plan §2 for the common session lifecycle.  
* **Configuration:** All ESP32 nodes share a local provisioning web UI (protected SoftAP at first boot/recovery and mDNS address in station mode), while Pi services use local configuration files. See [REQ-ESP32-COMMON.md](REQ-ESP32-COMMON.md) and [REQ-NODE-CONFIGURATION.md](REQ-NODE-CONFIGURATION.md) for the configuration contract. This does not change the trusted-node model for MQTT actuator commands.  
* **Example Companion Requirement Docs:**  
  * `REQ-ESP32-COMMON.md` *(shared platform, web provisioning and NTP requirements for ESP32 nodes)*  
  * `REQ-NODE-CONFIGURATION.md` *(common settings, role fields and Pi file configuration)*  
  * [REQ-MQTT-BROKER.md](REQ-MQTT-BROKER.md) *(Mosquitto system service, shared login, persistence, 4 KB packet limit, no TLS in v1)*  
  * `IMPLEMENTATION-PLAN.md` *(v1 hardware targets, toolchain baseline, sequenced implementation and acceptance gates)*  
  * `REQ-KEYCODE-VALIDATOR.md` *(example intermediate validator: ESP32 or Pi virtual node)*  
  * `REQ-CODE-MANAGER.md` *(example credential/code updater: ESP32 or Pi virtual node)*  
  * `REQ-GATE-ACTUATOR.md` *(relay pulse, deduplication, fail-safe rules)*  
  * `REQ-KEYPAD-ESP32.md` *(example input)*  
  * `REQ-QR-ESP32.md` *(example input)*  
  * `REQ-ALPR-NODE.md` *(example input: license plate recognition)*  
  * [REQ-ARCHIVE-NODE.md](REQ-ARCHIVE-NODE.md) *(v1 configurable JSON Lines logger and common diagnostic publication contract)*  
  * `REQ-STATE-NODE.md` *(example observer: live gate state & `last_opened_at`)*
