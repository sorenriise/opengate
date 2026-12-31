# M5-BENCH-GUIDE.md — Wiring and tests of the keypad, the transmitter and the Pi (v1.5)

These checks close the M5 exit gate of the [implementation plan](IMPLEMENTATION-PLAN.md) §3. They need real switches, a real transmit pin and a real Pi, which the host tests cannot show. For a new board or a changed circuit, go through the steps again: fill in the result column and keep the copy with the date, the boards and the firmware version.

**Status:** on 2026-12-30 the project owner reported that all tests have been run and work. No measured values were reported, and the backlight's hardware is still to be changed; see [Results on record](#results-on-record).

**Bench only.** From M5 on, the actuator firmware really transmits. Until M6 is finished, no receiver that can move a gate may be in range or connected, including the one in the gate itself. The two access codes of the stub Code Manager are printed in this repository.

## You need

* Two ESP32-C3 Super Mini boards that passed the [M4 checklist](M4-BENCH-CHECKLIST.md), the Pi 5, and the test network with its broker.
* The 3x4 keypad with its backlight, the 310 MHz OOK transmitter module, and the data sheets of both.
* A multimeter. A logic analyzer or an oscilloscope for the transmit pin; a cheap 8-channel USB analyzer at 1 MHz or more is enough.
* Resistors: 10 kΩ, and what the backlight needs. For the backlight a transistor: a small logic-level N-channel MOSFET (one that switches fully at 3.3 V) on GPIO 8, or an NPN transistor on GPIO 4 (section 2).
* On the broker machine, a window with everything that is published, including the entered codes. Use it with the test codes only:

  ```sh
  mosquitto_sub -h localhost -v -t 'hoa/gate/main/#'
  ```

  Put `-u opengate` and `-P <password>` on two lines of `~/.config/mosquitto_sub` and of `~/.config/mosquitto_pub` (mode 600), so that the password is not in a command.

## 1. Which pins

GPIO numbers as printed on the ESP32-C3 Super Mini. Sources: Espressif's ESP32-C3 data sheet (pin states at reset, power-up glitches) and published pinouts of the board. Boards from different sellers differ, so compare the print on yours.

| GPIO | While the chip starts | Keypad | Transmitter |
| --- | --- | --- | --- |
| 0, 1, 3, 4, 5 | Not driven, no pull resistor | Yes | **Yes** |
| 7, 10 | As above, with a dip of about 5 ns at power-up | Yes | Yes |
| 6 | Pull-up of about 45 kΩ | Yes | Refused |
| 2 | Selects how the chip starts; must not be LOW | Avoid | Refused |
| 8 | Must be HIGH while firmware is loaded over USB. Also the blue LED on the board, lit while the pin is LOW | Backlight, with the circuit in section 2 | Refused |
| 9 | BOOT button. LOW at power-on or reset starts the USB loader instead of the firmware. Pull-up | Row, with nothing else on the line | Refused |
| 20, 21 | Serial port of the chip's loader; 21 is driven HIGH and sends start messages until the firmware runs | Column | Refused |

"Refused": the Configuration tab does not accept the pin as Transmit GPIO, because it can be HIGH before the firmware runs.

The setup form of a new board already contains the pins below. You can change them there. **A board that already has a configuration keeps its saved pins** and shows those: change them in its Configuration tab before you connect anything.

Complete the table with your wires, and correct the pins if yours differ:

