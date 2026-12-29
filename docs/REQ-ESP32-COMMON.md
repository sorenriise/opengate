# REQ-ESP32-COMMON.md — Common ESP32 Node Requirements (v1.10)

## 1\. Purpose & Scope

This document defines the shared platform, networking, provisioning, time-sync, and update requirements that apply to **all ESP32 nodes** in the HOA Gate Access Architecture (the v1 ESP32-C3 Super Mini Keypad and RF Gate Actuator, and future ESP32 nodes including the Heltec ESP32-S3/SX1262 Code Manager).

Per the guiding architecture, these rules are non-blocking and resilient to temporary connectivity failures on a single subnet. A v1 target deployment assumes Internet and NTP access.

---

## 2\. Wi-Fi & MQTT Connectivity

* **Transport:** ESP32 nodes communicate with the Raspberry Pi MQTT broker over Wi-Fi, assuming all nodes and the broker reside on the same subnet. The Wi-Fi is a private, dedicated WPA2/WPA3 system network; MQTT runs without TLS on it ([REQ-MQTT-BROKER.md](REQ-MQTT-BROKER.md) §6).  
* **Candidate Lists:** Configuration stores an ordered/indexed list of valid **Wi-Fi SSIDs** (with corresponding credentials) and a list of candidate **MQTT brokers**, each a host name or an IPv4 address (with port).  
* **Broker by name:** Normally the list holds the Raspberry Pi's mDNS name, for example `opengate-pi5.local`, so that the Pi needs no fixed address. The node looks the name up again for every connection attempt and never keeps an old address, so it finds the broker again after the Pi's address has changed. The lookup must not hold up the main loop (keys, RF). A name that nothing answers to is a failed attempt like any other: the next candidate is tried, and the Overview says that the name was not found.  
* **RSSI-Based AP Selection:**  
  * Perform a Wi-Fi scan and rank candidate APs by **strongest RSSI first**.  
  * When multiple APs share the same SSID (multi-AP roaming/mesh), attempt the AP with the strongest RSSI first before falling back.
  * **Roaming:** While associated, re-scan for configured SSIDs every 120 seconds. Switch to another AP (BSSID) of a configured SSID only if its RSSI is at least 10 dB stronger than the current AP. Scan and switch only while the node is operationally idle: never during an active RF sequence (Actuator) or while a submission awaits feedback or a result pattern is showing (Keypad); defer the scan or switch to the next idle moment instead. A switch is a station disconnect and reconnect, so the node's normal disconnect rules apply. These values are fixed v1 behavior, listed in [REQ-NODE-CONFIGURATION.md](REQ-NODE-CONFIGURATION.md) §6.2.
* **Failure Recovery:**  
  * If AP association/connection fails across the candidate set, the Wi-Fi layer must **restart and re-initialize** (non-blocking backoff \+ clean re-init) rather than hanging indefinitely.  
  * MQTT reconnection must also be non-blocking and cycle through the configured broker list if a host is unreachable.
  * **Order on a loss:** Before any Wi-Fi, mDNS, OTA or MQTT cleanup starts, the role ends what must not outlive the connection. An active RF sequence is cut first and recorded as interrupted ([REQ-GATE-ACTUATOR.md](REQ-GATE-ACTUATOR.md) §4.3 step 6).
  * **Address change:** If the station gets another IP address while it stays associated, the connections of the old address are lost: apply the node's normal disconnect rules, then register mDNS and open the MQTT session again, once per change and without a restart. RAM state is kept as in §7. A station that is still associated but has no address waits up to 15 seconds for DHCP before it starts a new connection round.
* **MQTT client library:** espMqttClient, with the required settings and threading rules in [IMPLEMENTATION-PLAN.md](IMPLEMENTATION-PLAN.md) §2 (Arduino MQTT adapter). All nodes use the shared site broker login ([REQ-MQTT-BROKER.md](REQ-MQTT-BROKER.md) §2).

---

## 3\. mDNS Registration

* **Service Identity:** Every configured ESP32 node must register its configured, unique **mDNS hostname** (`<mdns_name>.local`) on the system LAN and serve the same configuration web UI at `http://<mdns_name>.local/` (and at its current station IP address).  
* **Lifecycle:** Re-announce or re-register mDNS after Wi-Fi reconnects, address changes or configuration updates.
* **Failed registration:** Repeat it every 30 seconds while the node is online and idle, until it succeeds, without touching the MQTT session or NTP. Show the failure on the Overview tab. It does not make the node unready: only people need the name.

