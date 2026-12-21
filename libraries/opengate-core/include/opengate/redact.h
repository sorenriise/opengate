// Keeps secrets out of log text.
#ifndef OPENGATE_REDACT_H
#define OPENGATE_REDACT_H

#include <string>
#include <string_view>
#include <vector>

namespace opengate {

inline constexpr char kRedactedMarker[] = "<redacted>";

// Replaces every occurrence of a registered secret in a text. A last line of
// defence: code should not format secrets into messages in the first place.
class Redactor {
 public:
  // Empty strings are ignored.
  void add_secret(std::string_view secret);
  void add_secrets(const std::vector<std::string>& secrets);

  std::string redact(std::string_view text) const;

 private:
  std::vector<std::string> secrets_;  // longest first
};

}  // namespace opengate

#endif  // OPENGATE_REDACT_H
