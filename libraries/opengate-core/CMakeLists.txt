# Portable core library. The same sources are compiled by PlatformIO for the
# ESP32 firmware (see library.json); keep both lists in step by using the
# standard include/ and src/ layout only.
add_library(opengate-core STATIC
  src/base64.cpp
  src/crc32.cpp
  src/hex.cpp
  src/sha256.cpp
)
add_library(opengate::core ALIAS opengate-core)

target_include_directories(opengate-core PUBLIC include)
opengate_target_defaults(opengate-core)
