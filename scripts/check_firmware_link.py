#!/usr/bin/env python3
"""Check what a linked ESP32 firmware image contains, from its linker map.

espMqttClient's manifest pulls in AsyncTCP (LGPL-3.0) and PlatformIO compiles
it, but OpenGate uses only the synchronous client, so none of AsyncTCP may end
up in an image (IMPLEMENTATION-PLAN §2). This reads the map file written next
to firmware.elf and fails if any AsyncTCP code or data, or espMqttClient's
asynchronous client, or the unused Matter or Bluetooth libraries, was placed in
the image. V1 also uses no TLS, so it fails if a TLS socket, TLS session code,
X.509 certificate processing, an HTTP(S) client or a secure MQTT transport is
in the image.

With --require-adapter it also fails unless the MQTT adapter itself is in the
image, so the check cannot pass on an image that links no MQTT code at all.

Usage:
    python3 scripts/check_firmware_link.py [--require-adapter] <firmware.map> [...]

Development utility only; needs Python 3.8 or later (PlatformIO already does).
"""

import re
import sys

MAP_START = "Linker script and memory map"
# An input section placed by the linker: [name] address size object-file.
# Long section names put the rest on the following line.
PLACED = re.compile(r"^\s+(?:\S+\s+)?0x([0-9a-fA-F]+)\s+0x([0-9a-fA-F]+)\s+(\S.*\.(?:o|obj)\)?)\s*$")
# An output section starts in the first column: name address size, the numbers
# on the next line after a long name.
OUTPUT = re.compile(r"^(\S+)(?:\s+0x([0-9a-fA-F]+)\s+0x[0-9a-fA-F]+)?\s*$")
OUTPUT_ADDRESS = re.compile(r"^\s+0x([0-9a-fA-F]+)\s+0x[0-9a-fA-F]+\s*$")
FORBIDDEN = {
    "AsyncTCP": re.compile(r"AsyncTCP"),
    "espMqttClient asynchronous client": re.compile(r"espMqttClientAsync\.cpp"),
    # No OpenGate firmware uses Matter or Bluetooth; see
    # projects/pio_libstdcxx_first.py for how they once got in. (The Arduino
    # core itself keeps one small libbt function to free Bluetooth memory.)
    "Matter (esp_matter)": re.compile(r"esp_matter\.a"),
    "Bluetooth stack": re.compile(r"libbt\.a\(ble_|libbtdm_app\.a"),
    # V1 uses no TLS (REQ-MQTT-BROKER §6): plain MQTT on a trusted network and
    # no HTTPS. espMqttClient always compiles its TLS client class, so compiled
    # is not the question; none of the following may be placed in an image.
    "NetworkClientSecure (Arduino TLS socket)": re.compile(
        r"NetworkClientSecure|WiFiClientSecure|ssl_client\.c(?:pp)?\.o|ClientSecureSync\.cpp"),
    "TLS session handling (mbedTLS SSL, esp-tls)": re.compile(
        r"libmbedtls\.a\(|libesp-tls\.a\(|libesp_tls\.a\("),
    "X.509 certificate processing": re.compile(
        r"libmbedx509\.a\(|x509[^/]*\.o|esp_crt_bundle|pkcs7"),
    "HTTPS and HTTP client support": re.compile(
        r"HTTPClient|libesp_http_client\.a\(|libesp_https_ota\.a\(|libesp_https_server\.a\("
        r"|HTTPUpdate|NetworkClientSecure"),
    "Secure MQTT transport (ESP-IDF mqtt, TLS transport)": re.compile(
        r"libmqtt\.a\(|transport_ssl|transport_ws|espMqttClientSecure"),
}
ADAPTER = {
    "opengate-arduino esp_mqtt_transport.cpp": re.compile(r"esp_mqtt_transport\.cpp"),
    "opengate-core mqtt_client.cpp": re.compile(r"mqtt_client\.cpp"),
    "espMqttClient MqttClient.cpp": re.compile(r"[/(]MqttClient\.cpp"),
}


def loaded_bytes(path):
    """Bytes placed in the image per object file.

    Only output sections with a load address count. Debug information and
    other non-loaded output sections are at address 0, and so are the input
    sections the linker removed.
    """
    totals = {}
    in_map = False
    section_loaded = False
    pending_section = False
    with open(path, "r", encoding="utf-8", errors="replace") as handle:
        for line in handle:
            if not in_map:
                in_map = line.startswith(MAP_START)
                continue
            if pending_section:
                pending_section = False
                match = OUTPUT_ADDRESS.match(line)
                if match:
                    section_loaded = int(match.group(1), 16) != 0
                    continue
            if line[:1] not in (" ", "\t", "\n", ""):
                match = OUTPUT.match(line)
                if match:
                    if match.group(2) is None:
                        section_loaded = False
                        pending_section = True
                    else:
                        section_loaded = int(match.group(2), 16) != 0
                continue
            if not section_loaded:
                continue
            match = PLACED.match(line)
            if not match:
                continue
            address, size, obj = int(match.group(1), 16), int(match.group(2), 16), match.group(3)
            if address and size:
                totals[obj] = totals.get(obj, 0) + size
    if not in_map:
        raise ValueError("not a linker map: '%s' not found" % MAP_START)
    return totals


def total_for(totals, pattern):
    return sum(size for obj, size in totals.items() if pattern.search(obj))


def check(path, require_adapter):
    totals = loaded_bytes(path)
    problems = []
    for name, pattern in FORBIDDEN.items():
        size = total_for(totals, pattern)
        if size:
            problems.append("%s: %d bytes are linked into the image" % (name, size))
        else:
            print("ok: %s: 0 bytes of %s in the image" % (path, name))
    for name, pattern in ADAPTER.items():
        size = total_for(totals, pattern)
        if size:
            print("ok: %s: %s is linked (%d bytes)" % (path, name, size))
        elif require_adapter:
            problems.append("%s is not in the image, so this check proves nothing" % name)
    return problems


def main(argv):
    require_adapter = "--require-adapter" in argv
    paths = [argument for argument in argv[1:] if argument != "--require-adapter"]
    if not paths:
        print(__doc__, file=sys.stderr)
        return 2
    failed = False
    for path in paths:
        try:
            problems = check(path, require_adapter)
        except (OSError, ValueError) as error:
            problems = [str(error)]
        for problem in problems:
            failed = True
            print("FAIL: %s: %s" % (path, problem), file=sys.stderr)
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
