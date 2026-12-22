// Checked access to the members of a wire message. Private to opengate-core:
// the field rules shared by every MQTT contract (REQ-NODE-CONFIGURATION §6.1)
// exist once, here.
#ifndef OPENGATE_CORE_MESSAGE_FIELDS_H
#define OPENGATE_CORE_MESSAGE_FIELDS_H

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "opengate/json.h"
#include "opengate/topics.h"

namespace opengate::fields {

inline constexpr std::size_t kNoLimit = static_cast<std::size_t>(-1);

// A nonempty string of at most `max_bytes` UTF-8 bytes.
inline bool is_text(std::string_view text, std::size_t max_bytes = kNoLimit) {
  return !text.empty() && text.size() <= max_bytes;
}

inline std::optional<std::string> string_member(const Json& object, std::string_view name) {
  const Json* value = json_member(object, name);
  return value != nullptr ? json_string(*value) : std::nullopt;
}

inline std::optional<std::string> text_member(const Json& object, std::string_view name,
                                              std::size_t max_bytes = kNoLimit) {
  std::optional<std::string> text = string_member(object, name);
  if (!text || !is_text(*text, max_bytes)) {
    return std::nullopt;
  }
  return text;
}

// A node identifier: 1-64 ASCII letters, digits, underscores or hyphens.
inline std::optional<std::string> node_id_member(const Json& object, std::string_view name) {
  std::optional<std::string> text = string_member(object, name);
  if (!text || !is_valid_identifier(*text)) {
    return std::nullopt;
  }
  return text;
}

// UTC epoch milliseconds: an integer from 0 to 2^53 - 1.
inline bool is_timestamp(std::int64_t value) {
  return value >= 0 && static_cast<std::uint64_t>(value) <= kJsonMaxSafeInteger;
}

inline std::optional<std::int64_t> timestamp_member(const Json& object,
                                                    std::string_view name = "timestamp") {
  const Json* value = json_member(object, name);
  const std::optional<std::uint64_t> timestamp =
      value != nullptr ? json_safe_uint(*value) : std::nullopt;
  if (!timestamp) {
    return std::nullopt;
  }
  return static_cast<std::int64_t>(*timestamp);
}

}  // namespace opengate::fields

#endif  // OPENGATE_CORE_MESSAGE_FIELDS_H
