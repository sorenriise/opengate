# MQTT broker (Mosquitto)

OpenGate uses one Eclipse Mosquitto broker on the Pi 5. The requirements are in
[docs/REQ-MQTT-BROKER.md](../../docs/REQ-MQTT-BROKER.md). `install.sh` installs and
configures it together with the services; the guide is
[docs/INSTALL-PI5.md](../../docs/INSTALL-PI5.md), also for changing the password,
the Pi's name and a Pi in two networks. This directory holds the reference
configuration. Nothing here contains a password.

| File | Purpose |
|---|---|
| `mosquitto.conf.example` | Complete `/etc/mosquitto/mosquitto.conf` for a site. Also the source of the isolated test broker's configuration. |
| `../../config/systemd/mosquitto.service.d/opengate.conf` | systemd drop-in: restart the broker after any exit. |
| `../../scripts/test-broker.sh` | Starts and stops an isolated broker for tests and development. |

Verified with Mosquitto 2.0.18 (Ubuntu 24.04) and the version of Debian 13, which
Raspberry Pi OS is based on.

Retained messages (status, inventories, state) are written to
`/var/lib/mosquitto/` on a clean stop and every 60 seconds while running, so they
survive a restart. The OpenGate services keep running while the broker is down and
reconnect on their own.

## Packet limit

`max_packet_size 4096` is the largest MQTT packet the broker accepts. OpenGate
programs refuse to publish a packet over 4096 bytes, counting the whole packet.
Mosquitto 2.0 counts slightly differently (remaining length plus one byte), so
it tolerates up to two bytes more; a sender that goes over is disconnected. The
largest v1 message, a full 200-byte inventory block on the longest allowed
topic, is 3645 bytes.

## Isolated test broker

`scripts/test-broker.sh` runs a separate broker for the automated tests and for
development. It takes its settings from `mosquitto.conf.example` and changes
only what isolation needs: one listener on 127.0.0.1 with a port you choose, a
password generated for that run, and all files in a directory you name. It
never listens on a LAN address and never touches `/etc/mosquitto` or the
system service.

```sh
scripts/test-broker.sh start /tmp/opengate-broker 18830   # prints the login
scripts/test-broker.sh info  /tmp/opengate-broker
scripts/test-broker.sh stop  /tmp/opengate-broker
```

Starting again with the same directory keeps the password and the retained
messages, which is how the restart tests work. The integration tests
(`ctest -R integration`) start and stop their own broker this way in a
temporary directory; they connect to 127.0.0.1 only.

If the test broker stops at once with "Unable to open config file", the
system confines `/usr/sbin/mosquitto` with AppArmor to its own paths (seen on
a GitHub runner with a newer Ubuntu and Mosquitto 2.0.22; not on Ubuntu 24.04).
On a development machine, unload the profile until the next reboot with
`sudo apparmor_parser -R /etc/apparmor.d/<the mosquitto profile>`, or set
`MOSQUITTO` to a broker executable outside the profile. On a Pi that runs the
site's broker use only the second way: the profile also protects that broker.
