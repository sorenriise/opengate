"""PlatformIO extra script: tell the firmware when and from what it was built.

Writes opengate_build_date.h into the project's build directory with

  OPENGATE_BUILD_UTC_DAY   the build day, in days since 1970-01-01 UTC
  OPENGATE_BUILD_COMMIT    the Git commit, "+" appended with local changes;
                           empty without Git

The day is the floor of the node's clock: an ESP32 starts at 1970 after a
power cut, and a time earlier than the build of the running firmware has not
been synchronized yet (REQ-ESP32-COMMON §6). SOURCE_DATE_EPOCH, the usual
variable for reproducible builds, sets the day explicitly.

The file is only rewritten when its content changes, and only build_info.cpp
of opengate-arduino includes it, so a new day recompiles that one file.
"""

import os
import subprocess
import time

Import("env")  # noqa: F821  (provided by PlatformIO/SCons)


def _git(*arguments):
    try:
        return subprocess.run(
            ("git", "-C", env.subst("$PROJECT_DIR")) + arguments,  # noqa: F821
            stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, check=True,
            universal_newlines=True).stdout.strip()
    except (OSError, subprocess.CalledProcessError):
        return ""


day = int(os.environ.get("SOURCE_DATE_EPOCH") or time.time()) // 86400
commit = _git("rev-parse", "--short=10", "HEAD")
if commit and _git("status", "--porcelain", "--untracked-files=no"):
    commit += "+"
content = "#define OPENGATE_BUILD_UTC_DAY %d\n#define OPENGATE_BUILD_COMMIT \"%s\"\n" % (day, commit)

directory = os.path.join(env.subst("$BUILD_DIR"), "opengate-build-date")  # noqa: F821
path = os.path.join(directory, "opengate_build_date.h")
previous = None
if os.path.isfile(path):
    with open(path, "r", encoding="utf-8") as handle:
        previous = handle.read()
if content != previous:
    os.makedirs(directory, exist_ok=True)
    with open(path, "w", encoding="utf-8") as handle:
        handle.write(content)

env.Append(CPPPATH=[directory])  # noqa: F821
