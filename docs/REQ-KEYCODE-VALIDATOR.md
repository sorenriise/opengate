# REQ-KEYCODE-VALIDATOR.md — Keycode Validator Node Specification (v1.9)

## 1\. Purpose & Architectural Role

This document specifies the requirements for a **Keycode Validator Node** within the HOA Gate Access Architecture. The v1 implementation is an independent Raspberry Pi 5 software service (see [IMPLEMENTATION-PLAN.md](IMPLEMENTATION-PLAN.md)). It uses a local configuration file as specified in [REQ-NODE-CONFIGURATION.md](REQ-NODE-CONFIGURATION.md), not an ESP32 web interface. Other hardware targets remain possible but are out of scope for v1.

The Validator consumes authoritative full-block provisions from the local Code Manager, persists valid replacements, and periodically publishes the hashes of the blocks actually installed. It does not retrieve credentials from external sources, interpret the future remote index, or perform LoRa synchronization. It makes decisions using the currently installed local table without requiring the manager to be online or an entire credential snapshot to be synchronized.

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

For the stub Block 0, place the two non-unused entries above in slots 0 and 1 respectively and fill slots 2–49 with zero words. The resulting block is 200 bytes and its CRC-32 checksum (defined in §3) is `3b90b063`. Its `payload_200b` Base64 is `AFAHWgCxsnY` followed by 256 `A` characters and `=` (268 characters); the empty block is 267 `A` characters followed by `=`. These are Code Manager test fixtures; the Validator itself must accept any valid provisioned entries according to the wire contract and must not hardcode either the stub codes or the number of occupied blocks.

---

## 3\. Code Block Provisioning, Persistence & Reconciliation

### 3.1. Canonical block message

The only full-block update topic for v1 is `hoa/gate/<area>/auth/codes/block`. The configured Code Manager is the sole authorized publisher for the area. Each message is a UTF-8 JSON object with the following required fields:

| Field | Type and meaning |
| --- | --- |
| `update_id` | Nonempty string; unique logical publication ID |
| `timestamp` | Integer; UTC Unix epoch milliseconds |
| `source_node_id` | Nonempty string identifying the Code Manager |
| `version` | Nonempty opaque source revision string; a manager must not reuse the same version and block index for different bytes. Informational for the Validator; no whole-table version match is required. |
| `block_index` | Integer 0–49 inclusive |
| `encoding` | String, exactly `"base64"` |
| `payload_200b` | String, standard RFC 4648 Base64 with padding, no whitespace; decodes to exactly 200 bytes (268 encoded characters) |
| `checksum` | String of exactly eight lowercase hexadecimal digits: CRC-32/ISO-HDLC of the 200 decoded bytes |

CRC-32 parameters: width 32, polynomial `0x04C11DB7` (reflected `0xEDB88320`), initial value `0xFFFFFFFF`, reflected input/output, final XOR `0xFFFFFFFF`. Check vector: ASCII `123456789` produces `cbf43926`. The checksum detects data corruption; it is not authentication. V1 relies on the trusted network for publisher authorization; the broker uses one shared login without topic ACLs.

Messages use QoS 1 and MUST NOT be retained. The Validator subscribes at QoS 1, rejecting retained block messages delivered on subscription (including any legacy retained data). Reject malformed JSON, missing required fields, incorrect field types/values, out-of-range indices, invalid or noncanonical Base64, decoded lengths other than 200, checksum mismatches, or malformed entries. Do not mutate installed blocks when a message is rejected. Do not accept `block_number`, `auth/codes/update`, raw binary, or hex as alternate block contracts in v1.

### 3.2. Act on the provisioned local table

The Validator owns a logical table of exactly 50 indexed blocks, each 200 bytes. An unprovisioned block is logically 200 zero bytes; all its entries are unused. There is no knowledge of how many blocks a particular Code Manager intends to populate.

For every well-formed authorized block update:

1. Validate the message and decode/check all 200 bytes using §§2 and 3.1.
2. If the bytes equal the active block at that index, the operation is an idempotent no-op; do not rewrite persistent storage or trigger an additional inventory report.
3. Otherwise atomically commit all 200 bytes and their integrity checksum to nonvolatile storage, then make that block active. A concurrent validation sees the entire previous block or the entire new block, never a partial copy. On persistence failure keep the previous active block and report the fault locally; do not claim that the new bytes are installed.
4. An explicit all-zero block clears exactly that index; it is a normal block replacement and is handled identically.

On boot, restore the last committed integrity-checked block at each index. Missing, unreadable, checksum-invalid or malformed stored blocks are treated as 200 zero bytes. An unprovisioned block is normal; an unreadable, corrupt or malformed previously provisioned block must be reported as a local storage fault. A power failure during replacement must leave a complete valid old or new block, or an unavailable block treated as empty. Persisted valid blocks are ready for validation as soon as local recovery completes; no manager handshake, snapshot version, manifest, or MQTT metadata is required. Reconnect does not clear the table or disable validation solely because reconciliation is pending. A Validator never authorizes from an uninstalled or corrupt block.

