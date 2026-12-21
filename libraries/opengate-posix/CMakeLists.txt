# Native platform adapters for the Pi 5 services and host tests. Depends on the
# portable core, never the reverse. libmosquitto joins this library in M1.
add_library(opengate-posix STATIC
  src/file_io.cpp
  src/skeleton_main.cpp
)
add_library(opengate::posix ALIAS opengate-posix)

target_include_directories(opengate-posix PUBLIC include)
target_link_libraries(opengate-posix PUBLIC opengate::core)
opengate_target_defaults(opengate-posix)
