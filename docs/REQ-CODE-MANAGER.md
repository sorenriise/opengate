# REQ-CODE-MANAGER.md — Stub Code Manager Specification (v0.1)

## 1\. Purpose & Architectural Role

This document specifies a minimal **stub Code Manager** node for the HOA Gate Access Architecture. Its sole purpose in this phase is to populate and publish **two valid keycodes**—`"1882"` and `"111222"`—over MQTT using the block-update contract established for the Keycode Validator (`REQ-KEYCODE-VALIDATOR.md`).

Per the guiding architecture, this stub may run as a virtual node on the Raspberry Pi (or on an ESP32) and is explicitly a placeholder before full credential storage, UI/admin workflows, revocations, and LoRa chunking are specified.

---

## 2\. Stub Credential Scope

* **Hardcoded Valid Codes:** Only `"1882"` and `"111222"` are valid.  
* **Normalization & Packing:**  
  * `"1882"` → 4-digit code, normalized to 6-digit representation `001882` with its 4-digit length flag and stub owner/type metadata.  
  * `"111222"` → 6-digit code `111222` with its 6-digit length flag and stub owner/type metadata.  
* **Block Layout Compatibility:**  
  * Pack the two entries into **Block `0`** (200 bytes \= 50 × 32-bit entries), filling remaining slots in Block `0` with the unused sentinel (`0x000` top/reserved bits as defined in `REQ-KEYCODE-VALIDATOR.md`).  
  * Blocks `1`–`49` are not actively populated by the stub (or are left untouched/empty).

---

## 3\. MQTT Publishing Behavior

All topics follow the architecture namespace (`hoa/gate/<area>/...`, e.g., `hoa/gate/main/...`):

* **Block Update (`hoa/gate/<area>/auth/codes/block`):**  
  * Publish Block `0` as a JSON payload containing `update_id`, `timestamp`, `source_node_id`, `block_number: 0`, encoding (`"base64"` or `"hex"`), and the 200-byte block payload.  
  * Publish on startup/connect, and optionally re-publish on a periodic heartbeat/resync interval or upon receiving a resync request (if configured).  
* **Retained Snapshot / Metadata (`hoa/gate/<area>/auth/codes/state`, `retain: true`):**  
  * Publish stub version/metadata (e.g., `stub-v0.1`, `block_count: 1`, `code_count: 2`, `timestamp`) so reconnecting validators can verify sync state.  
* **Node Status (`hoa/gate/<area>/<node_id>/status`, `retain: true`):**  
  * Publish `"online"` on connect with LWT set to `"offline"`.

---

## 4\. Constraints & Non-Goals (Stub Phase)

* No persistent database, external API, admin UI, or code-revocation/expiration logic.  
* No multi-block LoRa fragmentation/retry protocol (single MQTT publish of Block `0`).  
* Must use a unique `client_id` and respect broker ACLs (publish only to `.../auth/codes/...` and `.../status`).

---

## 5\. Testing & Verification Requirements

Per the architecture's testing mandate, the coding agent must implement and run automated tests as part of delivering this stub:

* **Unit tests:** Verify exact packing of `"1882"` (`001882`, 4-digit flag) and `"111222"` (6-digit flag), 200-byte Block `0` sizing, and `0x000` sentinel padding in unused slots.  
* **Integration tests:** Against an isolated local MQTT broker, verify publication of `hoa/gate/<area>/auth/codes/block` (block `0`), retained `auth/codes/state`, and LWT status, and confirm end-to-end acceptance of `"1882"` and `"111222"` alongside rejection of an arbitrary code (e.g., `"9999"`) when paired with the Keycode Validator.