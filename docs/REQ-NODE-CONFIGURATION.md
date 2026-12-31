# REQ-NODE-CONFIGURATION.md — Node Configuration Contract (v1.14)

## 1. Scope

This is the consolidated configuration parameter and defaults reference for OpenGate v1. All application nodes use the same logical configuration names and validation rules for applicable settings. ESP32 settings are editable through the local web UI in [REQ-ESP32-COMMON.md](REQ-ESP32-COMMON.md) §4 and persisted in nonvolatile storage. The Validator, stub Code Manager and stub Logger are independent Raspberry Pi 5 processes configured from local files. The future Heltec ESP32-S3/SX1262 Code Manager uses the common ESP32 UI plus the role-specific settings defined by its future LoRa/remote-source specification.

Configuration is administrative and local, not an MQTT credential-block update or a command. No runtime configuration change requires changing source code or recompiling firmware. Protocol constants (block encoding, wire schema, freshness windows, QoS and security invariants) are not operator settings. Device identity and compiled role are shown as read-only metadata; configurable node identity is distinct from hardware identity.

## 2. Common configuration parameters and defaults

This section and §3 enumerate the complete v1 operator-facing configuration schema identified in the current specifications. Every configuration field has a concrete sample value (including fields that require installer input), in addition to its type, actual default or entry policy, and validation requirements. §6 lists fixed operating values so they are not accidentally exposed as editable configuration. §7 lists settings whose exact values remain unspecified.

**Defaults and samples:** An actual default is the value automatically applied to a missing defaultable field. **Installer supplied** means the user must enter or explicitly confirm a valid site-specific value. **Sample value** is a concrete format example (using JSON notation for application fields); for an installer-supplied field it is a suggested placeholder, **not** a silent runtime fallback. **Pre-filled** means that the setup form of a device without a stored value already contains this value, and the installer can change it; it takes effect only when the form is saved, and a configuration without the field stays invalid. `Generated` means assigned by the device; `Fixed` means defined by the role, protocol or firmware. All times use the indicated units. Never replace an explicitly invalid value with a default. The samples describe an illustrative `main` installation and use placeholder credentials, addresses, identities, GPIOs and a synthetic RF value. Replace credentials and RF key, confirm identities and network addresses, and verify actual wiring before commissioning. The GPIO values are the site's wiring; the project owner reported on 2026-12-30 that the bench tests work with it. The backlight is to move to another pin (§3.1). No sample secret or working production RF key may be provisioned automatically.

Use the following names in the logical schema (nested structures are allowed in the UI, but the file representation uses these names). Required values without defaults must be supplied by the installer. Reject wrong types, unknown keys, invalid lengths, duplicate candidate entries and unsupported schema versions; do not start operational processing with invalid configuration. Normalize no secrets; do not silently truncate strings. Field validation must not rely on successful external DNS, Wi-Fi or MQTT connectivity.

### 2.1. All application nodes (ESP32 and Pi 5)

These fields appear in the ESP32 web configuration or the Pi JSON application file as applicable. The MQTT broker itself uses native broker configuration (§3.5), not this application schema.

| Configuration field | Type | Default / entry policy | Sample value | Requirements |
| --- | --- | --- | --- | --- |
| `schema_version` | Integer | `1` (fixed) | `1` | Read-only in the web UI; file must use supported revision 1. |
| `role` | Enum string | Fixed by application | `"keypad"` | `keypad`, `actuator`, `validator`, `code_manager`, `logger`; read-only in UI, must match program/firmware. |
| `area` | String | Installer supplied | `"main"` | Single MQTT topic level; 1–64 ASCII letters, digits, underscores or hyphens. |
| `node_id` | String | Installer supplied | `"keypad-main"` | Same syntax as area; unique within the area; choose a distinct value for each node. Must not be one of the reserved topic-level names `keypad`, `actuator`, `auth`, `audit`, `log`, `gate`, `system`, `qr`, `alpr` or `status` (case-sensitive), so `hoa/gate/<area>/<node_id>/status` never collides with a functional topic. |
| `client_id` | String | Installer supplied | `"main-keypad-main"` | Same syntax as area; unique across the broker. May be suggested from area/node ID; persist explicitly and validate the resulting length. |
| `mqtt_brokers` | Ordered array of objects | Installer supplied | `[{"host":"opengate-pi5.local","port":1883}]` | 1–8 unique candidates; each has `host` and `port`. Try in order with backoff. V1 has one logical broker, not unrelated independent brokers. |
| `mqtt_brokers[].host` | String: host name or IPv4 address | Installer supplied | ESP32: `"opengate-pi5.local"`; Pi: `"127.0.0.1"` | ESP32: the Pi's mDNS name with `.local`, a DNS name, or an IPv4 address, 1–80 characters; not `localhost` or `127.x.x.x`, which mean the node itself. The name is looked up again for every connection attempt, so the Pi's address may change. Pi services: `localhost` or an IPv4 address; they run on the broker's machine and look up no other names. Names are compared without regard to case. |
| `mqtt_brokers[].port` | Integer | `1883` | `1883` | TCP port 1–65535. Must match the chosen broker listener. |
| `mqtt_username` | String | Installer supplied | `"opengate"` | The shared site broker account, the same on every node ([REQ-MQTT-BROKER.md](REQ-MQTT-BROKER.md) §2); printable UTF-8, 1–128 bytes, no control characters. |
| `mqtt_password` | Secret string | Installer supplied | `"REPLACE_MQTT_PASSWORD"` | Printable UTF-8, 1–128 bytes, no control characters; matches the site broker account; no built-in default. |

