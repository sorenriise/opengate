# REQ-GATE-ACTUATOR.md — RF Gate Actuator Node Specification (v1.11)

## 1\. Purpose & Architectural Role

This document specifies the requirements for a **Gate Actuator Node** within the HOA Gate Access Architecture that triggers the gate via a **310 MHz OOK (On-Off Keying) RF transmission** rather than a hardwired relay contact. The v1 target is an ESP32-C3 Super Mini.

Per the guiding architecture, this node is a **command consumer**:

* It has no knowledge of credential validation, keypads, QR scanners, ALPR cameras, or policy rules.  
* It listens for open commands delivered by the trusted MQTT broker, checks message shape, expiration, duplicate delivery and local readiness, transmits the configured 8-bit OOK frame sequence, and publishes actuator status and command results. It never validates an access credential or performs a second authorization decision.

---

## 2\. Hardware Interface

* **310 MHz OOK RF Transmitter:** Connected to **1 dedicated GPIO** (DATA input of the transmitter module). A pull-down resistor of 10 kΩ from DATA to GND is required: the pin is not driven from power-on until the firmware has read a valid configuration. Wiring and electrical checks: [M5-BENCH-GUIDE.md](M5-BENCH-GUIDE.md) §§1–2.  
* **Configuration & Persistence:**  
  * Configurable **8-bit key** (entered through the web UI, persisted in NVS, and treated as a secret).  
  * Configurable TX GPIO pin, repeat count (default `5`), inter-transmission gap (default `40000 µs`), preamble timings, bit order and bit timings. Use the shared configuration UI and field names in [REQ-NODE-CONFIGURATION.md](REQ-NODE-CONFIGURATION.md) §3.2 and [REQ-ESP32-COMMON.md](REQ-ESP32-COMMON.md) §4. No live gate-open control in the web UI; invalid/uninitialized settings inhibit RF.  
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
  * Only one transmission may be active. For a distinct fresh command arriving while busy, consume its ID and reject it with reason `busy`; do not queue, overlap or restart RF sequences. A duplicate is rejected as `duplicate`, not treated as a new command. See §4 for the exact processing order. The RF output must default LOW on boot and reset.

---

## 4\. Open Command Trust, Delivery, Replay & MQTT Contracts

### 4.1. Trust model

V1 assumes a closed dedicated system Wi-Fi/LAN, commissioned trusted nodes, a private MQTT broker and synchronized UTC clocks (Internet/NTP as defined in the common requirements). The broker requires the shared site login but does not restrict topics by role; any trusted command producer on the network may issue a command on this area's open topic. The Actuator trusts the broker-delivered command and does not authenticate the access credential, check a validator identity allowlist, require a second approval, verify a signature, or implement a challenge/response protocol. The producer identity and reason are diagnostic metadata, not authorization claims to be evaluated.

Application-layer message signing, malicious or compromised trusted nodes, deliberate forgery, and attacks that rewrite command IDs or expiration times are out of scope for v1. Future signed messages may add integrity/authenticity protection without changing the separation of policy and actuation. The guards below address inadvertent duplicates, stale delivery and unsafe local execution even in a trusted network.

### 4.2. Open command (subscribed)

* **Topic:** `hoa/gate/<area>/actuator/cmd/open` for the Actuator's configured area.
* **Delivery:** Publish and subscribe using QoS 1; the publisher MUST set retain=false. Refuse delivery marked as retained (including a legacy retained command encountered on subscription). Use clean/nonpersistent MQTT sessions for command delivery (MQTT 3.1.1 Clean Session=1, or MQTT 5 Clean Start=1 with Session Expiry Interval=0). Neither producer nor Actuator may queue open actions while disconnected or automatically replay commands on reconnect; re-subscribe and handle only fresh commands delivered on the active session.
* **Payload:** UTF-8 JSON object with these required fields.

| Field | Type and semantics |
| --- | --- |
| `cmd_id` | Nonempty string, at most 128 UTF-8 bytes; unique within the area for each logical request; identical for retries or repeat processing of that request |
| `issued_at` | JSON integer UTC Unix epoch milliseconds when the original logical request was created; not refreshed on retransmission |
| `expires_at` | JSON integer UTC Unix epoch milliseconds; fixed at original creation, greater than `issued_at`, at most 5000 ms later |
| `source_event_id` | Nonempty string at most 128 UTF-8 bytes; source event or request ID for correlation |
| `validator_id` | Nonempty string at most 64 UTF-8 bytes; historical field name for command-producing node ID, not a security token |
| `reason` | Nonempty string at most 128 UTF-8 bytes; diagnostic reason, never the access credential |

