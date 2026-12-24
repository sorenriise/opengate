# Host unit tests and broker integration tests (CTest + GoogleTest).

# GoogleTest is pinned by release and archive hash. To build without network
# access, unpack the same release and pass
#   -DFETCHCONTENT_SOURCE_DIR_GOOGLETEST=/path/to/googletest-1.18.0
include(FetchContent)
set(OPENGATE_GOOGLETEST_VERSION 1.18.0)
FetchContent_Declare(googletest
  URL https://github.com/google/googletest/releases/download/v${OPENGATE_GOOGLETEST_VERSION}/googletest-${OPENGATE_GOOGLETEST_VERSION}.tar.gz
  URL_HASH SHA256=6e3191c1455468b3fc35a417fb565c1c5071aee1b7e7f85e30cf48a98d37d8b5
)
set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
set(BUILD_GMOCK ON CACHE BOOL "" FORCE)
set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(googletest)
include(GoogleTest)

# Helpers shared by the unit and integration tests.
add_library(opengate-test-support STATIC
  support/temp_dir.cpp
)
target_include_directories(opengate-test-support PUBLIC support)
target_link_libraries(opengate-test-support PUBLIC opengate::core)
opengate_target_defaults(opengate-test-support)

add_executable(opengate-unit-tests
  unit/test_actuator_node.cpp
  unit/test_base64.cpp
  unit/test_build.cpp
  unit/test_code_manager.cpp
  unit/test_config.cpp
  unit/test_config_store.cpp
  unit/test_crc32.cpp
  unit/test_credential.cpp
  unit/test_credential_messages.cpp
  unit/test_credential_table.cpp
  unit/test_diagnostic.cpp
  unit/test_esp32_node.cpp
  unit/test_file_block_store.cpp
  unit/test_file_io.cpp
  unit/test_fixture_blocks.cpp
  unit/test_gate_messages.cpp
  unit/test_hex.cpp
  unit/test_json.cpp
  unit/test_jsonl_writer.cpp
  unit/test_key_reader.cpp
  unit/test_keypad_matrix.cpp
  unit/test_keypad_node.cpp
  unit/test_keypad_role.cpp
  unit/test_log_record.cpp
  unit/test_logger_service.cpp
  unit/test_mqtt_client.cpp
  unit/test_redact.cpp
  unit/test_rf_player.cpp
  unit/test_service.cpp
  unit/test_sha256.cpp
  unit/test_station_manager.cpp
  unit/test_text_topics.cpp
  unit/test_validator_credentials.cpp
  unit/test_validator_decisions.cpp
  unit/test_web_app.cpp
)
target_link_libraries(opengate-unit-tests PRIVATE
  opengate::core opengate::posix opengate-logger-service opengate-validator-service
  opengate-code-manager-service opengate-test-support
  Threads::Threads GTest::gtest GTest::gmock GTest::gtest_main)
target_compile_definitions(opengate-unit-tests PRIVATE
  OPENGATE_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures"
  OPENGATE_CONFIG_EXAMPLES_DIR="${PROJECT_SOURCE_DIR}/config/examples")
opengate_target_defaults(opengate-unit-tests)

# One CTest entry per test case, discovered when ctest runs.
gtest_discover_tests(opengate-unit-tests TEST_PREFIX "unit." DISCOVERY_MODE PRE_TEST)

# The ESP32 web interface on this computer, with simulated hardware. Not a test:
# for looking at the page (README, "Web interface preview").
add_executable(opengate-ui-preview tools/ui_preview.cpp)
target_link_libraries(opengate-ui-preview PRIVATE opengate::core opengate-test-support)
target_compile_definitions(opengate-ui-preview PRIVATE
  OPENGATE_CONFIG_EXAMPLES_DIR="${PROJECT_SOURCE_DIR}/config/examples")
opengate_target_defaults(opengate-ui-preview)