The installer coordinates identities, broker accounts, area assignments and uniqueness across devices. A saved configuration is syntactically valid, not proof of operational readiness.

### 2.2. Common ESP32-only application settings

Both ESP32-C3 Super Mini projects inherit these settings in addition to §2.1. The future Heltec ESP32-S3 Code Manager also inherits them, subject to future offline-time requirements.

| Configuration field | Type | Default / entry policy | Sample value | Requirements |
| --- | --- | --- | --- | --- |
| `wifi_candidates` | Ordered array of objects | Installer supplied | `[{"ssid":"OpenGate-LAN","password":"REPLACE_WIFI_PASSWORD"}]` | 1–8 candidates, unique SSIDs, each containing `ssid` and `password`. |
| `wifi_candidates[].ssid` | String | Installer supplied | `"OpenGate-LAN"` | 1–32 UTF-8 bytes. |
| `wifi_candidates[].password` | Secret string | Installer supplied | `"REPLACE_WIFI_PASSWORD"` | 8–63 printable ASCII characters; WPA2/WPA3-compatible personal-network passphrase. Open/public networks are not supported in v1. |
| `mdns_name` | String | Installer supplied | `"keypad-main"` | Unique on subnet; single DNS label, 1–63 ASCII lower-case letters/digits/hyphens, no leading/trailing hyphen; omit `.local`. The illustrated name is accessed at `http://keypad-main.local/`. |
| `ntp_servers` | Ordered array of strings | Installer supplied | `["pool.ntp.org"]` | 1–3 valid hostnames or IPv4 addresses; reachable in the v1 deployment. No hardcoded site dependency. |
| `web_admin_password` | Secret string | Installer supplied | `"REPLACE_WEB_PASSWORD"` | 12–64 printable ASCII characters; required at first provisioning, distinct from OTA and broker credentials. |
| `ota_password` | Secret string | Installer supplied | `"REPLACE_OTA_PASSWORD"` | 12–64 printable ASCII characters; required at first provisioning, distinct from administration and broker credentials. |
| `setup_ap_password` | Secret string | `12345678` | `"12345678"` | 8–63 printable ASCII characters (WPA2 passphrase). Protects the setup/recovery AP; masked and kept when left unchanged like other secrets. Reset to the default by the USB/serial recovery command. |

Select matching scanned BSSIDs by strongest RSSI, then candidate list order for ties. Attempt manual SSID candidates not found in scan as fallback.

The setup AP name/address (§6.2) is a bootstrap setting managed by the common ESP32 layer, separate from the site's Wi-Fi candidates, and is not editable. The setup AP password is editable as `setup_ap_password`; before first configuration the shared default applies. The Configuration tab displays all applicable editable fields, actual defaults where defined, and sample values as help text or input placeholders for unfilled installer-supplied fields. Show examples for array shapes and numeric formats; secret examples are nonsecret placeholder/help text only, never an actual prefilled password or working key. An unfilled required field must remain unconfigured until a valid value is entered or explicitly confirmed. Do not persist or transmit placeholder credentials or the synthetic RF example automatically. Never return existing secret values in the page or HTTP responses. Each password field supports “unchanged” only when a saved value exists, or deliberate replacement. Editing/reordering candidate rows must preserve passwords by candidate identity rather than transfer a password to a different SSID.

### 2.3. Common Raspberry Pi 5 system configuration (OS-managed)

The Validator, stub Code Manager, stub Logger and Mosquitto share the Pi host's network/time configuration. Set OS parameters once, not independently in each application JSON file. Parameter descriptions below are not additional OpenGate JSON keys.

