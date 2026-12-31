# M4-BENCH-CHECKLIST.md — Common ESP32 platform on a real board (v1.1)

These checks close the M4 exit gate of the [implementation plan](IMPLEMENTATION-PLAN.md) §3. Everything here needs radio or real flash, which the host tests cannot show.

**Result:** on 2026-12-23 the project owner reported that the M4 tests all work on real hardware. The report has no measured values, so the result columns below are empty. Use the list again for another board or after a change to the platform.

Test the bare board: **no transmitter, no keypad and no gate wiring attached.** The M4 firmware drove no GPIO; firmware from M5 on drives the configured pins. Wiring and tests with hardware are in the [M5 bench guide](M5-BENCH-GUIDE.md).

## You need

* An ESP32-C3 Super Mini with 4 MB flash and a USB cable that carries data.
* A computer with this repository and PlatformIO Core 6.2.0 ([README](../README.md#esp32-firmware-builds-keypad-and-actuator)).
* A phone or a second computer with Wi-Fi.
* A 2.4 GHz WPA2/WPA3 network that you may switch off, with a Mosquitto broker as in [projects/mqtt-broker](../projects/mqtt-broker/README.md) and Internet access for NTP. It must not use 192.168.1.0/24, which is the board's setup network.
* On the broker machine, a window that shows what the board publishes:

  ```sh
  mosquitto_sub -h <broker> -u opengate -P '<password>' -v -t 'hoa/gate/main/log/#' -t 'hoa/gate/main/+/status'
  ```

Use passwords made up for this test. Steps 1 to 14 use the keypad firmware; repeat 1 to 4 with the actuator firmware on it or on a second board.

## 1. First start and provisioning

| # | Do | Expect | Result |
| --- | --- | --- | --- |
| 1 | Erase the board, then flash it over USB (this deletes everything on it): `pio run -d projects/keypad -t erase --upload-port <port>`, then `-t upload` instead of `-t erase`. Open `pio device monitor -d projects/keypad --port <port>` and type `status`. | Role, version and device ID; "Wi-Fi mode: setup"; not ready, because nothing is configured. If the board restarts over and over, see "Known board differences". | |
| 2 | On the phone, look for the network `OpenGate-<device ID>` and join it with `12345678`. Open `http://192.168.1.1/`. The phone may warn that there is no Internet; stay connected. | The page opens with three tabs. The device ID matches the serial output. | |
| 3 | **Wi-Fi Scan** tab: scan twice. | Your networks with signal and security, strongest first. The phone stays connected, or reconnects by itself, and the page keeps working. | |
| 4 | Take over your network with **Use**, fill in the rest of **Configuration**, first with a mistake (for example an administrator password that is too short), then correctly. Save and confirm. | The mistake is shown at its field and nothing is saved. Then the board announces its restart, the setup network disappears, and `status` shows station mode with an address. | |

## 2. Normal operation

| # | Do | Expect | Result |
| --- | --- | --- | --- |
| 5 | From a computer in the same network open `http://<mdns_name>.local/`, then the address from `status`. Log in. | Same page, same three tabs. Overview: station mode, network, signal, broker connected, clock synchronized. No problem remains (with the M4 firmware one: it did not operate the hardware yet). Passwords are never shown. | |
| 6 | Watch `mosquitto_sub`. | Status `online`; one `boot` record with version and reset reason; no password anywhere. | |
| 7 | Unplug the board for ten seconds, plug it in, wait a minute. | Status `offline`, then `online`. The configuration is unchanged. The `boot` record says `power_on`. If the board reached the broker before NTP answered, `boot` has no `timestamp` and a `clock_ready` record follows. | |
| 8 | Switch the access point off for one minute and on again. Stop the broker for a minute and start it again. | The board reconnects by itself both times, without a restart (uptime continues). Restart the browser page; the name `<mdns_name>.local` works again. | |
| 9 | Leave it running for a few hours, with the page open part of the time. | Uptime continues, no new `boot` record, smallest free memory on the Overview levels off. Write down the values. | |

## 3. Recovery

| # | Do | Expect | Result |
| --- | --- | --- | --- |
| 10 | Change the Wi-Fi password in Configuration to a wrong one, save. | After about two minutes `OpenGate-<device ID>` appears, protected by the configured setup password. The page there asks for the administrator password and still shows the rest of the configuration. Correct the password, save: the board is back in the network. | |
| 11 | Switch the access point off for five minutes, then on, without touching the board. | The recovery network appears, and disappears again after the board has found its network. A `wifi_recovered` record is published. | |
| 12 | Serial console: `setup`; look at the page; `restart`. Then `reset-credentials`, `reset-credentials confirm`. | `setup` opens the setup network although Wi-Fi works; `restart` ends it. After the reset the setup network uses `12345678` again, the page asks for a new administrator password, and everything else is still filled in. | |

## 4. Update over the network

Find `espota.py` in `~/.platformio/packages/framework-arduinoespressif32/tools/`. Make two builds with different versions: commit any change between them, so that the version on the Overview differs. The command is in the [README](../README.md#update-over-the-network).

| # | Do | Expect | Result |
| --- | --- | --- | --- |
| 13 | Send the second build with a wrong password, then with the right one. | Wrong: refused, the board keeps running. Right: progress to 100 %, restart, new version on the Overview, configuration unchanged. | |
| 14 | Send the first build again. As soon as the board restarts, unplug it, within 30 seconds of the start, and plug it in again. | The version from before this update is back: the new one was not confirmed yet. | |
| 15 | Send the actuator firmware to the keypad board. | It starts, sees that the configuration belongs to a keypad, and restarts with the keypad firmware by itself. | |

## 5. Roaming and watchdog

| # | Do | Expect | Result |
| --- | --- | --- | --- |
| 16 | With two access points of the same network name: move the board from one to the other, so that the other is clearly stronger. | Within a few minutes the address after "Connected to" on the Overview changes; the MQTT connection ends and comes back; no restart. Skip if you have only one access point, and say so. | |
| 17 | In a scratch copy, add `if (millis() > 60000) for (;;) {}` to `loop()` in `projects/keypad/src/main.cpp`, flash it over USB, and wait. Flash the normal firmware afterwards. | The board restarts about 70 seconds after each start, and the next `boot` record says `task_watchdog`. | |

## Known board differences

* **Weak or no Wi-Fi.** Some ESP32-C3 Super Mini boards have a poorly matched antenna and connect badly, or not at all, at full transmit power. If step 2 or 4 fails close to the access point, note the board's origin and report it. Limiting the transmit power is a small firmware change, but should be based on a measurement.
* **Restart loop right after flashing.** The board definition assumes flash that works in QIO mode. If the serial console shows flash read errors, report it; the build can use DIO instead.
* **USB console.** It is the chip's own USB port. It disappears for a moment at every restart, so the first lines after a start can be lost; type `status`.

## Report

| Item | Value |
| --- | --- |
| Date | |
| Board (seller, marking, chip revision from the flash tool) | |
| Firmware version | |
| Access point model | |
| Steps not done, and why | |
