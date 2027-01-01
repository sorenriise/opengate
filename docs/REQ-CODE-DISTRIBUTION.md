# 1B · Raspberry Pi 5 Code Manager and local MQTT

Part of the [HOA plan](REQ-CREDENTIAL-MANAGEMENT.md). Implement the connected Code Manager as a C++17 module in the existing `projects/code-manager/` Pi service. Run one process per area on the Raspberry Pi 5, separate from the Keycode Validator. This process connects directly to the cloud API over Internet Wi-Fi using HTTPS/WSS and to the private MQTT broker on the same Pi. It handles the complete round trip from fetching blocks to reporting installations.

Use the existing [Pi CMake and CTest workflow](IMPLEMENTATION-PLAN.md) and [file-based configuration](REQ-NODE-CONFIGURATION.md). Keep the [v1 stub](REQ-CODE-MANAGER.md) available for isolated tests. Select exactly one source per instance. Never fall back to synthetic codes on cloud failure or run two publishers in one area.

Phase 1B requires no Heltec hardware, PlatformIO build, radio abstraction, bridge process or inter-process protocol between manager halves. Introduce the hardware port and split only in [Phase 1C](REQ-CODE-MANAGER-LORA.md).

Only this managed mode extends [Keycode Validator §3](REQ-KEYCODE-VALIDATOR.md). The manager owns remote retrieval, verification, staging and retries. The Validator sees a local desired index and ordinary complete blocks. It never handles cloud credentials, remote transport, LoRa or accounts.

## 1. Canonical per-area snapshot

The Rust service projects active assignments into 50 fixed blocks, each containing 50 big-endian words. Use exactly the existing length, digit and metadata rules and zero unused words. Include an explicit 200-byte zero block when the last code is removed. A replacement should reuse the same slot. A removal remains reserved until confirmed. Assign an increasing positive integer `revision` per site and area, at most 9007199254740991. Start with revision 1 for an empty area. Every change sets it to the larger of the last revision plus one and the current time in UTC milliseconds, so that revisions keep increasing after an older backup is restored. 1A already does this. Administrative edits with no block changes need no new snapshot. Never reuse a revision for different content, including after restoring a backup.

Build one immutable snapshot per published revision from a consistent database view. Atomically expose its index and blocks together. Coalesce superseded work only when the new snapshot includes every still-applicable change. On initial connection export all current 1A assignments, even if no new user action occurs.

| Item | Exact definition |
| --- | --- |
| Leaf `H[i]` | SHA-256 of the raw 200 bytes of block `i`, with i from 0 through 49 |
| Compact index | First four bytes of each digest in index order, concatenated to exactly 200 bytes |
| Root | SHA-256 of the 50 **full binary** digests concatenated in index order, 1600 bytes before hashing |
| Snapshot identity | Site, area, revision and root. The root describes content only. |

This is a two-level Merkle index with a fixed fan-out of 50. Short prefixes select candidate blocks. Never authorize installation or confirm equality from prefixes alone. Verify the root over the complete staged table. On mismatch retrieve full digests, compare every position and fetch remaining discrepancies. Reject a conflicting root at the same revision. A lower revision can never supersede an accepted one.

Test vectors using [Validator fixtures](REQ-KEYCODE-VALIDATOR.md) follow.

| Table | Compact index in hex | Root in hex |
| --- | --- | --- |
| All empty | `6d9c54de` repeated 50 times | `b5616fce012b76ea95a51fcafdea47185106a5fec40b042db6f36520b0457760` |
| Stub block 0 and 49 empty blocks | `9f3e44e0` then `6d9c54de` repeated 49 times | `1aebace51e147b99e6ffc61906f0b80d5a8332d41a21dcbdb04e36ec2784797a` |

## 2. Machine API

Use `https://opengate.page/api/v1/device/sites/{site}/areas/{area}` with TLS verification. Provision each device separately with its site, area, device ID and revocable random bearer credential in protected configuration. Store a verifier server-side. Require exact scope and current authorization on every request and stream. Rotate and revoke independently of member sessions. Never put tokens in URLs. Revoke open streams on disablement. Keep credential data and hashes out of caches, telemetry and ordinary logs.

Use JSON, lowercase full SHA-256 hex and standard padded Base64. All responses are private and no-store. Authorize before revealing object existence.

