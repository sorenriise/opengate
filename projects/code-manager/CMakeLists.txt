# Stub Code Manager service (docs/REQ-CODE-MANAGER.md).
#
# The behavior lives in a small library so that the tests link the same code
# as the service.
add_library(opengate-code-manager-service STATIC src/code_manager_service.cpp)
target_include_directories(opengate-code-manager-service PUBLIC src)
target_link_libraries(opengate-code-manager-service PUBLIC opengate::posix opengate::core)
opengate_target_defaults(opengate-code-manager-service)

add_executable(opengate-code-manager src/main.cpp)
target_link_libraries(opengate-code-manager PRIVATE opengate-code-manager-service)
opengate_target_defaults(opengate-code-manager)

install(TARGETS opengate-code-manager RUNTIME DESTINATION bin)