V1 applies independently delivered blocks in receive order; the stub publishes immutable desired bytes for each index and repeats those same bytes when repairing it. Defining ordering of competing/reordered revisions, group-atomic changes across blocks, and maximum propagation latency for security-sensitive revocation belongs to a future dynamic Code Manager specification. A block accepted later replaces an earlier one; the current revision string and hash report alone are not replay protection for future dynamic credential provisioning.

### 3.3. Validator inventory publication

Publish the actual active block hashes on `hoa/gate/<area>/auth/codes/inventory/<validator_id>` at QoS 1, retained. The topic suffix is the configured Validator node ID (one topic level, unique within the area; 1–64 ASCII letters, digits, underscores or hyphens). The message is a UTF-8 JSON object with required fields:

| Field | Type and meaning |
| --- | --- |
| `timestamp` | Integer; UTC Unix epoch milliseconds |
| `validator_id` | Nonempty string; must equal the topic suffix |
| `block_sha256` | Array of exactly 50 strings, element at position i describes active block i; each string is the full SHA-256 digest encoded as exactly 64 lowercase hexadecimal digits |

Calculate each digest over exactly the canonical 200 raw bytes of the installed block, not Base64 text, JSON, timestamps, a CRC, or source revision. Hash even empty blocks as 200 zero bytes. Do not reuse a digest supplied by the manager; cache locally computed digests if desired and update them only when the corresponding installed bytes actually change. Construct each report from a consistent view of the local table's installed hashes. Serialize the inventory as compact JSON (no indentation or insignificant whitespace). Its maximum size is 3,479 bytes, about 3,645 bytes as a QoS 1 packet on a maximum-length topic, which fits the broker's 4096-byte packet limit ([REQ-MQTT-BROKER.md](REQ-MQTT-BROKER.md) §5).

Test vectors for the inventory:

| Logical block | SHA-256 (lowercase hex) |
| --- | --- |
| Stub Block 0 from §2 | `9f3e44e08165fab59a912d82bbad02858bfdc038125950ca6cdf508f35371bb0` |
| Empty block (200 zero bytes) | `6d9c54dee5660c46886f32d80e57e9dd0ffa57ee0cd2a762b036d9c8e0c3a33a` |

Report scheduling:
* Publish immediately on each MQTT connect/reconnect **after local recovery is complete and the credential-block subscription is active**, so the manager can respond with corrections. The first report reflects whatever valid blocks have been restored, including an all-empty table if this is first boot.
* Publish periodically, every 30 minutes (1,800,000 ms), using an injectable monotonic elapsed-time clock. Keep scheduling nonblocking. A report on reconnect begins a new periodic interval; periodic publication does not require any changes.
* After one or more actual block installations, publish a refreshed inventory within 5 seconds of the first change since the last report (coalesce further changes in that window). A periodic report in the same window may satisfy this requirement. Identical block messages do not themselves trigger another report. If disconnected, do not queue obsolete inventories; report the then-current table on reconnect.

A retained report is only a record of a Validator's last advertised state, not proof of liveness; node status is separate. An inventory is not an authorization message and must not contain raw codes. Only the area's Code Manager consumes inventories; do not write digests to ordinary audit logs; hashes are for equality checking, not authentication or confidentiality.

### 3.4. Reconciliation and scope boundary

The Code Manager compares the reported digests with its desired blocks and publishes a complete replacement message for each differing index (see [REQ-CODE-MANAGER.md](REQ-CODE-MANAGER.md) §3). All validators in an area may receive those same blocks. The Validator does not request a remote block, compare upstream generations, inspect a Merkle/index block, or infer missing credentials from a report; it accepts or rejects each provision on its own merits. The Validator may be temporarily behind the manager during recovery, and continues using the valid blocks actually installed. The inventory mechanism provides eventual reconciliation when both nodes and MQTT communication are available, not a lease or guarantee of instantaneous revocation.

Only the local push/inventory mechanism is required in v1. The future Code Manager may fetch a compact index containing partial SHA digests of remote blocks, receive push notifications or changed content from the remote source, and download changed full blocks. The remote hash truncation, index layout, authentication, transport, retry, and revision semantics are intentionally unspecified here. The local MQTT inventory uses full SHA-256 and is independent of remote index representation. The previous single-block retained `auth/codes/state` bootstrap is not used or subscribed to by the Validator.

---

## 4\. Validation & Decision Flow

