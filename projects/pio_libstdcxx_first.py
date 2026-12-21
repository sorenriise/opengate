"""PlatformIO extra script: take C++ library code from libstdc++, not from
whichever precompiled SDK component happens to carry a copy.

The firmware is built as C++17, where libstdc++ expects std::string's member
functions to come from libstdc++.a. The Arduino-ESP32 SDK components are built
with a newer standard and carry their own copies of those functions, and the
linker reaches them first because the toolchain adds libstdc++ last. One
std::string reference in our code then pulled in esp_matter, and through it the
Bluetooth stack and mDNS: about 580 KB of code that nothing calls.

This puts libstdc++ in front of the SDK components in the link order.
scripts/check_firmware_link.py fails if those libraries come back.
"""

Import("env")  # noqa: F821  (provided by PlatformIO/SCons)

libs = list(env.get("LIBS", []))  # noqa: F821
for index, lib in enumerate(libs):
    # "-lespressif__name" or "espressif__name", depending on the platform.
    if "espressif__" in str(lib):
        prefix = "-l" if str(lib).startswith("-l") else ""
        libs.insert(index, prefix + "stdc++")
        env.Replace(LIBS=libs)  # noqa: F821
        break
else:
    raise RuntimeError(
        "pio_libstdcxx_first.py: no SDK component in the link order; LIBS=%s"
        % " ".join(str(lib) for lib in libs)[:1500]
    )
