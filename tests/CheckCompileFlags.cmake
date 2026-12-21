# Verifies, from the compile database CMake exported, that every first-party
# translation unit was compiled as strict C++17 (-std=c++17, not gnu++17 and
# not a compiler default). Run by the build.compile_flags CTest entry.
if(NOT COMPILER_ID MATCHES "GNU|Clang")
  message(STATUS "SKIPPED flag check for compiler '${COMPILER_ID}' (only GCC and Clang are checked)")
  return()
endif()
if(NOT EXISTS "${COMPILE_COMMANDS}")
  message(FATAL_ERROR "No compile database at ${COMPILE_COMMANDS}")
endif()

file(READ "${COMPILE_COMMANDS}" database)
string(JSON count LENGTH "${database}")
math(EXPR last "${count} - 1")

set(checked 0)
foreach(index RANGE ${last})
  string(JSON source GET "${database}" ${index} file)
  string(FIND "${source}" "${SOURCE_ROOT}/" at_root)
  string(FIND "${source}" "/_deps/" in_deps)
  if(NOT at_root EQUAL 0 OR NOT in_deps EQUAL -1)
    continue()  # third-party (GoogleTest) or generated code
  endif()
  string(JSON command GET "${database}" ${index} command)
  if(NOT command MATCHES "-std=c\\+\\+17( |$)")
    message(SEND_ERROR "Not compiled with -std=c++17: ${source}\n  ${command}")
  endif()
  if(command MATCHES "-std=gnu")
    message(SEND_ERROR "Compiled with GNU extensions: ${source}\n  ${command}")
  endif()
  math(EXPR checked "${checked} + 1")
endforeach()

if(checked EQUAL 0)
  message(FATAL_ERROR "No first-party translation units found in ${COMPILE_COMMANDS}")
endif()
message(STATUS "${checked} first-party translation units compiled with -std=c++17")