| Method and suffix | Contract |
| --- | --- |
| `GET /index` | Latest complete `{site,area,revision,root,index_200b}`. Return an error while no initial snapshot exists. |
| `GET /revisions/{r}/hashes` | Same identity plus `block_sha256` containing exactly 50 full leaf hashes. Used for repair. |
| `GET /revisions/{r}/blocks/{i}` | Same identity plus `block_index`, `sha256` and `payload_200b` for exactly one index 0–49. |
| `GET /changes` | Authenticated WebSocket upgrade over WSS. Each committed update sends `{revision,root,changed}` where `changed` lists distinct changed indices. A notification triggers immediate retrieval of the latest index. |
| `POST /observations` | Report `{revision,root,validator_id,probe_id,observed_at,matching}`. Use UTC milliseconds and a sorted list of matching indices. Deduplicate by device, Validator and probe. Return success for identical retries. |

Return 401 for missing or invalid authorization, 403 for disallowed scope, 410 for unavailable superseded revisions and 429 with backoff for throttling. Never return a different revision under the requested identity. On 410 discard obsolete work and start at the current index. Check limits, types, lengths, scope, revision and integrity before consuming a response. Never expose a command endpoint.

Use an area-scoped [Cloudflare Durable Object with WebSockets](https://developers.cloudflare.com/durable-objects/best-practices/websockets/) for prompt notification. Keep D1 as the source of truth. On commit, dispatch the durable work from 1A immediately. Use a scheduled Worker retry for undelivered work. The index endpoint must recover outstanding projection work from committed state if a notification or worker is lost. Periodic repair must work even with push disabled.

## 3. Delivery and repair

1. On boot, Internet recovery and stream reconnection, initiate the subscription and immediately fetch the latest index. Also fetch it every **900,000 ms (15 minutes)** on an independent monotonic schedule. Notifications trigger an extra immediate refresh without postponing periodic checks. Refresh once the stream is established to close the subscription race. Allow HTTPS polling while the stream reconnects.
2. Start with the last verified table. Fetch missing or changed indices for the pinned revision. On cold start with no trusted cache fetch all needed blocks, generating known empty blocks locally only if the resulting full root verifies. Validate packing, length, full response digest and final root. Handle prefix matches with a different root using §1. Never combine data from incompatible revisions. A verified cached block can be reused when its bytes satisfy the new snapshot.
3. Stage and atomically activate the verified manager snapshot. Preserve the last good state on interruption. Ignore stale responses. If superseded, converge on the newest complete state. Persist the revision and root safely across restarts or require fresh synchronization before publishing. Do not rewrite unchanged snapshots to disk on each timer tick.
4. On activation publish the local index first and immediately push every changed full block, including deletions, without waiting for an inventory or periodic tick. On MQTT connect subscribe to inventory first and announce the latest verified index. Publish that index every 15 minutes even when unchanged and even during upstream failure if a verified cache exists. Mark upstream staleness separately.
5. Bound outstanding work and retry with exponential backoff and jitter, initially 1 second and capped at 60 seconds for network failures. Never spin or block MQTT servicing. The next successful periodic exchange must recover a missed push. No upper bound on revocation delay is promised during loss of connectivity.

## 4. Private MQTT contract

All topics below are relative to `hoa/gate/<area>/auth/codes/`. Use compact JSON and QoS 1. Only the configured manager publishes the index and blocks. Only the area's configured Keycode Validator IDs can report installations. Apply [Logger exclusions](REQ-ARCHIVE-NODE.md) to the entire subtree.

| Suffix | Retained | Payload |
| --- | --- | --- |
| `index` | No | `{source_node_id,revision,probe_id,block_sha256}` with the full 50 ordered hashes. Generate a new 32-character lowercase random hex probe ID for each logical announcement. |
| `block` | No | Existing [block message](REQ-KEYCODE-VALIDATOR.md) including Base64, CRC-32 and manager ID. Use the canonical decimal revision string in `version`. |
| `inventory/<validator_id>` | Yes | Existing timestamp, Validator ID and full installed digest array. Add integer `revision` and `probe_id` when reporting against a current announcement. |

The local MQTT connection carries full digests. With maximum 64-character IDs and area, 16-digit revision and timestamps, the compact message shapes above fit the existing 4096-byte MQTT 3.1.1 packet limit (3623 bytes for the index, 3719 for inventory).

- In managed mode subscribe to index and block before publishing startup inventory. Restore the last valid table and highest accepted index revision and hashes atomically for their respective records. A fresh Validator can report v1 inventory before it knows an index. The manager responds with an index if needed. An older retained inventory can guide repair but never confirm installation.
- Accept only current-session, non-retained announcements from the expected manager. Persist a newer desired index before allowing blocks for it. Reject older revisions and same-revision conflicts even after reboot. Accept a repeat announcement with a fresh probe. Do not rewrite an unchanged index. A desired index alone never changes an installed PIN.
- Immediately compare installed hashes on each fresh probe. Send one correlated inventory even if all match. **The inventory is the batched request for every mismatching index.** The manager compares all 50 positions and returns only the currently desired differing blocks. Coalesce duplicate requests with pushes already in flight. Never generate another probe simply because a current inventory arrived. A missed index is repaired by the next announcement or reconnect.
- Accept only a full, valid block for the current desired revision and matching full leaf hash. Ignore earlier, unannounced or conflicting replacements. Use existing atomic installation and duplicate rules. A delayed change from an older revision cannot restore a revoked PIN. Independent block installation permits temporary mixed state. Continue validating against installed bytes while updates are outstanding.
- Preserve startup, reconnect, 30-minute unsolicited inventory and the existing post-install report within five seconds. Include the latest live probe when available. A Validator reconnect clears the live probe. The first uncorrelated live inventory triggers a new announcement, including when the manager stayed online. Handle a missed push or index with the next comparison. One repair must not cause an endless publish loop.

## 5. Confirmation and exit tests

Only a matching, live response to a probe issued in the current connection for the desired revision can advance installation status. Distinguish the initial mismatch report from the subsequent confirmation. Forward an observation once per probe when all blocks match, or after a 30-second collection window with the latest partial match set if a response arrived. Never fabricate a response on timeout. After that window, on further progress issue a fresh probe for a new observation. Never acknowledge based on retained state, MQTT PUBACK, WebSocket delivery or a manager cache. The cloud checks device scope, desired revision and root, expected Validator, probe uniqueness, observation time and valid index set. Reject stale or conflicting observations and do not confirm another Validator by inference. Require every configured target for an area-wide confirmation. Show timestamps and flag reporting stale after two missed 15-minute intervals.

- Build and test with the native C++17 toolchain alone. On a Pi 5 run one managed Code Manager process, the broker and the separate Keycode Validator. Verify a cloud PIN change, installation, confirmation and recovery after Wi-Fi loss without a second manager process or any MCU hardware. Verify that an unavailable cloud never activates the stub.
- Cross-check the Rust exporter and C++ consumer with both vectors, boundary slots, leading zeros, all metadata limits, zero replacements and randomized tables. Simulate identical prefixes with unequal full digests. Ensure full verification catches the discrepancy.
- Simulate startup in both orders, a change between subscribe and fetch, missed or repeated notifications, no push for 15 minutes, failed requests, offline edits, stale revisions, concurrent replacement, restart mid-write and recovery from a corrupt local block. Use injected time and a real isolated broker.
- Drop one immediate block. Verify the next index elicits its repair without re-sending matching blocks. Repeat for a missed index, last-slot removal and a delayed older grant after revocation. Test the independent 30-minute report and 4096-byte packet limit.
- Verify no incorrect confirmation after stale reports, a wrong device, wrong area, revoked device, network outage or partial application. Recovery after connectivity returns must converge without a new administrator edit. Record healthy-path commit-to-install latency separately from outage recovery.

## 6. To settle before 1B

These came up while building 1A. Each has a proposal and none is decided.

| Question | Proposal |
| --- | --- |
| What `entry_meta` contains. It has 10 bits and there are 2500 slots. | The position within the block, 0 to 49. Together with the block index in the Validator's audit record it names the slot, and the website knows whose code was there at that time. |
| Where records of entries at the gate are kept | In the gate's own log, as today. The website shows no entries. |
| How a restored database is kept from the gates until revocations made after the backup are repeated ([INSTALL-WEBSITE.md](INSTALL-WEBSITE.md) §7) | A hold for each site that stops publishing. The operator's restore procedure sets it and an administrator lifts it after the review. Gates keep their last table in the meantime. |
| When a change counts as failed at the gate | When a report for the desired revision or a newer one does not have the expected contents of its block. A later matching report clears it. 1A already reads the status this way from `gate_blocks`. |