| OS / deployment parameter | Default / entry policy | Sample value | Requirements |
| --- | --- | --- | --- |
| Network interface / IP address | Site-specific | Ethernet, DHCP | Wired Ethernet or dedicated system Wi-Fi in the nodes' subnet. The address may be assigned by DHCP and may change, because the nodes use the Pi's name ([REQ-MQTT-BROKER.md](REQ-MQTT-BROKER.md) §3). |
| Wi-Fi SSID / password | Installer supplied if Wi-Fi | `OpenGate-LAN` / `REPLACE_WIFI_PASSWORD` | Managed by the OS; equivalent to ESP32 site Wi-Fi settings. Not needed if wired. |
| Hostname / mDNS | Site-specific | `opengate-pi5` / `opengate-pi5.local` | Unique host name, OS-managed, announced by `avahi-daemon`. The `.local` name is what the installer enters as broker in every ESP32 node; `scripts/check-pi-services.sh` prints it. |
| NTP server(s) | Site/OS configuration | `pool.ntp.org` | OS-managed time service; synchronized UTC wall clock required for v1. |
| Config file selection | Per-service installed path (§3.3–3.4, §3.6) | `/etc/opengate/validator.json` | UTF-8 JSON; `--config <path>` overrides the installed path. Paths shown are recommended installation locations from §4, not site-independent identity defaults. |
| Service accounts / units | Independent per service | `opengate-validator` / `opengate-validator.service` | systemd; installed accounts and units defined during implementation. |
| Secret-bearing application file permissions | `0600` recommended | `0600` | Service account and authorized administrators only; keep outside version control. |

Pi nodes do **not** have an ESP32 setup AP, web-administration password, OTA password or firmware GPIO settings.

## 3. Node-specific configuration parameters and defaults

Every application node inherits §2.1 plus the platform-specific subset (§2.2 for ESP32 or §2.3 for Pi). The node-specific requirements are normative for behavior. A board profile identifies which GPIO numbers are available and safe; do not select flash/USB/reserved or incompatible pins. Require an explicit validated wiring assignment before enabling GPIO functions and confirm it on the actual board. GPIO assignments must be distinct when connected to different functions.

### 3.1. Keypad (ESP32-C3 Super Mini)

Role: `keypad` (fixed). The GPIO assignments below are the site's wiring (decided 2026-12-27) and are pre-filled in the setup form. Confirm them against the actual wiring before saving. The backlight is planned to move from GPIO 8 to GPIO 4; the pre-filled value is still 8. GPIO 8 and 9 also select how the chip starts, and 20 and 21 are the loader's serial port, so the wiring has to follow [M5-BENCH-GUIDE.md](M5-BENCH-GUIDE.md) §2.

| Configuration field | Type | Default / entry policy | Sample value | Requirements |
| --- | --- | --- | --- | --- |
| `row_gpios` | Array of 4 GPIO integers | Installer supplied; pre-filled | `[5,6,7,9]` | Physical row order, all available (§6.2) and distinct. |
| `column_gpios` | Array of 3 GPIO integers | Installer supplied; pre-filled | `[21,20,10]` | Physical column order, distinct from row pins. |
| `backlight_gpio` | GPIO integer | Installer supplied; pre-filled | `8` | Distinct from all seven matrix pins. |
| `backlight_active_high` | Boolean | Installer supplied | `true` | Explicitly select `true` for active HIGH or `false` for active LOW, matching verified wiring. |

Interpret row/column indices using the fixed standard layout `123 / 456 / 789 / *0#`. State-machine timing, debounce and feedback semantics remain fixed v1 behavior (see §6.3 and [REQ-KEYPAD-ESP32.md](REQ-KEYPAD-ESP32.md)); they are not arbitrary site settings.

### 3.2. Actuator (ESP32-C3 Super Mini)

Role: `actuator` (fixed). The TX GPIO is the site's wiring (decided 2026-12-27) and is pre-filled in the setup form; confirm it before saving. The sample RF key illustrates a valid input type only; it is not a commissioned setting. RF carrier is provided by the 310 MHz OOK transmitter hardware; frequency is not a software configuration field.

| Configuration field | Type | Default / entry policy | Sample value | Requirements |
| --- | --- | --- | --- | --- |
| `tx_gpio` | GPIO integer | Installer supplied; pre-filled | `1` (separate actuator board) | One of 0, 1, 3, 4, 5, 7, 10: LOW when idle and not pulled or driven HIGH while the chip starts (§6.2). |
| `rf_key` | Secret unsigned 8-bit integer | Installer supplied | `165` (synthetic example only; UI may show `0xA5`) | 0–255; hex or decimal entry in UI, stored integer; never echo or include a working key in examples. |
| `bit_order` | Enum string | `msb_first` | `"msb_first"` | `msb_first` or `lsb_first`. |
| `repeat_count` | Positive integer | `5` | `5` | Total frame transmissions, not extra repeats. |
| `inter_frame_gap_us` | Nonnegative integer (µs) | `40000` | `40000` | Additional LOW gap between successive frames; none after last. |
| `preamble_high_us` | Positive integer (µs) | `5000` | `5000` | Preamble HIGH duration, once per sequence. |
| `preamble_low_us` | Positive integer (µs) | `5000` | `5000` | Preamble LOW duration. |
| `zero_high_us` | Positive integer (µs) | `600` | `600` | Logical zero HIGH duration. |
| `zero_low_us` | Positive integer (µs) | `3400` | `3400` | Logical zero LOW duration. |
| `one_high_us` | Positive integer (µs) | `2200` | `2200` | Logical one HIGH duration. |
| `one_low_us` | Positive integer (µs) | `1800` | `1800` | Logical one LOW duration. |
| `consumed_id_capacity` | Positive integer | `256` | `256` | Max unpruned consumed-ID entries kept in RAM; validate against available RAM and never silently evict unpruned IDs. |

