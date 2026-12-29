# REQ-MQTT-BROKER.md — MQTT Broker Configuration (v0.4)

## 1. Purpose and scope

This document specifies the v1 Eclipse Mosquitto broker on the Raspberry Pi 5: how it runs as a system service, listeners, login, persistence, packet size and the transport security choice. It completes the broker baseline in [IMPLEMENTATION-PLAN.md](IMPLEMENTATION-PLAN.md) §2 and [REQ-NODE-CONFIGURATION.md](REQ-NODE-CONFIGURATION.md) §3.5. The broker is off-the-shelf software configured by files; it holds no OpenGate application logic. Topic and payload contracts remain defined by the node specifications.

The sample configuration was checked against Mosquitto 2.0.18 on Linux; confirm the same behavior with the Mosquitto version packaged for the Pi's Raspberry Pi OS during M1.

## 2. Trust model and login

The system network is a private, dedicated Wi-Fi/LAN with only commissioned nodes ([HOA_Gate_Architecture.md](HOA_Gate_Architecture.md) §3). Within it, all nodes are trusted. Therefore v1 uses:

* **One shared site login.** Every node connects with the same broker username and password (`mqtt_username` / `mqtt_password` in [REQ-NODE-CONFIGURATION.md](REQ-NODE-CONFIGURATION.md) §2.1). Anonymous connections are refused, so a stray device on the LAN cannot connect by accident.
* **No per-node or per-role topic separation at the broker.** There is no ACL file. Each node publishes and subscribes only to the topics its node specification defines; that is an implementation rule of each node, not something the broker enforces. A misbehaving or compromised node could publish to any topic; this is outside the v1 threat model.
* `client_id` stays unique per node across the broker, so the broker can tell connections apart and deliver each node's last will.

The Logger's exclusion of credential topics and raw keypad input remains enforced by the Logger's own configuration validation ([REQ-ARCHIVE-NODE.md](REQ-ARCHIVE-NODE.md) §3).

## 3. System service

Run Mosquitto as a systemd system service on the Pi:

* Install it from the Raspberry Pi OS packages: `sudo apt install mosquitto mosquitto-clients`. The package provides `mosquitto.service`, which runs the broker as the unprivileged `mosquitto` user with `/etc/mosquitto/mosquitto.conf`.
* Enable it at boot and start it: `sudo systemctl enable --now mosquitto`.
* Restart it automatically after any exit, with a short delay, using a drop-in `/etc/systemd/system/mosquitto.service.d/opengate.conf`:

  ```ini
  [Service]
  Restart=always
  RestartSec=2
  ```

  Then run `sudo systemctl daemon-reload && sudo systemctl restart mosquitto`.
* The OpenGate Pi services (Validator, Code Manager, Logger) are separate systemd units with `After=mosquitto.service network-online.target` and `Wants=mosquitto.service`. Use `Wants`, not `Requires`, so they keep running and reconnect by themselves when the broker restarts.
* Check status with `systemctl status mosquitto` and logs with `journalctl -u mosquitto`.

**Name instead of a fixed address.** The Pi's LAN address may be assigned by DHCP and may change. The ESP32 nodes find the broker by the Pi's mDNS name, `<host name>.local`, for example `opengate-pi5.local`; the services on the Pi use `127.0.0.1` or `localhost`. Avahi (`avahi-daemon`, part of Raspberry Pi OS) answers for the name. The host name must be unique in the network: on a conflict Avahi calls the Pi `<host name>-2.local`, and the nodes would find the other device. Multicast must reach the Pi from the nodes: the same subnet, and no client isolation in the access point. Where that is impossible, a node's `mqtt_brokers` can hold a fixed address instead of or after the name.

## 4. Broker configuration

