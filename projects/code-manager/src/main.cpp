// Stub Code Manager service (docs/REQ-CODE-MANAGER.md).
//
// M0 build skeleton: proves the target builds and links the shared libraries.
// The service itself is implemented in later milestones.
#include "opengate/posix/skeleton_main.h"

int main(int argc, char** argv) {
  return opengate::posix::skeleton_main("opengate-code-manager", "code_manager", argc, argv);
}
