# REQ-GATE-ACTUATOR.md — RF Gate Actuator Node Specification (v1.1)

## 1\. Purpose & Architectural Role

This document specifies the requirements for a **Gate Actuator Node** within the HOA Gate Access Architecture that triggers the gate via a **310 MHz OOK (On-Off Keying) RF transmission** rather than a hardwired relay contact.

Per the guiding architecture, this node is a **command consumer**:

* It has no knowledge of credential validation, keypads, QR scanners, ALPR cameras, or policy rules.  
* It listens for authorized open commands over MQTT, enforces replay/expiration guards, transmits the configured 8-bit OOK frame sequence, and publishes actuator status.

---

## 2\. Hardware Interface

* **310 MHz OOK RF Transmitter:** Connected to **1 dedicated GPIO** (DATA input of the transmitter module).  
* **Configuration & Persistence:**  
  * Configurable **8-bit key** (e.g., 8-bit binary/hex value or bit array, configurable via build/NVS/config file).  
  * Configurable TX GPIO pin, repeat count (default `5`), inter-transmission gap (default `40000 µs`), preamble timings, and bit timings.  
* **Watchdog & Non-Blocking Execution:**  
  * Must use non-blocking state-machine scheduling and hardware watchdog protection so MQTT keepalives, reconnects, and status reporting never stall during transmission sequences.

---

## 3\. 310 MHz OOK Frame & Timing Specification

All RF timing parameters are represented as integer microseconds (`µs`, or `_us` in configuration field names). The nominal 4 ms bit slot is 4000 µs. These are the corrected intended v1 defaults, not independently measured receiver tolerances. Verify them against the target receiver using bench equipment before live gate commissioning.

* **Preamble (before the first transmission):**  
  * Total duration: **10000 µs** (`5000 µs` HIGH, then `5000 µs` LOW).  
* **Bit Encoding (8-bit key, MSB-first by default or explicitly configured bit order; nominal bit slot: 4 ms (4000 µs)):**  
  * Bit `0`: HIGH for **600 µs**, LOW for **3400 µs** (4000 µs total).  
  * Bit `1`: HIGH for **2200 µs**, LOW for **1800 µs** (4000 µs total).  
  * *(Implementation note: expose bit order and all durations as named configuration parameters in integer microseconds. Use a monotonic microsecond clock or hardware timing peripheral rather than the wall clock.)*  
* **Repeat & Gap Cadence:**  
  * Transmit the 8-bit frame **5 times total**.  
  * Insert a **40000 µs gap** (TX LOW/idle) **between each transmission** (4 gaps across 5 transmissions), measured from the end of the final bit slot of one frame to the start of the first bit slot of the next frame. The gap is additional to the final bit's LOW duration. The preamble is emitted once before the first frame only. No extra gap is required before the first frame or after the last frame.  
  * At default settings, total scheduled duration is 10000 + (5 × 8 × 4000) + (4 × 40000) = 330000 µs (330 ms). The output is LOW at completion.  
* **Concurrency & Queueing:**  
  * If a new valid open command arrives while a 5-repeat TX sequence is already in progress, either ignore/coalesce it (reporting busy/already-active) or deduplicate via `cmd_id` so overlapping RF bursts do not corrupt timing.

---

## 4\. MQTT Topic & Payload Contracts

All topics follow the architecture namespace (`hoa/gate/<area>/...`, e.g., `hoa/gate/main/...`):

* **Open Command (Subscribed):**  
  * **Topic:** `hoa/gate/<area>/actuator/cmd/open`  
  * **Expected fields:** `{ cmd_id, issued_at, expires_at, source_event_id, validator_id, reason }`  
  * **Validation rules:**  
    * Reject malformed JSON or missing required fields.  
    * Reject/ignore commands where current UTC Unix epoch milliseconds are at or after `expires_at`. For v1, assume an NTP-synchronized wall clock as defined in the Architecture and ESP32 Common requirements; LoRa time updates and offline clock handling are deferred. The expiry check is performed before starting transmission; local RF timing uses a monotonic clock.  
    * Deduplicate `cmd_id` so replayed or retained commands after reconnect do not re-trigger the gate.  
* **Actuator State (`retain: true`):**  
  * **Topic:** `hoa/gate/<area>/actuator/state`  
  * **States:** e.g., `idle`, `transmitting`, `pulsed` (completed), `rejected`, `fault`.  
* **Node Status (`retain: true`):**  
  * **Topic:** `hoa/gate/<area>/<node_id>/status`  
  * **Payload:** `"online"` when connected; LWT set to `"offline"` (`retain: true`).  
* **MQTT Client Rules:**  
  * Unique `client_id` and per-client ACLs (subscribe only to `.../cmd/open`; publish only to `.../actuator/state` and `.../status`).  
  * Non-blocking Wi-Fi/MQTT reconnection with backoff; never open/transmit on disconnect.

---

## 5\. Testing & Verification Requirements

Per the architecture's testing mandate, the coding agent must implement and run automated tests as part of delivering this module:

* **Unit tests (off-target / host-runnable):**  
  * Command guard tests: malformed payloads, expired `expires_at` (including boundary equality), duplicate `cmd_id` replay suppression, and fail-safe rejection.  
  * Frame/schedule builder tests: verify exact preamble (`5000 µs` HIGH / `5000 µs` LOW), 8-bit encoding (`0` \-\> `600 µs` HIGH / `3400 µs` LOW, `1` \-\> `2200 µs` HIGH / `1800 µs` LOW), `5` repetitions, four `40000 µs` gaps between transmissions, a single preamble, a total scheduled duration of `330000 µs`, and idle LOW on completion using a simulated monotonic clock and configurable 8-bit keys.  
* **Integration / harness tests:**  
  * Against an isolated local MQTT broker, verify subscription handling, `cmd_id` deduplication across reconnects, rejection of stale commands, and published `actuator/state` \+ LWT status transitions.  
* **Hardware / bench checks:**  
  * Capture GPIO/RF output on a logic analyzer or oscilloscope/SDR to verify exact 310 MHz OOK timing, preamble, 5-repeat spacing, watchdog stability, and real gate receiver response.
