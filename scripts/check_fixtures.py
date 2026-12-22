#!/usr/bin/env python3
"""Independent check of the shared test fixtures in tests/fixtures.

This is a development utility, not part of any deployed OpenGate component.
It deliberately shares no code with the C++ libraries: digests, checksums and
Base64 come from the Python standard library, and the message rules below are
written directly from the requirement documents. If this script and the C++
tests agree on the same fixture files, an error in one implementation is not
silently copied into the fixtures.

Usage:
    python3 scripts/check_fixtures.py [--verbose] [FIXTURE_DIR]

Exit status is 0 when every fixture matches its expectation, 1 otherwise.
Needs Python 3.8 or later and no third-party packages.
"""

import argparse
import base64
import hashlib
import json
import os
import re
import struct
import sys
import zlib

MAX_SAFE_INTEGER = 9007199254740991  # REQ-NODE-CONFIGURATION §6.1

# REQ-KEYCODE-VALIDATOR §2 and §3: published test vectors.
SPEC_BLOCK0_CRC32 = "3b90b063"
SPEC_EMPTY_CRC32 = "c971a876"  # REQ-CODE-MANAGER §3.1
SPEC_BLOCK0_SHA256 = "9f3e44e08165fab59a912d82bbad02858bfdc038125950ca6cdf508f35371bb0"
SPEC_EMPTY_SHA256 = "6d9c54dee5660c46886f32d80e57e9dd0ffa57ee0cd2a762b036d9c8e0c3a33a"
SPEC_BLOCK0_BASE64 = "AFAHWgCxsnY" + "A" * 256 + "="
SPEC_EMPTY_BASE64 = "A" * 267 + "="
SPEC_BLOCK0_BYTES = bytes.fromhex("0050075A" "00B1B276") + bytes(192)
SPEC_MAX_INVENTORY_BYTES = 3479
BROKER_MAX_PACKET_BYTES = 4096

NODE_ID_RE = re.compile(r"[A-Za-z0-9_-]{1,64}")
CODE_RE = re.compile(r"[0-9]{4,6}")
SHA256_HEX_RE = re.compile(r"[0-9a-f]{64}")
CRC32_HEX_RE = re.compile(r"[0-9a-f]{8}")
BASE64_RE = re.compile(r"(?:[A-Za-z0-9+/]{4})*(?:[A-Za-z0-9+/]{2}==|[A-Za-z0-9+/]{3}=)?")

# REQ-GATE-ACTUATOR §4.3 / §4.4.
RESULT_REASONS = {
    "completed": {"completed"},
    "fault": {"hardware_fault"},
    "rejected": {
        "malformed", "retained", "clock_unavailable", "disconnected",
        "issued_before_boot", "invalid_time", "expired", "duplicate",
        "capacity", "busy",
    },
}


class Malformed(Exception):
    """The payload does not satisfy the wire contract."""


# --------------------------------------------------------------------------
# Strict JSON object parsing (REQ-NODE-CONFIGURATION §6.1)
# --------------------------------------------------------------------------

def _no_duplicates(pairs):
    seen = {}
    for key, value in pairs:
        if key in seen:
            raise Malformed("duplicate member %r" % key)
        seen[key] = value
    return seen


def _no_constants(name):
    raise Malformed("non-JSON constant %s" % name)


def parse_object(payload):
    """UTF-8 JSON object; unknown members allowed, duplicate names malformed."""
    try:
        text = payload.decode("utf-8")
    except UnicodeDecodeError:
        raise Malformed("payload is not UTF-8")
    try:
        value = json.loads(text, object_pairs_hook=_no_duplicates, parse_constant=_no_constants)
    except ValueError as error:
        raise Malformed("not JSON: %s" % error)
    if not isinstance(value, dict):
        raise Malformed("payload is not a JSON object")
    return value


def member(obj, name):
    if name not in obj:
        raise Malformed("missing member %r" % name)
    return obj[name]


def utf8_len(text):
    return len(text.encode("utf-8"))


def require_string(obj, name, max_bytes=None):
    value = member(obj, name)
    if not isinstance(value, str) or value == "":
        raise Malformed("%s must be a nonempty string" % name)
    if max_bytes is not None and utf8_len(value) > max_bytes:
        raise Malformed("%s is longer than %d UTF-8 bytes" % (name, max_bytes))
    return value


def require_node_id(obj, name):
    value = member(obj, name)
    if not isinstance(value, str) or not NODE_ID_RE.fullmatch(value):
        raise Malformed("%s must be 1-64 ASCII letters, digits, '_' or '-'" % name)
    return value


