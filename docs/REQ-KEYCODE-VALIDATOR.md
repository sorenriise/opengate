# REQ-KEYCODE-VALIDATOR.md — Keycode Validator Node Specification (v1.0)

## 1\. Purpose & Architectural Role

This document specifies the requirements for a **Keycode Validator Node** within the HOA Gate Access Architecture. It may run as a physical ESP32 node or as a virtual/software node on the Raspberry Pi.

The node subscribes to keypad submission events, validates the entered code against a locally cached set of packed code blocks, publishes keypad feedback (`accepted` / `rejected`), issues gate-open commands on valid matches, and publishes an audit record for every decision.

---

## 2\. Compact Code Encoding & Block Layout

* **Entry format:** 32-bit unsigned integer (8 hex digits), representing 1 entry per 4 bytes.  
* **Block sizing:**  
  * **50 entries per block** \= **200 bytes** per block (LoRa-compatible payload size).  
  * Up to **50 blocks** (`0`–`49`) \= **2,500 entries** maximum.  
* **Sentinel / unused entry:** First 3 hex digits (`0x000...`, i.e., top 12 bits zero or `0x00000000` sentinel) indicate an unused slot and must never match a keypad entry.  
* **Bit / digit allocation (32-bit entry):**  
  * **Lower 20 bits / trailing representation:** Encodes the normalized 6-digit code value (`000000`–`999999`). 4- and 5-digit keypad entries are zero-padded on the left to 6 digits (e.g., `1234` → `001234`).  
  * **Length flags:** 2 bits record the original entered digit length (`4`, `5`, or `6` digits) so validation and logging preserve length context.  
  * **Metadata / owner & type:** Remaining bits (corresponding to the leading hex prefix/owner-type fields) identify credential owner, code type, and audit metadata for the transaction log.  
  * *Implementation note:* Document the exact bit-field masks/shifts in code and unit tests (e.g., ensuring the 2-bit length field, 6-digit numeric value, and owner/type metadata do not overlap within the 32-bit word).

---

## 3\. Code Block Synchronization & Updates

* **Source:** Code Manager publishes full-block updates (`block_index` `0`–`49`, 200-byte raw/base64/hex block payload) over MQTT.  
* **Atomic block replacement:** Updates replace an entire 200-byte block (50 entries) rather than patching individual slots.  
* **Bounds & integrity checks:** Reject updates with out-of-range `block_index`, invalid byte length (`!= 200`), or mismatched checksum/version metadata.  
* **Persistence:** Retain the active 50-block table across restarts/reconnects (non-volatile storage on ESP32 or disk on Pi), initializing to empty/unused entries if unprovisioned.

---

## 4\. Validation & Decision Flow

1. Subscribe to `hoa/gate/<area>/keypad/event`.  
2. Normalize the incoming `code` (digits only, 4–6 digits → zero-padded to 6 digits; reject malformed/non-numeric payloads as invalid).  
3. Search loaded blocks (`0`–`49`), skipping unused/sentinel slots (`0x000...` prefix).  
4. **On match (valid):**  
   * Publish feedback to `hoa/gate/<area>/keypad/feedback` (`"accepted"` / structured equivalent).  
   * Publish open command to `hoa/gate/<area>/actuator/cmd/open` with `source_event_id`, `validator_id`, `issued_at`, and short `expires_at`.  
   * Publish audit log record to `hoa/gate/<area>/audit/keycode`.  
5. **On no match or invalid payload (rejected):**  
   * Publish feedback to `hoa/gate/<area>/keypad/feedback` (`"rejected"` / structured equivalent).  
   * Do **not** publish to `actuator/cmd/open`.  
   * Publish audit log record to `hoa/gate/<area>/audit/keycode`.

---

## 5\. MQTT Topic & Payload Contracts

* **Subscribed Events:**  
  * `hoa/gate/<area>/keypad/event` — `{ event_id, timestamp, node_id, type: "keypad", code }`  
  * `hoa/gate/<area>/auth/codes/block` (or `.../auth/codes/update`) — JSON wrapper with `{ update_id, timestamp, block_index, encoding, payload_200b, checksum }`  
  * `hoa/gate/<area>/auth/codes/state` (`retain: true`) — Optional snapshot/version metadata on startup/reconnect  
* **Published Feedback:**  
  * `hoa/gate/<area>/keypad/feedback` — `{ event_id, node_id, status: "accepted" | "rejected", reason, timestamp }`  
* **Published Gate Command (valid only):**  
  * `hoa/gate/<area>/actuator/cmd/open` — `{ cmd_id, issued_at, expires_at, source_event_id, validator_id, reason }`  
* **Published Audit Record (all decisions):**  
  * `hoa/gate/<area>/audit/keycode` — `{ event_id, timestamp, code, decision: "accepted" | "rejected", block_index, entry_meta, validator_id }`  
* **Node Status (`retain: true`):**  
  * `hoa/gate/<area>/<node_id>/status` — `"online"` / LWT `"offline"`

---

## 6\. Testing & Verification Requirements

Per the architecture's testing mandate, the coding agent must implement and run automated tests as part of delivering this module:

* **Unit tests (host-runnable):**  
  * 32-bit pack/unpack and bit-field layout (4-, 5-, and 6-digit normalization, 2-bit length encoding, owner/type metadata, `0x000...` unused sentinel exclusion).  
  * Full-block replacement (200-byte / 50-entry blocks, `0`–`49` bounds, 2,500-code capacity, invalid length/index rejection).  
  * Validation outcomes (match → feedback \+ `cmd/open` \+ audit; miss/malformed → feedback only \+ audit, never `cmd/open`).  
* **Integration tests:**  
  * Against an isolated local MQTT broker, verify end-to-end keypad event fan-out, block updates, feedback topics, `cmd/open` issuance, audit log emission on both accept and reject, and reconnect/retained-state sync.  
* **Runtime / bench checks:**  
  * Verify memory/flash budget and persistence on ESP32 (if deployed on MCU) or systemd/restart recovery and ACL enforcement on Raspberry Pi.