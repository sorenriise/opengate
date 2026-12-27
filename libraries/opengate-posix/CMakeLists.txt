# Native platform adapters for the Pi 5 services and host tests. Depends on the
# portable core, never the reverse.

# libmosquitto (Eclipse Mosquitto client library, EPL-2.0/EDL-1.0) comes from
# the system: `apt install libmosquitto-dev` or `brew install mosquitto`.
find_path(OPENGATE_MOSQUITTO_INCLUDE_DIR mosquitto.h
  HINTS /opt/homebrew/include /usr/local/include)
find_library(OPENGATE_MOSQUITTO_LIBRARY mosquitto
  HINTS /opt/homebrew/lib /usr/local/lib)
if(NOT OPENGATE_MOSQUITTO_INCLUDE_DIR OR NOT OPENGATE_MOSQUITTO_LIBRARY)
  message(FATAL_ERROR
    "libmosquitto was not found. Install it first:\n"
    "  Debian, Ubuntu, Raspberry Pi OS: sudo apt install libmosquitto-dev\n"
    "  macOS: brew install mosquitto")
endif()
message(STATUS "libmosquitto: ${OPENGATE_MOSQUITTO_LIBRARY}")

add_library(opengate-posix STATIC
  src/clocks.cpp
  src/config_file.cpp
  src/connection_report.cpp
  src/console.cpp
  src/file_block_store.cpp
  src/file_io.cpp
  src/jsonl_writer.cpp
  src/mosquitto_transport.cpp
  src/random_id.cpp
  src/service.cpp
)
add_library(opengate::posix ALIAS opengate-posix)

target_include_directories(opengate-posix PUBLIC include)
target_include_directories(opengate-posix SYSTEM PRIVATE "${OPENGATE_MOSQUITTO_INCLUDE_DIR}")
target_link_libraries(opengate-posix
  PUBLIC opengate::core
  PRIVATE "${OPENGATE_MOSQUITTO_LIBRARY}" Threads::Threads)
opengate_target_defaults(opengate-posix)
