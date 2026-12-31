# REQ-KEYPAD-ESP32.md — Keypad Input Node Specification (v1.8)

## 1\. Purpose & Architectural Role

This document specifies the requirements for a **Keypad Input Node** running on an ESP32-C3 Super Mini in the v1 deployment within the HOA Gate Access Architecture. The node captures key presses from a 3x4 matrix keypad with a dedicated backlight control line, manages digit-entry state and user visual feedback, and publishes completed codes to MQTT for validation.

Per the guiding architecture, this node is a **thin producer**:

* It has no knowledge of valid keycodes, schedules, authorization rules, gate relays, or other nodes.  
* It communicates strictly via MQTT topics and enforces fail-safe behavior on network or broker issues.

---

## 2\. Hardware Interface

All common and keypad-specific configuration (including the seven matrix GPIOs, backlight GPIO and polarity) is set using the shared web UI; see [REQ-NODE-CONFIGURATION.md](REQ-NODE-CONFIGURATION.md) §3.1 and [REQ-ESP32-COMMON.md](REQ-ESP32-COMMON.md) §4. The board profile and actual wiring must be verified before enabling GPIO functions.

* **Matrix Keypad (3x4):**  
  * Keys: `0`–`9`, `*` (reset), and `#` (terminator).  
  * Matrix switch contacts connected to **7 dedicated ESP32 GPIOs** (rows and columns scanned via non-blocking matrix scanning).  
  * Scan using one active row driven LOW at a time, inactive rows high-impedance, and column inputs with pull-ups (or an electrically equivalent verified safe implementation). Never drive opposing output levels through simultaneously closed switches. Scan every key at least once per 10 ms; debounce press and release for 30 ms of stable samples; emit only one press per held key. If multiple keys are detected, emit no digits; signal one local input error, and suppress further key events until all keys are released and debounced.  
* **Backlit LED:**  
  * Controlled by **1 dedicated ESP32 GPIO** (separate from the 7 matrix GPIOs), supporting steady-on illumination and brief off-on feedback pulses. The GPIO drives a transistor, not the light itself ([M5-BENCH-GUIDE.md](M5-BENCH-GUIDE.md) §2).  
  * OFF while the keypad is out of service: setup, recovery, firmware update and restart. The matrix is not scanned then, and keys pressed during that time have no effect later.  
* **Watchdog & Power:**  
  * Must use non-blocking loops and hardware watchdog protection so scanning, backlight timing, and MQTT reconnects never stall.

---

## 3\. Input Collection & State Machine Rules

The entry logic is hardware-independent, with injected monotonic milliseconds, wall clock and event-ID generator. Valid digit strings are 4–6 ASCII digits; leading zeroes are significant. Exactly one entry can be submitted at a time.

### 3.1. States

* `IDLE`: no buffered digits and no pending submission.
* `COLLECTING`: 1–5 buffered digits, with an inactivity deadline 15,000 ms after the last debounced key press. The sixth digit triggers immediate submission, never a six-digit buffered state.
* `AWAITING_FEEDBACK`: a completed entry has been published; keep only the pending event ID, original wall-clock timestamp, submit monotonic time and whether it auto-submitted at six digits. No additional submission while waiting.
* `SHOW_RESULT`: display an accepted or rejected blink pattern, then clear attempt state and return to `IDLE`. Keep the auto-submission flag until result animation completes so a trailing `#` is still ignored throughout the post-submission state. Do not accept new entries while displaying a result.

### 3.2. Entry transitions

| Current state | Input | Transition / action |
| --- | --- | --- |
| IDLE | Digit | Buffer digit; enter COLLECTING. |
| IDLE | `*` | Clear/reset; stay IDLE. |
| IDLE | `#` | Local reject; SHOW_RESULT; no publish. |
| COLLECTING | Digit, total 2–5 digits | Append and restart inactivity timer. |
| COLLECTING | Sixth digit | Append, automatically submit exactly once; enter AWAITING_FEEDBACK if published, otherwise SHOW_RESULT with local rejection. Set auto-submission flag. |
| COLLECTING | `#`, 4 or 5 digits | Submit exactly once; enter AWAITING_FEEDBACK if published, otherwise SHOW_RESULT with local rejection. Clear auto-submission flag. |
| COLLECTING | `#`, 1–3 digits | Clear digits; local reject; SHOW_RESULT; no publish. |
| COLLECTING | `*` | Clear digits/timer and return to IDLE. |
| COLLECTING | Inactivity reaches 15,000 ms | Clear digits/timer and return to IDLE without publishing. |
| AWAITING_FEEDBACK or SHOW_RESULT for an automatic six-digit submission | `#` | Ignore completely; no publish, pattern change or timer reset. |
| AWAITING_FEEDBACK or SHOW_RESULT | Any other key (including `*`; also `#` after a manual submission) | Discard the key; start the local rejected pattern or coalesce with a rejected pattern already running. Invalidate pending feedback, enter/remain SHOW_RESULT. Never submit again, queue digits, or interrupt a rejected pattern by restarting it. |
| AWAITING_FEEDBACK | Valid correlated feedback before deadline (§3.3) | Consume pending ID; SHOW_RESULT with accepted/rejected pattern. |
| AWAITING_FEEDBACK | Feedback deadline or disconnect/clock-invalid condition | Consume pending ID; SHOW_RESULT with local rejection. |
| SHOW_RESULT | Pattern finishes | Clear attempt state, auto-submission flag and timers; IDLE. |

