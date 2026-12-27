# M5-BENCH-GUIDE.md — Wiring and tests of the keypad, the transmitter and the Pi (v1.1)

These checks close the M5 exit gate of the [implementation plan](IMPLEMENTATION-PLAN.md) §3. They need real switches, a real transmit pin and a real Pi, which the host tests cannot show. **None of it has been done yet.** Fill in the result column and keep the copy with the date, the boards and the firmware version.

**Bench only.** From M5 on, the actuator firmware really transmits. Until M6 is finished, no receiver that can move a gate may be in range or connected, including the one in the gate itself. The two access codes of the stub Code Manager are printed in this repository.

## You need

* Two ESP32-C3 Super Mini boards that passed the [M4 checklist](M4-BENCH-CHECKLIST.md), the Pi 5, and the test network with its broker.
* The 3x4 keypad with its backlight, the 310 MHz OOK transmitter module, and the data sheets of both.
* A multimeter. A logic analyzer or an oscilloscope for the transmit pin; a cheap 8-channel USB analyzer at 1 MHz or more is enough.
* Resistors: 10 kΩ, and what the backlight needs. A small logic-level N-channel MOSFET or an NPN transistor for the backlight.
* On the broker machine, a window with everything that is published, including the entered codes. Use it with the test codes only:

  ```sh
  mosquitto_sub -h <broker> -v -t 'hoa/gate/main/#'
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
| 8 | As 2; also the blue LED on the board | Avoid | Refused |
| 9 | BOOT button; LOW starts the USB loader. Pull-up | Avoid | Refused |
| 20, 21 | Serial port of the chip's loader; 21 is driven HIGH | Avoid | Refused |

"Refused": the Configuration tab does not accept the pin as Transmit GPIO, because it can be HIGH before the firmware runs. The keypad needs eight pins, exactly the eight without a second use. The samples in the Configuration tab are such a set: rows 0, 1, 3, 4, columns 5, 6, 7, backlight 10. They are a proposal; what counts is your wiring.

Write down your assignment:

| Function | GPIO | Wire colour / connector pin |
| --- | --- | --- |
| Row 1 (keys 1 2 3) | | |
| Row 2 (keys 4 5 6) | | |
| Row 3 (keys 7 8 9) | | |
| Row 4 (keys * 0 #) | | |
| Column 1 (keys 1 4 7 *) | | |
| Column 2 (keys 2 5 8 0) | | |
| Column 3 (keys 3 6 9 #) | | |
| Backlight switch | | |
| Transmitter DATA (second board) | | |

## 2. Wiring

**All ESP32 pins are 3.3 V pins.** Nothing that is connected to them may be above 3.3 V, not even through a pull-up resistor. Wire with everything unpowered.

**Keypad matrix.** Rows and columns go directly to the pins; no resistors are needed. The firmware drives one row LOW at a time and leaves the others open, and uses the chip's own pull-ups on the columns. For a cable longer than about a metre, add 4.7 kΩ from each column to 3.3 V.

If the keypad has no diagram, find the lines with the multimeter on continuity: hold a key and look for the two lines that are connected. Keys in the same row share one line, keys in the same column share the other. No two lines may be connected while no key is pressed.

**Backlight.** A pin can deliver a few milliamperes, not the current of a backlight. Switch it with a transistor:

```text
backlight supply + ──[series resistor as the keypad needs]── LED + ... LED − ── drain
GPIO ──[100 Ω]── gate            gate ──[10 kΩ]── GND            source ── GND
```

With this circuit the light is on when the pin is HIGH; choose HIGH in the Configuration tab. The 10 kΩ keep it dark while the chip starts. Measure the current of the backlight once and compare it with the transistor's rating.

**Transmitter.**

```text
module DATA ── GPIO (Transmit GPIO)         module DATA ──[10 kΩ]── GND
module GND  ── GND of the board             module VCC  ── its own supply voltage
```

* **The 10 kΩ resistor from DATA to GND is required.** From power-on until the firmware runs, and on a board without a configuration, the pin is not driven at all. Only the resistor keeps DATA LOW then.
* Check in the module's data sheet that 3.0 V counts as HIGH at its DATA input at the supply voltage you use. Some 5 V modules need more; those need a level shifter, or a lower supply voltage.
* Check that the DATA input has no pull-up to a voltage above 3.3 V: with the module powered and DATA open, measure DATA against GND.
* Transmit into a dummy load or with the shortest possible range, and only as the rules for 310 MHz at your place allow.

**Power.** An ESP32-C3 takes short peaks of about 350 mA while it transmits over Wi-Fi. Feed the board from a supply that can deliver 500 mA or more, and the transmitter not from a GPIO.

## 3. Pi 5

Update the installation as described in [config/README.md](../config/README.md): build, `cmake --install`, and copy the three units again, because they changed. Then, from the repository:

| # | Do | Expect | Result |
| --- | --- | --- | --- |
| 1 | `sudo scripts/check-pi-services.sh` | "All checks passed": broker and services run and start at boot, files are private, the clock is synchronized, the broker refuses a client without the login, all three services are online. | |
| 2 | `sudo scripts/check-pi-services.sh --restart-test` | "All checks passed" after about a minute: every service and the broker were killed and came back, the credential blocks are unchanged, the retained inventory survived. | |
| 3 | `sudo reboot`; after two minutes step 1 again. | All checks passed without touching anything. | |
| 4 | Pull the Pi's plug while it runs, wait ten seconds, plug it in; after two minutes step 1 again. | All checks passed. Note how long the clock took: `journalctl -b -u systemd-timesyncd`. | |
| 5 | Leave it for a day, then step 1, and `systemctl show -p NRestarts opengate-logger opengate-validator opengate-code-manager mosquitto`. | All checks passed, no restarts. | |

## 4. Keypad

**Before you install the M5 firmware**, open the Configuration tab and check the row, column and backlight pins. The M4 firmware ignored them; this one uses them right after its first start.

| # | Do | Expect | Result |
| --- | --- | --- | --- |
| 6 | With the keypad connected, install `projects/keypad` over USB or over the network. | The board restarts with its configuration, the backlight goes on, and the Overview says "Ready to operate". | |
| 7 | Enter `1234#`, `5678#`, `9012#`, waiting for the light after each. | Three `keypad/event` messages with exactly these codes. That proves the row and column order for every digit. Each key gives one short blink. The light then blinks 3 times fast: rejected. | |
| 8 | Enter `12*1882#`, then `118822`. | `*` clears: the first event has the code `1882`. The second is sent with the sixth digit, without `#`. | |
| 9 | Hold `1` for five seconds, release it, then `882#`. | One digit for the long press: the code is `1882`. | |
| 10 | Press `1` and `2` together. Then `#` alone. | 3 fast blinks each, no event. | |
| 11 | With the Pi's services running, enter one of the two test codes, then a wrong one. | Accepted: 5 slow blinks (each 1/4 s off, 1/4 s on). Rejected: 3 fast ones (1/10 s). A slow-motion video of a phone shows the times. | |
| 12 | Stop the broker (`sudo systemctl stop mosquitto`), enter a code, start the broker again. | 3 fast blinks at once; after the reconnection nothing is sent late. | |
| 13 | Load the machine: open the Overview in two browsers, start Wi-Fi scans in the Wi-Fi Scan tab, switch the access point off and on. Meanwhile enter codes. Then read the Overview, section Operation. | No key is lost or doubled. **Longest time between key scans** at most 10 ms, **Key presses lost** 0. **Longest main loop pause** is how late a blink can be: write it down. | |
| 14 | Switch the access point off for three minutes, press keys, switch it on again. | With the recovery network the light goes off and keys do nothing: out of service. When Wi-Fi is back the light is on, and nothing of what was typed is sent. | |
| 14a | Give the board another address while it stays connected: on the DHCP server of the test network set the lease time to 2 minutes, restart the board, then reserve a different address for its MAC address (the device ID on the Overview) and wait for the next renewal. Then open the page in a new private window, by the new address and by `http://<mdns_name>.local/`, and enter a test code. | The serial console says that the address has changed, or that Wi-Fi ended and is back. Both addresses open the page. The Overview shows the new address and a **Running for** time that has not started again. The code is answered: the MQTT subscription is back. | |
| 15 | Logic analyzer on the four rows, no key pressed. | One row LOW at a time for 2 ms, each every 8 ms; between the pulses the line is open (with the analyzer's input it may float), never driven HIGH. | |

If a key is stuck, or a row is shorted to a column, the Overview says so after a minute.

## 5. Transmitter

### 5.1. The pin alone

**Leave the transmitter module off for this part.** Connect the logic analyzer and the 10 kΩ resistor to the Transmit GPIO. Check the pin in the Configuration tab before installing the M5 firmware, as for the keypad. If the stored pin is one the new firmware refuses (section 1), the board goes back to the M4 firmware by itself; choose another pin first.

| # | Do | Expect | Result |
| --- | --- | --- | --- |
| 16 | Record while you: plug the board in; press RESET; type `restart` and `setup` on the serial console; hold BOOT and press RESET; install a firmware over the network. | The line stays LOW all the time. Note anything longer than 1 µs. | |
| 17 | Record one sequence. From the repository: `python3 scripts/bench_open_command.py \| mosquitto_pub -h <broker> -q 1 -s -t hoa/gate/main/actuator/cmd/open` | One sequence. `actuator/state` goes `transmitting`, then `idle`; `actuator/result` says `completed`. | |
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
