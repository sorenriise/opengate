#!/usr/bin/env python3
"""Print one fresh open command for a bench test of the transmitter.

BENCH ONLY. An actuator that receives the command transmits its RF sequence
once. Never use it where a receiver could operate a real gate
(docs/M5-BENCH-GUIDE.md).

The command is valid for five seconds, so pipe it directly to the broker:

    python3 scripts/bench_open_command.py | mosquitto_pub -h <broker> -q 1 -s \\
        -t hoa/gate/<area>/actuator/cmd/open

mosquitto_pub reads the login from ~/.config/mosquitto_pub, one option per
line (-u opengate, -P <password>). The clock of this computer must be right.
"""

import json
import time
import uuid

LIFETIME_MS = 5000


def main():
    now = int(time.time() * 1000)
    request = "bench-" + uuid.uuid4().hex
    print(json.dumps({
        "cmd_id": request,
        "issued_at": now,
        "expires_at": now + LIFETIME_MS,
        "source_event_id": request,
        "validator_id": "bench",
        "reason": "bench_test",
    }), end="")


if __name__ == "__main__":
    main()
