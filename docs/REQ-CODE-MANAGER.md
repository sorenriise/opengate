# REQ-CODE-MANAGER.md — Stub Code Manager Specification (v0.6)

## 1\. Purpose & Architectural Role

This document specifies a minimal **stub Code Manager** node for the HOA Gate Access Architecture. Its sole purpose in this phase is to populate and publish **two valid keycodes**—`"1882"` and `"111222"`—over MQTT using the block-update contract established for the Keycode Validator (`REQ-KEYCODE-VALIDATOR.md`).

The v1 stub runs as an independent Raspberry Pi 5 process, using the local configuration file in [REQ-NODE-CONFIGURATION.md](REQ-NODE-CONFIGURATION.md). The full future Code Manager is planned for Heltec ESP32-S3 with SX1262 and will use the common ESP32 configuration UI; see [IMPLEMENTATION-PLAN.md](IMPLEMENTATION-PLAN.md). No Heltec or LoRa implementation is required for the v1 stub. It owns the desired credential table and reconciles it against hashes of the blocks installed by each Validator. This responsibility stays with the manager when its hardcoded data is replaced with a remote credential source; the Validator's local protocol does not depend on that source.

---

## 2\. Stub Credential Scope

* **Hardcoded valid codes:** Only the two synthetic test credentials specified in Validator §2 are desired. These fixtures are for testing only and must not be used as real HOA access credentials.
* **Normalization & Packing:** Use the normative masks, length mapping, metadata values, byte order and test vectors in [REQ-KEYCODE-VALIDATOR.md](REQ-KEYCODE-VALIDATOR.md) §2.
* **Desired table:** The manager owns exactly 50 logical 200-byte blocks. Desired Block 0 contains the two fixture words in slots 0 and 1 and 48 zero-word sentinel slots. Each of desired Blocks 1–49 is 200 zero bytes. The manager need not allocate 50 actual buffers: it may generate the empty block once and reuse its bytes and digest.
* **Hashes:** Compute full SHA-256 digests over the desired raw bytes for every index, using the definition and test vectors in Validator §3.3. Each report is compared against this desired table, including empty blocks; a nonempty block at an index 1–49 is a discrepancy requiring an explicit zero-block replacement. The Validator never infers empty blocks from the stub's implementation or source revision.

---

## 3\. Local MQTT Provisioning & Reconciliation

All topics follow `hoa/gate/<area>/...`. The manager is the sole authorized publisher of credentials for its configured area.

### 3.1. Publish full blocks

On `hoa/gate/<area>/auth/codes/block`, publish a UTF-8 JSON object using Validator §3.1: `update_id`, `timestamp`, `source_node_id`, `version`, `block_index`, `encoding`, `payload_200b`, and `checksum`. Use QoS 1, `retain: false`. For v1, use `version = "stub-v0.1"`, `encoding = "base64"`, the applicable desired block index, standard padded Base64 of exactly 200 bytes, and the calculated CRC-32 checksum of those bytes. For Block 0 the checksum is `3b90b063`; for a zero block it is `c971a876`. A fresh `update_id` is assigned for each logical publication; MQTT retransmissions retain that message's ID. The version and block bytes remain fixed for the stub.

After every MQTT connect/reconnect, subscribe at QoS 1 to `hoa/gate/<area>/auth/codes/inventory/+` and publish the desired Block 0 once. Do not proactively publish the 49 zero blocks on every connection; send them when reconciliation identifies a mismatch. Do not retain block messages or publish `auth/codes/state` snapshot metadata. The future dynamic manager will proactively push a full replacement for each index whose desired bytes change, independent of any inventory timer; the v1 stub's desired contents are static.

### 3.2. Compare and repair

Accept inventories on `hoa/gate/<area>/auth/codes/inventory/<validator_id>`, as defined in Validator §3.3. Require exact field types, matching topic-suffix and payload Validator ID, and exactly 50 valid lowercase SHA-256 hex digests. Reject malformed or unauthorized reports without publishing corrective blocks. Both live and retained inventory reports may be used; a retained report is historical information and not evidence that the Validator is currently online. Support the inventory message size in Validator §3.3.

For each valid inventory:

1. Compare its digest at every index 0–49 to the SHA-256 digest of the manager's desired bytes at that index.
2. For each mismatch, publish one complete desired block at that index, including an explicit 200-byte zero block if the desired block is empty. Do not publish an index whose digest matches in response to that inventory.
3. Do not mark a block installed merely because a publication succeeded or MQTT acknowledged it; a subsequent matching live inventory confirms what the Validator reported as installed at that time. A duplicate or stale report may cause an identical replacement to be published again, which is harmless because the desired table is fixed for the stub and the Validator treats equal bytes idempotently.

There is no directed per-validator transfer; all Validator subscribers in the area may receive corrections. Reports are per-validator, because one may be missing a block that another has installed. Do not infer the state of another Validator from a matching report. With the subscription-before-inventory rule, an unprovisioned or restarted Validator triggers necessary block transfers immediately; retained inventory lets a manager that starts later identify differences. If a transfer is missed or not applied, repair is attempted again when the Validator next reports (regularly every 30 minutes). Do not continuously poll or retry in a tight loop.

### 3.3. Node status

On `hoa/gate/<area>/<node_id>/status`, publish `"online"` on connect with retained LWT `"offline"`. Node connectivity and matching inventory are distinct observations. Publish only the block topic, own status and own `hoa/gate/<area>/log/<node_id>` diagnostic topic, and subscribe only to the area's inventory topics (a role rule; the broker uses one shared login without topic ACLs in v1). Emit boot/fault/recovery diagnostics according to [REQ-ARCHIVE-NODE.md](REQ-ARCHIVE-NODE.md) §5. Do not log raw credentials or inventory hashes in ordinary diagnostics.

---

## 4\. Constraints, Non-Goals & Future Remote Source

* No persistent credential database, remote retrieval/API, admin UI, dynamic revocation/expiration logic, or LoRa fragmentation/retry protocol is required in the stub.
* Design intent for later versions: the manager obtains a compact remote index block containing a partial SHA digest for each code block (a light Merkle-style hash index), uses that index to identify changed/missing blocks, and retrieves changed full blocks from the remote credential source. The remote source is expected to push change notifications or updated data in the normal case. A future manager may additionally compare indexes to recover from missed remote changes.
* The manager, not the Validator, owns upstream comparison, change discovery, downloads, verification, and retry. Once a replacement is verified and becomes the manager's desired block, it is pushed locally using §3.1; existing local inventory reconciliation remains independent of upstream source and transport.
* The remote index's hash algorithm/truncation, byte layout, version ordering, authentication/verification, fetch and push protocols, and LoRa transfer are intentionally deferred. The full SHA-256 digest used for the local Validator inventory does not constrain the eventual compact remote index. Dynamic revocation and multi-block transaction/freshness guarantees are not supplied by the static stub or periodic reconciliation.
* Use a unique `client_id`, the shared site broker login, and the topic rules in §3.3.

---

## 5\. Testing & Verification Requirements

Per the architecture's testing mandate, the coding agent must implement and run automated tests as part of delivering this stub:

* **Unit tests:** Verify exact packed words and wire bytes in Validator §2, 200-byte Block 0 sizing, 48 all-zero padding words, standard padded Base64 length of 268 characters, CRC-32 for Block 0 and the empty block, SHA-256 vectors, and exact JSON field names and types from Validator §3. For a matching 50-entry inventory, publish no corrections. For an all-empty inventory, publish only Block 0 as correction; for a mismatch at a normally empty index, send an explicit zero block. Cover multiple mismatches, malformed reports, mismatched node IDs, incorrect digest lengths or array size, and separate inventories from multiple Validators.
* **Integration tests:** Against an isolated local MQTT broker, verify non-retained QoS 1 block publishing and retained per-Validator inventory at QoS 1, startup in either order, manager/Validator restart and broker reconnect. Simulate missed updates and a stale cached nonempty block, including Blocks 1–49; verify corrective publication and subsequent matching inventory. Assert unchanged blocks are not republished in response to matching reports; duplicate repairs do not cause a publication loop. Use injected elapsed time to exercise the 30-minute period and post-install reports without waiting in real time. Confirm the two synthetic credentials are accepted, different-length representations and nonmatching codes rejected, existing valid blocks remain available during manager outages, and an empty or corrupted block cannot authorize. Verify the manager ignores inventories whose `validator_id` does not match the topic suffix and never acts on another area's topics.