A multi-key input error in IDLE or COLLECTING clears the entry and starts the rejected pattern, without publishing. In AWAITING_FEEDBACK or SHOW_RESULT, treat it as a post-submission local error. The same rejection pattern coalescing applies. After SHOW_RESULT completes, any later key starts a new input operation under IDLE rules; the trailing-`#` exception applies only while the automatic submission's pending or result state is active.

Apply due timeouts/pattern completions before processing inputs at the same monotonic instant (e.g., a key at exactly 15,000 ms inactivity is processed from IDLE; feedback at exactly 2,000 ms is too late). For a key and feedback at the same instant, process the key first. Suppressing late feedback or showing a local error does not cancel an already-published request or retract an already-executed gate command. The keypad is not an actuator or authorization node. The accepted pattern is best effort: it says that the Validator accepted the code, not that the gate moved. The RF link is one-way, so no node knows whether the gate opened, and in rare cases (deadline or connection loss right after the feedback) the open command is withheld although the pattern was shown.

### 3.3. Submission and two-second feedback window

At submission, if MQTT is connected, the feedback subscription is active, and wall-clock synchronization is valid, generate a single unique event ID, preserve the entered digit string and publish one logical event (see §5). Clear the digit buffer, record the pending ID and monotonic submission time, and wait at most 2,000 ms. MQTT may retransmit the same event within the active session using the original ID and timestamp; do not explicitly re-submit it or queue it for reconnection. If publication cannot be initiated, reject locally, clear the buffer and do not queue an event.

Accept feedback only if all of the following are true:

* It is delivered on the configured area's feedback topic, is not a retained delivery, and the payload is well-formed as specified in §5.
* State is AWAITING_FEEDBACK; its `node_id` equals the configured keypad ID and `event_id` equals the outstanding submission ID.
* Both the synchronized wall clock and the monotonic clock are valid. Monotonic elapsed time since submission is strictly less than 2,000 ms.
* Its UTC `timestamp` is a safe, nonnegative JSON integer in epoch milliseconds. With `now_utc_ms` the receiver's synchronized time, require `-1000 <= now_utc_ms - timestamp < 2000` (the permitted 1-second future skew matches the Actuator contract; feedback age at or beyond 2,000 ms is discarded).

The first valid response consumes the outstanding ID. Ignore duplicate, mismatched, retained, malformed, future-dated beyond tolerance, or stale feedback without blinking or extending the deadline. If no valid response has arrived before the deadline, render the local rejected pattern once and discard all subsequent responses to that event. A feedback timeout/error is not a cancellation; it must never cause the keypad to send a second command. Only a new completed entry can create a new event. The separate five-second open-command admission lifetime remains as specified by the Actuator; acceptance feedback confirms a credential decision, not physical gate movement.

---

## 4\. Backlight Feedback Behavior

The backlight is normally steadily ON. Implement its pattern scheduler independently of MQTT, scanning and watchdog servicing using injected monotonic elapsed time. Use logical ON/OFF regardless of hardware polarity and the following v1 defaults:

| Pattern | OFF / ON per cycle | Repetitions | Total duration |
| --- | --- | ---: | ---: |
| Registered key pulse | 50 ms / return to steady ON | 1 | 50 ms |
| Accepted | 250 ms / 250 ms | 5 | 2,500 ms |
| Rejected (local or remote) | 100 ms / 100 ms | 3 | 600 ms |

For a normal registered key press (digits or reset during entry, or successful manual/automatic submission), perform the short OFF–ON pulse. A further normal key press during that short pulse restarts only that short pulse. An ignored trailing `#` does not blink. Result patterns take priority over ordinary key pulses and start with OFF; at completion return to steady ON. A post-submission prohibited key replaces a pending or accepted pattern with the rejected pattern immediately; if rejection is already running, coalesce further prohibited keys without restarting it. Cancel pending feedback if a local error supersedes the wait. No accepted animation may overwrite a local rejection from the same attempt. Continue scanning and MQTT servicing during patterns; the state machine, not blocking delays, determines which keys are honored.

---

## 5\. MQTT Topic & Payload Contracts

All topics follow the architecture namespace (`hoa/gate/<area>/...`, e.g., `hoa/gate/main/...`):