# --- Integration tests against an isolated Mosquitto broker -----------------
#
# scripts/test-broker.sh starts the broker: loopback only, generated password,
# temporary directory. Without a Mosquitto broker on this machine the tests are
# reported as skipped, not passed.
find_program(OPENGATE_MOSQUITTO_BROKER mosquitto
  HINTS /usr/sbin /usr/local/sbin /opt/homebrew/sbin /opt/homebrew/opt/mosquitto/sbin
        /usr/local/opt/mosquitto/sbin)
find_program(OPENGATE_MOSQUITTO_PASSWD mosquitto_passwd
  HINTS /usr/sbin /usr/local/sbin /opt/homebrew/bin /opt/homebrew/opt/mosquitto/bin
        /usr/local/opt/mosquitto/bin)

# The Arduino MQTT adapter is tested on the host too: espMqttClient also builds
# for Linux (not for macOS). Same release as the firmware
# (projects/platformio-common.ini), pinned by commit.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  option(OPENGATE_TEST_ESPMQTTCLIENT "Test the Arduino MQTT adapter on the host" ON)
else()
  set(OPENGATE_TEST_ESPMQTTCLIENT OFF)
endif()

if(OPENGATE_MOSQUITTO_BROKER AND OPENGATE_MOSQUITTO_PASSWD)
  add_executable(opengate-integration-tests
    integration/test_broker_config.cpp
    integration/test_credentials.cpp
    integration/test_gate_path.cpp
    integration/test_logger.cpp
    integration/test_main.cpp
    integration/test_mqtt_adapters.cpp
    support/integration.cpp
    support/probe_client.cpp
    support/service_program.cpp
    support/tcp_proxy.cpp
    support/test_broker.cpp
  )
  target_include_directories(opengate-integration-tests SYSTEM PRIVATE
    "${OPENGATE_MOSQUITTO_INCLUDE_DIR}")
  target_link_libraries(opengate-integration-tests PRIVATE
    opengate::core opengate::posix opengate-logger-service opengate-validator-service
    opengate-code-manager-service opengate-test-support
    "${OPENGATE_MOSQUITTO_LIBRARY}" Threads::Threads GTest::gtest GTest::gmock)
  target_compile_definitions(opengate-integration-tests PRIVATE
    OPENGATE_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures"
    OPENGATE_CONFIG_EXAMPLES_DIR="${PROJECT_SOURCE_DIR}/config/examples"
    OPENGATE_TEST_BROKER_SCRIPT="${PROJECT_SOURCE_DIR}/scripts/test-broker.sh"
    OPENGATE_LOGGER_BINARY="$<TARGET_FILE:opengate-logger>"
    OPENGATE_VALIDATOR_BINARY="$<TARGET_FILE:opengate-validator>"
    OPENGATE_CODE_MANAGER_BINARY="$<TARGET_FILE:opengate-code-manager>"
    OPENGATE_HAVE_ESPMQTTCLIENT=$<BOOL:${OPENGATE_TEST_ESPMQTTCLIENT}>)
  add_dependencies(opengate-integration-tests
    opengate-logger opengate-validator opengate-code-manager)
  opengate_target_defaults(opengate-integration-tests)

  if(OPENGATE_TEST_ESPMQTTCLIENT)
    set(OPENGATE_ESPMQTTCLIENT_VERSION 1.7.3)
    FetchContent_Declare(espmqttclient
      GIT_REPOSITORY https://github.com/bertmelis/espMqttClient.git
      GIT_TAG decfa510584c88cd1f0d24e591b92ac37d5bae2e  # v1.7.3
      GIT_SHALLOW FALSE
    )
    # Populate only: the library's own CMakeLists.txt is for ESP-IDF.
    FetchContent_GetProperties(espmqttclient)
    if(NOT espmqttclient_POPULATED)
      FetchContent_Populate(espmqttclient)
    endif()
    file(GLOB_RECURSE OPENGATE_ESPMQTTCLIENT_SOURCES CONFIGURE_DEPENDS
      "${espmqttclient_SOURCE_DIR}/src/*.cpp")
    # The library and the adapter built for the host, with the firmware's
    # required setting (projects/platformio-common.ini).
    add_library(opengate-espmqttclient-host STATIC
      ${OPENGATE_ESPMQTTCLIENT_SOURCES}
      "${PROJECT_SOURCE_DIR}/libraries/opengate-arduino/src/esp_mqtt_transport.cpp")
    target_include_directories(opengate-espmqttclient-host SYSTEM PUBLIC
      "${espmqttclient_SOURCE_DIR}/src")
    target_include_directories(opengate-espmqttclient-host PUBLIC
      "${PROJECT_SOURCE_DIR}/libraries/opengate-arduino/include")
    target_compile_definitions(opengate-espmqttclient-host PUBLIC
      EMC_ALLOW_NOT_CONNECTED_PUBLISH=0 EMC_MAX_TOPIC_LENGTH=192)
    target_compile_options(opengate-espmqttclient-host PRIVATE -w)  # third-party code
    target_link_libraries(opengate-espmqttclient-host PUBLIC opengate::core Threads::Threads)
    target_compile_features(opengate-espmqttclient-host PUBLIC cxx_std_17)
    target_link_libraries(opengate-integration-tests PRIVATE opengate-espmqttclient-host)
  endif()

  gtest_discover_tests(opengate-integration-tests TEST_PREFIX "integration."
    DISCOVERY_MODE PRE_TEST
    PROPERTIES RUN_SERIAL TRUE TIMEOUT 120)
