# QR reader and Validator integration

**Proposed post-v1 requirements, draft 0.1.** This is the future QR input role illustrated as `REQ-QR-ESP32.md` in the [architecture](HOA_Gate_Architecture.md). Use this document for that role. It does not add a scanner to M5. The current [Keycode Validator](REQ-KEYCODE-VALIDATOR.md) subscribes only to keypad inputs for access decisions. A future Validator extension is required before enabling this reader.

## 1. Device and credential format

A commissioned reader observes one physical presentation and publishes one MQTT event. The area Validator alone decides whether the credential is valid. The reader has no local credential table, public Internet lookup, resident identity, RF key or actuator command interface.

Use the same numeric credential for [browser presentation](REQ-RESIDENT-APPLICATION.md), [Wallet passes](REQ-WALLET-INTEGRATION.md), and keypad fallback. The decoded payload is exactly 4–6 ASCII digits. New visitor codes are exactly six digits. Preserve leading zeros. `004271` is distinct from `4271`. Never append `#` to a QR. Reject URLs, invitation links, whitespace, embedded NUL, Unicode numerals, overlength frames and arbitrary JSON. Transport framing belongs to the scanner adapter. Strip only its documented frame delimiters. Never extract a plausible substring from an invalid frame.

Implement the state machine and parser in portable C++17 with injected time, ID source, scanner and MQTT interfaces. Provide a host simulator before choosing the scanner. For an ESP32 use Arduino, PlatformIO and [common platform requirements](REQ-ESP32-COMMON.md). Document board, reader model, signal levels, framing, presence detection and wiring before assigning production pins. Never execute scanner-supplied URLs or persist images or raw readings.

## 2. Presentation state machine

| State | Event | Action |
| --- | --- | --- |
| Inhibited | Startup, setup, update, loss of readiness or sensor fault | Discard pending scans and partial input. Require a clear field before arming. |
| Waiting for removal | Reader ready and field clear for 500 ms continuously | Arm for one new presentation. |
| Armed | First complete decode or invalid frame | Consume the presentation. Publish only a valid, current code when ready. Return to waiting for removal. |
| Waiting for removal | Same or different QR remains visible | Emit nothing. Reset the clear timer. |

Readiness requires a working scanner, normal operation, valid UTC and an active current MQTT session. On becoming ready, move from inhibited to waiting for removal. Use monotonic timing. The proposed 500 ms interval is a testable initial value. Require a reliable indication of absence or a scanner mode that requires physical removal for each trigger. A quiet serial port alone cannot distinguish removal from a scanner suppressing repeats. Reject hardware that cannot meet this contract until a suitable adapter is specified.

Never buffer scans for reconnect. A code held in view across a reboot or outage must be removed and presented again. If publishing fails, count a local failure and require a new presentation. A local beep or light may indicate a decoded scan or an unavailable reader. It must never indicate authorization or gate movement. No QR-specific decision feedback is required in this first release.

## 3. MQTT contract

Follow the [broker](REQ-MQTT-BROKER.md) and [common configuration](REQ-NODE-CONFIGURATION.md) rules. Assign a unique node and client ID, for example `qr-main` and `main-qr-main`. Reserve the future configuration role `qr` for the reader. Keep the private site login off public clients. Publish normal retained status with offline LWT and best-effort credential-free diagnostics.

Publish at QoS 1, retain false, on `hoa/gate/<area>/qr/event` using a clean session. The example uses `main`, synthetic data and a fixed test time.

```json
{
  "event_id": "c5e55b06-e33e-4c2d-a4c8-b08b061754a9",
  "timestamp": 1800000000000,
  "node_id": "qr-main",
  "type": "qr",
  "token": "004271"
}
```

All five fields are required. Use a fresh random UUID per presentation, unique across input nodes and restarts. `timestamp` is an integer UTC epoch millisecond observation time. `node_id` follows the existing area identity rules. `type` must equal `qr`. `token` is the decoded string. Create IDs at the reader independently of QR data. Never emit the same scan on `keypad/event`. Preserve event ID and timestamp on any in-session retry. Discard old-session messages and partial assemblies. Do not log this topic, even via a wildcard.

## 4. Validator extension

1. Add the area's `qr/event` subscription alongside keypad input in a QR-capable Validator. Use QoS 1 and a clean session. Silently discard retained and disconnected-generation deliveries. Reject malformed JSON, duplicate members, invalid fields, wrong types, invalid digits and out-of-area topics. Ignore unknown additional members under the existing extension rule. Never accept a payload-supplied area or a command embedded in a scan.
2. Apply the existing input time checks to the original timestamp. Reject a clock more than 1,000 ms behind the event and reject at or beyond event time plus 5,000 ms. Use checked arithmetic and reject unavailable time. Reuse the exact code-length match and installed table. For managed areas enforce [local validity and revocation](REQ-CREDENTIAL-MANAGEMENT.md) on both input paths. Never contact a remote service while deciding.
3. On acceptance recheck the session, deadline and credential window immediately before publication. Issue the existing [open command](REQ-GATE-ACTUATOR.md) with `cmd_id` and `source_event_id` equal to `event_id`, `issued_at` equal to the scan timestamp, `expires_at` equal to that timestamp plus 5,000 ms, the configured `validator_id` and reason `keycode_match`. The credential window governs admission. The five-second command deadline governs delivery after admission. Never refresh IDs or times on duplicate delivery. Never publish a command on rejection.
4. Use the existing `audit/keycode` decision schema and the originating reader ID. Do not send keypad feedback for QR scans. Retain the [Logger exclusions](REQ-ARCHIVE-NODE.md). No QR content, codes, hashes of codes or invitation details in status, logs, diagnostics, counters or command reasons. Count reads, invalid frames, suppressed repeats, sent events and unavailable-reader failures without storing payloads.

## 5. Acceptance tests

- Use a simulated scanner and broker. Present `004271` continuously for ten seconds. Expect one event. Check removal at 499 and 500 ms, a second distinct presentation, a switch without removal, and a held code during restart and reconnect.
- Feed the parser split frames, oversized input, malformed delimiters, non-ASCII digits, URL and JSON text. Verify no publish and clean recovery on the next presentation.
- Run the example at the fixed test time. Assert that the command deadline is `1800000005000`. Exercise age 4,999 and 5,000 ms, future skew 1,000 and 1,001 ms, wrong area, retained messages and duplicates. One logical command must produce at most one simulated transmission within a boot.
- Test keypad and QR against identical installed credentials, including leading zeros, unavailable policy, local expiry during upstream loss and confirmed removal. Inspect all Logger output. Check there is no keypad feedback or second input event from a QR.
- On an isolated bench with no live actuator, scan from both phone platforms, the visitor website, saved passes offline and printed copies. Record scanner, distance, angle, screen brightness, direct sunlight, glare and repeat behavior. A readable copy must follow the same validity rules as the original.
