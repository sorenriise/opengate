# Common settings for every first-party native target.
#
# C++17 is required explicitly, with compiler extensions off, so the build
# never depends on a compiler's default language level (IMPLEMENTATION-PLAN §2).

option(OPENGATE_WARNINGS_AS_ERRORS "Treat compiler warnings in first-party code as errors" OFF)

function(opengate_target_defaults target)
  target_compile_features(${target} PUBLIC cxx_std_17)
  set_target_properties(${target} PROPERTIES
    CXX_STANDARD 17
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
  )
  if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(${target} PRIVATE
      -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    if(OPENGATE_WARNINGS_AS_ERRORS)
      target_compile_options(${target} PRIVATE -Werror)
    endif()
  endif()
endfunction()