---

## 4\. Provisioning and Local Web UI

The local configuration interface is common to all ESP32 firmware, with role-specific fields supplied by each node. It is an administrative interface, not a gate-open API or an alternative transport between nodes. The complete field contract is in [REQ-NODE-CONFIGURATION.md](REQ-NODE-CONFIGURATION.md).

### 4.1. First boot and recovery

* If there is no valid committed configuration, start a password-protected SoftAP named `OpenGate-<device-suffix>`, where the suffix is the device's station MAC address as 12 uppercase hexadecimal digits (e.g. `OpenGate-A1B2C3D4E5F6`). Serve DHCP on `192.168.1.0/24` and HTTP on the fixed address **`http://192.168.1.1/`** (port 80). Direct navigation must work; automatic captive-portal redirection is optional.
* **Unreadable storage is not an empty device.** Only a confirmed absence of both stored copies counts as "no configuration". If any copy cannot be read, the node keeps its outputs safe and its radio off, writes nothing, reports the fault on the serial console and reads again after 1 second, doubling to 30 seconds. It then starts normally. Until then neither the default setup password nor the `setup` and `reset-credentials` commands are available. The other copy is not used meanwhile, because the unreadable one may be newer.
* Protect the setup AP with WPA2 using the setup AP password. Until a valid configuration has been committed, this is the shared default `12345678`. The administrator can change it with the `setup_ap_password` field in the Configuration tab; the configured value then protects the recovery AP. The USB/serial recovery command restores the default. The default is shared by all devices: anyone within Wi-Fi range who knows it can configure an unprovisioned board, so perform first-boot setup in a controlled location.
* While uninitialized or explicitly in setup/recovery, disable operational event/command processing and OTA; the actuator's RF output must remain LOW. The web UI must remain usable without Internet, NTP, or a broker. Wi-Fi scans must work while the setup AP serves the UI; use asynchronous scanning with AP/station capability as needed, without blocking the HTTP server or watchdog.
* Save and reboot into station mode as prescribed in §4.3. Once configured, normally disable the setup AP and serve the same UI on the station IP/mDNS name per §3. All three tabs remain available in normal operation.
* A configured unit that cannot obtain a station IP from any candidate for 120 consecutive seconds after boot or loss of association must enter the protected recovery AP mode, preserving the last committed configuration. Reattempt station connection with backoff while offering recovery; after a station IP is successfully obtained, stop the AP before enabling operational MQTT traffic and return to normal operation. The AP counts as stopped only when the driver and its network interface are confirmed off; until then the node stays in recovery without MQTT, mDNS or OTA, repeats the shutdown after 1, 2 and 4 seconds, and restarts the radio after another 8. If the candidate LAN overlaps the setup subnet, do not attempt to serve/route normal LAN traffic across conflicting AP and station subnets; stop the AP before enabling station services. Broker unavailability or NTP failure alone does not start a recovery AP. Support a documented USB/serial command to force setup even if Wi-Fi is available; forced setup remains in effect until an explicit save/reboot or exit/reboot, and is not remembered across a restart. A physical USB/serial recovery command may reset administrative credentials and the setup AP password (to the default) if necessary; it must not erase other committed configuration. After such a reset the node stays in setup until a new web administrator password has been saved. The commands (`setup`, `reset-credentials`, `restart`, `status`, `help`) are described in the repository README.
* A provisioned recovery UI continues to require the configured web administrator password. The first-boot UI is reachable only on the protected setup AP; setting a web administrator password is mandatory before committing the first configuration.

### 4.2. Web interface

Serve local HTML/CSS/JavaScript from firmware; do not depend on a CDN or external service. The page must be usable in a normal phone or desktop browser. Provide at least these three tabs in this order:

1. **Overview (default):** role, firmware version, device/node ID, area, configured state, uptime, station/AP mode, IP address, SSID and RSSI when connected, active broker endpoint and connection state, clock synchronization and operational readiness/fault information. Include role-specific counters and health (keypad entries/accepted/rejected/timeouts; actuator transmissions/rejections/aborts and local RF readiness); do not display submitted access codes, RF key, passwords or credential block data. A connection indicator is not proof that the node is ready to operate or that a gate moved.
2. **Wi-Fi Scan:** on-request scan showing SSID, BSSID, RSSI in dBm and security type, strongest RSSI first; distinguish multiple APs for one SSID. Allow selecting an SSID to populate a candidate in Configuration, and permit manual entry for hidden or currently unavailable SSIDs. A scan or selection never applies configuration. Report scanning, empty results and errors without restarting the device. In station mode, scan without deliberately disconnecting; defer or reject scans if they would disrupt an active RF sequence or keypad feedback transaction. If connectivity nonetheless drops, apply existing node disconnect rules.
3. **Configuration:** simple text/number/password inputs and repeatable Wi-Fi/broker candidate rows; common fields plus every role-specific configurable setting. Display current non-secret values (or defaults for an uninitialized unit), mask secrets without returning their stored values to the browser, allow deliberate replacement/clearing only when valid, and provide explicit **Save and reboot** and discard controls. Show field-specific validation errors and confirm before a reboot; changing Wi-Fi credentials or mDNS may change the URL. Fixed protocol invariants are not runtime configuration knobs.

The configured UI (including overview and scans) requires a web administrator password, distinct from the OTA password and broker credentials. For v1, HTTP on the private system LAN and protected setup AP is acceptable; do not expose or forward the web server to public/guest networks. HTTP credentials and settings are not end-to-end encrypted; the trusted-network assumption remains a deployment prerequisite. Require authentication and a server-validated anti-CSRF token for state-changing requests (including first-boot save), prohibit wildcard CORS, do not mutate state in GET requests, do not echo secrets in responses/URLs, and reject oversized or invalid request bodies. Protect the setup/recovery AP with the configured setup AP password, or the default before first configuration; do not route traffic between it and the LAN.

### 4.3. Commit & reboot

Validate the entire candidate configuration on the device before saving (browser validation alone is insufficient). Persist a versioned configuration atomically in nonvolatile storage, leaving an intact old or new configuration after interrupted writes. Invalid submissions leave the current configuration and operation unchanged. A successfully committed change applies only after reboot; acknowledge the save before rebooting and return a clear reconnection instruction. Quiesce operational processing before reboot; use the node-specific disconnect/abort behavior, including forcing RF LOW and never resuming a command. Nothing but configuration is persisted (§7), so a reboot clears all runtime state; the Actuator uses the existing expiry and issued-before-boot time guards after clock synchronization (§4.3 of the Actuator specification), rather than persistent command IDs. Never carry pending keypad feedback or outgoing commands across reboot. If a new configuration cannot connect, use the recovery path in §4.1.

---

## 5\. Over-the-Air (OTA) Updates