Install the following as the complete broker configuration (replace the distribution's default `/etc/mosquitto/mosquitto.conf`, keeping a backup). It needs no change for a site.

```conf
# /etc/mosquitto/mosquitto.conf — OpenGate v1
per_listener_settings false

# Every IPv4 address the Pi has now or gets later (see below). MQTT 3.1.1 clients.
listener 1883 0.0.0.0

# One shared site login; no anonymous clients; no ACL file (see §2)
allow_anonymous false
password_file /etc/mosquitto/passwd

# Retained status/inventory/state survive broker restarts
persistence true
persistence_location /var/lib/mosquitto/
autosave_interval 60
retain_available true

# Largest accepted MQTT packet in bytes (see §5)
max_packet_size 4096

log_dest syslog
log_type error
log_type warning
log_type notice
```

| Setting | Value | Reason |
| --- | --- | --- |
| Listener | TCP 1883 on `0.0.0.0`: all IPv4 addresses of the Pi, loopback included | A listener bound to one address stops being reachable when the address changes, and Mosquitto's `bind_interface` looks up the address only at the start. The broker is therefore reachable from every network the Pi is in, still only with the login. Do not connect the Pi to a public or guest network. If it must be, block port 1883 there with a firewall, or give the Pi a fixed LAN address and use two listeners, one on that address and one on `127.0.0.1`. |
| `allow_anonymous` | `false` | Every client logs in with the shared site account. |
| `password_file` | `/etc/mosquitto/passwd` | One account, created with `sudo mosquitto_passwd -c /etc/mosquitto/passwd opengate`. |
| ACL file | None | No topic separation in v1 (§2). |
| `persistence` | `true`, saved every 60 s and on clean shutdown | Keeps retained status, inventory and actuator state across restarts. A crash may lose up to 60 s of retained changes; nodes republish status and inventory on reconnect, so this is acceptable. |
| `max_packet_size` | `4096` | §5. Larger packets cause the broker to disconnect the sender. |
| Sessions | Clients use clean sessions | The broker keeps no queued messages for disconnected clients. Offline queueing is forbidden by the node specs, including the client library outbox. Both MQTT adapters must discard old-generation pending messages as defined in Implementation Plan §2. |
| Retained messages | Enabled | Only status, inventory and actuator state are published retained; the node specs, not the broker, enforce this. |

**File ownership:** `/etc/mosquitto/passwd` holds the hashed site password. Make it readable only by the broker's service account (e.g. owner `mosquitto`, mode `0600`) and keep it out of version control. The repository holds a placeholder example only (`projects/mqtt-broker/mosquitto.conf.example`). `/var/lib/mosquitto/` is writable by the broker only.

## 5. Maximum packet size

`max_packet_size` limits the whole MQTT packet (fixed header, topic, packet ID and payload). V1 uses **4096 bytes**.

The largest v1 message is the Validator inventory. With the maximum field sizes (64-character area, 64-character Validator ID, largest safe-integer timestamp, 50 digests), compact JSON is 3,479 bytes and the complete QoS 1 PUBLISH packet is about 3,645 bytes, about 450 bytes under the limit. Publishers serialize JSON compactly (no indentation or insignificant whitespace). All other v1 messages (credential block about 500 bytes, commands, feedback, results, audit and diagnostics) are well below 1 KB. A diagnostic's optional `details` must stay small enough that the packet fits.

The ESP32 nodes only receive keypad feedback and open commands, both under 1 KB.

Checked against Mosquitto 2.0.18 with `max_packet_size 4096`: a maximum-size compact inventory on a maximum-length topic was accepted and delivered.

## 6. Transport security (TLS)

V1 uses **plain MQTT over TCP port 1883 without TLS** between nodes and the broker. This follows the v1 trust boundary: a closed, dedicated private system Wi-Fi/LAN (WPA2/WPA3) with commissioned nodes only. The shared login and messages cross that network unencrypted; anyone with access to it can observe them. Do not expose the listener to public or guest networks.

TLS is not planned for v1. A later version could add a TLS listener on port 8883 without changing topics or payloads.

## 7. Tests

M1 broker tests run against an isolated broker using this configuration with a test password and a temporary persistence directory. Verify at least:

* anonymous connection refused; wrong password refused; the shared account can publish and subscribe on the v1 topics;
* a maximum-size compact inventory on a maximum-length topic is accepted; a packet above 4096 bytes disconnects the sender;
* retained status and inventory survive a broker restart;
* on the Pi: after a change of the Pi's address a node finds the broker by the Pi's name, without a restart of the broker;
* on the Pi: the service starts at boot, restarts after being killed, and the OpenGate services reconnect after a broker restart;
* with the shared adapter integration harness, disconnect a producer before PUBACK and confirm its unacknowledged operational publication is not transmitted on the new connection; reject a publish while disconnected, discard any previous-generation incoming application work, then verify normal fresh traffic after re-subscription.
