// Compile-time and run-time checks that the host build really is strict C++17.
#include <optional>
#include <string_view>
#include <tuple>

#include <gtest/gtest.h>

#include "opengate/version.h"

// The compiler is in C++17 mode or later.
static_assert(__cplusplus >= 201703L, "host build must be C++17");
static_assert(opengate::kCxxStandard >= 201703L, "portable core must be C++17");

// A few C++17-only constructs, so an older mode cannot slip through with a
// lying __cplusplus.
namespace {

constexpr std::string_view kName = "opengate";
constexpr std::optional<int> kMaybe = 17;

template <typename... Values>
constexpr int sum(Values... values) {
  return (0 + ... + values);  // fold expression
}

static_assert(kName.size() == 8);
static_assert(kMaybe.has_value());
static_assert(sum(1, 2, 3) == 6);

}  // namespace

TEST(Build, UsesCxx17) {
  EXPECT_GE(opengate::kCxxStandard, 201703L);
  const auto [major, minor] = std::tuple{1, 7};  // structured binding
  EXPECT_EQ(major + minor * 10, 71);
  if constexpr (sizeof(int) >= 2) {
    SUCCEED();
  }
}

TEST(Build, PortableCodeIsCompiledWithoutGnuExtensions) {
#if defined(__GNUC__) || defined(__clang__)
#if defined(__STRICT_ANSI__)
  SUCCEED();
#else
  FAIL() << "compiled with GNU extensions (-std=gnu++NN); expected -std=c++17";
#endif
#else
  GTEST_SKIP() << "only checked for GCC and Clang";
#endif
}

TEST(Build, VersionIsSemantic) {
  const std::string_view version = opengate::kVersion;
  int dots = 0;
  for (const char c : version) {
    ASSERT_TRUE((c >= '0' && c <= '9') || c == '.') << version;
    dots += (c == '.') ? 1 : 0;
  }
  EXPECT_EQ(dots, 2) << version;
}
