"""PlatformIO extra script: compile every C++ source of the firmware as C++17.

IMPLEMENTATION-PLAN §2 requires the ESP32 firmware to be built as C++17 and not
at a tool default. The Arduino-ESP32 framework passes its own flags
(-std=gnu++2b and -std=gnu++2a). With platformio/espressif32 8.0.0,
`build_unflags` does not remove them, and they come after anything set in
`build_flags`. GCC obeys the last -std flag on the command line, so the
firmware would silently be compiled as C++20.

This script is loaded before the platform configures the build
(`extra_scripts = pre:...` in platformio-common.ini) and registers a build
middleware. The middleware sees every C++ source file of the framework, the
libraries and the project, and puts -std=gnu++17 at the very end of its
compile command, after every other flag. That makes C++17 the standard in
effect no matter which flags the framework adds, or when it adds them.

scripts/check_firmware_flags.py verifies the result from the compile database,
and libraries/opengate-arduino has a static_assert on __cplusplus.
"""

Import("env")  # noqa: F821  (provided by PlatformIO/SCons)

CXX_STANDARD = "-std=gnu++17"
CXX_SUFFIXES = (".cpp", ".cc", ".cxx", ".c++")


def _force_cxx17(build_env, node):
    if not str(node).lower().endswith(CXX_SUFFIXES):
        return node  # C and assembly sources are left alone
    # $CXXCOM is expanded when the file is compiled, so every flag set later by
    # the platform or framework is still included, and ours stays last.
    return build_env.Object(node, CXXCOM="%s %s" % (build_env["CXXCOM"], CXX_STANDARD))


env.AddBuildMiddleware(_force_cxx17)  # noqa: F821
