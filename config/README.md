# Configuration samples and Pi service files

The fields and their rules are specified in
[docs/REQ-NODE-CONFIGURATION.md](../docs/REQ-NODE-CONFIGURATION.md). Every file
here contains placeholders only. Real site files hold the MQTT password: keep
them out of the repository (`*.local.json` and `config/local/` are ignored by
git).

| File | For |
|---|---|
| `examples/validator.json` | Keycode Validator, installed as `/etc/opengate/validator.json` |
| `examples/code-manager.json` | Code Manager, `/etc/opengate/code-manager.json` |
| `examples/logger.json` | Logger, `/etc/opengate/logger.json` |
| `examples/keypad.json`, `examples/actuator.json` | The ESP32 nodes' settings as one JSON document. The firmware does not read files; these show the document that the device's setup page stores. |
| `systemd/opengate-*.service` | One systemd unit per Pi service |
| `systemd/mosquitto.service.d/opengate.conf` | Broker restart drop-in, see [projects/mqtt-broker](../projects/mqtt-broker/README.md) |

Status: the Logger, the Validator and the Code Manager are working services.
The Validator decides keypad entries: for a matching code it publishes an open
command. The Code Manager is a stub that publishes the two synthetic test codes
printed in this repository: a development and bench fixture, not a production
credential source. Never run it on a system that can operate a real gate.

## Check a configuration

Every program validates its file at startup and can do only that:

```sh
opengate-logger --check-config --config /etc/opengate/logger.json
```

Exit status 0 means valid. Otherwise the status is 78 and each problem is
listed by field name and rule. Values are never printed, so the output is safe
to paste into a report. Unknown fields, a wrong role and a missing required
field are all errors.

## The broker's address

The services run on the same Pi as the broker, so their `mqtt_brokers` stay
`127.0.0.1` or `localhost`. The ESP32 nodes use the Pi's name instead, for
example `opengate-pi5.local`; then the Pi needs no fixed address
([projects/mqtt-broker](../projects/mqtt-broker/README.md)).

## Install the Logger on the Pi

Install the broker first ([projects/mqtt-broker](../projects/mqtt-broker/README.md)).

1. Build and install the programs to `/usr/local/bin` (needs `cmake`, a C++17
   compiler and `libmosquitto-dev`):

   ```sh
   cmake -S . -B build/release -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF
   cmake --build build/release --parallel
   sudo cmake --install build/release
   ```

2. Create the service account and the configuration, readable only by that
   account because it holds the MQTT password:

   ```sh
   sudo groupadd --system opengate
   sudo useradd --system --gid opengate --no-create-home --shell /usr/sbin/nologin opengate-logger
   sudo install -d -m 755 /etc/opengate
   sudo install -m 600 -o opengate-logger -g opengate config/examples/logger.json /etc/opengate/logger.json
   sudoedit /etc/opengate/logger.json      # area, site, password, topics
   sudo -u opengate-logger opengate-logger --check-config --config /etc/opengate/logger.json
   ```

3. Install and start the unit. systemd creates `/var/log/opengate` for the
   service account.

   ```sh
   sudo install -m 644 config/systemd/opengate-logger.service /etc/systemd/system/
   sudo systemctl daemon-reload
   sudo systemctl enable --now opengate-logger
   ```

## Install the Validator and the Code Manager on the Pi

The same steps as for the Logger, with their own accounts, files and units:

```sh
sudo useradd --system --gid opengate --no-create-home --shell /usr/sbin/nologin opengate-validator
sudo useradd --system --gid opengate --no-create-home --shell /usr/sbin/nologin opengate-code-manager
sudo install -m 600 -o opengate-validator -g opengate config/examples/validator.json /etc/opengate/validator.json
sudo install -m 600 -o opengate-code-manager -g opengate config/examples/code-manager.json /etc/opengate/code-manager.json
sudoedit /etc/opengate/validator.json       # area, node_id, password, data_dir
sudoedit /etc/opengate/code-manager.json    # area, password
sudo install -m 644 config/systemd/opengate-validator.service config/systemd/opengate-code-manager.service /etc/systemd/system/
sudo systemctl daemon-reload
sudo systemctl enable --now opengate-validator opengate-code-manager
```

The Validator stores its credential blocks in `data_dir`. Its unit lets
systemd create `/var/lib/opengate` for the service account; the Validator
creates the last component of `data_dir` (for example
`/var/lib/opengate/validator-main`) itself, readable by that account only. Use
a separate `data_dir` for every area and Validator ID: the Validator records
the identity in the directory and refuses to start (status 78) on a directory
that belongs to another one. It never deletes or copies stored blocks; to
discard them, stop the service and remove the directory yourself.

## Check the installation

```sh
sudo scripts/check-pi-services.sh                 # looks only
sudo scripts/check-pi-services.sh --restart-test  # also kills and restarts everything
```

It checks that the broker and the services run and start at boot, that the
files are private and valid, that the clock is synchronized, that the broker
refuses a client without the login and that all services are online. It also
prints the name under which the ESP32 nodes reach the broker, after looking it up
as they do. The restart test interrupts the system for about a minute, and is skipped if one of the
other checks failed. Repeat the first command after a
reboot and after a power cut. The steps for the Pi 5 are in the
[bench guide](../docs/M5-BENCH-GUIDE.md) §3.

CI runs the installation steps of this file and of the broker's README, and
both checks, on a hosted Linux arm64 machine (`scripts/test-pi-install.sh`).

## Update an installation

Build and `sudo cmake --install build/release` again, copy the units again,
then:

```sh
sudo install -m 644 config/systemd/opengate-*.service /etc/systemd/system/
sudo systemctl daemon-reload
sudo systemctl restart opengate-logger opengate-validator opengate-code-manager
```

The configuration and the stored credential blocks stay.

## Start, stop, observe

```sh
sudo systemctl start|stop|restart opengate-logger
systemctl status opengate-logger
journalctl -u opengate-logger -f
```

The service starts whether or not the broker is up and keeps trying to
connect. "active (running)" therefore does not mean that it is connected: its
journal says `connected to the broker`, or why not. The usual reason is
`not_authorized`: `mqtt_username` or `mqtt_password` in its file is not the
broker's login. Correct the file, then restart the service; it reads the file
only when it starts. On `stop` (SIGTERM) it publishes its retained `offline` status,
disconnects and exits with status 0. systemd restarts it two seconds after any
other exit, except for an invalid configuration (status 78), which needs an
administrator: correct the file, then `sudo systemctl restart` the service.

The Logger appends one JSON object per line to `log_file`. It is the only
writer; to rotate the file, stop the service, move the file and start it again.

## Run a service by hand against the test broker

```sh
scripts/test-broker.sh start /tmp/opengate-broker 18830   # prints the login
cp config/examples/logger.json /tmp/logger.local.json     # set port 18830, the printed password and a log_file under /tmp
build/host/projects/logger/opengate-logger --config /tmp/logger.local.json
scripts/test-broker.sh stop /tmp/opengate-broker
```