Use unsigned integer microseconds and checked arithmetic. Require equal total bit durations for zero and one, and reject schedules that exceed the board implementation's tested timing/resource limits. Document those limits before hardware commissioning; do not accept arbitrary unbounded repeats or transmit durations. The limits are at most 20 frames and at most 1,500,000 µs per sequence: with both, every valid sequence fits into the pulse memory of the ESP32-C3 and its timing does not depend on software. Validate the entire configuration before enabling RF. Default bit slot: 4000 µs; total default schedule: 330000 µs (330 ms). These are derived values, not additional editable fields. The default waveform and physical verification requirements in [REQ-GATE-ACTUATOR.md](REQ-GATE-ACTUATOR.md) apply. No manual transmit/test/open control in the configuration web UI.

### 3.3. Keycode Validator (Raspberry Pi 5)

Role: `validator` (fixed).

| Configuration field / deployment setting | Type | Default / entry policy | Sample value | Requirements |
| --- | --- | --- | --- | --- |
| `data_dir` | Absolute filesystem path | Installer supplied | `"/var/lib/opengate/validator-main"` | Directory for durable block state, unique to the area/Validator identity, writable only by the service account. |
| Configuration file location | Path, CLI/deployment setting | Recommended: `/etc/opengate/validator.json` | `/etc/opengate/validator.json` | Override with `--config <path>`; not a JSON field. |

Do not accidentally use credentials persisted for one area in another area. Do not delete or copy credential data automatically when configuration changes. Credential geometry, inventory cadence and decision/command lifetime remain fixed protocol/behavior constants (§6.5). No hardcoded production code or remote synchronization endpoint.

### 3.4. Stub Code Manager (Raspberry Pi 5)

Role: `code_manager` (fixed). Only the applicable common application fields are required.

| Configuration field / deployment setting | Type | Default / entry policy | Sample value | Requirements |
| --- | --- | --- | --- | --- |
| Additional application JSON fields | None | Not applicable | None | V1 stub has no role-specific editable fields. |
| Configuration file location | Path, CLI/deployment setting | Recommended: `/etc/opengate/code-manager.json` | `/etc/opengate/code-manager.json` | Override with `--config <path>`; not a JSON field. |

The desired table is the immutable synthetic fixture described in [REQ-CODE-MANAGER.md](REQ-CODE-MANAGER.md); it is not an operator-entered credential list. No persistent credential database, remote endpoint, LoRa or dynamic updates in the v1 stub. See §6.6 for fixed stub behavior.

### 3.5. MQTT broker (Raspberry Pi 5)

The broker is Eclipse Mosquitto, configured separately from OpenGate application JSON. The complete configuration and system service setup are in [REQ-MQTT-BROKER.md](REQ-MQTT-BROKER.md); this table summarizes them. This is the deployment baseline in [IMPLEMENTATION-PLAN.md](IMPLEMENTATION-PLAN.md) §2 and [HOA_Gate_Architecture.md](HOA_Gate_Architecture.md) §7. These are logical broker settings, not invented application schema keys or a complete native Mosquitto configuration file.

| Broker setting | Default / entry policy | Sample value | Requirements |
| --- | --- | --- | --- |
| MQTT protocol | MQTT 3.1.1 | MQTT 3.1.1 | Agreed v1 protocol for all clients. |
| Listener TCP port | `1883` | `1883` | Private dedicated system network only; coordinate with clients. |
| Listener address/interface | `0.0.0.0` | `0.0.0.0` | All IPv4 addresses of the Pi, also after a change; reachable from commissioned nodes and local Pi services. No public or guest network exposure: see the listener's note in [REQ-MQTT-BROKER.md](REQ-MQTT-BROKER.md) §4. |
| Anonymous access | Disabled | Disabled | Require authenticated node accounts. |
| User/password file | Installer supplies the site password | `/etc/mosquitto/passwd` (account `opengate`) | One shared site account; created with `mosquitto_passwd`; readable only by the broker service account; outside version control. |
| ACL file | None | None | No per-node topic separation in v1; trusted private network ([REQ-MQTT-BROKER.md](REQ-MQTT-BROKER.md) §2). |
| Retained status/inventory persistence | Enabled | Enabled | Preserve retained state across normal broker restarts; use persistent broker state directory. |
| Persistence directory/file | `/var/lib/mosquitto/`, `autosave_interval 60` | `/var/lib/mosquitto/` / `mosquitto.db` | Writable by broker service only; saved every 60 s and on clean shutdown. |
| MQTT maximum packet size | `max_packet_size 4096` | `4096` bytes | Largest message (compact inventory) is about 3,645 bytes as a packet; larger packets disconnect the sender ([REQ-MQTT-BROKER.md](REQ-MQTT-BROKER.md) §5). |
| Transport security | No TLS in v1 | Plain TCP 1883 | Trusted private LAN only; not planned for v1 ([REQ-MQTT-BROKER.md](REQ-MQTT-BROKER.md) §6). |
| Service startup/restart | systemd system service, enabled at boot, `Restart=always` | `mosquitto.service` | Runs independently of the OpenGate services, which start after it and reconnect on their own ([REQ-MQTT-BROKER.md](REQ-MQTT-BROKER.md) §3). |
| Operational session behavior | Clean/nonpersistent | Clean Session = 1 | Client-level constraint; no offline replay of commands/events/feedback. Retain only designated topics (see §6.1). |

