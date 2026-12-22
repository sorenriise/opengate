# Shared test fixtures

Canonical test data taken from the requirement documents. Every build and test
harness uses these same files, so a wire rule is checked against one set of
examples. Everything here is synthetic: the two codes are the published test
codes, not real access credentials, and nothing here can transmit RF.

The files are exact byte sequences. `.gitattributes` stops Git from changing
line endings; do not reformat them or add a trailing newline to a message file.

## `blocks/` — credential blocks

| File | Contents |
| --- | --- |
| `block0.bin` | Stub Block 0: code `1882` (metadata 1) in slot 0, code `111222` (metadata 2) in slot 1, 48 unused slots. 200 bytes, big-endian words `0050075A`, `00B1B276`. |
| `empty.bin` | Empty block: 200 zero bytes. |
| `*.crc32` | CRC-32/ISO-HDLC of the block, eight lowercase hex digits (`3b90b063`, `c971a876`). |
| `*.sha256` | SHA-256 of the block, 64 lowercase hex digits. |
| `*.b64` | Standard padded Base64 of the block, 268 characters. |

The text files hold one value followed by a newline. Source:
[REQ-KEYCODE-VALIDATOR.md](../../docs/REQ-KEYCODE-VALIDATOR.md) §2 and §3,
[REQ-CODE-MANAGER.md](../../docs/REQ-CODE-MANAGER.md) §3.1.

## `messages/` — MQTT payloads

One file per example, holding the payload bytes exactly as published.
`well-formed/` payloads satisfy the wire contract for their topic;
`malformed/` payloads break the rule named by the file. Unknown extra
members are well-formed; duplicate member names are malformed
([REQ-NODE-CONFIGURATION.md](../../docs/REQ-NODE-CONFIGURATION.md) §6.1).

| Directory | Topic | Contract |
| --- | --- | --- |
| `keypad-event/` | `hoa/gate/<area>/keypad/event` | Keypad §5, Validator §4 |
| `keypad-feedback/` | `hoa/gate/<area>/keypad/feedback` | Keypad §5 |
| `open-command/` | `hoa/gate/<area>/actuator/cmd/open` | Actuator §4.2 |
| `actuator-result/` | `hoa/gate/<area>/actuator/result` | Actuator §4.4 |
| `actuator-state/` | `hoa/gate/<area>/actuator/state` | Actuator §4.4 |
| `keycode-audit/` | `hoa/gate/<area>/audit/keycode` | Validator §5 |
| `inventory/` | `hoa/gate/<area>/auth/codes/inventory/<validator_id>` | Validator §3.3 |
| `code-block/` | `hoa/gate/<area>/auth/codes/block` | Validator §3.1 and §2 |

Notes:

* "Well-formed" is about the payload only. A well-formed message can still be
  rejected for another reason: it was delivered retained, it is stale, it is a
  duplicate, or the node is not ready. Those cases depend on delivery flags,
  clocks and state, not on the payload, and are covered by the tests of the
  milestone that implements them.
* An open command whose lifetime is wrong (`expires_at` not after `issued_at`,
  or more than 5000 ms) is well-formed and rejected as `invalid_time`, not
  `malformed`. Such commands are in `time-boundaries.json`.
* `inventory/well-formed/maximum-size.json` is the largest v1 message: exactly
  3,479 bytes, about 3,645 bytes as a QoS 1 packet on a maximum-length topic.
* `actuator-result/malformed/status-aborted.json` records that v1 has no
  `aborted` result (Actuator §4.3 step 6).
* `code-block/well-formed/unused-slots-with-low-bits.json` contains words whose
  top 12 bits are zero but whose low bits are not. Validator §2 defines these
  as unused slots that never match, so the block is accepted, although a
  Code Manager must write `00000000` for padding.

## `time-boundaries.json` — freshness rules

Well-formed messages with the clock values that decide whether they are
admitted. Each case gives the receiver's current UTC time (`now_ms`), and where
relevant the Actuator's boot time (`boot_utc_ms`) or the keypad's monotonic
time since submission (`elapsed_since_submit_ms`), with the expected outcome in
`admitted`. Open-command cases that are not admitted also give the Actuator
rejection `reason`.

| Section | Rule |
| --- | --- |
| `open_command` | Actuator §4.3 step 2, in order: `issued_before_boot`, `invalid_time`, `expired`. |
| `keypad_event` | Validator §4 step 2: current time strictly before timestamp + 5000 ms; timestamp at most 1000 ms ahead. |
| `keypad_feedback` | Keypad §3.3: `-1000 <= now - timestamp < 2000` and less than 2000 ms since submission. |

## Checking the fixtures

Two unrelated implementations check these files:

* the C++ unit tests (`tests/unit/test_fixture_blocks.cpp`) check the blocks
  with the portable core's own CRC-32, SHA-256 and Base64;
* `scripts/check_fixtures.py` checks every file with the Python standard
  library and rules written directly from the requirements. CTest runs it as
  `fixtures.independent_check`.

```sh
python3 scripts/check_fixtures.py            # summary
python3 scripts/check_fixtures.py --verbose  # every check, and why each malformed file fails
```

When you add a fixture, put it in the matching directory and run the script.
A new message kind also needs its rules added to the script.
