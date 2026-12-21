# Stub Code Manager service (docs/REQ-CODE-MANAGER.md).
add_executable(opengate-code-manager src/main.cpp)
target_link_libraries(opengate-code-manager PRIVATE opengate::posix opengate::core)
opengate_target_defaults(opengate-code-manager)

install(TARGETS opengate-code-manager RUNTIME DESTINATION bin)
