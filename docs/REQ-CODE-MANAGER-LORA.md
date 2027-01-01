# 1C · Split the Code Manager across two Heltec boards

The [third part of Phase 1](REQ-CREDENTIAL-MANAGEMENT.md) introduces the Heltec port and splits the single Phase 1B Pi 5 Code Manager into two firmware projects connected by LoRa. It preserves the [1B cloud API, snapshots and local MQTT protocol](REQ-CODE-DISTRIBUTION.md). No public Internet route or external DNS is required at the gate.

## 1. Deployment

| Component | Connections | Authority and duties |
| --- | --- | --- |
| Internet bridge | Heltec ESP32-S3 + SX1262, Internet Wi-Fi, HTTPS/WSS and LoRa | Owns the scoped cloud device credential, retrieves and verifies snapshots, sends changes, serves repairs and forwards gate observations. No gate broker login. |
| Gate Code Manager | Heltec ESP32-S3 + SX1262, LoRa and private gate Wi-Fi | Owns the local broker identity. Reassembles, verifies and stages snapshots, announces the local index, publishes blocks and compares Validator inventories. No cloud token. |
| Pi 5 and other gate nodes | Private gate LAN only | Existing broker, Keycode Validator, actuator and keypad continue the 1B contract. No radio protocol in the Validator. |

Build both firmware projects in C++17 with Arduino and PlatformIO. Extract reusable snapshot logic from the Pi implementation during 1C and test it against the 1B fixtures. Use the compact radio messages below for the link between boards. Keep the full MQTT hash arrays on the gate LAN. Start with one paired bridge and gate per area. Provide a host simulation with two independent processes and a lossy duplex channel. During cutover stop and disable the Pi Code Manager service before enabling the gate board as the MQTT publisher. Revoke the old cloud credential and provision a separate one for the bridge. Keep the Pi broker and Keycode Validator running. Preserve site, area, revision history and the installed table. Never run parallel authoritative managers.

## 2. Application protocol

Pair each link to exactly one site and area. Bind every message to the link and direction. Use compact binary messages with fixed-width unsigned big-endian integers, raw digests and raw block bytes. The complete snapshot identity is the configured scope, 64-bit revision within the 1B range and 32-byte root. Never mix fragments across identities.

| Logical message | Direction | Data and action |
| --- | --- | --- |
| `SYNC` | Gate → bridge | Request latest index on start, reconnect or missing schedule. Include last verified revision and root if available. |
| `INDEX` | Bridge → gate | Snapshot identity, 200-byte prefix index and time of last successful cloud check. Send immediately on change, on request and every 15 minutes even if unchanged. |
| `BLOCK` | Bridge → gate | Snapshot identity, one-byte block index, 200 raw bytes and 32-byte full digest. Push every changed block immediately following the index. Send explicit empty replacements. |
| `WANT` | Gate → bridge | Snapshot identity and seven-byte missing-block bitmap. Bit `i % 8` in byte `floor(i/8)` represents index `i`. Unused high bits are zero. Return only requested blocks or the newer index if superseded. |
| `HASHES_REQUEST` / `HASHES` | Gate ↔ bridge | Request and return the 50 full digests for a pinned snapshot if prefixes cannot explain a root mismatch. Check the digest list against the root before selecting repairs. |
| `OBSERVATION` / `RECEIPT` | Gate ↔ bridge | Return the 1B Validator observation with matching bitmap, Validator ID, observation time and probe ID. Send receipt only after the cloud accepts it. Deduplicate retries. |
| `TIME_REQUEST` / `TIME_REPLY` | Gate ↔ bridge | Correlated request and fresh UTC response from a synchronized bridge for the local time service. Never reuse a delayed response after restart. |

The bridge follows the 1B immediate notification and independent 15-minute fetch schedule. The gate issues a missing-block request after allowing the advertised push to finish. Retry failed transfers with bounded backoff. Newer announcements supersede incomplete older work. Never wait for an acknowledgement from an unreachable peer to schedule later periodic announcements.

Activate a manager snapshot only after verifying all blocks and recomputing the root. A cold gate may fetch all 50 blocks. On a warm restart reuse verified content. Publish the 1B local index and changed blocks immediately after activation. Keep the independent local 15-minute announcements running during radio loss. A fresh local inventory does not establish that the bridge knows the latest cloud revision.

Maintain separate last successful cloud check, radio contact and live Validator observation times. Carry the original observation time through any retry. During loss retain bounded recent observations, coalescing superseded records. After reconnection refresh the index and obtain a fresh local probe. Treat late historical observations as history only. A radio acknowledgement alone never confirms a PIN change.

## 3. Radio and time requirements

- Use a maintained authenticated, encrypted transport with unique per-link provisioning and replay protection that survives reboot. Protect codes, indexes, requests, observations and time in both directions. Never reuse website, QR or MQTT secrets. Do not send plaintext credentials over the air.
- Fragment logical messages according to the qualified radio payload limit, accounting for framing and security overhead. Include a unique transfer ID, message type, fragment number, count and total length. Bound memory and concurrent assemblies. Reject invalid, conflicting, oversized, expired or wrong-peer fragments. Reorder and deduplicate before exposing a complete message. Time out incomplete transfers and request repair. Use monotonic scheduling, bounded retries and jitter.
- Before firmware interoperability work, freeze the board revision and wiring, permitted regional radio settings, packet and airtime budgets, transport library, frame layout, provisioning, retry timing and measured round-trip limits in a tested radio profile. These are hardware decisions still open. Do not assume a 200-byte block plus headers fits one frame.
- Provide a site-local time source. Proposed deployment uses a Pi 5 with battery-backed RTC for holdover and a LAN NTP service configured in the gate devices' `ntp_servers`. Feed the Pi with authenticated fresh bridge time through the gate manager when available. Require a matching outstanding request, bounded transit delay and a synchronized bridge. Reject stale samples and flag implausible jumps. Set and test a maximum holdover based on measured drift and existing clock tolerances before commissioning. An unsynchronized gate must keep the existing fail-closed time checks. Never derive UTC from the age of a stored credential snapshot.

## 4. Exit tests

1. Migrate a working 1B installation and verify that rebooting the Pi does not restart its Code Manager or lose installed PINs. With the gate WAN physically disconnected, provision an empty gate, update one block and remove the last PIN in another. Verify live local installation and confirmation back to the website. Verify the bridge never talks to MQTT and the gate never contacts the public API.
2. Inject dropped, delayed, reordered, duplicated and corrupted frames, a missed change and a missed index. Restart each peer during transfer. Test a superseded revision and prolonged outages on either side. Verify continued admission against installed data when time is valid, successful eventual repair and no stale rollback.
3. Exercise unauthorized peers, replay, invalid fragments, buffer exhaustion and interrupted key provisioning. Confirm no raw credentials in telemetry and no partial block installation.
4. Test cold boot with valid RTC, invalid RTC, stale time reply, radio recovery and loss of holdover. Confirm command freshness checks remain unchanged. A gate with invalid time must not open.
5. On isolated hardware measure a full 50-block recovery, one changed block, idle 15-minute reconciliation and simultaneous reverse traffic. Record airtime, power, memory, retry counts and end-to-end installation time at the intended range. Keep the actuator disconnected during tests.