The broker does not have a gate `area`, OpenGate `role`, `client_id`, or per-application JSON file; nodes are distinguished by `client_id`; all share one site login. Reference config examples must contain no actual passwords. [REQ-MQTT-BROKER.md](REQ-MQTT-BROKER.md) is the complete broker specification; M1 installs and tests it.

### 3.6. Stub Logger (Raspberry Pi 5)

Role: `logger` (fixed). Inherits the common application fields and Pi OS settings. See [REQ-ARCHIVE-NODE.md](REQ-ARCHIVE-NODE.md) for subscription validation, site enrichment, diagnostic contract and append behavior.

| Configuration field / deployment setting | Type | Default / entry policy | Sample value | Requirements |
| --- | --- | --- | --- | --- |
| `site` | String | Installer supplied | `"hoa-demo"` | 1–128 printable UTF-8 bytes, no control characters; installation identifier distinct from gate area. Inject only when missing in received JSON. |
| `log_topics` | Array of strings | Installer supplied | `["hoa/gate/main/audit/keycode","hoa/gate/main/actuator/cmd/open","hoa/gate/main/actuator/result","hoa/gate/main/log/+"]` | Nonempty list of unique valid MQTT filters scoped to configured area. Exclude credential inputs, `auth/#` and any filter matching those topics. |
| `log_file` | Absolute filesystem path | Installer supplied | `"/var/log/opengate/main.jsonl"` | One writer, append-only complete records, access restricted to service account/administrators. |
| Configuration file location | Path, CLI/deployment setting | Recommended: `/etc/opengate/logger.json` | `/etc/opengate/logger.json` | Override with `--config <path>`; not a JSON field. |

The JSON Lines format is fixed; no automatic rotation, remote upload or retention settings are required in the stub. Other nodes require no additional configuration to publish their own diagnostic objects on `hoa/gate/<area>/log/<node_id>`.

### 3.7. Future full Code Manager (Heltec ESP32-S3 + SX1262)

Role: `code_manager` (fixed). Future MCU project inherits common ESP32 parameters in §2.1–2.2 as applicable. No v1 defaults or configuration field names have been agreed for upstream credential source endpoints/identity, remote index/hash options, LoRa frequency/channel/modulation, addressing, retry, power or time distribution. These are deferred to the future manager and offline-time specifications; do not invent operational defaults or ask the v1 stub to implement them.

## 4. Raspberry Pi configuration and deployment

Each v1 application service reads a UTF-8 JSON configuration file at startup. Recommended installed paths: `/etc/opengate/validator.json`, `/etc/opengate/code-manager.json`, and `/etc/opengate/logger.json`; support a `--config <path>` override for development/test and multiple deployments. Use the same applicable field names/types/defaults as §2–3. Wi-Fi association, hostname/mDNS and NTP are **OS-managed** on the Pi (including SSID/password if it uses Wi-Fi); do not duplicate those secrets in each app file. The three Pi applications do not require ESP32 web/OTA/setup-AP fields. The MQTT broker is configured in its own native broker configuration, password and ACL files.

Illustrative Validator config (non-working placeholder credentials; replace before use):

```json
{
  "schema_version": 1,
  "role": "validator",
  "area": "main",
  "node_id": "validator-main",
  "client_id": "main-validator-main",
  "mqtt_brokers": [{"host": "127.0.0.1", "port": 1883}],
  "mqtt_username": "opengate",
  "mqtt_password": "REPLACE_MQTT_PASSWORD",
  "data_dir": "/var/lib/opengate/validator-main"
}
```

Provide sample files with placeholders only, including the sample values for each applicable field in §§2–3, documented setup instructions, and startup diagnostics identifying invalid field names without logging values of secrets. Installed secret-bearing files must be outside version control and readable only by the service account and authorized administrators (e.g., mode 0600 owned by the service user). Use independent service users and systemd units; configuration changes take effect on restart, not partial live reload. Reject missing/invalid files and do not process events or issue commands until valid configuration and the node's readiness requirements are satisfied. The Pi service starts again after a restart with its persistent state intact, when that role has persistent state. All Pi application services must tolerate startup before the broker and reconnect without manual intervention.