* **Keypad Event (published once on completed 4–6 digit entry; QoS 1, not retained):**  
  * **Topic:** `hoa/gate/<area>/keypad/event` (example: `hoa/gate/main/keypad/event`)  
  * **Payload:**

```json
{
  "event_id": "<unique-id>",
  "timestamp": 1766016000000,
  "node_id": "<keypad-node-id>",
  "type": "keypad",
  "code": "<4-to-6-digit-string>"
}
```

The example `timestamp` is an integer in UTC Unix epoch milliseconds; use the NTP-synchronized wall clock at submission time, per [REQ-ESP32-COMMON.md](REQ-ESP32-COMMON.md) §6. The `code` remains a string, preserving original length and leading zeroes. The configured `node_id` is unique within the area (1–64 ASCII letters, digits, underscores or hyphens). Each completed logical entry receives a globally unique `event_id` (e.g. a random UUID, at most 128 UTF-8 bytes) within the gate area, including across node restarts. Generate it from random bits, not from a counter kept in flash. All delivery retries for one entry retain the original ID and timestamp because the Validator derives a stable, short-lived open command from them. Never assign a new ID or timestamp to retry an old submission.

* **Keypad Feedback (subscribed, QoS 1, not retained):**
  * **Topic:** `hoa/gate/<area>/keypad/feedback`
  * **Required JSON object:** `{ event_id, node_id, status, reason, timestamp }`. `event_id` echoes the original event ID (nonempty, at most 128 UTF-8 bytes); `node_id` is the originating keypad's configured ID, not the Validator's ID; `status` is exactly `"accepted"` or `"rejected"`; `reason` is a nonempty diagnostic string at most 128 UTF-8 bytes, not a secret or code; `timestamp` is the Validator's UTC Unix epoch millisecond decision timestamp as a safe nonnegative integer. No bare-string feedback. Apply §3.3's pending-ID and age checks.
  * Activate the feedback subscription before allowing submission after connect or reconnect. Use clean/nonpersistent MQTT sessions for transient keypad events and feedback (see Actuator §4.2); neither event nor feedback is retained or queued through a disconnected session.

* **Node Status (`retain: true`):**  
  * **Topic:** `hoa/gate/<area>/<node_id>/status`  
  * **Payload:** `"online"` when connected; Last Will and Testament (LWT) set to `"offline"` (`retain: true`).  
* **MQTT Client Rules:**  
  * Unique `client_id` and the shared site broker login (publish only to `.../keypad/event`, its own `.../status` and its own `.../log/<node_id>` diagnostic topic per [REQ-ARCHIVE-NODE.md](REQ-ARCHIVE-NODE.md) §5; subscribe to its area's `.../keypad/feedback` topic).  
  * Non-blocking Wi-Fi and MQTT reconnection with backoff; do not block local keypad scanning or backlight feedback when the broker is temporarily unreachable.

---

## 6\. Testing & Verification Requirements

Per the architecture's testing mandate, the coding agent must implement and run automated tests as part of delivering this module:

* **Unit tests (off-target / host-runnable):**
  * Exercise every §3 transition with injected monotonic/UTC clocks and event IDs: initial state; 0–3 digits then `#` rejects; 4 and 5 digits need `#`; sixth digit submits exactly once; leading zeroes; `*` clears before submission; 14,999/15,000 ms idle boundary; repeated trailing `#` ignored both while waiting and displaying after six digits; other keys (including `*`) reject in both states without extra publication; manual repeated `#` rejects; no new inputs until result completes; return to IDLE.
  * First valid correlated feedback at monotonic 1,999 ms vs 2,000 ms; UTC age 1,999 vs 2,000 ms, negative/future skew −1,000 vs −1,001 ms; malformed/unknown-status/retained messages, duplicate feedback, another keypad/attempt's feedback, old messages after timeout/reconnect/reboot, same-tick key/feedback and timeout/feedback priority, response suppressed by a local post-submit error. No feedback may be accepted without pending ID or valid wall clock.
  * Verify simulated GPIO scheduler traces for key pulse, five slow and three fast blinks, pattern duration/priority and rejection coalescing; prove no blocking waits and steady ON at completion. Simulate debouncing, held keys, multi-key lockout/release and safe scan-state transitions.
  * No event on disconnected/not-ready submission; timeout/rejection on disconnect or invalid clock while pending; no queue or new ID on automatic reconnect/retry.
* **Integration / harness tests:**
  * Against an isolated local MQTT broker, verify exact QoS 1 non-retained event and feedback schemas, LWT/status, feedback topic subscription, two keypads receiving the same area topic (only the initiating keypad displays feedback), QoS duplicate delivery (no double animation/submission), delay/drop feedback and disconnect/reconnect. Assert pending and display timing with an injectable clock.
* **Hardware / bench checks:**
  * Verify safe 7-GPIO matrix scanning during multiple held keys, no GPIO contention, stable debounce/release behavior, 1-GPIO backlight timing and polarity, and watchdog stability during sustained input/network loss.
