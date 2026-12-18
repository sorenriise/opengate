# HOA Gate Access Architecture (v1.4)

## 1\. Purpose & Scope

This document defines the pure, broker-centric architecture for an HOA gate access system. It establishes the communication contracts, node roles, decoupling rules, and failure behavior so a coding agent can implement individual modules independently from companion requirement specs.

All node types listed below represent **example modular roles** in the architecture—new inputs, processors/validators, actuators, and observers can be added or removed without modifying existing nodes. Nodes may be deployed physically on microcontrollers (such as ESP32s) or as virtual/software nodes running on a host (such as a Raspberry Pi).

---

## 2\. Architectural Roles (Example Nodes)

* **Central Broker (Raspberry Pi):** Hosts the MQTT message broker and enforces topic/client access control (ACLs). Routes messages across decoupled nodes without embedding domain-specific business logic inside the broker itself.  
* **Input Nodes (Producers):** Independent devices or services that capture raw access observations and publish events—unaware of policy, storage, or gate hardware.  
  * *Examples:* Keypad ESP32, QR Scanner ESP32, License Plate Recognition (ALPR) camera node.  
* **Intermediate Validator & Policy / Management Nodes (Processors & Configurators):** Decoupled nodes that sit between event producers and command consumers—or manage dynamic rule/credential sets—by subscribing to events/state and publishing authorization outcomes or configuration updates over MQTT. Any such node may run as an ESP32 or as a virtual service on the Raspberry Pi.  
  * *Example — Keycode Validator Node (ESP32 or Pi virtual node):* Subscribes to keypad events (`hoa/gate/+/keypad/event`), evaluates whether a submitted code is valid (against active codes, schedules, or rules), and publishes an authorization/open decision (`hoa/gate/+/actuator/cmd/open` or a policy decision topic).  
  * *Example — Code / Credential Management Node (ESP32 or Pi virtual node):* Maintains and updates the set of valid keycodes (or passes/plates) and publishes updates or snapshots (e.g., `hoa/gate/+/auth/codes/block` and retained state) so validators or policy services stay current without tight coupling.  
* **Actuator Node (Command Consumer):** Subscribes to authorized open commands and triggers the physical gate relay/signal—unaware of how the user authenticated or which validator approved the request.  
  * *Example:* Gate Actuator ESP32 (or Pi-attached relay controller).  
* **Observer & Persistence Nodes (Fan-Out Consumers):** Passive subscribers that leverage MQTT pub/sub fan-out to record history or maintain live system state without coupling to input, validator, or actuator nodes.  
  * *Example — Archiving / Audit Log Node:* Subscribes to event, validation, command, and state topics (e.g., `hoa/gate/+/+/event`, `hoa/gate/+/auth/#`, `hoa/gate/+/actuator/cmd/#`) to write an immutable, append-only audit trail.  
  * *Example — State Update / Shadow Node:* Subscribes to node health, gate position/contact sensors, and actuator confirmations to maintain a single current-state view (gate open/closed, last opened timestamp, and online/offline status).

---

## 3\. Core Design Principles

* **Single-function decoupling:** Every node performs one role and interacts exclusively through MQTT topics—no peer-to-peer calls, direct RPC, or cross-node awareness.  
* **Runtime flexibility (ESP32 or virtual Pi node):** Any processor, validator, management, or observer role can be implemented as an ESP32 node or a virtual node/container/service on the Raspberry Pi as long as it honors the MQTT topic and payload contracts.  
* **Thin producers, modular policy/validation:** Input nodes report *what was observed*; validation and credential management live in dedicated nodes or services rather than being hardcoded into input or actuator firmware.  
* **Native MQTT fan-out:** Multiple consumers (validators, archiving, state update, monitoring) receive the same events independently via topic subscriptions—no separate per-consumer queues required.  
* **Explicit state vs. command separation:** Observations, policy updates, and health belong on `.../event`, `.../auth/...`, `.../state`, or `.../status` topics; physical actions belong exclusively on `.../cmd/...` topics.  
* **Fail-safe posture:** Disconnects, malformed payloads, unknown/stale codes, or expired commands must never default to opening the gate.

---

## 4\. MQTT Topic & Payload Contracts

All nodes share a consistent topic namespace (`hoa/gate/<area>/...`). For v1, deployments assume Internet access and NTP-synchronized UTC wall clocks for both physical and virtual nodes. All MQTT wall-clock fields (`timestamp`, `issued_at`, `expires_at`, `last_opened_at`, etc.) are JSON integers representing Unix epoch milliseconds (UTC). Local elapsed-time logic uses a monotonic clock. Future LoRa-based time distribution is out of scope for v1; it must preserve these timestamp semantics.

The node-specific requirements define the detailed wire contracts. [REQ-KEYCODE-VALIDATOR.md](REQ-KEYCODE-VALIDATOR.md) §§2–3 are normative for credential entry encoding, full-block payloads and stub snapshot synchronization:

* **Input Events (Producers → Fan-Out Consumers):**  
  * `hoa/gate/main/keypad/event` — `{ event_id, timestamp, node_id, type: "keypad", code }`  
  * `hoa/gate/main/qr/event` — `{ event_id, timestamp, node_id, type: "qr", token }`  
  * `hoa/gate/main/alpr/event` — `{ event_id, timestamp, node_id, type: "alpr", plate, confidence }`  
