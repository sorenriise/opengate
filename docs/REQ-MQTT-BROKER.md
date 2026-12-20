# REQ-MQTT-BROKER.md — MQTT Broker Configuration (v0.1)

## 1. Purpose and scope

This document specifies the v1 Eclipse Mosquitto broker on the Raspberry Pi 5: listeners, authentication, the per-node access rules (ACL matrix), persistence, packet size and the transport security choice. It completes the broker baseline in [IMPLEMENTATION-PLAN.md](IMPLEMENTATION-PLAN.md) §2 and [REQ-NODE-CONFIGURATION.md](REQ-NODE-CONFIGURATION.md) §3.5. The broker is off-the-shelf software configured by files; it holds no OpenGate application logic. Topic and payload contracts remain defined by the node specifications.

The sample files below use the illustrative `main` area and node IDs from [REQ-NODE-CONFIGURATION.md](REQ-NODE-CONFIGURATION.md). They were checked against Mosquitto 2.0.18 on Linux; confirm the same behavior with the Mosquitto version packaged for the Pi's Raspberry Pi OS during M1.

## 2. Identity convention

* Each application node has its own broker account. **The broker username must equal the node's configured `node_id`** (`mqtt_username` = `node_id`). This lets one ACL `pattern` rule using `%u` grant every node its own status and diagnostic topics.
* Because usernames are broker-wide, a `node_id` must be unique across the whole broker, not just within its area. V1 uses one area per broker, so this matches the existing rule.
* `client_id` stays a separate, broker-unique value as in Node Configuration §2.1. ACL rules use `%u` (username), never `%c` (client ID).
* No anonymous access. No shared accounts between nodes. No superuser account is used by any application node.

## 3. Broker configuration