def require_timestamp(obj, name):
    value = member(obj, name)
    # bool is a subclass of int in Python; JSON true/false are not integers.
    if type(value) is not int or value < 0 or value > MAX_SAFE_INTEGER:
        raise Malformed("%s must be a nonnegative safe integer" % name)
    return value


# --------------------------------------------------------------------------
# Per-message contracts
# --------------------------------------------------------------------------

def check_keypad_event(payload):
    """REQ-KEYPAD-ESP32 §5, REQ-KEYCODE-VALIDATOR §4."""
    obj = parse_object(payload)
    require_string(obj, "event_id", 128)
    require_timestamp(obj, "timestamp")
    require_node_id(obj, "node_id")
    if member(obj, "type") != "keypad":
        raise Malformed("type must be \"keypad\"")
    code = member(obj, "code")
    if not isinstance(code, str) or not CODE_RE.fullmatch(code):
        raise Malformed("code must be a string of 4-6 ASCII digits")
    return obj


def check_keypad_feedback(payload):
    """REQ-KEYPAD-ESP32 §5."""
    obj = parse_object(payload)
    require_string(obj, "event_id", 128)
    require_node_id(obj, "node_id")
    if member(obj, "status") not in ("accepted", "rejected"):
        raise Malformed("status must be accepted or rejected")
    require_string(obj, "reason", 128)
    require_timestamp(obj, "timestamp")
    return obj


def check_open_command(payload):
    """REQ-GATE-ACTUATOR §4.2 (shape only; the time guards are separate)."""
    obj = parse_object(payload)
    require_string(obj, "cmd_id", 128)
    require_timestamp(obj, "issued_at")
    require_timestamp(obj, "expires_at")
    require_string(obj, "source_event_id", 128)
    require_string(obj, "validator_id", 64)
    require_string(obj, "reason", 128)
    return obj


def check_actuator_result(payload):
    """REQ-GATE-ACTUATOR §4.4."""
    obj = parse_object(payload)
    for name in ("cmd_id", "source_event_id"):
        if member(obj, name) is not None:
            require_string(obj, name, 128)
    require_timestamp(obj, "timestamp")
    status = member(obj, "status")
    if not isinstance(status, str) or status not in RESULT_REASONS:
        raise Malformed("status must be completed, rejected or fault")
    reason = require_string(obj, "reason")
    if reason not in RESULT_REASONS[status]:
        raise Malformed("reason %r is not defined for status %r" % (reason, status))
    return obj


def check_actuator_state(payload):
    """REQ-GATE-ACTUATOR §4.4."""
    obj = parse_object(payload)
    state = member(obj, "state")
    cmd_id = member(obj, "cmd_id")
    reason = member(obj, "reason")
    expected_reason = {"idle": None, "transmitting": None, "not_ready": "clock_unavailable",
                       "fault": "hardware_fault"}
    if not isinstance(state, str) or state not in expected_reason:
        raise Malformed("state must be idle, transmitting, not_ready or fault")
    if state == "transmitting":
        require_string(obj, "cmd_id", 128)
    elif cmd_id is not None:
        raise Malformed("cmd_id must be null unless transmitting")
    if reason != expected_reason[state]:
        raise Malformed("reason %r does not belong to state %r" % (reason, state))
    if "timestamp" in obj:  # omitted without a valid clock
        require_timestamp(obj, "timestamp")
    return obj


def check_keycode_audit(payload):
    """REQ-KEYCODE-VALIDATOR §5: credential-free decision record."""
    obj = parse_object(payload)
    if member(obj, "event_id") is not None:
        require_string(obj, "event_id", 128)
    if member(obj, "node_id") is not None:
        require_node_id(obj, "node_id")
    if "timestamp" in obj:
        require_timestamp(obj, "timestamp")
    decision = member(obj, "decision")
    if decision not in ("accepted", "rejected"):
        raise Malformed("decision must be accepted or rejected")
    require_string(obj, "reason", 128)
    index, meta = member(obj, "block_index"), member(obj, "entry_meta")
    if decision == "accepted":
        if type(index) is not int or not 0 <= index <= 49:
            raise Malformed("block_index must be 0-49 for an accepted code")
        if type(meta) is not int or not 0 <= meta <= 1023:
            raise Malformed("entry_meta must be 0-1023 for an accepted code")
    elif index is not None or meta is not None:
        raise Malformed("block_index and entry_meta must be null for a rejection")
    require_node_id(obj, "validator_id")
    if "code" in obj:
        raise Malformed("an audit record never contains the code")
    return obj