* **Credential & Rule Management (Management Node → Validators / Observers):**  
  * `hoa/gate/main/auth/codes/block` — Full replacement of one 200-byte block; `{ update_id, timestamp, source_node_id, version, block_index, encoding, payload_200b, checksum }`. See Validator §§2–3 for exact fields, serialization and integrity checks.  
  * `hoa/gate/main/auth/codes/state` — `{ timestamp, source_node_id, version, block_count, code_count, block_checksum }`. In the v1 stub, both block and state are retained at QoS 1 so a validator can receive the complete single-block snapshot after subscribing.  
  * There is no `auth/codes/update` alias in v1. Incremental set/upsert/revoke messages and general multi-block snapshot synchronization are future extensions, not interchangeable with full-block messages.  
* **Authorization Commands (Validator / Policy Node → Actuator \+ Observers):**  
  * `hoa/gate/main/actuator/cmd/open` — `{ cmd_id, issued_at, expires_at, source_event_id, validator_id, reason }`  
* **System State & Health (`retain: true`):**  
  * `hoa/gate/main/<node>/status` — LWT/heartbeat (`online` / `offline`) for both physical ESP32s and virtual Pi nodes  
  * `hoa/gate/main/actuator/state` — Actuator feedback (e.g., `idle`, `pulsed`, `fault`)  
  * `hoa/gate/main/gate/position` — Physical gate sensor state (`open` / `closed`, if fitted)  
  * `hoa/gate/main/system/state` — Published by the State Update node with current gate status, `last_opened_at`, and aggregated node health

---

## 5\. End-to-End Message Flow

1. **Credential/code management (asynchronous):** A Code Management node (ESP32 or Pi virtual node) publishes the retained full block on `hoa/gate/main/auth/codes/block` and the matching retained metadata on `.../auth/codes/state`. Validators activate the verified v1 stub snapshot as defined in Validator §3; Archiving logs the change if deployed.  
2. **Event capture:** An input node (e.g., Keypad ESP32, QR ESP32, or ALPR node) publishes an observation event to its `.../event` topic.  
3. **Parallel fan-out:**  
   * Relevant validator/policy nodes (e.g., Keycode Validator on an ESP32 or Pi) subscribe to the event topic and evaluate validity.  
   * The Archiving Node independently logs the incoming event.  
4. **Command & execution:** If valid, the validator publishes an open command with a short `expires_at` window to `hoa/gate/main/actuator/cmd/open`.  
   * The Gate Actuator validates expiration, deduplicates `cmd_id`, pulses the gate trigger, and publishes to `.../actuator/state`.  
   * The Archiving Node logs the command and outcome.  
5. **State aggregation:** The State Update Node consumes sensor, actuator, and LWT updates (across physical and virtual nodes) to publish the authoritative current snapshot to `hoa/gate/main/system/state`.

---

## 6\. Testing & Verification Strategy

* **Mandatory agent responsibility:** Coding agents implementing any node or service in this architecture **must implement and execute** appropriate automated unit and integration tests as part of their implementation—not leave testing as an afterthought or manual-only step.  
* **Pure logic & state unit tests:** Isolate domain/state logic (code validation, rule updates/revocations, command expiration/deduplication, state aggregation, payload parsing) from hardware/MQTT transport code so it can be unit-tested deterministically on a host machine with injectable clocks/IDs. Include explicit fail-safe tests for malformed payloads, invalid/expired codes, stale/duplicate commands, and broker/input disconnects.  
* **MQTT & multi-node integration tests:** Test nodes against an isolated/ephemeral local MQTT broker over the documented topic/payload contracts to verify end-to-end fan-out across independent producers, validators, actuators, and observers (archiving and state updates), including reconnect and retained-message behavior.  
* **Bench / hardware checks:** Separate hardware-specific checks (relay pulse timing, pin/sensor/scanner/camera I/O, Wi-Fi drops, broker ACL enforcement) for targeted bench verification while keeping host unit and local broker integration tests fast and repeatable.

---

## 7\. Reliability, Security & Agent Handoff Rules

* **Identity & ACLs:** Each physical or virtual node uses a unique `client_id` and per-client broker credentials/ACLs (e.g., input nodes publish only to their own `.../event` and `.../status`; code management nodes publish only to `.../auth/codes/...` and `.../status`; validator nodes subscribe to events/code updates and publish to `.../cmd/open`; actuator nodes subscribe only to `.../cmd/open` and publish to `.../actuator/state` and `.../status`).  
* **Replay & stale-command protection:** Actuators must reject commands at or after `expires_at` or with a previously executed `cmd_id`.  
* **Non-blocking & resilient operation:** ESP32 nodes must handle Wi-Fi/MQTT reconnects non-blockingly without stalling local watchdogs; virtual Pi nodes must handle broker restarts cleanly, re-subscribe automatically, and sync retained state.  
* **Example Companion Requirement Docs:**  
  * `REQ-ESP32-COMMON.md` *(shared platform and NTP requirements for ESP32 nodes)*  
  * `REQ-KEYCODE-VALIDATOR.md` *(example intermediate validator: ESP32 or Pi virtual node)*  
  * `REQ-CODE-MANAGER.md` *(example credential/code updater: ESP32 or Pi virtual node)*  
  * `REQ-GATE-ACTUATOR.md` *(relay pulse, deduplication, fail-safe rules)*  
  * `REQ-KEYPAD-ESP32.md` *(example input)*  
  * `REQ-QR-ESP32.md` *(example input)*  
  * `REQ-ALPR-NODE.md` *(example input: license plate recognition)*  
  * `REQ-ARCHIVE-NODE.md` *(example observer: immutable audit log)*  
  * `REQ-STATE-NODE.md` *(example observer: live gate state & `last_opened_at`)*
