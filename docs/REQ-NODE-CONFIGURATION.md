# REQ-NODE-CONFIGURATION.md — Node Configuration Contract (v1.0)

## 1. Scope

All v1 nodes use the same logical configuration names and validation rules for applicable settings. ESP32 settings are editable through the local web UI in [REQ-ESP32-COMMON.md](REQ-ESP32-COMMON.md) §4 and persisted in nonvolatile storage. The Validator and stub Code Manager are independent Raspberry Pi 5 processes configured from local files. The future Heltec ESP32-S3/SX1262 Code Manager uses the common ESP32 UI plus the role-specific settings defined by its future LoRa/remote-source specification.

Configuration is administrative and local, not an MQTT credential-block update or a command. No runtime configuration change requires changing source code or recompiling firmware. Protocol constants (block encoding, wire schema, freshness windows, QoS and security invariants) are not operator settings. Device identity and compiled role are shown as read-only metadata; configurable node identity is distinct from hardware identity.

## 2. Common logical fields

Use the following names in the logical schema (nested structures are allowed in the UI, but the file representation uses these names). Required values without defaults must be supplied by the installer. Reject wrong types, unknown keys, invalid lengths, duplicate candidate entries and unsupported schema versions; do not start operational processing with invalid configuration. Normalize no secrets; do not silently truncate strings. Field validation must not rely on successful external DNS, Wi-Fi or MQTT connectivity.

| Field | Applicability | Type / default / validation |
| --- | --- | --- |
| `schema_version` | All application nodes | Integer `1`, read-only in UI. |
| `role` | All application nodes | Read-only `keypad`, `actuator`, `validator` or `code_manager`; must match the program/firmware. |
| `area` | All | Required, one MQTT topic level, 1–64 ASCII letters, digits, underscores or hyphens. |
| `node_id` | All | Required, same syntax as area; unique within the area. |
| `client_id` | All | Required, unique across the broker; 1–64 ASCII letters, digits, underscores or hyphens. May initially be suggested from area/node ID; must be persisted explicitly. |
| `mqtt_brokers` | All | Ordered nonempty array (max 8) of objects `{host, port}`, IPv4 address and integer TCP port 1–65535 (default 1883). Pi services may also use loopback. Try candidates in list order with backoff; endpoints in a list must serve the same logical deployment, not unrelated areas or independent unsynchronized brokers. The v1 deployment has one broker. |
| `mqtt_username`, `mqtt_password` | All | Required nonempty per-node credentials matching broker account and ACL; printable UTF-8, max 128 bytes each, no control characters. No default shared credentials. |
| `ntp_servers` | ESP32; Pi OS equivalent | Ordered nonempty list of up to 3 valid hostnames or IPv4 addresses. Required, no hardcoded site dependency. Pi time service is configured at OS level, see §4. |
| `wifi_candidates` | ESP32; Pi OS equivalent if Wi-Fi is used | Nonempty ordered list (max 8) of `{ssid, password}`; unique SSIDs, 1–32 UTF-8 bytes each, WPA2/WPA3-compatible personal-network passphrase 8–63 printable ASCII characters. Open/public networks are not a v1 supported deployment. When selecting APs, rank matching scanned BSSIDs by RSSI, use list order for ties, and attempt manual candidates not found in scan as fallback. |
| `mdns_name` | ESP32; Pi hostname equivalent | Required, unique on subnet, single DNS label 1–63 ASCII lower-case letters/digits/hyphens, no leading/trailing hyphen, without `.local`. |
| `web_admin_password`, `ota_password` | ESP32 | Required separate secrets, 12–64 printable ASCII characters, no shared default; first boot requires both. |

The setup AP name/address and device-generated AP password are bootstrap settings managed by the common ESP32 layer, separate from the site's Wi-Fi candidates. They are not editable secrets in the normal UI. In the Configuration tab show all applicable fields except read-only/internal values; never return existing secret values. Each password field supports "unchanged" (only when a saved value exists) or a deliberate replacement. Editing or reordering candidate rows must preserve passwords by candidate identity, not accidentally transfer passwords to different SSIDs.

The installer must coordinate identities, broker accounts, area assignments, and uniqueness across devices. A saved configuration is syntactically valid, not proof of operational readiness.

## 3. Role-specific fields

The node-specific requirements are normative for default timings and protocol behavior. A board profile identifies which GPIO numbers are available and safe; do not select flash/USB/reserved or incompatible pins. Require an explicit validated wiring assignment before enabling GPIO functions and confirm it on the actual board. GPIO assignments must be distinct when connected to different functions.

### 3.1. Keypad (ESP32-C3 Super Mini)

| Field | Type / default |
| --- | --- |
| `row_gpios` | Array of exactly four GPIO integers, in physical row order. |
| `column_gpios` | Array of exactly three GPIO integers, in physical column order. |
| `backlight_gpio` | One GPIO integer distinct from the seven matrix pins. |
| `backlight_active_high` | Boolean; explicitly select to match wiring. |