Timestamp values must be nonnegative safe integers (maximum 9007199254740991). Additional unknown members are permitted and ignored (see [REQ-NODE-CONFIGURATION.md](REQ-NODE-CONFIGURATION.md) §6.1). The publisher must not renew the same request by changing its ID or times. For a keypad-triggered request, use the originating `event_id` as `cmd_id` and `source_event_id`; use its UTC timestamp as `issued_at` and that timestamp plus 5000 ms as `expires_at`. Other event-based producers follow the same rule for globally unique source IDs within the area. A direct trusted command producer generates a new unique request ID and assigns the original request timestamp once. Both IDs may be that request ID. An MQTT retry reuses the exact command fields. Publishers must not enqueue commands during loss of connectivity. An expired user attempt requires a new input/request, not a fresh command generated from an old request.

### 4.3. Command acceptance and duplicate protection

Use the synchronized wall clock for freshness and a monotonic clock for local RF timing. V1 assumes all node clocks are synchronized (NTP when Internet is available; LoRa time distribution later). The actuator's wall clock is not ready while it reads earlier than the build date of the running firmware ([REQ-ESP32-COMMON.md](REQ-ESP32-COMMON.md) §6), which is normal for a few seconds after a power cut until NTP answers: commands are then refused as `clock_unavailable` and `actuator/state` is `not_ready`. No other synchronization check is made. `boot_utc` is fixed when the clock first becomes ready. LoRa time and extended clock holdover/rollback recovery are deferred. No additional fixed startup inhibition period is required in v1.

Process commands serially with respect to local readiness and the consumed-ID store. Apply the steps in order; the first failing check determines the single rejection reason (e.g. a retained malformed delivery is `malformed`).

1. Reject malformed payloads or invalid types/ranges as `malformed`, retained deliveries as `retained`, an unavailable clock as `clock_unavailable`, and a disconnected/inactive command session as `disconnected`. No RF.
2. Let `now` be the current UTC epoch milliseconds and `boot_utc` the wall-clock time of the current boot (`now` minus monotonic uptime, fixed when the clock first becomes valid). Reject as `issued_before_boot` when `issued_at < boot_utc + 1000` (the existing conservative 1-second boot-time margin; equality passes this check). Reject as `invalid_time` when `expires_at <= issued_at`, the lifetime exceeds 5000 ms, or `issued_at > now + 1000` (the permitted future clock skew is 1 second). Reject as `expired` when `now >= expires_at`. No RF.
3. Reject a previously consumed `cmd_id` as `duplicate`; check the consumed-ID store, not the MQTT DUP flag or transport packet ID. Do not start another transmission.
4. For a new fresh command, record the ID and its expiry in the consumed-ID store before generating any RF or returning a busy rejection. Mark it consumed even if the Actuator is busy, to prevent a retransmitted busy command from opening later. If the store has no free capacity, do not transmit; report `capacity`.
5. If already transmitting, reject as `busy` without queueing. Otherwise verify the connection, valid clock and expiration again immediately before starting RF. If no longer ready, do not transmit; report the appropriate rejection. On success, publish the transmitting state and initiate one configured RF sequence. Expiration is an admission deadline; once a sequence begins it need not be truncated solely because the deadline passes.
6. On completion set the output LOW and publish completed result. On observed Wi-Fi/MQTT disconnect or hardware fault during transmission, abort the sequence, force the output LOW as soon as the failure is detected and before any network or MQTT cleanup starts, and never resume it. The same applies when the node itself ends operation (setup, update, restart). A sequence that took 100 ms longer than scheduled is a hardware fault, also when it has already ended by the time this is noticed. Report a hardware fault as a `fault` result when connected. An abort caused by disconnect is only an audit/diagnostic observation: do not publish a delayed `aborted` result for it after reconnect; publish the `rf_aborted` diagnostic described in §4.4 instead. Physical movement may already have been requested; the Actuator does not infer whether the gate actually opened.