def check_inventory(payload):
    """REQ-KEYCODE-VALIDATOR §3.3."""
    obj = parse_object(payload)
    require_timestamp(obj, "timestamp")
    require_node_id(obj, "validator_id")
    digests = member(obj, "block_sha256")
    if not isinstance(digests, list) or len(digests) != 50:
        raise Malformed("block_sha256 must be an array of exactly 50 strings")
    for digest in digests:
        if not isinstance(digest, str) or not SHA256_HEX_RE.fullmatch(digest):
            raise Malformed("each digest must be 64 lowercase hexadecimal digits")
    return obj


def check_block_bytes(raw):
    """REQ-KEYCODE-VALIDATOR §2: every word is unused or a valid entry."""
    if len(raw) != 200:
        raise Malformed("block must be exactly 200 bytes, got %d" % len(raw))
    for slot, (word,) in enumerate(struct.iter_unpack(">I", raw)):
        if word & 0xFFF00000 == 0:
            continue  # unused slot
        length_flag = (word >> 20) & 0x3
        value = word & 0x000FFFFF
        if length_flag == 0:
            raise Malformed("slot %d: zero length flag in a used entry" % slot)
        digits = length_flag + 3
        if value > 10 ** digits - 1:
            raise Malformed("slot %d: value %d out of range for %d digits" % (slot, value, digits))


def check_code_block(payload):
    """REQ-KEYCODE-VALIDATOR §3.1."""
    obj = parse_object(payload)
    require_string(obj, "update_id")
    require_timestamp(obj, "timestamp")
    require_string(obj, "source_node_id")
    require_string(obj, "version")
    index = member(obj, "block_index")
    if type(index) is not int or not 0 <= index <= 49:
        raise Malformed("block_index must be an integer 0-49")
    if member(obj, "encoding") != "base64":
        raise Malformed("encoding must be exactly \"base64\"")
    text = member(obj, "payload_200b")
    if not isinstance(text, str) or not BASE64_RE.fullmatch(text):
        raise Malformed("payload_200b is not standard padded Base64")
    raw = base64.b64decode(text, validate=True)
    if base64.b64encode(raw).decode("ascii") != text:
        raise Malformed("payload_200b is not canonical Base64")
    checksum = member(obj, "checksum")
    if not isinstance(checksum, str) or not CRC32_HEX_RE.fullmatch(checksum):
        raise Malformed("checksum must be eight lowercase hexadecimal digits")
    check_block_bytes(raw)
    if checksum != "%08x" % (zlib.crc32(raw) & 0xFFFFFFFF):
        raise Malformed("checksum does not match the decoded bytes")
    return obj


MESSAGE_KINDS = {
    "keypad-event": check_keypad_event,
    "keypad-feedback": check_keypad_feedback,
    "open-command": check_open_command,
    "actuator-result": check_actuator_result,
    "actuator-state": check_actuator_state,
    "keycode-audit": check_keycode_audit,
    "inventory": check_inventory,
    "code-block": check_code_block,
}


# --------------------------------------------------------------------------
# Time rules
# --------------------------------------------------------------------------

def open_command_decision(command, now_ms, boot_utc_ms):
    """REQ-GATE-ACTUATOR §4.3 step 2, in the specified order."""
    issued, expires = command["issued_at"], command["expires_at"]
    if issued < boot_utc_ms + 1000:
        return False, "issued_before_boot"
    if expires <= issued or expires - issued > 5000 or issued > now_ms + 1000:
        return False, "invalid_time"
    if now_ms >= expires:
        return False, "expired"
    return True, None


def keypad_event_fresh(event, now_ms):
    """REQ-KEYCODE-VALIDATOR §4 step 2."""
    timestamp = event["timestamp"]
    return now_ms < timestamp + 5000 and timestamp <= now_ms + 1000


def keypad_feedback_in_window(feedback, now_ms, elapsed_ms):
    """REQ-KEYPAD-ESP32 §3.3."""
    age = now_ms - feedback["timestamp"]
    return elapsed_ms < 2000 and -1000 <= age < 2000


# Boundary cases the implementation plan (M3 table) requires to exist.
REQUIRED_BOUNDARY_CASES = {
    "open_command": {
        "age-4999", "age-5000-now-equals-expires-at", "future-skew-1000", "future-skew-1001",
        "boot-guard-999", "boot-guard-1000-equality",
    },
    "keypad_event": {"age-4999", "age-5000", "future-skew-1000", "future-skew-1001"},
    "keypad_feedback": {
        "utc-age-1999", "utc-age-2000", "future-skew-1000", "future-skew-1001",
        "elapsed-1999", "elapsed-2000",
    },
}