## 5. Verification

* Round-trip the same applicable field values across the file parser and ESP32 configuration logic; test required fields, wrong types, invalid names, duplicate candidates, invalid ports/pins, malformed JSON, unsupported revisions, secrets and default RF timings.
* Test Pi startup with a missing/corrupt/invalid configuration, correct file, override path, broker initially unavailable and service restart with persisted Validator data. Verify isolated data directories and no credential leakage from logs/examples.
* Test config persistence and rejection of invalid updates without modifying the previous valid configuration. Verify that a configuration save/reboot cannot enable a previously invalid configuration, and that ESP32 nodes write flash only when configuration is saved.
* Verify every applicable editable setting and its sample format/help text appear in the ESP32 Configuration tab; verify required sample placeholders do not become operational values without installer input, and and exercise both normal and recovery workflows under [REQ-ESP32-COMMON.md](REQ-ESP32-COMMON.md).

## 6. Fixed operating values (reference, not editable settings)

These values are collected from the current behavior/wire requirements for implementers and operators. They are not additional JSON fields or web inputs. Changes require revising the corresponding requirements and associated tests. Defaults for adjustable RF parameters are already listed in §3.2 and are not repeated as independently adjustable fields.

### 6.1. Common protocol and deployment

| Parameter / invariant | Specified value | Source |
| --- | --- | --- |
| MQTT topic namespace | `hoa/gate/<area>/...` | Architecture §4 |
| MQTT protocol | 3.1.1 in v1 | Implementation plan §2 |
| Operational message QoS | 1 where specified for event, feedback, block, inventory, open, result, audit and diagnostics | Node MQTT contracts |
| Retained messages | Designated state/status/inventory; never retain keypad events/feedback, code block updates, open commands, results, audit decisions or diagnostic records | Architecture §4 and node specs |
| Operational sessions | Clean/nonpersistent; no queued operational commands across disconnect | Actuator §4, Keypad §5, Validator §4–5 |
| Wall-clock timestamp | Nonnegative safe integer (maximum 9007199254740991), UTC Unix epoch milliseconds (not uptime) | Architecture §4; Actuator §4 |
| Maximum permitted future clock skew for events/commands/feedback | 1000 ms inclusive | Validator §4, Actuator §4, Keypad §3.3 |
| Maximum open-command lifetime | 5000 ms from original issuance; equality at expiry is too late | Actuator §4; Validator §4 |
| Max event/command/source-event ID length | 128 UTF-8 bytes where specified | Keypad §5; Actuator §4 |
| Max command producer ID length | 64 UTF-8 bytes | Actuator §4 |
| Max reason string length | 128 UTF-8 bytes; Validator feedback/audit reasons are free-form diagnostics | Keypad §5; Actuator §4; Validator §5 |
| Unknown JSON members in MQTT messages | Permitted and ignored by receivers (useful for future tracing); duplicate member names are malformed. Required members keep their specified types. Does not apply to configuration files, which reject unknown keys (§2). | All node MQTT contracts |
| Wall clock | Assumed synchronized in v1. Pi/host: always valid (OS-managed NTP). ESP32-C3/S3 (built-in RTC without battery, plus NTP; LoRa later): not ready while earlier than the build date of the running firmware, valid from then on | Implementation plan §2.2; ESP32 common §6 |
| MQTT maximum packet size | 4096 bytes; maximum compact inventory 3,479 bytes (about 3,645 as a packet) | Broker §5; Validator §3.3 |
| ESP32 flash use | Configuration only; all runtime state and logs in RAM | ESP32 common §7 |
| Diagnostic topic | `hoa/gate/<area>/log/<node_id>`; non-retained JSON, own topic only | Logger §5 |
| Logger output | UTF-8 JSON Lines, add top-level `site` only if absent | Logger §4 |
| Node status payload | `online` on connect / retained LWT `offline` | Architecture §4 and node specs |
| Topology | One authoritative manager, one decision-producing Validator and one physical Actuator per area; multiple keypads permitted | Implementation plan §1 |

### 6.2. Common ESP32 bootstrap and operational defaults

