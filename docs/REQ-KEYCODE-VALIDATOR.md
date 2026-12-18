# REQ-KEYCODE-VALIDATOR.md — Keycode Validator Node Specification (v1.1)

## 1\. Purpose & Architectural Role

This document specifies the requirements for a **Keycode Validator Node** within the HOA Gate Access Architecture. It may run as a physical ESP32 node or as a virtual/software node on the Raspberry Pi.

The node subscribes to keypad submission events, validates the entered code against a locally cached set of packed code blocks, publishes keypad feedback (`accepted` / `rejected`), issues gate-open commands on valid matches, and publishes an audit record for every decision.

---

## 2\. Compact Code Encoding & Block Layout

This section is the normative wire-format definition for the Code Manager and Keycode Validator.

* **Entry:** Unsigned 32-bit word; 50 entries per 200-byte block, up to 50 blocks (indices 0–49), for a maximum of 2,500 slots.
* **Serialization:** Write each word in big-endian (network) byte order, most significant byte first; slots are serialized in increasing slot order. Host-native integer byte order must not be used on the wire.
* **Bit allocation:**

| Bits | Mask | Shift | Field |
| --- | --- | --- | --- |
| 31–22 | `0xFFC00000` | 22 | `entry_meta`: unsigned 10-bit metadata reference (0–1023) |
| 21–20 | `0x00300000` | 20 | Original code length flag |
| 19–0 | `0x000FFFFF` | 0 | Unsigned numeric code value |

The length flag values are fixed: `0b00` = reserved/unused, `0b01` = 4 digits, `0b10` = 5 digits, `0b11` = 6 digits. Metadata is an opaque reference in v1, returned unchanged for audit purposes; it is not an inline owner ID plus type. A future credential catalog may resolve it to owner/type information. No owner/type subdivision or catalog is required in v1.

Pack a valid entry as `(entry_meta << 22) | (length_flag << 20) | code_value`, checking ranges before packing. The code value represents a base-10 integer, not packed BCD or a hexadecimal interpretation of the entered digits. Leading zeroes are preserved by the length flag. For a code of length L, the value must be in the range 0 through 10^L − 1.

**Unused slots:** The manager MUST emit `0x00000000` for padding. Any word with `(word & 0xFFF00000) == 0` is unused and must never match. For all other words, a zero length flag or a code value outside the range of its encoded length is malformed; reject a block containing such an entry.

**Matching:** The submitted code MUST be a JSON string of 4–6 ASCII decimal digits. Match both its original length and its numeric value against a valid entry. Left-zero-padding is only a representation; a four-digit code is not equivalent to a five- or six-digit code containing additional leading zeroes. Metadata is not part of the match.

**Canonical synthetic test vectors:**

| Code | Metadata | Length flag | Packed word (hex) | Wire bytes (hex) |
| --- | ---: | ---: | --- | --- |
| `1882` | 1 | 1 | `0050075A` | `00 50 07 5A` |
| `111222` | 2 | 3 | `00B1B276` | `00 B1 B2 76` |
| Unused | 0 | 0 | `00000000` | `00 00 00 00` |

For the stub Block 0, place the two non-unused entries above in slots 0 and 1 respectively and fill slots 2–49 with zero words. The resulting block is 200 bytes and its CRC-32 checksum (defined in §3) is `3b90b063`.

---

## 3\. Code Block Synchronization & Updates

### 3.1. Canonical block message

The only full-block update topic for v1 is `hoa/gate/<area>/auth/codes/block`. Each message is a UTF-8 JSON object with the following required fields:

| Field | Type and meaning |
| --- | --- |
| `update_id` | Nonempty string; unique logical publication ID |
| `timestamp` | Integer; UTC Unix epoch milliseconds |
| `source_node_id` | Nonempty string identifying the Code Manager |
| `version` | Nonempty string identifying the credential snapshot; a manager must not reuse a version for different credential data |
| `block_index` | Integer 0–49 inclusive; the v1 stub publishes only 0 |
| `encoding` | String, exactly `"base64"` |
| `payload_200b` | String, standard RFC 4648 Base64 with padding, no whitespace; decodes to exactly 200 bytes (268 encoded characters) |
| `checksum` | String of exactly eight lowercase hexadecimal digits: CRC-32/ISO-HDLC of the 200 decoded bytes |

CRC-32 parameters: width 32, polynomial `0x04C11DB7` (reflected `0xEDB88320`), initial value `0xFFFFFFFF`, reflected input/output, final XOR `0xFFFFFFFF`. Check vector: ASCII `123456789` produces `cbf43926`. The checksum detects data corruption; it is not an authentication mechanism. Authorization of the publisher is enforced by the broker ACLs.

Reject malformed JSON, missing required fields, incorrect field types/values, out-of-range indices, invalid or noncanonical Base64, decoded lengths other than 200, checksum mismatches, or malformed entries. Do not mutate any installed blocks when a message is rejected. A valid block represents replacement of all 50 slots; stage it without modifying the active table and install it only according to the snapshot activation rules in §3.2. Never patch slots individually. Do not accept `block_number`, `auth/codes/update`, raw binary, or hex as alternate block contracts in v1.

