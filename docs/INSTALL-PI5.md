# INSTALL-PI5.md — Installing and updating the Raspberry Pi 5 (v1.0)

One script, [`install.sh`](../install.sh), installs everything the Pi 5 needs: the packages, the MQTT broker and the three OpenGate services. It builds the programs, runs all tests, installs the files and checks the result. The same command updates an installation. This is the only installation guide for the Pi; the ESP32 boards are in the [README](../README.md#esp32-nodes).

**For the bench only.** The Code Manager installs two access codes that are printed in this public repository. Do not use this system with a real gate.

## 1. Prepare the Pi

1. Write **Raspberry Pi OS (64-bit)** to the card with Raspberry Pi Imager. In its settings choose:
   * a **host name** that no other device in the network has, for example `opengate-pi5`. The boards find the broker by this name;
   * your user name and password, SSH, and the Wi-Fi network if the Pi is not wired.
2. Put the Pi into the network of the boards: the same subnet, and an access point that lets its clients reach each other ("client isolation" or "AP isolation" off). It needs no fixed address.
3. The Pi needs the Internet for the installation, and afterwards for the time.

Do not connect the Pi to a public or guest network. The broker accepts nobody without the password, but nothing is encrypted ([REQ-MQTT-BROKER.md](REQ-MQTT-BROKER.md) §6).

## 2. Install

On the Pi, as your own user:

```sh
sudo apt install -y git
git clone https://github.com/sorenriise/opengate.git
cd opengate
./install.sh
```

It first asks for what it cannot know, then needs you no more:

| Question | Answer |
| --- | --- |
| Your password | For `sudo`, if the Pi asks for it. |
| Gate area | Part of every MQTT topic, the same in all boards. `main` unless there are several gates. |
| Name of this installation | Written into the log records, to tell installations apart. |
| MQTT password | One for the broker, the services and all boards. Press Enter to have one generated. If boards are set up already, enter theirs. |

Then it does the following. If a step fails, it stops there; until the tests have passed, nothing but packages has been installed.

| Step | What happens |
| --- | --- |
| Packages | Installs those that are missing: compiler, CMake, Mosquitto, Avahi and a few tools. |
| Build | Builds the programs and the tests in `build/pi`. |
| Tests | Runs all unit tests, and the integration tests with a broker of their own. This takes several minutes. |
| Configuration | Fills in the three configuration files and checks them with the new programs. |
| Installation | Copies the files listed in [section 7](#7-what-is-where). |
| Start and check | Starts everything, now and at every boot, and runs `scripts/check-pi-services.sh`. |

It must end with **All checks passed** and the values for the boards. Then restart the Pi and check that everything comes back by itself:

```sh
sudo reboot
# after two minutes, in the opengate directory
sudo scripts/check-pi-services.sh
```

**Then the boards.** Enter the printed values in each board's Configuration tab: the area, the Pi's name with `.local` (for example `opengate-pi5.local`) as broker address with port 1883, the user name `opengate` and the MQTT password ([README](../README.md#setting-up-a-board)). To read the password again:

```sh
sudo grep mqtt_password /etc/opengate/logger.json
```

## 3. Update

```sh
cd opengate
git pull
./install.sh
```

It asks nothing except your `sudo` password. The configuration, the MQTT password, the stored credential blocks and the log stay. The services stop for a few seconds near the end. While it builds and tests, the Pi is busy, so do not measure response times then.

This also works on a Pi that was installed by hand with the earlier instructions.

## 4. Change a setting

| Setting | How |
| --- | --- |
| MQTT password | `./install.sh --new-password --skip-tests`, then enter it in every board. Until then the boards cannot connect. |
| A service's configuration | `sudoedit /etc/opengate/logger.json` (or `validator.json`, `code-manager.json`), then `sudo systemctl restart opengate-logger`. The fields are in [REQ-NODE-CONFIGURATION.md](REQ-NODE-CONFIGURATION.md) §2.1 and §3. |
| Gate area | It is in all three files: in `area`, `node_id`, `client_id`, `log_topics`, `log_file` and `data_dir`. Give the Validator a new `data_dir`; it refuses one that belongs to another area. Then change every board. |
| The Pi's name | `sudo raspi-config`, System Options, Hostname. Restart the Pi, then change the broker address in every board. |
| The broker's configuration | `sudoedit /etc/mosquitto/mosquitto.conf`, then `sudo systemctl restart mosquitto`. An update keeps a file that you changed and shows how it differs from the repository's. |

After every change run `sudo scripts/check-pi-services.sh`.

**A Pi in a second network.** The broker listens on every address of the Pi, because an address that may change cannot be written into its configuration. If one of the networks is public or for guests, block port 1883 there with a firewall, or give the Pi a fixed address in the system network and replace `listener 1883 0.0.0.0` by two lines:

```conf
listener 1883 <the fixed address>
listener 1883 127.0.0.1
```

The check then reports that the broker does not listen on every address; this is what you chose.

## 5. Check and observe

```sh
sudo scripts/check-pi-services.sh                 # only looks
sudo scripts/check-pi-services.sh --restart-test  # also kills and restarts everything, about a minute
systemctl status opengate-validator               # one service; the others are opengate-logger,
journalctl -u opengate-validator -f               #   opengate-code-manager and mosquitto
sudo systemctl stop opengate-validator            # also start, restart
sudo tail -f /var/log/opengate/main.jsonl         # the log; its name contains the area
```

The check looks at the broker and the services, whether they start at boot, the files and their access rights, the clock, the login, and the name by which the boards find the broker.

* **"active (running)" does not mean connected.** A service starts without the broker and keeps trying. Its journal says `connected to the broker`, or why not.
* After a change of the Pi's address a board notices the lost connection within about a minute, looks the name up again and reconnects.
* A board accepts several broker addresses and tries them in order. A fixed address as the second one helps if the name should ever not be found.
* The Logger is the only writer of its log. To begin a new file, stop the service, move the old file away and start the service.

## 6. When something fails

| Message | What to do |
| --- | --- |
| A test fails | Nothing was installed. Run `./install.sh` again. If the same test fails, report its name and the lines above "Failed". |
| `Unable to locate package`, `Could not resolve` | The Pi has no Internet, or its package list is damaged: `sudo apt update` shows more. |
| `does not accept /etc/opengate/...` | The new version refuses a field, which is named above the message. Correct it with `sudoedit` and run `./install.sh` again. |
| `cannot log in: the broker refuses ...` | The broker and that service have different passwords: `./install.sh --new-password --skip-tests`. |
| `the clock is not synchronized` | Wait a minute after a start. `timedatectl` must say "System clock synchronized: yes"; otherwise the Pi does not reach its time server. |
| `the broker listens at ... only` | The broker's configuration still names an address. Replace the `listener` lines by `listener 1883 0.0.0.0`, then `sudo systemctl restart mosquitto`. |
| `another device is called ...` | Give one of the two another host name (section 4). |
| A service stops with status 78 | Its configuration is invalid. The journal names the field; correct it and restart the service. |

## 7. What is where

| File on the Pi | Content |
| --- | --- |
| `/usr/local/bin/opengate-validator`, `opengate-code-manager`, `opengate-logger` | The programs |
| `/etc/opengate/validator.json`, `code-manager.json`, `logger.json` | Configurations with the MQTT password. Each belongs to its service's account, mode 600 |
| `/etc/systemd/system/opengate-*.service` | The services, started at boot, restarted two seconds after a failure |
| `/etc/mosquitto/mosquitto.conf` | The broker's configuration; the previous one is `mosquitto.conf.dist` |
| `/etc/mosquitto/passwd` | The broker's login `opengate`, hashed |
| `/etc/systemd/system/mosquitto.service.d/opengate.conf` | Restarts the broker after any exit |
| `/var/lib/opengate/` | The Validator's credential blocks. Never edit or copy them |
| `/var/lib/mosquitto/` | The broker's retained messages |
| `/var/log/opengate/` | The log |

The services run under their own accounts without a login: `opengate-validator`, `opengate-code-manager` and `opengate-logger`, in the group `opengate`.

**Without questions.** For a script or a second Pi, give the answers as options: `./install.sh --area main --site my-hoa < /dev/null`. It generates the MQTT password. `./install.sh --help` lists all options. CI installs this way on Debian 13 and Ubuntu 24.04, both Linux arm64 ([`scripts/test-pi-install.sh`](../scripts/test-pi-install.sh)).