| Parameter / behavior | Specified value |
| --- | --- |
| Setup/recovery AP SSID | Generated: `OpenGate-<MAC>`, station MAC address as 12 uppercase hexadecimal digits |
| Setup/recovery AP password | Shared default `12345678` until changed through `setup_ap_password`; reset to the default by the USB/serial recovery command |
| Setup IP / network | `192.168.1.1`, DHCP on `192.168.1.0/24` |
| Local HTTP port | `80`; direct HTTP under trusted-network v1 assumption |
| Wi-Fi recovery threshold | 120 s continuously unable to obtain station IP |
| Wi-Fi AP selection | Matching APs ranked by strongest RSSI; candidate order breaks ties |
| Wi-Fi roaming re-scan interval | 120 s while associated, only when operationally idle |
| Wi-Fi roaming switch threshold | Candidate AP at least 10 dB stronger than the current AP; switch only when operationally idle |
| MQTT broker selection | Configured candidate order with nonblocking backoff; names looked up for every attempt, `.local` by mDNS, IPv4 only. A name that is not found counts as a failed attempt after about 7 s |
| Configuration landing tab | Overview; Wi-Fi Scan and Configuration also available |
| Active mode after successful configuration | Station mode; setup AP normally off |
| Configuration activation | Atomic save, then reboot; runtime state is not preserved |
| Setup/recovery mode | No operational event/command processing or OTA; RF LOW |
| Normal OTA | Password-protected; don't start during active RF; no resuming commands on reset |
| Time | Synchronized NTP in v1, repeated every hour; time-dependent operation inhibited while the clock is earlier than 00:00 UTC of the firmware's build day |
| Station IP assignment | DHCP; DHCP host name `opengate-<device ID>` |
| Wi-Fi connection attempt / scan limit | 15 s each; 2 s for an old connection to end |
| Wi-Fi backoff between rounds | 1 s doubling to 30 s; with the recovery AP on, 30 s to 60 s, and postponed while someone used the recovery page in the last 2 min |
| Wi-Fi driver re-initialization | After every failed round without the recovery AP; after every fifth with it |
| Recovery AP shutdown | Online only when confirmed off; repeated after 1, 2 and 4 s, then a radio restart after another 8 s |
| Address lost while associated | 15 s for DHCP, then a new connection round |
| mDNS registration retry | Every 30 s while online and idle, until it succeeds |
| Unreadable stored configuration | Out of service with the radio off; read again after 1 s, doubling to 30 s |
| Main-loop watchdog | 10 s, then restart |
| HTTP limits | Request body 8192 bytes; 3 s without data or 5 s in total for a body; 5 connections |
| Web login | 4 sessions, each ending after 30 min without use; after 5 wrong passwords in a row, 30 s pause |
| Stored configuration size | 5500 bytes as compact JSON; two copies with checksum, written alternately |
| OTA transport | ArduinoOTA protocol (espota), port 3232, firmware image only; at most 10 min per update |
| OTA trial | 30 s of main loop before a new firmware is confirmed; the previous one returns otherwise |
| Flash partition table | `min_spiffs.csv`: two application slots of 1,966,080 bytes |
| Board profile: accepted GPIOs | 0–10, 20 and 21 (18 and 19 are USB). For `tx_gpio` only 0, 1, 3, 4, 5, 7 and 10: 2, 8 and 9 select how the chip starts, 6 has a pull-up at reset, 20 and 21 are the loader's serial port |
| RF sequence limits | At most 20 frames, 1,500,000 µs in total, 1024 remembered command IDs |
| RF supervision | Fault when a sequence ends more than 1 ms early, takes 100 ms longer than scheduled, or is not over by then |

Source: [REQ-ESP32-COMMON.md](REQ-ESP32-COMMON.md) §§2–6. The timeouts, backoff, watchdog, HTTP, login, storage and OTA values were chosen in M4; the project owner reported on 2026-12-23 that the M4 tests work on real hardware. The board profile and the RF values were chosen in M5 from the ESP32-C3 data sheet and driver source; the project owner reported on 2026-12-30 that the tests of the [M5 bench guide](M5-BENCH-GUIDE.md) work, without measured values.

### 6.3. Keypad fixed input and feedback parameters

| Parameter | Specified v1 value |
| --- | --- |
| Matrix and layout | 4 rows × 3 columns; `123 / 456 / 789 / *0#` |
| Maximum scan interval per key | 10 ms (the firmware scans every 8 ms) |
| Debounce, press and release | 30 ms stable samples |
| Valid code length | 4–6 ASCII digits, leading zeroes significant |
| Manual/automatic submission | `#` after 4/5 digits; auto-submit upon sixth digit |
| Inactivity timeout | 15000 ms |
| Pending feedback deadline | 2000 ms; equality is too late |
| Maximum feedback timestamp age | Strictly less than 2000 ms, with future skew tolerance in §6.1 |
| Registered key pulse | 50 ms OFF, then steady ON |
| Accepted pattern | 5 × (250 ms OFF + 250 ms ON), 2500 ms total |
| Rejected pattern | 3 × (100 ms OFF + 100 ms ON), 600 ms total |
| Backlight idle | Logical ON (physical polarity configured in §3.1); OFF while the keypad is out of service (setup, recovery, update) |
| Pending submissions | At most one |
| Post-auto-submit trailing `#` | Ignored while awaiting/displaying result; other keys trigger rejection rather than a second submission |

Source: [REQ-KEYPAD-ESP32.md](REQ-KEYPAD-ESP32.md) §§2–5.

### 6.4. Actuator fixed parameters