**Consumed-ID store:** Keep entries **in RAM only**, keyed by `cmd_id` within the configured area, with their original `expires_at`. The ESP32 has only internal flash, so the store is never written to flash ([REQ-ESP32-COMMON.md](REQ-ESP32-COMMON.md) §7). Retain each record until at least `expires_at + 60000` ms (60-second grace under the v1 NTP assumption), pruning expired/grace-complete records only with a valid clock. The default bounded capacity is 256 unpruned entries; do not evict a younger record to make room. The store starts empty at every boot. Preserve this store across Wi-Fi loss, roaming and MQTT disconnect/reconnect within the same device boot. Discard old-session incoming commands, outgoing results and unacknowledged publications as specified in the Implementation Plan §2; do not resume interrupted transmissions. A reboot (including power cycle, software restart or OTA restart) forgets earlier IDs. The existing five-second freshness check and issued-before-boot check in step 2 provide operational stale-command protection under the v1 synchronized-clock assumption. They are not an unconditional at-most-once guarantee across reboot: a still-fresh previously consumed ID could be admitted if clock uncertainty allows it to pass all time guards. At-most-once admission of an unchanged request within its validity window is required within a single boot, including reconnects, without flash writes. A power failure after recording an ID but before completing RF may lose or partially execute that command; prefer no automatic retry over duplicate physical actuation. No exactly-once gate-movement guarantee is claimed.

### 4.4. State and outcome topics

* **Actuator State (retained, QoS 1):** `hoa/gate/<area>/actuator/state` — UTF-8 JSON object `{ state, cmd_id, reason, timestamp }`:
  * `state` (required) is exactly one of:
    * `idle` — configuration valid, clock valid; ready to admit a command.
    * `transmitting` — an RF sequence is in progress.
    * `not_ready` — temporarily unable to transmit for a recoverable reason, currently only `clock_unavailable`.
    * `fault` — unable to transmit until repaired: `hardware_fault`.
  * `cmd_id` (required) is the command being transmitted when `state` is `transmitting`, otherwise JSON null.
  * `reason` (required) is JSON null for `idle` and `transmitting`; for `not_ready` and `fault` it is the §4.3 reason code (`clock_unavailable` or `hardware_fault`).
  * `timestamp` is current synchronized UTC epoch milliseconds; omit it when the clock is unavailable.

  Transitions: after boot and recovery, publish `idle`, `not_ready` or `fault` as applicable. `idle` → `transmitting` when a sequence starts (§4.3 step 5). `transmitting` → `idle` on completion, or → `fault` on a hardware fault. `idle` ↔ `not_ready` as clock validity changes. `fault` persists until cleared by a successful restart. A transmission aborted by disconnect cannot be published at the time; on reconnect publish the then-current state (normally `idle`). Busy, duplicate and other rejections never change the state. Publish on every MQTT connect and on every transition. The retained value can be stale if the node fails mid-sequence; consumers must read it together with the node's status/LWT. A completed sequence is reported through `actuator/result`, not by a separate state. Physical gate position is a separate sensor-derived state, if available.
* **Command Result (not retained, QoS 1):** `hoa/gate/<area>/actuator/result` — JSON object `{ cmd_id, source_event_id, timestamp, status, reason }`. Echo the request identifiers; if a malformed payload has no usable identifiers use JSON null for the affected identifier(s). `timestamp` is current synchronized UTC epoch milliseconds. If the clock is unavailable, suppress the timestamped result rather than invent a timestamp, and report the local readiness fault via operational status/diagnostics. `status` is `completed` with reason `completed` on RF completion; `rejected` for pre-start guards (including `capacity`); `fault` for `hardware_fault`. The reason codes are defined in §4.3. A transmission interrupted by connectivity loss cannot report at the time, and its outcome is not replayed as a result in the next connection generation. Instead, on the next connection publish one best-effort diagnostic on the Actuator's own `hoa/gate/<area>/log/<node_id>` topic ([REQ-ARCHIVE-NODE.md](REQ-ARCHIVE-NODE.md) §5) with `event: "rf_aborted"`, `level: "warning"` and the interrupted `cmd_id` in `details`; a reboot is recorded by the normal `boot` diagnostic. Any later delivery of that command (or other pre-boot/stale command) is rejected by the §4.3 guards and reported as a normal `rejected` result, which is the audit trail for it. Report each observed attempt's final outcome when connected with valid time; a duplicate response does not mean the original request failed. Do not interpret a completed RF sequence as a verified gate opening. Result delivery is best effort when connectivity is lost, not a promise of durable audit delivery.
* **Node Status (retained):** `hoa/gate/<area>/<node_id>/status` — `"online"` when connected and LWT `"offline"` on loss.
* **MQTT Client Rules:** Unique `client_id`, shared site broker login, nonblocking Wi-Fi/MQTT reconnect. Actuator subscribes to its configured area's command topic only; publishes state, result, own status and its own `.../log/<node_id>` diagnostics per [REQ-ARCHIVE-NODE.md](REQ-ARCHIVE-NODE.md) §5. Never take an MQTT PUBACK, a result message, or a retained operational state to be an authorization or a physical gate-position confirmation.

