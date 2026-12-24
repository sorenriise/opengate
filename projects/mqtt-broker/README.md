# MQTT broker (Mosquitto)

OpenGate uses one Eclipse Mosquitto broker on the Pi 5. The requirements are in
[docs/REQ-MQTT-BROKER.md](../../docs/REQ-MQTT-BROKER.md); this directory holds the
reference configuration and the steps to install it. Nothing here contains a
password.

| File | Purpose |
|---|---|
| `mosquitto.conf.example` | Complete `/etc/mosquitto/mosquitto.conf` for a site. Also the source of the isolated test broker's configuration. |
| `../../config/systemd/mosquitto.service.d/opengate.conf` | systemd drop-in: restart the broker after any exit. |
| `../../scripts/test-broker.sh` | Starts and stops an isolated broker for tests and development. |

Verified with Mosquitto 2.0.18 (Ubuntu 24.04 package). Raspberry Pi OS ships a
2.0.x package as well. CI runs the steps below on Linux arm64 under systemd
(`scripts/test-pi-install.sh`); `scripts/check-pi-services.sh` checks the result
on a Pi.

## Install on the Pi

1. Install the packages and stop the broker while it is configured:

   ```sh
   sudo apt update
   sudo apt install mosquitto mosquitto-clients
   sudo systemctl stop mosquitto
   ```

2. Install the configuration, keeping the distribution's file as a backup.
   Edit the first `listener` line to the Pi's private LAN address.

   ```sh
   sudo cp /etc/mosquitto/mosquitto.conf /etc/mosquitto/mosquitto.conf.dist
   sudo cp projects/mqtt-broker/mosquitto.conf.example /etc/mosquitto/mosquitto.conf
   sudoedit /etc/mosquitto/mosquitto.conf
   ```

3. Create the shared site login. `mosquitto_passwd` asks for the password and
   stores only a hash. Use the same password as `mqtt_password` in every node's
   configuration; do not put it on a command line or in this repository.

   ```sh
   sudo mosquitto_passwd -c /etc/mosquitto/passwd opengate
   sudo chown mosquitto:mosquitto /etc/mosquitto/passwd
   sudo chmod 600 /etc/mosquitto/passwd
   ```

4. Install the restart drop-in, then enable and start the service:

   ```sh
   sudo install -D -m 644 config/systemd/mosquitto.service.d/opengate.conf \
     /etc/systemd/system/mosquitto.service.d/opengate.conf
   sudo systemctl daemon-reload
   sudo systemctl enable --now mosquitto
   ```

5. Check it:

   ```sh
   systemctl status mosquitto
   journalctl -u mosquitto -n 20
   # Refused: anonymous
   mosquitto_sub -h 127.0.0.1 -t 'hoa/gate/#' -C 1 -W 2
   # Accepted: the shared login. Put "-u opengate" and "-P <password>" on two
   # lines of ~/.config/mosquitto_sub (mode 600) so the password stays out of
   # the shell history.
   mosquitto_sub -h 127.0.0.1 -t 'hoa/gate/+/+/status' -v -W 5
   ```

Start, stop and restart are `sudo systemctl start|stop|restart mosquitto`.
Retained messages (status, inventories, state) are written to
`/var/lib/mosquitto/` on a clean stop and every 60 seconds while running, so
they survive a restart. The OpenGate services keep running while the broker is
down and reconnect on their own.

To change the password, run `mosquitto_passwd` again without `-c`, restart the
broker and update every node's configuration.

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
`MOSQUITTO` to a broker executable outside the profile. Do not do this on the
Pi that runs the site broker; tests do not belong there.
