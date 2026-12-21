# Stub Logger service (docs/REQ-ARCHIVE-NODE.md).
add_executable(opengate-logger src/main.cpp)
target_link_libraries(opengate-logger PRIVATE opengate::posix opengate::core)
opengate_target_defaults(opengate-logger)
