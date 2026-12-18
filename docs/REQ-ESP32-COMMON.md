# REQ-ESP32-COMMON.md — Common ESP32 Node Requirements (v1.1)

## 1\. Purpose & Scope

This document defines the shared platform, networking, provisioning, time-sync, and update requirements that apply to **all ESP32 nodes** in the HOA Gate Access Architecture (such as the Keypad ESP32, RF Gate Actuator ESP32, and any ESP32-hosted validator or sensor node).

Per the guiding architecture, these rules are non-blocking and resilient to temporary connectivity failures on a single subnet. A v1 target deployment assumes Internet and NTP access.

---

## 2\. Wi-Fi & MQTT Connectivity

* **Transport:** ESP32 nodes communicate with the Raspberry Pi MQTT broker over Wi-Fi, assuming all nodes and the broker reside on the same subnet.  
* **Candidate Lists:** Configuration stores an ordered/indexed list of valid **Wi-Fi SSIDs** (with corresponding credentials) and a list of candidate **MQTT broker IP addresses** (with port).  
* **RSSI-Based AP Selection:**  
  * Perform a Wi-Fi scan and rank candidate APs by **strongest RSSI first**.  
  * When multiple APs share the same SSID (multi-AP roaming/mesh), attempt the AP with the strongest RSSI first before falling back.  
* **Failure Recovery:**  
  * If AP association/connection fails across the candidate set, the Wi-Fi layer must **restart and re-initialize** (non-blocking backoff \+ clean re-init) rather than hanging indefinitely.  
  * MQTT reconnection must also be non-blocking and cycle through the configured broker IP list if a host is unreachable.

---

## 3\. mDNS Registration

* **Service Identity:** Every ESP32 node must register an **mDNS hostname** defined in its node configuration (e.g., `<mdns_name>.local`).  
* **Lifecycle:** Re-announce or re-register mDNS after Wi-Fi reconnects or configuration updates.

---

## 4\. Initial Provisioning & Captive Portal

* **First-Boot / Unconfigured Mode:** When no valid configuration exists in non-volatile storage (or when explicitly triggered into provisioning mode), the ESP32 must bring up a **Wi-Fi SoftAP** with a **DHCP server**.  
* **Configuration Web UI:** Serve a simple HTTP configuration page at **`http://192.168.1.1:80`** allowing an administrator to enter and save:  
  * List of valid Wi-Fi SSIDs and passwords  
  * Node mDNS name  
  * List of MQTT broker IP addresses (and port, if applicable)  
  * OTA update password  
  * Node-specific settings as needed  
* **Commit & Reboot:** Persist the configuration atomically and reboot into normal station/MQTT operation.

---

## 5\. Over-the-Air (OTA) Updates

* **Authentication Required:** Every ESP32 node must enable **OTA firmware updates** protected by the **password set during initial configuration** (and updatable via re-provisioning).  
* **Safety:** Reject unauthenticated OTA attempts and preserve non-blocking operation / watchdog health during transfers.

---

## 6\. Time Synchronization (NTP)

* **v1 deployment assumption:** Internet access and a reachable NTP server are available. ESP32 nodes synchronize their wall clocks via NTP, non-blockingly, before publishing time-dependent MQTT messages or processing time-dependent authorization commands. The Raspberry Pi and other software nodes likewise have NTP-synchronized clocks.
* **Timestamping:** All MQTT wall-clock timestamps are JSON integers representing UTC Unix epoch milliseconds, including `timestamp`, `issued_at`, and `expires_at`. Uptime or monotonic values must not be substituted for an absolute wall-clock timestamp.
* **Local timing:** Use a monotonic clock for keypad timeouts, feedback animation, Wi-Fi/MQTT backoff, and watchdog-related scheduling; RF waveform scheduling uses microsecond resolution.
* **Future scope:** Offline deployments will receive time updates over LoRa. The transport, clock holdover and recovery policy for no-NTP environments are explicitly deferred; no LoRa timing protocol or offline authorization mode is required in v1.

---

## 7\. Testing & Verification Requirements

Per the architecture's testing mandate, the coding agent must implement and run automated tests as part of delivering this common ESP32 layer:

* **Unit tests (host-runnable / off-target):**  
  * AP scan ranking/sorting (strongest RSSI first, multi-AP same-SSID ordering, empty/filtered scan results).  
  * Config schema validation, serialization/persistence round-trips, and MQTT broker IP failover ordering.  
  * NTP-synchronized wall-clock timestamp formatting and separation of wall-clock and monotonic elapsed-time logic, using injected clocks.  
* **Integration / harness tests:**  
  * Provisioning/HTTP config handler tests (validating SSID lists, mDNS name, MQTT IPs, and OTA password persistence) and MQTT reconnect/failover tests against a local test broker.  
* **Hardware / bench checks:**  
  * Verify SoftAP \+ DHCP \+ `192.168.1.1:80` first-boot flow, mDNS resolution, multi-AP RSSI roaming, AP-failure re-initialization, authenticated OTA upload, and successful NTP synchronization with Internet access.