Install the following as the complete broker configuration (replace the distribution's default `/etc/mosquitto/mosquitto.conf`, keeping a backup). Adjust the LAN address to the Pi's actual private address.

```conf
# /etc/mosquitto/mosquitto.conf — OpenGate v1
per_listener_settings false

# Private system LAN and loopback for the Pi-local services. MQTT 3.1.1 clients.
listener 1883 192.168.50.10
listener 1883 127.0.0.1

# Authentication and authorization
allow_anonymous false
password_file /etc/mosquitto/passwd
acl_file /etc/mosquitto/acl

# Retained status/inventory/state survive broker restarts
persistence true
persistence_location /var/lib/mosquitto/
autosave_interval 60
retain_available true

# Largest accepted MQTT packet (bytes). Inventory JSON is at most ~3.5 KB.
max_packet_size 16384

log_dest syslog
log_type error
log_type warning
log_type notice
```

| Setting | Value | Reason |
| --- | --- | --- |
| Listeners | TCP 1883 on the private LAN address and on `127.0.0.1` | ESP32 nodes connect over the LAN; Pi services may use loopback. Never bind to a public or guest interface. |
| `allow_anonymous` | `false` | Every client authenticates. Anonymous connections are refused. |
| `password_file` | `/etc/mosquitto/passwd` | Hashed per-node passwords created with `mosquitto_passwd`. |
| `acl_file` | `/etc/mosquitto/acl` | §4. With an ACL file loaded, anything not explicitly granted is denied. |
| `persistence` | `true`, saved every 60 s and on clean shutdown | Keeps retained status, inventory and actuator state across restarts. A crash may lose up to 60 s of retained changes; nodes republish status and inventory on reconnect, so this is acceptable. |
| `max_packet_size` | `16384` | Above the 4096-byte inventory minimum plus overhead. Larger packets cause the broker to disconnect the sender. |
| Sessions | Clients use clean sessions | The broker keeps no queued messages for disconnected clients. Offline queueing is forbidden by the node specs, so no `persistent_client_expiration` tuning is needed. |
| Retained messages | Enabled | Only status, inventory and actuator state are published retained; the broker does not enforce this, the node specs do. |

**File ownership:** `passwd` and `acl` contain account data. Make them readable only by the broker's service account (e.g. owner `mosquitto`, mode `0600`) and keep them out of version control. The repository holds placeholder examples only (`projects/mqtt-broker/mosquitto.conf.example`, `acl.example`). `/var/lib/mosquitto/` is writable by the broker only.

**Accounts:** create one account per node, for example `mosquitto_passwd /etc/mosquitto/passwd keypad-main`. Use a distinct random password for each and enter the same value in that node's `mqtt_password`.

## 4. Access rules (ACL matrix)

`<area>` below is the configured area, written literally in the ACL file. `<id>` is the node's own `node_id` (= username).

| Role | Publish (write) | Subscribe (read) |
| --- | --- | --- |
| Every node (pattern) | `hoa/gate/<area>/<id>/status`, `hoa/gate/<area>/log/<id>` | — |
| Keypad | `.../keypad/event` | `.../keypad/feedback` |
| Validator | `.../keypad/feedback`, `.../actuator/cmd/open`, `.../audit/keycode`, `.../auth/codes/inventory/<id>` | `.../keypad/event`, `.../auth/codes/block` |
| Code Manager | `.../auth/codes/block` | `.../auth/codes/inventory/+` |
| Actuator | `.../actuator/state`, `.../actuator/result` | `.../actuator/cmd/open` |
| Logger | — | exactly the filters in its `log_topics` (never `auth/#` or raw input events; see [REQ-ARCHIVE-NODE.md](REQ-ARCHIVE-NODE.md) §3) |

The pattern rules also give the Logger write access to its own `log/<id>` topic; it does not use it ([REQ-ARCHIVE-NODE.md](REQ-ARCHIVE-NODE.md) §5). The inventory write rule is per Validator user, not a pattern, so no other role can publish an inventory under its own name. Commands, feedback, credential blocks and inventories are granted only to the roles above.

Sample `/etc/mosquitto/acl` for area `main`:

```conf
# Every node: own status and own diagnostics (username == node_id)
pattern write hoa/gate/main/%u/status
pattern write hoa/gate/main/log/%u

user keypad-main
topic write hoa/gate/main/keypad/event
topic read hoa/gate/main/keypad/feedback

user validator-main
topic read hoa/gate/main/keypad/event
topic read hoa/gate/main/auth/codes/block
topic write hoa/gate/main/auth/codes/inventory/validator-main
topic write hoa/gate/main/keypad/feedback
topic write hoa/gate/main/actuator/cmd/open
topic write hoa/gate/main/audit/keycode

user code-manager-main
topic write hoa/gate/main/auth/codes/block
topic read hoa/gate/main/auth/codes/inventory/+

user actuator-main
topic read hoa/gate/main/actuator/cmd/open
topic write hoa/gate/main/actuator/state
topic write hoa/gate/main/actuator/result

user logger-main
topic read hoa/gate/main/audit/keycode
topic read hoa/gate/main/actuator/cmd/open
topic read hoa/gate/main/actuator/result
topic read hoa/gate/main/log/+
```

Add a `user` block for each additional keypad with the keypad rules. Keep the logger's `topic read` lines identical to its configured `log_topics`; configuration cannot widen broker permissions. A second area on the same broker needs its own `pattern` lines and user blocks with that area written literally.

Mosquitto silently drops a publish the ACL denies (the publisher is not disconnected) and delivers nothing from a denied subscription. Tests therefore check what a permitted reader receives, not the publisher's return code.

## 5. Transport security (TLS)

V1 uses **plain MQTT over TCP port 1883 without TLS**. This follows the v1 trust boundary in [HOA_Gate_Architecture.md](HOA_Gate_Architecture.md) §3: a closed, dedicated system LAN with commissioned nodes only. Broker passwords and messages cross that LAN unencrypted; anyone with access to it can observe them. Do not expose the listener to public or guest networks.

TLS is deferred. A later version may add a TLS listener on port 8883 with a site CA, and switch clients to TLS (`espMqttClientSecure` on ESP32, libmosquitto TLS on the Pi). That change does not alter topics, payloads or ACLs.

## 6. Tests

M1 broker tests run against an isolated broker using this configuration with test accounts and a temporary persistence directory. Verify at least:

* anonymous connection refused; wrong password refused;
* each role's allowed publications delivered and every other publication dropped (e.g. keypad to `cmd/open`, logger to `cmd/open`, actuator to `auth/codes/block`, keypad to another node's status or log topic, any user to another area);
* a Validator cannot publish another Validator's inventory; the manager reads retained inventories at subscribe;
* the logger receives its configured topics and nothing from `keypad/event` or `auth/#`;
* a 5000-byte inventory is accepted; a packet above 16384 bytes disconnects the sender;
* retained status and inventory survive a broker restart.
