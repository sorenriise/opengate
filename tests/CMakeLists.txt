# Host unit tests (CTest + GoogleTest). Integration tests against an isolated
# broker join in M1.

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

add_executable(opengate-unit-tests
  unit/test_base64.cpp
  unit/test_build.cpp
  unit/test_crc32.cpp
  unit/test_file_io.cpp
  unit/test_fixture_blocks.cpp
  unit/test_hex.cpp
  unit/test_sha256.cpp
)
target_link_libraries(opengate-unit-tests PRIVATE
  opengate::core opengate::posix GTest::gtest GTest::gmock GTest::gtest_main)
target_compile_definitions(opengate-unit-tests PRIVATE
  OPENGATE_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures")
opengate_target_defaults(opengate-unit-tests)

# One CTest entry per test case, discovered when ctest runs.
gtest_discover_tests(opengate-unit-tests TEST_PREFIX "unit." DISCOVERY_MODE PRE_TEST)

# The three service skeletons build, link and report the shared version.
foreach(app validator code-manager logger)
  add_test(NAME apps.${app}.version COMMAND opengate-${app} --version)
  set_tests_properties(apps.${app}.version PROPERTIES
    PASS_REGULAR_EXPRESSION "^opengate-${app} ${PROJECT_VERSION} ")
  # Run without options, a skeleton must refuse to look like a service.
  add_test(NAME apps.${app}.refuses_to_run COMMAND opengate-${app})
  set_tests_properties(apps.${app}.refuses_to_run PROPERTIES
    PASS_REGULAR_EXPRESSION "not implemented yet")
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
