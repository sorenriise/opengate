# QR Validator on Raspberry Pi 5

**Website Phase 2 · proposed post-v1 requirements.** Run one C++17 QR Validator process per enabled area on the Pi 5 alongside the existing [Keycode Validator](REQ-KEYCODE-VALIDATOR.md). Each owns one access input topic. This extends the [architecture](HOA_Gate_Architecture.md) for Phase 2 only. The v1 milestones and Website Phase 1 require no QR software.

## 1. Ownership and deployment

All topic suffixes below are relative to `hoa/gate/<area>/`. Subscribe to exact topics in the configured area. The [broker](REQ-MQTT-BROKER.md) retains its trusted private network model. Topic ownership is an application rule.

| Process | Access input | Outputs |
| --- | --- | --- |
| Keycode Validator | `keypad/event` | `keypad/feedback`, `audit/keycode`, `actuator/cmd/open` |
| QR Validator | `qr/event` | `audit/qr`, `actuator/cmd/open` |
| Actuator | `actuator/cmd/open` from either process | Existing `actuator/state` and `actuator/result` |
| Keypad | `keypad/feedback` and, in Phase 2, `actuator/result` | `keypad/event` and local light patterns |

The Keycode Validator alone participates in PIN block provisioning and inventory. The QR Validator has no dependency on the Code Manager, PIN database, website, Wallet provider or Keycode Validator during admission. Neither validator forwards a request to the other. Stopping or restarting one must leave the other operational.

Use a separate executable and systemd unit following the Pi broker startup and reconnect rules. Give it an independent service identity, configuration, MQTT session, status, offline LWT and health reporting. Extend [node configuration](REQ-NODE-CONFIGURATION.md) in Phase 2 with roles `qr` for the reader and `qr_validator` for this process. Use normal common Pi settings plus the following configuration.

| Setting | Example | Requirement |
| --- | --- | --- |
| `area` | `main` | Local MQTT area |
| `node_id` | `qr-validator-main` | Unique node with a distinct derived MQTT client ID |
| `gate_id` | `2` | Integer 2–255, unique within the HOA and mapped to this area by the issuer |
| `keyring_path` | `/etc/opengate/qr-main.keys` | Protected local file for this HOA, readable only by the QR service account (0600) |

Use a JSON object mapping canonical decimal key IDs `"0"` through `"15"` to 32 hex characters per key. Refuse empty, malformed, duplicate or insecure key material. Never supply production key defaults. Fail closed for QR on missing configuration, unusable keyring or invalid time. Report a credential-free fault. Commission the site, area, numeric gate ID and keys together. Never take the local gate identity from a scan. Do not reassign a gate ID while outstanding passes reference it.

## 2. Decision and command

1. Subscribe to [reader events](REQ-QR-READER.md) at QoS 1 with a clean session. Discard retained, wrong-topic and previous-session messages. Reject malformed or oversized JSON, duplicate members, missing or mistyped required fields and unsafe timestamps. Ignore unknown additional members. Never use input to override local configuration.
2. Let `t` be the original scan timestamp and `now` synchronized UTC, both in epoch milliseconds. Require `-1000 <= now - t < 5000` using checked arithmetic. Reject unavailable time.
3. Decode and authenticate the [signed credential](REQ-SIGNED-QR-CREDENTIAL.md) using only the configured site's indicated key. Enforce every field constraint. Require `gate_id == 1` or equality with the local gate ID. Require **both** `t` and `now` inside `[valid_from * 1000, expires_at * 1000)`. A scan made before the start cannot become valid in transit.
4. Immediately before publishing, recheck readiness, session, freshness and validity. On acceptance publish the existing [Actuator §4](REQ-GATE-ACTUATOR.md) command at QoS 1, retain false. Set both IDs to the original scan `event_id`, `issued_at` to `t`, and command `expires_at` to `min(t + 5000, credential.expires_at * 1000)`. Use the configured QR Validator node ID and `reason` of `qr_match`. Never publish an open command on rejection or queue one across reconnects.
5. Within a live session, suppress repeat event IDs through their original freshness deadline. Bound the cache and reject new scans on capacity exhaustion until entries expire. Preserve original identifiers and deadlines on transport retries. A duplicate event must never create a fresh command identity or extend its lifetime. A new physical presentation has a new ID and may be admitted again within the window.