| Function | GPIO | Wire colour / connector pin |
| --- | --- | --- |
| Row 1 (keys 1 2 3) | 5 | |
| Row 2 (keys 4 5 6) | 6 | |
| Row 3 (keys 7 8 9) | 7 | |
| Row 4 (keys * 0 #) | 9 | |
| Column 1 (keys 1 4 7 *) | 21 | |
| Column 2 (keys 2 5 8 0) | 20 | |
| Column 3 (keys 3 6 9 #) | 10 | |
| Backlight switch | 8 (pre-filled); to be moved to 4 | |
| Transmitter DATA (second board) | 1 | |

## 2. Wiring

**All ESP32 pins are 3.3 V pins.** Nothing that is connected to them may be above 3.3 V, not even through a pull-up resistor. Wire with everything unpowered.

**Keypad matrix.** Rows and columns go directly to the pins; no resistors are needed. The firmware drives one row LOW at a time and leaves the others open, and uses the chip's own pull-ups on the columns. For a cable longer than about a metre, add 4.7 kΩ from each column to 3.3 V.

If the keypad has no diagram, find the lines with the multimeter on continuity: hold a key and look for the two lines that are connected. Keys in the same row share one line, keys in the same column share the other. No two lines may be connected while no key is pressed.

Row 4 is on GPIO 9, the pin of the BOOT button. Connect nothing else to this line: no capacitor and no resistor to GND. If it is LOW at power-on or reset, the board waits for the USB loader and the keypad stays dead. The keys themselves cannot cause that, because they connect the row only to a column, and nothing pulls a column LOW then. Do not press the BOOT button in operation: it holds the whole row LOW.

**Backlight.** A pin can deliver a few milliamperes, not the current of a backlight. Switch it with a transistor:

```text
backlight supply + ──[series resistor as the keypad needs]── LED + ... LED − ── drain
GPIO 8 ──[100 Ω]── gate         gate ──[10 kΩ]── 3.3 V          source ── GND
```

With this circuit the light is on when the pin is HIGH; choose HIGH in the Configuration tab.

* **On GPIO 8 the 10 kΩ go to 3.3 V, not to GND.** The chip accepts firmware over USB only if GPIO 8 is HIGH at that moment. The light is therefore on while the board starts, and until the firmware switches it. On another pin without a second use, connect the 10 kΩ to GND instead; the light then stays dark until the firmware runs.
* Use a MOSFET on GPIO 8, not an NPN transistor: the base of an NPN transistor pulls the pin LOW.
* If the keypad module has its own circuit for the light, check it: connect it to GPIO 8, hold RESET and measure GPIO 8 against GND. It must be at least 2.5 V.
* The blue LED on the board is on the same pin and does the opposite: it is lit while the light is off.
* Measure the current of the backlight once and compare it with the transistor's rating.

**Backlight on GPIO 4 (planned change).** GPIO 4 has no second use while the chip starts, so an ordinary NPN transistor (2N3904, BC547, 2N2222) is enough and loading firmware over USB no longer depends on this circuit:

```text
backlight supply + ──[series resistor as the keypad needs]── LED + ... LED − ── collector
GPIO 4 ──[1 kΩ]── base          base ──[10 kΩ]── GND            emitter ── GND
```

* The 10 kΩ go to GND here. The light stays dark until the firmware switches it on. Remove the 10 kΩ to 3.3 V of the circuit for GPIO 8.
* The pin gives the base about 2.5 mA, enough for a backlight of up to about 25 mA. For more current use the MOSFET, with its 10 kΩ to GND.
* The order of the transistor's legs differs between types: check its data sheet.
* The setup form still pre-fills 8, and a configured board keeps its saved pin. Set **Backlight GPIO** to 4 in the Configuration tab, with HIGH for on, and save.
* Afterwards repeat steps 6 and 11, and install the firmware once over USB as in step 6a.

**Transmitter.**

```text
module DATA ── GPIO 1 (Transmit GPIO)       module DATA ──[10 kΩ]── GND
module GND  ── GND of the board             module VCC  ── its own supply voltage
```

* **The 10 kΩ resistor from DATA to GND is required.** From power-on until the firmware runs, and on a board without a configuration, the pin is not driven at all. Only the resistor keeps DATA LOW then.
* Check in the module's data sheet that 3.0 V counts as HIGH at its DATA input at the supply voltage you use. Some 5 V modules need more; those need a level shifter, or a lower supply voltage.
* Check that the DATA input has no pull-up to a voltage above 3.3 V: with the module powered and DATA open, measure DATA against GND.
* Transmit into a dummy load or with the shortest possible range, and only as the rules for 310 MHz at your place allow.

**Power.** An ESP32-C3 takes short peaks of about 350 mA while it transmits over Wi-Fi. Feed the board from a supply that can deliver 500 mA or more, and the transmitter not from a GPIO.

## 3. Pi 5

Update the installation as described in [config/README.md](../config/README.md): build, `cmake --install`, and copy the three units again, because they changed. If the broker's configuration still names the Pi's address, replace its `listener` lines as described in [projects/mqtt-broker](../projects/mqtt-broker/README.md) ("Changing an existing installation"). Then, from the repository:

| # | Do | Expect | Result |
| --- | --- | --- | --- |
| 1 | `sudo scripts/check-pi-services.sh` | "All checks passed": broker and services run and start at boot, files are private, the clock is synchronized, the broker refuses a client without the login, all three services are online, and the name for the boards leads to the broker. **Write this name down**, for example `opengate-pi5.local`. If a service "cannot log in", its `mqtt_password` is not the broker's: correct the file it names and restart the service. | |
| 2 | `sudo scripts/check-pi-services.sh --restart-test` | "All checks passed" after about a minute: every service and the broker were killed and came back, the credential blocks are unchanged, the retained inventory survived. | |
| 3 | `sudo reboot`; after two minutes step 1 again. | All checks passed without touching anything. | |
| 4 | Pull the Pi's plug while it runs, wait ten seconds, plug it in; after two minutes step 1 again. | All checks passed. Note how long the clock took: `journalctl -b -u systemd-timesyncd`. | |
| 5 | Leave it for a day, then step 1, and `systemctl show -p NRestarts opengate-logger opengate-validator opengate-code-manager mosquitto`. | All checks passed, no restarts. | |

## 4. Keypad

**Before you install the M5 firmware**, open the Configuration tab and check the row, column and backlight pins. The M4 firmware ignored them; this one uses them right after its first start.

**After you have installed it**, enter the Pi's name from step 1 as MQTT broker, in place of the address, and save. The M4 firmware accepts addresses only. If you go back to it later, enter the address again first.

| # | Do | Expect | Result |
| --- | --- | --- | --- |
| 6 | With the keypad connected, install `projects/keypad` over USB or over the network. | The board restarts with its configuration, the backlight goes on, and the Overview says "Ready to operate". | |
| 6a | With everything connected, install the firmware once over USB. Then hold `*`, `0` and `#` one after the other, each while you plug the board in. | The installation works without the BOOT button, so the light's circuit does not disturb GPIO 8. The board starts normally every time, so row 4 does not disturb GPIO 9. | |
| 7 | Enter `1234#`, `5678#`, `9012#`, waiting for the light after each. | Three `keypad/event` messages with exactly these codes. That proves the row and column order for every digit. Each key gives one short blink. The light then blinks 3 times fast: rejected. | |
| 8 | Enter `12*1882#`, then `118822`. | `*` clears: the first event has the code `1882`. The second is sent with the sixth digit, without `#`. | |
| 9 | Hold `1` for five seconds, release it, then `882#`. | One digit for the long press: the code is `1882`. | |
| 10 | Press `1` and `2` together. Then `#` alone. | 3 fast blinks each, no event. | |
| 11 | With the Pi's services running, enter one of the two test codes, then a wrong one. | Accepted: 5 slow blinks (each 1/4 s off, 1/4 s on). Rejected: 3 fast ones (1/10 s). A slow-motion video of a phone shows the times. | |
| 12 | Stop the broker (`sudo systemctl stop mosquitto`), enter a code, start the broker again. | 3 fast blinks at once; after the reconnection nothing is sent late. | |
| 13 | Load the machine: open the Overview in two browsers, start Wi-Fi scans in the Wi-Fi Scan tab, switch the access point off and on. Meanwhile enter codes. Then read the Overview, section Operation. | No key is lost or doubled. **Longest time between key scans** at most 10 ms, **Key presses lost** 0. **Longest main loop pause** is how late a blink can be: write it down. | |
| 14 | Switch the access point off for three minutes, press keys, switch it on again. | With the recovery network the light goes off and keys do nothing: out of service. When Wi-Fi is back the light is on, and nothing of what was typed is sent. | |
| 14a | Give the board another address while it stays connected: on the DHCP server of the test network set the lease time to 2 minutes, restart the board, then reserve a different address for its MAC address (the device ID on the Overview) and wait for the next renewal. Then open the page in a new private window, by the new address and by `http://<mdns_name>.local/`, and enter a test code. | The serial console says that the address has changed, or that Wi-Fi ended and is back. Both addresses open the page. The Overview shows the new address and a **Running for** time that has not started again. The code is answered: the MQTT subscription is back. | |
| 14b | Give the **Pi** another address: reserve a different one for it on the DHCP server, then pull its network cable for ten seconds (or `sudo reboot`). Touch neither the broker nor the boards. After a minute look at the Overview, enter a test code, and run step 1 again. | The board notices the lost connection within about a minute and connects again, without a restart; the Overview still shows the name. The code is answered. Step 1 shows the new address behind the name. | |
| 14c | In the Configuration tab enter a broker name that does not exist, such as `nobody.local`. Afterwards enter the right one again. | The Overview says that nothing in the network answers to the name. The page stays quick, and **Longest time between key scans** stays at most 10 ms. | |
| 15 | Logic analyzer on the four rows, no key pressed. | One row LOW at a time for 2 ms, each every 8 ms; between the pulses the line is open (with the analyzer's input it may float), never driven HIGH. | |

If a key is stuck, or a row is shorted to a column, the Overview says so after a minute.

## 5. Transmitter

### 5.1. The pin alone

**Leave the transmitter module off for this part.** Connect the logic analyzer and the 10 kΩ resistor to the Transmit GPIO. Check the pin in the Configuration tab before installing the M5 firmware, as for the keypad. If the stored pin is one the new firmware refuses (section 1), the board goes back to the M4 firmware by itself; choose another pin first.

| # | Do | Expect | Result |
| --- | --- | --- | --- |
| 16 | Record while you: plug the board in; press RESET; type `restart` and `setup` on the serial console; hold BOOT and press RESET; install a firmware over the network. | The line stays LOW all the time. Note anything longer than 1 µs. | |
| 17 | Record one sequence. From the repository: `python3 scripts/bench_open_command.py \| mosquitto_pub -h localhost -q 1 -s -t hoa/gate/main/actuator/cmd/open` | One sequence. `actuator/state` goes `transmitting`, then `idle`; `actuator/result` says `completed`. | |
| 18 | Measure the recording, with the default timing. | See the table below. | |
| 19 | Repeat step 17 ten times while the Overview is open in two browsers and Wi-Fi scans run. | The same times. Each time, compare **Last measured length us** on the Overview with the recording and write down the largest difference. The board measures in an interrupt, which can be late, so its value may be a little higher. A sequence measured 100 ms too long is treated as a fault; a difference of more than a few milliseconds needs a look before that limit can be trusted. | |
| 20 | Send the same command twice: `python3 scripts/bench_open_command.py > /tmp/c`, then `mosquitto_pub ... -s < /tmp/c` two times within five seconds. | One sequence; the second result is `rejected`, `duplicate`. Sent again after ten seconds: `expired`. | |
| 21 | In the Configuration tab set **Frames per sequence** to 20 (a sequence of 1.41 s). Send a command and, during it, stop the broker on the Pi: `mosquitto_pub ...; sleep 0.5; sudo systemctl kill -s KILL mosquitto` | The line goes LOW early and stays LOW. After the reconnection: no result for that command, one `rf_aborted` record, nothing is transmitted. | |
| 21a | The same, but end the Wi-Fi connection during the sequence instead of stopping the broker: on the administration page of the access point, disconnect or block the board. Cutting the access point's power is not enough: the board notices that only after about six seconds, when the sequence is long over. | The line goes LOW early and stays LOW. After the reconnection the same as in 21: no result, one `rf_aborted` record, nothing transmitted. Overview: **Cut short by a lost connection** one higher, **Completed** unchanged. | |
| 21b | Change the address of this board as in step 14a. After the change, send the command of step 20 once more from the same file, then a new one. | No restart. The old command is refused, the new one gives exactly one sequence. | |
| 22 | The same, but press RESET during the sequence, and once more with `restart` on the serial console. | LOW at once, no pulse afterwards, not even after the reconnection. | |
| 23 | In a scratch copy, put `delay(50); abort();` in front of `return started;` in `projects/actuator/src/rmt_pulses.cpp`, flash it, send a command. Flash the normal firmware afterwards. | LOW within a millisecond of the crash, a restart, nothing resumed. The next `boot` record says `crash`. | |

Set **Frames per sequence** back to your value afterwards.

| Part of the sequence, with default timing | Expected | Measured |
| --- | --- | --- |
| Preamble HIGH / LOW | 5000 µs / 5000 µs | |
| Bit 0 HIGH / LOW | 600 µs / 3400 µs | |
| Bit 1 HIGH / LOW | 2200 µs / 1800 µs | |
| Bits per frame, in the configured order | 8, equal to your RF key | |
| Last falling edge of a frame to the first rising edge of the next | 41800 µs if the last bit is 1, 43400 µs if it is 0 | |
| Number of frames | 5 | |
| First rising edge to the end of the last bit | 330000 µs | |

The clock of the board is a crystal: 330 µs (0.1 %) more or less would already be unusual. Do not publish a recording made with a real RF key: it contains the key.

### 5.2. With the transmitter module

| # | Do | Expect | Result |
| --- | --- | --- | --- |
| 24 | Connect the module with the 10 kΩ resistor in place. Measure DATA while idle and its HIGH level during a sequence. | Below 0.3 V idle; HIGH above what the module's data sheet requires. | |
| 25 | Measure the module's supply current idle and transmitting. | As in its data sheet; idle means no carrier. | |
| 26 | Look at the signal with an SDR or a spectrum analyzer: idle, during a sequence, and while the board starts. | A carrier at 310 MHz only during the HIGH parts. Write down the frequency. | |
| 27 | Test a receiver of the same type as the gate's, **on the bench, with nothing connected to its relay**. | It reacts to the right RF key and not to another one. If not, the timing defaults need correcting: they come from the specification and were never measured on a receiver. | |

## Results on record

| Date | What | Result |
| --- | --- | --- |
| 2026-12-30 | All tests of this guide, with the M5 software (pull request 21) | The project owner reported that all have been run and work. Firmware version and measured values were not given. |

Still open:

* **Backlight hardware.** The change of its circuit and the move from GPIO 8 to GPIO 4 (section 2) are not done. The project owner accepts the present state for now. The light has to be tested again after the change.
* **Measured values.** The report below is not filled in. The longest time between key scans, the pulse times of the RF sequence and the carrier frequency are therefore not on record. M6 asks for them ([implementation plan](IMPLEMENTATION-PLAN.md) §3).

## Report

| Item | Value |
| --- | --- |
| Date | |
| Boards (seller, marking), one line each | |
| Keypad and transmitter module (type, supply voltage) | |
| Firmware versions | |
| Raspberry Pi OS and Mosquitto version (`mosquitto -h \| head -1`) | |
| Longest time between key scans / longest main loop pause | |
| Largest difference between the measured length on the Overview and the recording (step 19) | |
| Measured carrier frequency | |
| Steps not done, and why | |
