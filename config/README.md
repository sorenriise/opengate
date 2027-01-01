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
| `systemd/mosquitto.service.d/opengate.conf` | Broker restart drop-in |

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

## On the Pi

[docs/INSTALL-PI5.md](../docs/INSTALL-PI5.md) is the guide: how `install.sh`
installs and updates everything, how to change a setting, check and observe the
services, and which file is where. `install.sh` fills in the three samples of the
Pi services: in a sample the word `main` always is the gate area.

* The services run on the same Pi as the broker, so their `mqtt_brokers` stay
  `127.0.0.1` or `localhost`. The ESP32 nodes use the Pi's name instead, for
  example `opengate-pi5.local`.
* A service reads its file only when it starts.
* On `stop` (SIGTERM) a service publishes its retained `offline` status,
  disconnects and exits with status 0. systemd restarts it two seconds after any
  other exit, except for an invalid configuration (status 78), which needs an
  administrator.
* The Validator stores its credential blocks in `data_dir`. Its unit lets systemd
  create `/var/lib/opengate` for the service account; the Validator creates the
  last component itself, readable by that account only. Every area and Validator
  ID needs its own `data_dir`: the Validator records the identity in the directory
  and refuses to start (status 78) on one that belongs to another. It never
  deletes or copies stored blocks; to discard them, stop the service and remove
  the directory yourself.

## Run a service by hand against the test broker

```sh
scripts/test-broker.sh start /tmp/opengate-broker 18830   # prints the login
cp config/examples/logger.json /tmp/logger.local.json     # set port 18830, the printed password and a log_file under /tmp
build/host/projects/logger/opengate-logger --config /tmp/logger.local.json
scripts/test-broker.sh stop /tmp/opengate-broker
```
