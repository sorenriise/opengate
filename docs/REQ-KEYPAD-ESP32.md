# REQ-KEYPAD-ESP32.md — Keypad Input Node Specification (v1.2)

## 1\. Purpose & Architectural Role

This document specifies the requirements for a **Keypad Input Node** running on an ESP32 within the HOA Gate Access Architecture. The node captures key presses from a 3x4 matrix keypad with a dedicated backlight control line, manages digit-entry state and user visual feedback, and publishes completed codes to MQTT for validation.

Per the guiding architecture, this node is a **thin producer**:

* It has no knowledge of valid keycodes, schedules, authorization rules, gate relays, or other nodes.  
* It communicates strictly via MQTT topics and enforces fail-safe behavior on network or broker issues.

---

## 2\. Hardware Interface

* **Matrix Keypad (3x4):**  
  * Keys: `0`–`9`, `*` (reset), and `#` (terminator).  
  * Matrix switch contacts connected to **7 dedicated ESP32 GPIOs** (rows and columns scanned via non-blocking matrix scanning).  
  * The scanning must be implemented to be hardware safe for keymash that could otherwise cause a short circuit and damage the gpio.  
* **Backlit LED:**  
  * Controlled by **1 dedicated ESP32 GPIO** (separate from the 7 matrix GPIOs), supporting steady-on illumination and brief off-on feedback pulses.  
* **Watchdog & Power:**  
  * Must use non-blocking loops and hardware watchdog protection so scanning, backlight timing, and MQTT reconnects never stall.

---

## 3\. Input Collection & State Machine Rules

* **Digit length:** Accepts **4 to 6 numeric digits** (`0`–`9`) per entry attempt.  
* **Termination rules:**  
  * **4 or 5 digits:** Must be terminated by pressing `#` to submit the code.  
  * **6 digits:** Automatically completes/submits upon the 6th digit, **or** may optionally be terminated with `#` after the 6th digit (without double-submitting the same code).  
  * Pressing `#` with **fewer than 4 digits** must **not** submit a valid code; it should clear/reset the current buffer (or reject the incomplete attempt locally without publishing a valid code).  
  * Entering more than 6 digits without `#` must either reject/reset the buffer or treat extra digits safely without emitting an invalid overflow payload.  
* **Reset key (`*`):**  
  * Pressing `*` at any time immediately clears/resets the collected digit buffer and idle/timeout timer.  
* **Idle timeout (15 seconds):**  
  * Maintain a **15-second inactivity timer** measured from the **most recent key press**.  
  * If 15 seconds elapse with no key press, automatically clear/reset the digit buffer back to empty/idle.

---

## 4\. Backlight Feedback Behavior

* **Steady-on state:** The keypad backlight LED should remain **on** during normal active/ready operation (subject to any configured power/hardware state).  
* **Key-press pulse feedback:** When a key press is registered, perform a **short off-on blink** (briefly turning the backlight GPIO off and back on) to give immediate tactile/visual confirmation that the press was registered, then return to steady-on.  
* **Non-blocking timing:** Backlight pulse timing must be non-blocking (elapsed-time based) so key scanning and MQTT loop handling continue uninterrupted.  
* Error and acceptance feedback:  The implementation must listen on a MQTT topic for acceptance or rejection of the entered key.  On receiving the “accepted” message, it must blink 5 times slowly. On receiving the “rejected” it must blink 3 times fast.  
* Other user errors detected locally, like pressing \# before there are 4 digits, can locally trigger the “rejected” blink.

---

## 5\. MQTT Topic & Payload Contracts

All topics follow the architecture namespace (`hoa/gate/<area>/...`, e.g., `hoa/gate/main/...`):

* **Keypad Event (Published on completed 4–6 digit entry):**  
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

The example `timestamp` is an integer in UTC Unix epoch milliseconds; use the NTP-synchronized wall clock at submission time, per [REQ-ESP32-COMMON.md](REQ-ESP32-COMMON.md) §6. The `code` remains a string, preserving original length and leading zeroes. Each completed logical entry receives a globally unique `event_id` (e.g. a UUID, at most 128 UTF-8 bytes) within the gate area, including across node restarts. All delivery retries for one entry retain the original ID and timestamp because the Validator derives a stable, short-lived open command from them. Never assign a new ID or timestamp to retry an old submission.

* **Node Status (`retain: true`):**  
  * **Topic:** `hoa/gate/<area>/<node_id>/status`  
  * **Payload:** `"online"` when connected; Last Will and Testament (LWT) set to `"offline"` (`retain: true`).  
* **MQTT Client Rules:**  
  * Unique `client_id` and configured broker credentials/ACLs (publish only to its own `.../event` and `.../status` topics).  
  * Non-blocking Wi-Fi and MQTT reconnection with backoff; do not block local keypad scanning or backlight feedback when the broker is temporarily unreachable.

---

## 6\. Testing & Verification Requirements

Per the architecture's testing mandate, the coding agent must implement and run automated tests as part of delivering this module:

* **Unit tests (off-target / host-runnable):**  
  * Extract the keypad collection state machine, 4–6 digit rules (`#` required for 4–5 digits, optional/immediate on 6th digit, `#` with `<4` digits, `*` reset), and 15-second idle timeout logic into a pure, hardware-independent module.  
  * Test with an injected/simulated clock (`now_ms`) across normal submissions, boundary lengths (`3`, `4`, `5`, `6` digits), `#` edge cases, `*` mid-entry resets, exact 15-second timeout expiry vs. key press at `14,999 ms`, and payload formatting.  
* **Integration / harness tests:**  
  * Test MQTT publishing and LWT/status behavior against a local test broker, verifying valid JSON payloads on `hoa/gate/<area>/keypad/event` and proper behavior during broker disconnect/reconnect cycles.  
* **Hardware / bench checks:**  
  * Verify 7-GPIO matrix key scanning/debouncing, 1-GPIO backlight steady-on and short off-on pulse behavior, and watchdog stability under sustained input on ESP32 hardware.