### 3.2. Single-block stub snapshot

The current Code Manager is the stub in [REQ-CODE-MANAGER.md](REQ-CODE-MANAGER.md). It is the sole publisher of credential data for its configured area. For this phase, the complete snapshot comprises Block 0 plus the following required metadata object on `hoa/gate/<area>/auth/codes/state`:

| Field | Type and meaning |
| --- | --- |
| `timestamp` | Integer; UTC Unix epoch milliseconds |
| `source_node_id` | Nonempty string; same manager identity as Block 0 |
| `version` | String; `"stub-v0.1"` for the specified fixture |
| `block_count` | Integer; exactly 1 |
| `code_count` | Integer; exactly 2 |
| `block_checksum` | String; the checksum of Block 0 (same format as `checksum`) |

The manager publishes both objects with QoS 1 and `retain: true` on connect/reconnect. The validator subscribes at QoS 1 to both topics and handles their arrival in either order.

On startup or reconnect, the validator must not authorize until it has a valid Block 0 and metadata for that connection with matching source identity, version and checksum, and whose occupied-slot count matches `code_count`. Versions are opaque equality identifiers, not timestamps or sequence numbers. Repeated identical snapshot messages are idempotent; message timestamps and update IDs may differ on republication. An inconsistent pair or any block index other than 0 must not activate a stub snapshot. During initialization/synchronization, reject keypad submissions without issuing an open command.

Upon verification, install Block 0 and clear Blocks 1–49 as a single atomic activation of the stub snapshot. Persist the active table and snapshot identity across restarts (non-volatile storage on ESP32 or disk on Pi); an unprovisioned validator starts with empty entries. Recovery of a persisted table does not remove the requirement to verify the current retained snapshot before authorizing.

This is deliberately a single-block bootstrap contract: MQTT retains only the latest message on an exact topic. The general block format supports indices 0–49, but the retained single-topic stub transport is not a multi-block synchronization protocol. Version ordering, removal/revocation, recovery of multiple blocks, and LoRa transfer are deferred until a future credential-manager specification defines them. They must not be improvised by the v1 coding agent.

---

## 4\. Validation & Decision Flow

1. Subscribe to `hoa/gate/<area>/keypad/event`.  
2. Require a synchronized active snapshot per §3. Validate the incoming `code` per §2; keep its original length and numeric value.  
3. Search loaded blocks (`0`–`49`), skipping unused/sentinel slots and matching both length and numeric value.  
4. **On match (valid):**  
   * Publish feedback to `hoa/gate/<area>/keypad/feedback` (`"accepted"` / structured equivalent).  
   * Publish open command to `hoa/gate/<area>/actuator/cmd/open` with all fields from §5, including `cmd_id`, `source_event_id`, `validator_id`, `reason`, `issued_at`, and short `expires_at` (UTC Unix epoch milliseconds).  
   * Publish audit log record to `hoa/gate/<area>/audit/keycode`.  
5. **On no match, invalid payload, or incomplete credential synchronization (rejected):**  
   * Publish feedback to `hoa/gate/<area>/keypad/feedback` (`"rejected"` / structured equivalent).  
   * Do **not** publish to `actuator/cmd/open`.  
   * Publish audit log record to `hoa/gate/<area>/audit/keycode`.

---

## 5\. MQTT Topic & Payload Contracts

* **Subscribed Events:**  
  * `hoa/gate/<area>/keypad/event` — `{ event_id, timestamp, node_id, type: "keypad", code }`  
  * `hoa/gate/<area>/auth/codes/block` — Required full-block contract in §3.1, QoS 1; retained for the v1 stub.  
  * `hoa/gate/<area>/auth/codes/state` — Required snapshot metadata contract in §3.2, QoS 1, retained.  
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
  * Exact masks, shifts, big-endian encoding, and all vectors from §2; cover all three length flags, leading zeroes, identical numeric values with different lengths, zero and maximum values, metadata boundaries, unused slots, and malformed words.  
  * Full-block decoding and replacement (200-byte / 50-entry blocks, `0`–`49` bounds, 2,500-slot capacity, strict field types, invalid Base64/length/index/checksum rejection, CRC check vectors). A rejected block must not modify the installed table.  
  * Stub snapshot activation for both arrival orders, repeated identical messages, inconsistent source/version/checksum/count, startup before either message, stale persisted Blocks 1–49 cleared on activation, and offline/reconnect synchronization.  
  * Validation outcomes (match → feedback \+ `cmd/open` \+ audit; miss/malformed → feedback only \+ audit, never `cmd/open`).  
* **Integration tests:**  
  * Against an isolated local MQTT broker, verify end-to-end keypad event fan-out, block updates, feedback topics, `cmd/open` issuance, audit log emission on both accept and reject, and reconnect/retained-state sync. Start the manager before the validator to verify late-subscriber bootstrap; reverse startup order and repeat after validator restart. Verify that a keypad submission before synchronization never produces `cmd/open`.  
* **Runtime / bench checks:**  
  * Verify memory/flash budget and persistence on ESP32 (if deployed on MCU) or systemd/restart recovery and ACL enforcement on Raspberry Pi.
