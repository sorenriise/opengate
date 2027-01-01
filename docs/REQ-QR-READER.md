# QR reader

**Website Phase 2 · proposed post-v1 requirements.** This is the future QR input role illustrated as `REQ-QR-ESP32.md` in the [architecture](HOA_Gate_Architecture.md). It is independent of M5 and Website Phase 1.

## 1. Device and credential format

A commissioned reader reports one physical presentation to the area's separate [Pi 5 QR Validator](REQ-QR-VALIDATOR.md). The reader has no signing keys, credential table, public Internet lookup, identity, RF key or command interface. Only the QR Validator authenticates and authorizes a scan.

Require the 47-character [signed QR format](REQ-SIGNED-QR-CREDENTIAL.md) from the [visitor website](REQ-RESIDENT-APPLICATION.md) or [Wallet](REQ-WALLET-INTEGRATION.md). Check length, `OG` prefix and Base45 alphabet. Reject PINs, URLs, arbitrary JSON, NULs, non-ASCII data and extra characters. Strip only the scanner's configured transport delimiters. Preserve spaces and punctuation exactly. Never extract a substring from an invalid frame.

Implement the state machine and parser in portable C++17 with injected time, ID source, scanner and MQTT interfaces. Provide a host simulator before choosing the scanner. For an ESP32 use Arduino, PlatformIO and [common platform requirements](REQ-ESP32-COMMON.md). Document board, reader model, signal levels, framing, presence detection and wiring before assigning production pins. Never execute scanner-supplied URLs or persist images or raw readings.

## 2. Presentation state machine

| State | Event | Action |
| --- | --- | --- |
| Inhibited | Startup, setup, update, loss of readiness or sensor fault | Discard pending scans and partial input. Require a clear field before arming. |
| Waiting for removal | Reader ready and field clear for 500 ms continuously | Arm for one new presentation. |
| Armed | First complete decode or invalid frame | Consume the presentation. Publish only a well-formed scan when ready. Return to waiting for removal. |
| Waiting for removal | Same or different QR remains visible | Emit nothing. Reset the clear timer. |

Readiness requires a working scanner, normal operation, valid UTC and an active current MQTT session. On becoming ready, move from inhibited to waiting for removal. Use monotonic timing. The proposed 500 ms interval is a testable initial value. Require a reliable indication of absence or a scanner mode that requires physical removal for each trigger. A quiet serial port alone cannot distinguish removal from a scanner suppressing repeats. Reject hardware that cannot meet this contract until a suitable adapter is specified.

Never buffer scans for reconnect. A code held in view across a reboot or outage must be removed and presented again. If publishing fails, count a local failure and require a new presentation. A local beep or light may indicate a decoded scan or an unavailable reader. It must never indicate authorization or gate movement. The area keypad can indicate an RF completion as defined in [QR Validator §4](REQ-QR-VALIDATOR.md).

## 3. MQTT contract

Follow the [broker](REQ-MQTT-BROKER.md) and [common configuration](REQ-NODE-CONFIGURATION.md) rules. Assign a unique node and client ID, for example `qr-main` and `main-qr-main`. Reserve the future configuration role `qr` for the reader. Keep the private site login off public clients. Publish normal retained status with offline LWT and best-effort credential-free diagnostics.

Publish at QoS 1, retain false, on `hoa/gate/<area>/qr/event` using a clean session. The example uses area `main` and the interoperability fixture at its inclusive start.

```json
{
  "event_id": "c5e55b06-e33e-4c2d-a4c8-b08b061754a9",
  "timestamp": 1800000000000,
  "node_id": "qr-main",
  "type": "qr",
  "token": "OG212.00FPDUOQHPD/L4900 8P%12$MH:OHQAC0QG-Q13TL"
}
```

All five fields are required. Use a fresh random UUID per presentation, unique across input nodes and restarts. `timestamp` is an integer UTC epoch millisecond observation time. `node_id` follows the existing area identity rules. `type` must equal `qr`. `token` is the exact decoded QR text. Create IDs at the reader independently of QR data. Never emit the same scan on `keypad/event`. Preserve event ID and timestamp on any in-session retry. Discard old-session messages and partial assemblies. Do not log this topic, even via a wildcard.

## 4. Acceptance tests

- Use a simulated scanner and broker. Present the fixture continuously for ten seconds. Expect one event. Check removal at 499 and 500 ms, a second distinct presentation, a switch without removal, and a held code during restart and reconnect.
- Feed the parser split frames, oversized input, malformed delimiters, numeric PINs, non-ASCII data, extra spaces, missing spaces, URL and JSON text. Verify no publish and clean recovery on the next presentation.
- Deliver the example to the QR Validator only. Verify one logical command, no parallel keypad submission and no raw QR data in logs. Test end-to-end preservation of the fixture and a valid payload with a trailing space.
- On an isolated bench with no live actuator, scan from both phone platforms, the visitor website, saved passes offline and printed copies. Record scanner, distance, angle, screen brightness, direct sunlight, glare and repeat behavior. A readable copy must follow the same validity rules as the original.