---

## 5\. Testing & Verification Requirements

Per the architecture's testing mandate, the coding agent must implement and run automated tests as part of delivering this module:

* **Unit tests (off-target / host-runnable):**  
  * Command guard tests: malformed fields and ranges, retained message rejection, no trusted clock, disconnected session, 5-second maximum lifetime, 1-second future-skew boundary, exact expiry equality, fixed request ID/expiry across retries, duplicate suppression, and acceptance of a fresh command from a permitted trusted producer without a signature or local identity allowlist.  
  * Consumed-ID tests: verify the ID is recorded before simulated RF; duplicate rejection in the same session and across Wi-Fi/MQTT reconnects without reboot; no flash writes for the store; capacity and pruning; a new busy request is consumed and remains rejected on repeated delivery after the RF sequence ends. Test expiry/disconnect before RF start, abort on disconnect/hardware fault during RF, and never resume after reset. Check result IDs/reasons and busy rejections do not change transmitting state; on disconnect during RF verify no `aborted` result is published after reconnect and one `rf_aborted` diagnostic is. State tests: exact `actuator/state` JSON for each of `idle`, `transmitting`, `not_ready` and `fault`, every transition in §4.4, publication on connect, omitted timestamp without a valid clock, and no state change on rejected commands.
  * Reboot/freshness tests with injected clocks: simulate power cycle, software restart and OTA restart; assert empty RAM store, RF LOW, no resumed command and no flash write. With clock unavailable reject even fresh commands; once valid clock and active subscription are established, apply the existing time guards without an additional fixed startup wait. With consistent synchronized clocks, reject a pre-boot request replayed after reset, both while nominally unexpired and after expiry. Verify `issued_at = boot_utc + 999` fails the boot guard and `issued_at = boot_utc + 1000` passes that guard subject to all other checks; verify a fresh post-boot command can be admitted. Exercise 4999/5000 ms command age, 1000/1001 ms future skew and `now == expires_at`, choosing test timestamps that isolate each guard. Do not assert cross-boot ID deduplication independently of the time guards.  
  * Frame/schedule builder tests: verify exact preamble (`5000 µs` HIGH / `5000 µs` LOW), 8-bit encoding (`0` \-\> `600 µs` HIGH / `3400 µs` LOW, `1` \-\> `2200 µs` HIGH / `1800 µs` LOW), `5` repetitions, four `40000 µs` gaps between transmissions, a single preamble, a total scheduled duration of `330000 µs`, and idle LOW on completion using a simulated monotonic clock and configurable 8-bit keys.  
* **Integration / harness tests:**  
  * Against an isolated local MQTT broker, verify clean-session subscription handling, QoS 1 duplicate delivery, non-retention, rejection of legacy retained/stale commands, `cmd_id` deduplication across reconnects within one boot, time-guard rejection after simulated actuator restart, no delivery from an offline application or transport queue, no processing of stale incoming messages from an earlier connection generation, and correlation of `actuator/result`, `actuator/state` and LWT transitions. Test at least two different configured trusted command producer IDs without local allowlist changes.  
* **Hardware / bench checks:**  
  * Capture GPIO/RF output on a logic analyzer or oscilloscope/SDR to verify exact 310 MHz OOK timing, preamble, 5-repeat spacing, watchdog stability, and real gate receiver response.
