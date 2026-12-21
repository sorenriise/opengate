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
| `examples/keypad.json`, `examples/actuator.json` | The ESP32 nodes' settings as one JSON document. The firmware does not read files; these show the same model the device setup page will store (M4/M5). |
| `systemd/opengate-*.service` | One systemd unit per Pi service |
| `systemd/mosquitto.service.d/opengate.conf` | Broker restart drop-in, see [projects/mqtt-broker](../projects/mqtt-broker/README.md) |

Status: the Logger is a working service. The Validator and Code Manager still
validate their configuration and then exit with status 3 ("not implemented
yet"); install their units when their milestones land.

## Check a configuration

Every program validates its file at startup and can do only that:

```sh
opengate-logger --check-config --config /etc/opengate/logger.json
```

Exit status 0 means valid. Otherwise the status is 78 and each problem is
listed by field name and rule. Values are never printed, so the output is safe
to paste into a report. Unknown fields, a wrong role and a missing required
field are all errors.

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

## Start, stop, observe

```sh
sudo systemctl start|stop|restart opengate-logger
systemctl status opengate-logger
journalctl -u opengate-logger -f
```

The service starts whether or not the broker is up and keeps trying to
connect. On `stop` (SIGTERM) it publishes its retained `offline` status,
disconnects and exits with status 0. systemd restarts it two seconds after any
other exit, except for an invalid configuration (status 78), which needs an
administrator.

The Logger appends one JSON object per line to `log_file`. It is the only
writer; to rotate the file, stop the service, move the file and start it again.

## Run a service by hand against the test broker

```sh
scripts/test-broker.sh start /tmp/opengate-broker 18830   # prints the login
cp config/examples/logger.json /tmp/logger.local.json     # set port 18830, the printed password and a log_file under /tmp
build/host/projects/logger/opengate-logger --config /tmp/logger.local.json
scripts/test-broker.sh stop /tmp/opengate-broker
```
