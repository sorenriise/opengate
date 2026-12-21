"""PlatformIO extra script: keep AsyncTCP out of the firmware.

espMqttClient's manifest requires AsyncTCP (LGPL-3.0) for its asynchronous
client, so PlatformIO installs and compiles it even though OpenGate uses only
the synchronous `espMqttClient` class (IMPLEMENTATION-PLAN §2). Compiled, its
object file leaves a static initializer in the image although nothing calls
it. This script removes the two asynchronous sources from the build instead:

  AsyncTCP's AsyncTCP.cpp                 the library itself
  espMqttClient's espMqttClientAsync.cpp  the only code that uses it

The headers stay available, so every other espMqttClient source compiles
unchanged. Code that tried to use the asynchronous client would then fail to
link, which is intended. scripts/check_firmware_link.py verifies from the
linker map that no AsyncTCP code is in a linked image.
"""

import os

Import("env")  # noqa: F821  (provided by PlatformIO/SCons)

EXCLUDED_SOURCES = ("AsyncTCP.cpp", "espMqttClientAsync.cpp")


def _skip_async_sources(build_env, node):
    if os.path.basename(str(node)) in EXCLUDED_SOURCES:
        return None  # not compiled, not linked
    return node


env.AddBuildMiddleware(_skip_async_sources)  # noqa: F821
