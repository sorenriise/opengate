# Stub Logger service (docs/REQ-ARCHIVE-NODE.md).
#
# The behavior lives in a small library so that the tests link the same code
# as the service.
add_library(opengate-logger-service STATIC src/logger_service.cpp)
target_include_directories(opengate-logger-service PUBLIC src)
target_link_libraries(opengate-logger-service PUBLIC opengate::posix opengate::core)
opengate_target_defaults(opengate-logger-service)

add_executable(opengate-logger src/main.cpp)
target_link_libraries(opengate-logger PRIVATE opengate-logger-service)
opengate_target_defaults(opengate-logger)

install(TARGETS opengate-logger RUNTIME DESTINATION bin)
