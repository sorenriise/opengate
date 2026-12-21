// OpenGate portable core: version and language-standard guard.
#ifndef OPENGATE_VERSION_H
#define OPENGATE_VERSION_H

// Every build that uses the portable core must be C++17 or later
// (IMPLEMENTATION-PLAN §2). Fail loudly rather than rely on a tool default.
#if !defined(__cplusplus) || __cplusplus < 201703L
#error "OpenGate requires C++17 (host: CMAKE_CXX_STANDARD 17, ESP32: -std=gnu++17)"
#endif

// Single source of the first-party version. The root CMakeLists.txt reads this
// line; keep libraries/*/library.json in step with it.
#define OPENGATE_VERSION "0.1.0"

namespace opengate {

inline constexpr char kVersion[] = OPENGATE_VERSION;

// Value of __cplusplus the translation unit was compiled with.
inline constexpr long kCxxStandard = __cplusplus;

}  // namespace opengate

#endif  // OPENGATE_VERSION_H