For the [reader fixture](REQ-QR-READER.md), the command is

```json
{
  "cmd_id": "c5e55b06-e33e-4c2d-a4c8-b08b061754a9",
  "issued_at": 1800000000000,
  "expires_at": 1800000005000,
  "source_event_id": "c5e55b06-e33e-4c2d-a4c8-b08b061754a9",
  "validator_id": "qr-validator-main",
  "reason": "qr_match"
}
```

The Actuator applies the same existing checks to both sources. It never verifies a QR or PIN or selects a preferred validator. A busy rejection is final for that command. Keep the consumed-ID, boot, clock and fault rules unchanged. Expiry limits the start of RF transmission. An already started transmission follows the normal completion rules.

## 3. Audit and confidentiality

Publish `audit/qr` at QoS 1, retain false, for each decision with usable correlation and time. Include `event_id`, reader `node_id`, decision `timestamp` in UTC milliseconds, `validator_id`, `decision` (`accepted` or `rejected`), a bounded diagnostic `reason` and `entry_meta` (null on rejection). Report uncorrelatable input by counters only. Keep decisions separate from actuator results. Never publish `keypad/feedback` for a QR scan.

Allow [Logger](REQ-ARCHIVE-NODE.md) selection of `audit/qr`. Continue excluding `qr/event` even via wildcards. Never log raw events, QR text, tags, MAC inputs, keys, links or PINs. A captured valid QR is reusable. The broker and all joined nodes remain trusted.

## 4. Confirmation on the area keypad

Keep the [keypad's](REQ-KEYPAD-ESP32.md) correlated feedback, timeout, key handling and rejection behavior unchanged for its own PIN attempts. Add a best-effort, nonblocking indication for other successful commands regardless of validator. Use the existing non-retained `actuator/result` at QoS 1 in the current clean session. Never blink on a raw request or retained state.

- Require a well-formed live result with both IDs, `status` and `reason` both `completed`, valid synchronized time and `-1000 <= now - result.timestamp < 2000` ms. Reject stale, retained, pre-connection, malformed, failed, busy or duplicate results. This indicates RF completion. Gate movement is unobserved.
- Suppress results for the keypad's own submissions, including rejected, cancelled and timed-out attempts. Remember submitted IDs through the full possible command lifetime, maximum configured RF duration, result freshness and skew allowance. Preserve that history on reconnect. After losing history on boot, inhibit the extra indication for that interval. Never suppress ordinary PIN feedback because the result subscription is down.
- Consume each eligible `cmd_id` once, even when the indication is skipped. Retain seen IDs through the freshness window including skew. Use bounded RAM and skip extra indications if tracking is unavailable. Never queue a blink.
- Only when idle, play the same five 250 ms OFF / 250 ms ON cycles as the accepted pattern. Leave input state idle. A key interrupts this indication and is processed normally. Prioritize a simultaneous key, local feedback or error. Never clear digits, satisfy an outstanding PIN request, interrupt a local result or mask a rejection.

## 5. Acceptance tests

- Use independent Pi processes, a test broker and simulated RF. Stop each validator in turn. Exercise right and wrong topics, cross-area traffic, broker restart, stale session callbacks, bad keys and missing time. A QR must work with an empty PIN table and the website offline. A PIN must work with the QR service stopped.
- Run the interoperability fixture. Test wildcard and specific gates, wrong site and tampering. Test both clocks at start −1 ms, start, end −1 ms and end. Scan 250 ms before expiry and verify the shortened deadline, including rejection by the Actuator at expiry. Exercise age 4999/5000 ms and future skew 1000/1001 ms.
- Redeliver one event and command. Expect at most one RF sequence. Race distinct PIN and QR commands during transmission. Expect the existing busy behavior and no deferred second transmission. Check audit separation and secret-free logs.
- Test both orders of local feedback and actuator result, duplicates, an unrelated completion during typing, timeout, local error, reboot and reconnect. Check result ages 1999/2000 ms. An idle keypad blinks once for another successful source. A new key during that blink starts normal input. No QR decision can complete a PIN attempt.