Interpret row/column indices using the fixed standard layout `123 / 456 / 789 / *0#`. State-machine timing, debounce and feedback semantics remain as defined in [REQ-KEYPAD-ESP32.md](REQ-KEYPAD-ESP32.md); they are not arbitrary site settings in v1.

### 3.2. Actuator (ESP32-C3 Super Mini)

| Field | Type / default |
| --- | --- |
| `tx_gpio` | Required GPIO integer capable of safe idle-LOW output. |
| `rf_key` | Required 8-bit unsigned value (0–255); accept a hex or decimal text representation in UI, store integer; treat as a secret and never echo to the browser. No working RF key in examples. |
| `bit_order` | `msb_first` (default) or `lsb_first`. |
| `repeat_count` | Positive integer; default 5. |
| `inter_frame_gap_us` | Nonnegative integer; default 40000. |
| `preamble_high_us`, `preamble_low_us` | Positive integers; defaults 5000, 5000. |
| `zero_high_us`, `zero_low_us` | Positive integers; defaults 600, 3400. |
| `one_high_us`, `one_low_us` | Positive integers; defaults 2200, 1800. |
| `consumed_id_capacity` | Positive integer; default 256. Validate against available storage and never silently evict unpruned IDs when reducing capacity. |

Use unsigned integer microseconds and checked arithmetic. Require equal total bit durations for zero and one, and reject schedules that exceed the board implementation's tested timing/resource limits. Document those limits before hardware commissioning; do not accept arbitrary unbounded repeats or transmit durations. Validate the entire configuration before enabling RF. The default waveform and physical verification requirements in [REQ-GATE-ACTUATOR.md](REQ-GATE-ACTUATOR.md) apply. No manual transmit/test/open control in the configuration web UI.

### 3.3. Validator (Raspberry Pi 5)

* `data_dir`: required absolute path for durable block state; provision a distinct directory per deployment area/validator identity, writable only by that service account. Do not accidentally use credentials persisted for one area in another area. Do not delete or copy credential data automatically when configuration changes.
* Credential geometry, inventory cadence and the decision/command lifetime rules remain protocol constants. No hardcoded production code or remote synchronization endpoint.

### 3.4. Stub Code Manager (Raspberry Pi 5)

Only the applicable common application fields are required. The desired table is the immutable synthetic fixture described in [REQ-CODE-MANAGER.md](REQ-CODE-MANAGER.md); it is not entered as an operational credential list. The future manager's remote source and LoRa parameters will be defined in its own specification.

## 4. Raspberry Pi configuration and deployment

Each v1 application service reads a UTF-8 JSON configuration file at startup. Example installed paths: `/etc/opengate/validator.json` and `/etc/opengate/code-manager.json`; support a `--config <path>` override for development/test and multiple deployments. Use the same applicable field names/types/defaults as §2–3. Wi-Fi association, hostname/mDNS and NTP are **OS-managed** on the Pi (including SSID/password if it uses Wi-Fi); do not duplicate those secrets in each app file. The two applications do not require ESP32 web/OTA/setup-AP fields. The MQTT broker is configured in its own native broker configuration, password and ACL files.

Illustrative Validator config (non-working placeholder credentials; replace before use):

```json
{
  "schema_version": 1,
  "role": "validator",
  "area": "main",
  "node_id": "validator-main",
  "client_id": "main-validator-main",
  "mqtt_brokers": [{"host": "127.0.0.1", "port": 1883}],
  "mqtt_username": "validator-main",
  "mqtt_password": "REPLACE_WITH_INSTALLER_SECRET",
  "data_dir": "/var/lib/opengate/validator-main"
}
```

Provide sample files with placeholders only, documented setup instructions, and startup diagnostics identifying invalid field names without logging values of secrets. Installed secret-bearing files must be outside version control and readable only by the service account and authorized administrators (e.g., mode 0600 owned by the service user). Use independent service users and systemd units; configuration changes take effect on restart, not partial live reload. Reject missing/invalid files and do not process events or issue commands until valid configuration and the node's readiness requirements are satisfied. The Pi service starts again after a restart with its persistent state intact. Both services must tolerate startup before the broker and reconnect without manual intervention.

## 5. Verification

* Round-trip the same applicable field values across the file parser and ESP32 configuration logic; test required fields, wrong types, invalid names, duplicate candidates, invalid ports/pins, malformed JSON, unsupported revisions, secrets and default RF timings.
* Test Pi startup with a missing/corrupt/invalid configuration, correct file, override path, broker initially unavailable and service restart with persisted Validator data. Verify isolated data directories and no credential leakage from logs/examples.
* Test config persistence and rejection of invalid updates without modifying the previous valid configuration. Verify that a configuration save/reboot or identity change cannot erase unexpired actuator consumed-ID entries or enable a previously invalid configuration.
* Verify every applicable editable setting appears in the ESP32 Configuration tab, and exercise both normal and recovery workflows under [REQ-ESP32-COMMON.md](REQ-ESP32-COMMON.md).
