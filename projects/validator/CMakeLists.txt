# Keycode Validator service (docs/REQ-KEYCODE-VALIDATOR.md).
add_executable(opengate-validator src/main.cpp)
target_link_libraries(opengate-validator PRIVATE opengate::posix opengate::core)
opengate_target_defaults(opengate-validator)

install(TARGETS opengate-validator RUNTIME DESTINATION bin)