* **Authentication Required:** Every ESP32 node must enable **OTA firmware updates** in normal station operation protected by the **password set during initial configuration** (and updatable through the Configuration tab).  
* **Safety:** Reject unauthenticated OTA attempts and preserve non-blocking operation / watchdog health during transfers. Do not begin an update during an active RF sequence; inhibit new operational submissions/commands while installing firmware and retain the committed configuration across the update. An OTA restart must never resume a pending command. If the client's request expires before the node has granted it, nothing is installed and the node returns to operation.
* **Trial start:** A firmware installed over the network is on trial at its first start. It is confirmed after its main loop has run for 30 seconds, at the next idle moment, or by a restart that an administrator requests. If it crashes, hangs or loses power before that, cannot use the stored configuration (for example because it is the other role's firmware) or cannot read it for 30 seconds, the previous firmware starts again.
* **Image size:** An update cannot change the flash partition table. The firmware projects fix a table with two application slots of 1,966,080 bytes each from the first flashed firmware on.

---

## 6\. Time Synchronization (NTP)

* **v1 deployment assumption:** Internet access and a reachable NTP server are available. ESP32 nodes synchronize their wall clocks via the configured NTP server(s), non-blockingly, before publishing time-dependent MQTT messages or processing time-dependent authorization commands. The Raspberry Pi and other software nodes likewise have NTP-synchronized clocks.
* **Clock after restart:** The ESP32-C3 and ESP32-S3 keep wall-clock time in their built-in RTC across a restart, and NTP (later LoRa) keeps it corrected. The RTC has no battery: after a power cut it starts at 1970. A node therefore treats its wall clock as **not ready while it reads earlier than the build date of the running firmware** (00:00 UTC of the build day), and as valid from then on. This is the only check; whether and when NTP last answered is shown on the Overview tab but does not gate operation. While the clock is not ready the node does not submit keypad events, authorize or transmit, and omits `timestamp` from diagnostics. Use the existing time guards; no extra fixed startup wait is required. Do not use uptime as UTC.
* **Build date:** Each firmware build records its own UTC build day. A firmware must not be built on a machine whose clock is wrong; an updated firmware moves the limit forward.
* **Timestamping:** All MQTT wall-clock timestamps are JSON integers representing UTC Unix epoch milliseconds, including `timestamp`, `issued_at`, and `expires_at`. Uptime or monotonic values must not be substituted for an absolute wall-clock timestamp.
* **Local timing:** Use a monotonic clock for keypad timeouts, feedback animation, Wi-Fi/MQTT backoff, and watchdog-related scheduling; RF waveform scheduling uses microsecond resolution.
* **Operational diagnostics:** All configured ESP32 nodes publish a best-effort initial boot diagnostic and relevant fault/recovery records on their own `hoa/gate/<area>/log/<node_id>` topic per [REQ-ARCHIVE-NODE.md](REQ-ARCHIVE-NODE.md) §5. Untimestamped diagnostics are allowed while the wall clock is not ready (omit `timestamp`); they do not enable authorization or actuation. Never publish secrets or block local operation waiting for logging.
* **Future scope:** Offline deployments will receive time updates over LoRa. The transport, clock holdover and recovery policy for no-NTP environments are explicitly deferred; no LoRa timing protocol or offline authorization mode is required in v1.

---

## 7\. Flash Use and Runtime State

ESP32 nodes have only internal flash, which wears out with repeated writes. Therefore:

* **Only configuration is persisted** in nonvolatile storage (NVS): the committed configuration of §4.3, including its secrets and the setup AP password. It is written only when an administrator saves a configuration or a recovery command resets credentials.
* **Everything else stays in RAM** and is lost on reboot: pending keypad submissions and feedback, the Actuator's consumed-ID store, counters shown on the Overview tab, diagnostics and any log or trace output. All requests are ephemeral (seconds), so nothing operational needs to survive a reboot.
* **Reconnect is not a reboot:** Wi-Fi roaming, loss and MQTT reconnects do not clear the Actuator's RAM consumed-ID store. Discard queued application deliveries/publications from the disconnected MQTT generation, invalidate pending Keypad feedback on observed loss, and reestablish subscriptions before operational processing, following Implementation Plan §2.
* **No logging to flash.** Diagnostics go to MQTT ([REQ-ARCHIVE-NODE.md](REQ-ARCHIVE-NODE.md) §5) and to the USB serial console only. "Report locally" in the node specifications means the serial console and RAM counters, never a flash file.
* Firmware updates (OTA or USB) write flash by nature; that is not runtime logging.

---

## 8\. Testing & Verification Requirements

Per the architecture's testing mandate, the coding agent must implement and run automated tests as part of delivering this common ESP32 layer:

* **Unit tests (host-runnable / off-target):**  
  * AP scan ranking/sorting (strongest RSSI first, multi-AP same-SSID ordering, empty/filtered scan results).  
  * Config schema validation, serialization/persistence round-trips, and MQTT broker failover ordering, by name and by address.  
  * Flash use: only a configuration save (or recovery reset) writes NVS; runtime operation, counters and diagnostics cause no flash writes.  
  * Failure injection: storage read errors in one or both copies, an AP that does not stop (also with overlapping subnets), a failed mDNS registration, an address change with and without a gap, and an OTA request that expires before it is granted. Each must recover without a restart once the cause is gone.  
  * NTP-synchronized wall-clock timestamp formatting and separation of wall-clock and monotonic elapsed-time logic, using injected clocks.  
* **Integration / harness tests:**  
  * Provisioning/HTTP handler tests: all three tabs, defaults and role fields, candidate validation and atomic commit/reboot, unchanged secret handling, authentication/CSRF, invalid configuration and power-loss recovery, and never rendering or logging secret values. Test both first-boot and configured paths, the default setup AP password before first configuration, a changed password protecting the recovery AP and its reset to the default by the USB/serial command, scan status/selection, recovery triggers and no RF/input events in setup mode. MQTT reconnect/failover tests against a local test broker.  
* **Hardware / bench checks:**  
  * Verify protected SoftAP + DHCP + `192.168.1.1:80` first-boot flow, Wi-Fi scanning from a browser while the AP is active, save/reboot and mDNS access to the same three tabs, multi-AP RSSI roaming (120-second re-scan, 10 dB switch threshold, no scan or switch during an active RF sequence or keypad feedback), automatic and physical recovery, recovery after wrong Wi-Fi credentials without loss of committed configuration, authenticated OTA upload, and successful NTP synchronization. Confirm scanning, web requests and provisioning do not cause unintended RF, blocked keypad feedback, watchdog resets or secret disclosure.