else()
  add_test(NAME integration.broker
    COMMAND ${CMAKE_COMMAND} -E echo
      "SKIPPED: no Mosquitto broker found (apt install mosquitto, brew install mosquitto)")
  set_tests_properties(integration.broker PROPERTIES SKIP_REGULAR_EXPRESSION "SKIPPED")
endif()

# The three service programs build, link and report the shared version.
foreach(app validator code-manager logger)
  add_test(NAME apps.${app}.version COMMAND opengate-${app} --version)
  set_tests_properties(apps.${app}.version PROPERTIES
    PASS_REGULAR_EXPRESSION "^opengate-${app} ${PROJECT_VERSION} ")
  # The sample configuration is valid for its program...
  add_test(NAME apps.${app}.sample_config_is_valid
    COMMAND opengate-${app} --check-config
            --config ${PROJECT_SOURCE_DIR}/config/examples/${app}.json)
  set_tests_properties(apps.${app}.sample_config_is_valid PROPERTIES
    PASS_REGULAR_EXPRESSION "is valid")
  # ...and a missing one is refused before anything else happens.
  add_test(NAME apps.${app}.refuses_missing_config
    COMMAND opengate-${app} --config ${CMAKE_CURRENT_BINARY_DIR}/no-such-config.json)
  set_tests_properties(apps.${app}.refuses_missing_config PROPERTIES
    PASS_REGULAR_EXPRESSION "invalid configuration in ")
endforeach()
# The compiler was really invoked with C++17 and without GNU extensions.
add_test(NAME build.compile_flags
  COMMAND ${CMAKE_COMMAND}
    -DCOMPILE_COMMANDS=${CMAKE_BINARY_DIR}/compile_commands.json
    -DSOURCE_ROOT=${PROJECT_SOURCE_DIR}
    -DCOMPILER_ID=${CMAKE_CXX_COMPILER_ID}
    -P ${CMAKE_CURRENT_SOURCE_DIR}/CheckCompileFlags.cmake)

# Independent check of the fixture files with the Python standard library
# (scripts/check_fixtures.py). Python is a development utility only; without it
# the test is reported as skipped, not passed.
find_package(Python3 3.8 COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
  add_test(NAME fixtures.independent_check
    COMMAND Python3::Interpreter ${PROJECT_SOURCE_DIR}/scripts/check_fixtures.py
            ${CMAKE_CURRENT_SOURCE_DIR}/fixtures)
else()
  add_test(NAME fixtures.independent_check
    COMMAND ${CMAKE_COMMAND} -E echo "SKIPPED: python3 not found; run scripts/check_fixtures.py elsewhere")
  set_tests_properties(fixtures.independent_check PROPERTIES SKIP_REGULAR_EXPRESSION "SKIPPED")
endif()