1. Subscribe at QoS 1 to non-retained `hoa/gate/<area>/keypad/event` using a clean/nonpersistent session. Discard retained deliveries silently: no feedback, command or audit record (they are not current user attempts); count/report locally. Use the event contract in [REQ-KEYPAD-ESP32.md](REQ-KEYPAD-ESP32.md) §5, including type `keypad` and a valid originating `node_id`. The normal v1 deployment has one decision-producing Keycode Validator per area; additional inventory-reporting replicas are not additional independent decision authorities.  
2. Require local block recovery to have completed per §3.2; no whole-table synchronization or confirmation is required. Validate the incoming `code` per §2; keep its original length and numeric value. Before matching, reject malformed IDs/timestamps or a stale/future event: require `event_id` to satisfy the command ID constraints, a valid UTC timestamp, current synchronized time strictly before event timestamp + 5000 ms, and event timestamp no more than 1000 ms ahead of current time.  
3. Search loaded blocks (`0`–`49`), skipping unused/sentinel slots and matching both length and numeric value. Search in ascending block index, then ascending slot order, and use the first match. If the same code appears in more than one entry, that first entry alone supplies `block_index` and `entry_meta` for the audit record; later duplicates are ignored. Duplicates are not a provisioning error.  
4. **On a match with a fresh, well-formed event and active MQTT connection (valid):**  
   * Publish structured `accepted` feedback to `hoa/gate/<area>/keypad/feedback` immediately when the credential decision is made (no blocking wait for the Actuator).  
   * Publish the open command to `hoa/gate/<area>/actuator/cmd/open` according to the normative contract in [REQ-GATE-ACTUATOR.md](REQ-GATE-ACTUATOR.md) §4. For the same logical event, set both `cmd_id` and `source_event_id` to the original globally unique keypad `event_id`; set `issued_at` to the event's UTC epoch-millisecond `timestamp` and `expires_at` to that timestamp + 5000 ms. Use the configured Validator node ID in `validator_id` and `reason = "keycode_match"`. Do not refresh those IDs or times on duplicate processing/retries. Recheck the deadline before publishing; a previously accepted credential is not evidence of successful RF transmission. Never queue an open command for submission after reconnect.  
   * Publish the credential-free audit record to `hoa/gate/<area>/audit/keycode` per §5, independently of the Logger.  
5. **On no match, invalid or stale payload, unavailable MQTT/clock, or local table recovery not yet complete (rejected):**  
   * Publish structured `rejected` feedback to `hoa/gate/<area>/keypad/feedback` when connectivity and timestamping permit and the original event has usable `node_id` and `event_id` values. If the event cannot be correlated, do not invent identifiers or broadcast a rejection for other keypads.  
   * Do **not** publish to `actuator/cmd/open`.  
   * Publish the credential-free audit record per §5 when connected; if disconnected, report locally without submitted credentials. Do not queue an old audit record for reconnect.

---

## 5\. MQTT Topic & Payload Contracts

* **Subscribed Events:**  
  * `hoa/gate/<area>/keypad/event` — `{ event_id, timestamp, node_id, type: "keypad", code }`, QoS 1, not retained; see Keypad §5.  
  * `hoa/gate/<area>/auth/codes/block` — Required full-block contract in §3.1, QoS 1, not retained.  
* **Published credential inventory:**  
  * `hoa/gate/<area>/auth/codes/inventory/<validator_id>` — `{ timestamp, validator_id, block_sha256 }`, QoS 1, retained; see §3.3.  
* **Published Feedback:**  
  * `hoa/gate/<area>/keypad/feedback` — required structured JSON `{ event_id, node_id, status: "accepted" | "rejected", reason, timestamp }`, QoS 1, not retained; see Keypad §5 for field types. Echo the original event ID and originating keypad ID; the timestamp is the synchronized UTC decision time in integer milliseconds, not the input-event timestamp. `reason` is a free-form diagnostic string (nonempty, at most 128 UTF-8 bytes, never the code). In a closed v1 system no consumer branches on it; the keypad and logger treat it as opaque. Suggested values are `keycode_match` for acceptance and `invalid_code`, `malformed_event`, `stale_event` or `not_ready` for rejection; tests assert the `status`/`decision` and the reason constraints, not a particular rejection reason. Publish promptly; the keypad independently discards feedback after its two-second pending response deadline or if timestamp age is at least two seconds. Do not queue feedback for later reconnect. MQTT retries preserve the original message. Keypad feedback acknowledges the validator decision only, not gate position; the five-second command freshness contract remains unchanged.  
* **Published Gate Command (valid only):**  
  * `hoa/gate/<area>/actuator/cmd/open` — `{ cmd_id, issued_at, expires_at, source_event_id, validator_id, reason }`, QoS 1, not retained; clean/nonpersistent command session and no offline command queue per Actuator §4.  
