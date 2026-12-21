#!/usr/bin/env python3
"""Check the compiler flags PlatformIO really used for an ESP32 firmware project.

Reads a compile database written by `pio run -t compiledb` and fails unless
every C++ translation unit is compiled as C++17, the shared libraries were
compiled from this repository's libraries/ directory (linked, not copied), and
espMqttClient was built with EMC_ALLOW_NOT_CONNECTED_PUBLISH=0
(IMPLEMENTATION-PLAN §2).

GCC obeys the last -std flag on a command line. The Arduino-ESP32 framework
adds its own -std flags, so the rule checked here is that the last one, the
one in effect, is -std=gnu++17 (see projects/pio_cxx17.py).

Usage:
    python3 scripts/check_firmware_flags.py projects/keypad/compile_commands.json [...]

Development utility only; needs Python 3.8 or later (PlatformIO already does).
"""

import json
import os
import shlex
import sys

REPO_ROOT = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), os.pardir))
CXX_SUFFIXES = (".cpp", ".cc", ".cxx")
REQUIRED_STD = "-std=gnu++17"
REQUIRED_DEFINE = "EMC_ALLOW_NOT_CONNECTED_PUBLISH=0"
SHARED_LIBRARIES = ("opengate-core", "opengate-arduino")


def check(path):
    problems = []
    with open(path, "r", encoding="utf-8") as handle:
        entries = json.load(handle)

    cxx_units = 0
    wrong_standard = {}  # flags found -> example sources
    shared_units = {name: 0 for name in SHARED_LIBRARIES}
    mqtt_units = 0
    for entry in entries:
        source = os.path.normpath(os.path.join(entry["directory"], entry["file"]))
        if not source.endswith(CXX_SUFFIXES):
            continue
        cxx_units += 1
        arguments = shlex.split(entry["command"])
        standards = [argument for argument in arguments if argument.startswith("-std=")]
        if not standards or standards[-1] != REQUIRED_STD:
            wrong_standard.setdefault(" ".join(standards) or "no -std flag", []).append(source)

        defines = set()
        for index, argument in enumerate(arguments):
            if argument == "-D" and index + 1 < len(arguments):
                defines.add(arguments[index + 1])
            elif argument.startswith("-D"):
                defines.add(argument[2:])

        for name in SHARED_LIBRARIES:
            expected_dir = os.path.join(REPO_ROOT, "libraries", name, "src") + os.sep
            if ("%s%s%s" % (os.sep, name, os.sep)) in source:
                if os.path.realpath(source).startswith(os.path.realpath(expected_dir)):
                    shared_units[name] += 1
                else:
                    problems.append("%s: %s was compiled from a copy, not from %s" % (source, name, expected_dir))

        if "espMqttClient" in source:
            mqtt_units += 1
            if REQUIRED_DEFINE not in defines:
                problems.append("%s: built without -D %s" % (source, REQUIRED_DEFINE))

    for flags, sources in sorted(wrong_standard.items()):
        problems.append("%d C++ units compiled with [%s], expected %s as the last -std flag (for example %s)" % (
            len(sources), flags, REQUIRED_STD, os.path.relpath(sources[0], REPO_ROOT)))
    if cxx_units == 0:
        problems.append("no C++ translation units in the compile database")
    for name, count in shared_units.items():
        if count == 0:
            problems.append("no %s sources from this repository were compiled" % name)
    if mqtt_units == 0:
        problems.append("espMqttClient was not compiled")

    print("%s: %d C++ units, %d with %s in effect; shared sources: %s; espMqttClient units: %d" % (
        path, cxx_units, cxx_units - sum(len(v) for v in wrong_standard.values()), REQUIRED_STD,
        ", ".join("%s=%d" % item for item in shared_units.items()), mqtt_units))
    return problems


def main():
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    failed = False
    for path in sys.argv[1:]:
        for problem in check(path):
            failed = True
            print("FAIL  %s" % problem)
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