| Parameter | Specified v1 value |
| --- | --- |
| RF transmitter hardware | 310 MHz OOK; fixed 8-bit frame |
| RF preamble | Once per full sequence |
| Concurrent transmissions | One maximum; no busy queue |
| RF idle/boot/reset | LOW |
| Freshness | 5000 ms maximum command lifetime; 1000 ms permitted future skew; record original ID (in RAM) before RF; reject `issued_at < boot_utc + 1000`; valid synchronized UTC required, no additional fixed startup holdoff |
| Consumed-ID retention (RAM) | Until at least `expires_at + 60000 ms` (60-second grace), prune only with a valid clock |
| Consumed-ID store initial state | Empty at every boot; preserved across Wi-Fi/MQTT reconnects and roaming within the same boot; never written to flash |
| `actuator/state` values | `idle`, `transmitting`, `not_ready`, `fault`; retained JSON object (Actuator §4.4) |

Source: [REQ-GATE-ACTUATOR.md](REQ-GATE-ACTUATOR.md) §§2–4. See §3.2 for mutable timing and capacity defaults.

### 6.5. Validator fixed parameters

| Parameter | Specified v1 value |
| --- | --- |
| Logical block count | 50 (indices 0–49) |
| Block size | 200 raw bytes |
| Entries per block | 50 unsigned 32-bit packed entries in big-endian order |
| Table capacity | 2500 slots; 10000 raw block bytes |
| Empty block | 200 zero bytes |
| Wire block encoding | Standard padded Base64, 268 characters |
| Block integrity checksum | CRC-32/ISO-HDLC |
| Reported block digest | Full SHA-256 over raw block bytes |
| Inventory count | Exactly 50 digests, index order |
| Periodic inventory interval | 30 min (1800000 ms) |
| Post-install inventory window | Within 5000 ms of the first actual change since last report; coalesce updates |
| Inventory on connection | After subscription and local recovery; restart periodic interval |
| Event admission / keypad command expiry | Strictly before originating event timestamp + 5000 ms; 1000 ms future-skew tolerance |
| Unavailable/corrupt block | Treat as empty; report previously provisioned corrupt/unreadable block as fault |
| Duplicate code entries | First match wins: lowest block index, then lowest slot |

Source: [REQ-KEYCODE-VALIDATOR.md](REQ-KEYCODE-VALIDATOR.md) §§2–4.

### 6.6. Stub Code Manager fixed parameters

| Parameter | Specified v1 value |
| --- | --- |
| Desired data | 50 logical blocks: synthetic fixture entries in Block 0, all other slots/blocks zero |
| Credential source revision | `stub-v0.1` |
| Block encoding/checks | Same as Validator (§6.5) |
| Initial/reconnect push | Desired Block 0 once after subscription |
| Mismatch repair | Complete replacement per differing index, including empty blocks |
| Independent reconciliation polling timer | None; respond to Validator inventory on connect/change/periodic report |

Source: [REQ-CODE-MANAGER.md](REQ-CODE-MANAGER.md) §§2–4. The synthetic fixture is development/test data, not production access credentials.

## 7. Values not yet specified

The following are implementation/deployment decisions or intentionally deferred parameters, not optional new runtime configuration keys. The coding agent must not silently treat guesses as site defaults. Where relevant, document tested values in the applicable requirements/implementation plan before hardware commissioning; make any future operator-facing additions explicit in this schema.

| Item | Applies to | Current status |
| --- | --- | --- |
| MQTT keepalive, connection timeout and reconnect/backoff bounds | ESP32 and Pi applications | Nonblocking reconnect required; exact values not specified. |
| Time-service settings on the Pi; LoRa and offline clock policy | Pi 5; ESP32 later | Managed by the operating system on the Pi. LoRa/extended offline clock policy deferred. ESP32 interval: §6.2. |
| Confirmation of the board profile and RF limits | ESP32-C3 boards | Values in §6.2 and §3.2; the setup form is pre-filled with the site's GPIOs. Bench tests reported as working on 2026-12-30; measured values, and the backlight on GPIO 4, still to be recorded in the [M5 bench guide](M5-BENCH-GUIDE.md). |
| Mosquitto version packaged for the Pi's OS | Pi 5 | Configuration checked on Mosquitto 2.0.18; confirm on the Pi in M1 ([REQ-MQTT-BROKER.md](REQ-MQTT-BROKER.md)). |
| OpenGate Pi service unit names, restart delay, log levels/rotation | Pi 5 | Implementation/deployment settings; no exact defaults defined yet (broker service settings are in [REQ-MQTT-BROKER.md](REQ-MQTT-BROKER.md) §3). |
| Periodic node heartbeat interval (if used beyond connect/LWT) | Application nodes | No exact interval defined in current architecture. |
| Remote source parameters, remote hash/index, LoRa RF and timing parameters | Future Heltec Code Manager | Explicitly deferred; see §3.7. |