# --------------------------------------------------------------------------
# Runner
# --------------------------------------------------------------------------

class Report:
    def __init__(self, verbose):
        self.verbose = verbose
        self.checked = 0
        self.failures = []

    def ok(self, label):
        self.checked += 1
        if self.verbose:
            print("ok    %s" % label)

    def fail(self, label, why):
        self.checked += 1
        self.failures.append("%s: %s" % (label, why))
        print("FAIL  %s: %s" % (label, why))

    def expect(self, condition, label, why="does not match"):
        if condition:
            self.ok(label)
        else:
            self.fail(label, why)


def read_bytes(path):
    with open(path, "rb") as handle:
        return handle.read()


def read_text_line(path):
    return read_bytes(path).decode("ascii").strip()


def check_vectors(report):
    """Spec vectors that need no fixture file."""
    report.expect("%08x" % zlib.crc32(b"123456789") == "cbf43926", "vector: CRC-32 check value")
    for code, meta, flag, expected in (("1882", 1, 1, 0x0050075A), ("111222", 2, 3, 0x00B1B276)):
        word = (meta << 22) | (flag << 20) | int(code, 10)
        report.expect(word == expected, "vector: packed word for code %s" % code,
                      "got %08X, spec says %08X" % (word, expected))
    report.expect(SPEC_BLOCK0_BYTES[:8] == bytes.fromhex("0050075A00B1B276"),
                  "vector: block 0 wire bytes are big-endian")


def check_blocks(report, root):
    blocks = os.path.join(root, "blocks")
    cases = (
        ("block0", SPEC_BLOCK0_BYTES, SPEC_BLOCK0_CRC32, SPEC_BLOCK0_SHA256, SPEC_BLOCK0_BASE64),
        ("empty", bytes(200), SPEC_EMPTY_CRC32, SPEC_EMPTY_SHA256, SPEC_EMPTY_BASE64),
    )
    for name, spec_bytes, spec_crc, spec_sha, spec_b64 in cases:
        label = "blocks/%s" % name
        try:
            raw = read_bytes(os.path.join(blocks, name + ".bin"))
            crc_file = read_text_line(os.path.join(blocks, name + ".crc32"))
            sha_file = read_text_line(os.path.join(blocks, name + ".sha256"))
            b64_file = read_text_line(os.path.join(blocks, name + ".b64"))
        except (OSError, UnicodeDecodeError) as error:
            report.fail(label, "cannot read: %s" % error)
            continue
        crc = "%08x" % (zlib.crc32(raw) & 0xFFFFFFFF)
        sha = hashlib.sha256(raw).hexdigest()
        b64 = base64.b64encode(raw).decode("ascii")
        report.expect(raw == spec_bytes, label + ".bin equals the specified bytes")
        report.expect(crc == spec_crc, label + ".bin CRC-32 equals the spec value", "computed " + crc)
        report.expect(sha == spec_sha, label + ".bin SHA-256 equals the spec value", "computed " + sha)
        report.expect(b64 == spec_b64, label + ".bin Base64 equals the spec text")
        report.expect(crc_file == crc, label + ".crc32 matches the bytes", "file says " + crc_file)
        report.expect(sha_file == sha, label + ".sha256 matches the bytes", "file says " + sha_file)
        report.expect(b64_file == b64 and len(b64_file) == 268, label + ".b64 matches the bytes")
        try:
            check_block_bytes(raw)
            report.ok(label + ".bin entries are valid")
        except Malformed as error:
            report.fail(label + ".bin entries", str(error))


