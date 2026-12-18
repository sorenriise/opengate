# REQ-ESP32-COMMON.md — Common ESP32 Node Requirements (v1.0)

## 1\. Purpose & Scope

This document defines the shared platform, networking, provisioning, time-sync, and update requirements that apply to **all ESP32 nodes** in the HOA Gate Access Architecture (such as the Keypad ESP32, RF Gate Actuator ESP32, and any ESP32-hosted validator or sensor node).

Per the guiding architecture, these rules are non-blocking and resilient to offline or single-subnet deployments.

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

* **Best-Effort Sync:** Nodes may operate in environments **without internet access**. If upstream/local NTP is reachable, synchronize wall-clock time via NTP; if NTP is unavailable or times out, continue normal MQTT and local control operation without blocking or failing startup.  
* **Timestamping:** Use NTP-synced timestamps when available and fall back cleanly to monotonic/uptime or un-synced markers clearly noted in payloads/logs.

---

## 7\. Testing & Verification Requirements

Per the architecture's testing mandate, the coding agent must implement and run automated tests as part of delivering this common ESP32 layer:

* **Unit tests (host-runnable / off-target):**  
  * AP scan ranking/sorting (strongest RSSI first, multi-AP same-SSID ordering, empty/filtered scan results).  
  * Config schema validation, serialization/persistence round-trips, and MQTT broker IP failover ordering.  
  * NTP fallback/status state transitions (synced vs. offline/unavailable).  
* **Integration / harness tests:**  
  * Provisioning/HTTP config handler tests (validating SSID lists, mDNS name, MQTT IPs, and OTA password persistence) and MQTT reconnect/failover tests against a local test broker.  
* **Hardware / bench checks:**  
  * Verify SoftAP \+ DHCP \+ `192.168.1.1:80` first-boot flow, mDNS resolution, multi-AP RSSI roaming, AP-failure re-initialization, authenticated OTA upload, and offline operation with unreachable NTP.