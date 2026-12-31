# Portable core library. The same sources are compiled by PlatformIO for the
# ESP32 firmware (see library.json); keep both lists in step by using the
# standard include/ and src/ layout only.

# JSON library: nlohmann/json, MIT, pinned by release and archive hash. The
# firmware pins the same release in projects/platformio-common.ini. To build
# without network access, unpack the same release and pass
#   -DFETCHCONTENT_SOURCE_DIR_NLOHMANN_JSON=/path/to/json
include(FetchContent)
set(OPENGATE_NLOHMANN_JSON_VERSION 3.12.0)
FetchContent_Declare(nlohmann_json
  URL https://github.com/nlohmann/json/releases/download/v${OPENGATE_NLOHMANN_JSON_VERSION}/json.tar.xz
  URL_HASH SHA256=42f6e95cad6ec532fd372391373363b62a14af6d771056dbfc86160e6dfff7aa
)
set(JSON_BuildTests OFF CACHE INTERNAL "")
set(JSON_Install OFF CACHE INTERNAL "")
FetchContent_MakeAvailable(nlohmann_json)

add_library(opengate-core STATIC
  src/actuator_node.cpp
  src/actuator_role.cpp
  src/backlight.cpp
  src/base64.cpp
  src/code_manager.cpp
  src/config.cpp
  src/config_form.cpp
  src/config_store.cpp
  src/crc32.cpp
  src/credential.cpp
  src/credential_messages.cpp
  src/credential_table.cpp
  src/diagnostic.cpp
  src/esp32_node.cpp
  src/gate_messages.cpp
  src/hex.cpp
  src/json.cpp
  src/key_reader.cpp
  src/keypad_matrix.cpp
  src/keypad_node.cpp
  src/keypad_role.cpp
  src/log_record.cpp
  src/mqtt_client.cpp
  src/random_id.cpp
  src/redact.cpp
  src/rf_player.cpp
  src/rf_schedule.cpp
  src/rf_symbols.cpp
  src/sha256.cpp
  src/station_manager.cpp
  src/text.cpp
  src/topics.cpp
  src/validator_credentials.cpp
  src/validator_decisions.cpp
  src/web_app.cpp
  src/web_page.cpp
  src/wifi_networks.cpp
)
add_library(opengate::core ALIAS opengate-core)

target_include_directories(opengate-core PUBLIC include)
# Third-party headers are system headers: our warning flags do not apply.
target_include_directories(opengate-core SYSTEM PUBLIC "${nlohmann_json_SOURCE_DIR}/include")
opengate_target_defaults(opengate-core)