def check_messages(report, root):
    messages = os.path.join(root, "messages")
    counts = {}
    found = sorted(os.listdir(messages)) if os.path.isdir(messages) else []
    for kind in found:
        if kind not in MESSAGE_KINDS:
            report.fail("messages/%s" % kind, "no rules for this message kind in check_fixtures.py")
    for kind, checker in MESSAGE_KINDS.items():
        for expectation in ("well-formed", "malformed"):
            folder = os.path.join(messages, kind, expectation)
            names = sorted(os.listdir(folder)) if os.path.isdir(folder) else []
            counts[(kind, expectation)] = len(names)
            if not names:
                report.fail("messages/%s/%s" % (kind, expectation), "no fixture files")
            for name in names:
                label = "messages/%s/%s/%s" % (kind, expectation, name)
                payload = read_bytes(os.path.join(folder, name))
                try:
                    checker(payload)
                    problem = None
                except Malformed as error:
                    problem = str(error)
                if expectation == "well-formed":
                    report.expect(problem is None, label, "expected well-formed, but: %s" % problem)
                else:
                    report.expect(problem is not None, label, "expected malformed, but it passes every rule")
                    if problem is not None and report.verbose:
                        print("        (%s)" % problem)

    # REQ-KEYCODE-VALIDATOR §3.3 / REQ-MQTT-BROKER §5: largest v1 message.
    path = os.path.join(messages, "inventory", "well-formed", "maximum-size.json")
    if os.path.isfile(path):
        payload = read_bytes(path)
        topic = "hoa/gate/%s/auth/codes/inventory/%s" % ("a" * 64, "V" * 64)
        body = 2 + len(topic) + 2 + len(payload)  # topic length, topic, packet id, payload
        packet = 1 + (2 if body >= 128 else 1) + body  # fixed header + remaining length
        report.expect(len(payload) == SPEC_MAX_INVENTORY_BYTES, "maximum-size inventory is 3479 bytes",
                      "is %d bytes" % len(payload))
        report.expect(packet <= BROKER_MAX_PACKET_BYTES, "maximum-size inventory fits a 4096-byte packet",
                      "QoS 1 packet would be %d bytes" % packet)
    else:
        report.fail("messages/inventory/well-formed/maximum-size.json", "missing")
    return counts


def check_time_boundaries(report, root):
    path = os.path.join(root, "time-boundaries.json")
    try:
        data = parse_object(read_bytes(path))
    except (OSError, Malformed) as error:
        report.fail("time-boundaries.json", "cannot read: %s" % error)
        return 0
    total = 0
    for section, required in REQUIRED_BOUNDARY_CASES.items():
        cases = data.get(section, {}).get("cases", [])
        names = [case.get("name") for case in cases]
        report.expect(len(names) == len(set(names)), "time-boundaries %s: case names are unique" % section)
        missing = sorted(required - set(names))
        report.expect(not missing, "time-boundaries %s: required boundary cases present" % section,
                      "missing %s" % ", ".join(missing))
        for case in cases:
            total += 1
            label = "time-boundaries %s/%s" % (section, case.get("name"))
            try:
                if section == "open_command":
                    command = check_open_command(json.dumps(case["command"]).encode("utf-8"))
                    admitted, reason = open_command_decision(command, case["now_ms"], case["boot_utc_ms"])
                    actual = (admitted, reason)
                    expected = (case["admitted"], case.get("reason"))
                elif section == "keypad_event":
                    event = check_keypad_event(json.dumps(case["event"]).encode("utf-8"))
                    actual, expected = keypad_event_fresh(event, case["now_ms"]), case["admitted"]
                else:
                    feedback = check_keypad_feedback(json.dumps(case["feedback"]).encode("utf-8"))
                    actual = keypad_feedback_in_window(feedback, case["now_ms"], case["elapsed_since_submit_ms"])
                    expected = case["admitted"]
            except (KeyError, Malformed) as error:
                report.fail(label, "bad case: %s" % error)
                continue
            report.expect(actual == expected, label, "rules give %r, fixture expects %r" % (actual, expected))
    return total


def main():
    default_root = os.path.join(os.path.dirname(os.path.abspath(__file__)), os.pardir, "tests", "fixtures")
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("fixture_dir", nargs="?", default=default_root)
    parser.add_argument("--verbose", action="store_true", help="list every check, not only failures")
    args = parser.parse_args()
    root = os.path.normpath(args.fixture_dir)
    if not os.path.isdir(root):
        print("fixture directory not found: %s" % root)
        return 1

    report = Report(args.verbose)
    check_vectors(report)
    check_blocks(report, root)
    counts = check_messages(report, root)
    boundary_cases = check_time_boundaries(report, root)

    print("Fixture directory: %s" % root)
    for kind in MESSAGE_KINDS:
        print("  %-16s %3d well-formed, %3d malformed" %
              (kind, counts.get((kind, "well-formed"), 0), counts.get((kind, "malformed"), 0)))
    print("  %-16s %3d cases" % ("time boundaries", boundary_cases))
    print("%d checks, %d failed" % (report.checked, len(report.failures)))
    return 1 if report.failures else 0


if __name__ == "__main__":
    sys.exit(main())
