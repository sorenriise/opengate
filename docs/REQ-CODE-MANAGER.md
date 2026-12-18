# REQ-CODE-MANAGER.md — Stub Code Manager Specification (v0.2)

## 1\. Purpose & Architectural Role

This document specifies a minimal **stub Code Manager** node for the HOA Gate Access Architecture. Its sole purpose in this phase is to populate and publish **two valid keycodes**—`"1882"` and `"111222"`—over MQTT using the block-update contract established for the Keycode Validator (`REQ-KEYCODE-VALIDATOR.md`).

Per the guiding architecture, this stub may run as a virtual node on the Raspberry Pi (or on an ESP32) and is explicitly a placeholder before full credential storage, UI/admin workflows, revocations, and LoRa chunking are specified.

---

## 2\. Stub Credential Scope

* **Hardcoded valid codes:** Only the two synthetic test credentials specified in Validator §2 are valid. These fixtures are for testing only and must not be used as real HOA access credentials.
* **Normalization & Packing:** Use the normative masks, length mapping, metadata values, byte order and test vectors in [REQ-KEYCODE-VALIDATOR.md](REQ-KEYCODE-VALIDATOR.md) §2.
* **Block Layout Compatibility:** Publish Block 0 with the two fixture words in slots 0 and 1 and 48 zero-word sentinel slots. The payload is exactly 200 bytes before Base64 encoding, with checksum `3b90b063`. The stub snapshot is authoritative for the entire logical table: all slots in Blocks 1–49 are unused. The validator clears those blocks when activating the snapshot; the manager does not send 49 empty-block messages.

---

## 3\. MQTT Publishing Behavior

Use the canonical contracts in [REQ-KEYCODE-VALIDATOR.md](REQ-KEYCODE-VALIDATOR.md) §§2–3; the manager must not define a separate interpretation of the wire format.

* **Block Update:** On `hoa/gate/<area>/auth/codes/block`, publish Block 0 as a UTF-8 JSON object with the required fields `update_id`, `timestamp`, `source_node_id`, `version`, `block_index`, `encoding`, `payload_200b`, and `checksum`. For this stub, `version = "stub-v0.1"`, `block_index = 0`, `encoding = "base64"`, and `checksum = "3b90b063"`. The payload is standard padded Base64 of the packed 200 bytes. Do not publish to `auth/codes/update` or use the field name `block_number`.
* **Snapshot Metadata:** On `hoa/gate/<area>/auth/codes/state`, publish the required object from Validator §3.2 with the same `source_node_id` and `version`, `block_count = 1`, `code_count = 2`, and `block_checksum = "3b90b063"`.
* **Delivery:** Publish both block and metadata at QoS 1 with `retain: true` on every MQTT connect/reconnect, including initial startup. A late subscriber must be able to retrieve both retained messages without waiting for a manager restart. Duplicate publication is permitted; the snapshot version and bytes remain fixed for the stub fixture. All `timestamp` values are UTC Unix epoch milliseconds.
* **Node Status:** On `hoa/gate/<area>/<node_id>/status`, publish `"online"` on connect with the retained LWT set to `"offline"`.

---

## 4\. Constraints & Non-Goals (Stub Phase)

* No persistent database, external API, admin UI, or code-revocation/expiration logic.  
* No general multi-block synchronization or LoRa fragmentation/retry protocol. The retained MQTT bootstrap is intentionally limited to Block 0 and its metadata; the generalized 50-block format does not imply a complete transport protocol.  
* Must use a unique `client_id` and respect broker ACLs (publish only to `.../auth/codes/...` and `.../status`).

---

## 5\. Testing & Verification Requirements

Per the architecture's testing mandate, the coding agent must implement and run automated tests as part of delivering this stub:

* **Unit tests:** Verify exact packed words and wire bytes in Validator §2, 200-byte Block 0 sizing, 48 all-zero padding words, standard padded Base64 length of 268 characters, CRC-32 `3b90b063`, and exact JSON field names and types from Validator §3.  
* **Integration tests:** Against an isolated local MQTT broker, verify QoS 1 and retention for both the Block 0 and snapshot metadata publications, matching identity/version/checksum, and LWT status. Start the validator both before and after the manager and verify acceptance of the two synthetic credentials and rejection of nonmatching codes (including different-length representations of the same numeric value); restart the validator and confirm retained snapshot recovery.