* **Published Audit Record (each decision when connected, QoS 1, not retained):**  
  * `hoa/gate/<area>/audit/keycode` — JSON object `{ event_id, node_id, timestamp, decision, reason, block_index, entry_meta, validator_id }`. Never include the submitted `code`, its numerical representation, hashes of it or credential block data. The Logger writes this JSON as received, adding `site` only when missing (see [REQ-ARCHIVE-NODE.md](REQ-ARCHIVE-NODE.md)).  
  * `event_id` and `node_id` echo the usable original event identifiers or JSON null individually when missing/malformed. `decision` is `accepted` or `rejected`; `reason` uses the same diagnostic reason as the corresponding feedback decision (even when feedback cannot be delivered). `block_index` and `entry_meta` are the matched block index and opaque 10-bit metadata for accepted decisions, otherwise JSON null. `validator_id` is the configured Validator ID. `timestamp` is the current synchronized UTC decision time in integer epoch milliseconds; omit this field only if the wall clock is unavailable. All other fields are required. This record distinguishes a credential decision from gate motion. Delivery is best effort; MQTT retries may duplicate a record.  
* **Message parsing:** All subscribed and published messages are JSON objects; unknown additional members are permitted and ignored by receivers (see [REQ-NODE-CONFIGURATION.md](REQ-NODE-CONFIGURATION.md) §6.1).  
* **Operational Diagnostics:** Publish boot/error/recovery objects to own `hoa/gate/<area>/log/<node_id>` per [REQ-ARCHIVE-NODE.md](REQ-ARCHIVE-NODE.md) §5; no raw access codes or inventories in diagnostics.  
* **Node Status (`retain: true`):**  
  * `hoa/gate/<area>/<node_id>/status` — `"online"` / LWT `"offline"`

---

## 6\. Testing & Verification Requirements

Per the architecture's testing mandate, the coding agent must implement and run automated tests as part of delivering this module:

* **Unit tests (host-runnable):**  
  * Exact masks, shifts, big-endian encoding, and all vectors from §2; cover all three length flags, leading zeroes, identical numeric values with different lengths, duplicate entries in the same and in different blocks (first match by block then slot), zero and maximum values, metadata boundaries, unused slots, and malformed words.  
  * Full-block decoding and replacement (200-byte / 50-entry blocks, `0`–`49` bounds, 2,500-slot capacity, strict field types, invalid Base64/length/index/checksum rejection, CRC check vectors). A rejected block must not modify the installed table.  
  * Independently install any index (including 0 and 49) without waiting for metadata; verify that other blocks remain unchanged. Test explicit all-zero replacements, duplicates that do not rewrite storage or trigger extra reports, persistence failure/power interruption, reboot recovery, and empty treatment of missing/corrupt blocks.  
  * SHA-256 test vectors from §3.3; verify all 50 hashes in index order, hashes of the stored raw bytes and zero blocks, updated digest only after successful installation, report schema and exact scheduling (connect, monotonic 30-minute interval, coalesced reports within 5 seconds after changes, and reconnect with current rather than obsolete inventory).  
  * Feedback contract tests: original keypad ID/event ID echoed, correct decision timestamp and status, a nonempty free-form reason within 128 bytes, retained events discarded without feedback, command or audit, unknown extra event members ignored, no retained or bare-string response, no response with invented correlation for malformed events, no feedback queue after disconnect, and correct latency-independent behavior (no wait for Actuator result).  
  * Validation outcomes (fresh match → feedback + `cmd/open` + audit; miss/malformed/stale → feedback + audit where permitted, never `cmd/open`). Verify the credential-free audit schema, matching identifiers/reason, null matched fields for rejections, optional timestamp only when clock invalid, correlation without raw codes and no audit replay on reconnect. Verify exact command ID/time derivation from the original keypad event; duplicate event processing or two trusted validators processing the same event must not produce a new logical command ID or refreshed expiry. Test exact 5-second expiry and 1-second future-skew boundaries, invalid timestamps/IDs, and broker loss with no queued open command.  
* **Integration tests:**  
  * Against an isolated local MQTT broker, verify end-to-end keypad event fan-out, block updates, feedback topics, `cmd/open` issuance, audit log emission on both accept and reject, and inventory reconciliation. Start the manager before the validator and vice versa; verify an initially empty Validator obtains Block 0, preloaded unmatched blocks (including nonzero indices) are repaired, invalid/retained block messages do not overwrite installed blocks, and failed/missed transfers are repaired at the next report. Restart either service or the broker and check recovery. Verify valid persisted codes remain usable with the manager offline or during reconciliation, while empty/corrupt/unprovisioned blocks never produce a match. Verify a maximum-size inventory is accepted by the broker's 4096-byte packet limit.  
* **Runtime / bench checks:**  
  * Verify Pi 5 systemd startup/restart recovery, file configuration and the shared broker login.
