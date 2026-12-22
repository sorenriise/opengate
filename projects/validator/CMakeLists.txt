# Keycode Validator service (docs/REQ-KEYCODE-VALIDATOR.md).
#
# The behavior lives in a small library so that the tests link the same code
# as the service.
add_library(opengate-validator-service STATIC src/validator_service.cpp)
target_include_directories(opengate-validator-service PUBLIC src)
target_link_libraries(opengate-validator-service PUBLIC opengate::posix opengate::core)
opengate_target_defaults(opengate-validator-service)

add_executable(opengate-validator src/main.cpp)
target_link_libraries(opengate-validator PRIVATE opengate-validator-service)
opengate_target_defaults(opengate-validator)

install(TARGETS opengate-validator RUNTIME DESTINATION bin)
