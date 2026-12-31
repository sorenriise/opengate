#!/usr/bin/env python3
"""Look up a .local name the way the ESP32 nodes do, and print its IPv4 addresses.

The nodes find the broker by the Raspberry Pi's mDNS name. They ask with a
single multicast question from an ordinary port ("one-shot query", RFC 6762
section 5.1), so this program does the same: it needs nothing but Python and
does not use the computer's own name lookup, which may have other sources.

Usage: python3 scripts/mdns_lookup.py <name>.local [--from <address>]

--from names one of this computer's addresses, to ask in that network.
Exit status 1 means that nothing answered.
"""

import argparse
import os
import socket
import struct
import sys

GROUP = ("224.0.0.251", 5353)
TYPE_A = 1
CLASS_IN = 1
TRIES = 3
WAIT_S = 1.0


def question(name):
    labels = b"".join(bytes([len(label)]) + label for label in name.encode("ascii").split(b"."))
    return labels + b"\0" + struct.pack(">HH", TYPE_A, CLASS_IN)


def skip_name(packet, at):
    while True:
        length = packet[at]
        if length >= 0xC0:  # compressed: a pointer ends the name
            return at + 2
        at += 1 + length
        if length == 0:
            return at


def addresses(packet, query_id):
    """The A records in the answer to our question."""
    packet_id, flags, questions, answers = struct.unpack(">HHHH", packet[:8])
    if packet_id != query_id or not flags & 0x8000:
        return []
    at = 12
    for _ in range(questions):
        at = skip_name(packet, at) + 4
    found = []
    for _ in range(answers):
        at = skip_name(packet, at)
        kind, _, _, size = struct.unpack(">HHIH", packet[at:at + 10])
        at += 10
        if kind == TYPE_A and size == 4:
            found.append(socket.inet_ntoa(packet[at:at + 4]))
        at += size
    return found


def look_up(name, source):
    query_id = int.from_bytes(os.urandom(2), "big")
    query = struct.pack(">HHHHHH", query_id, 0, 1, 0, 0, 0) + question(name)
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock:
        sock.settimeout(WAIT_S)
        if source:
            sock.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_IF, socket.inet_aton(source))
            sock.bind((source, 0))
        for _ in range(TRIES):
            sock.sendto(query, GROUP)
            try:
                while True:
                    found = addresses(sock.recv(4096), query_id)
                    if found:
                        return found
            except socket.timeout:
                pass
            except (IndexError, struct.error):
                pass  # not a DNS packet
    return []


def main():
    parser = argparse.ArgumentParser(description="Look up a .local name as the ESP32 nodes do.")
    parser.add_argument("name")
    parser.add_argument("--from", dest="source", metavar="ADDRESS")
    options = parser.parse_args()
    labels = options.name.split(".")
    if labels[-1].lower() != "local" or not all(0 < len(label) < 64 for label in labels):
        parser.error("the name must end in .local")
    try:
        found = look_up(options.name, options.source)
    except OSError as error:
        sys.exit("cannot ask the network: %s" % error)
    if not found:
        sys.exit("nothing answers to %s" % options.name)
    print("\n".join(found))


if __name__ == "__main__":
    main()
