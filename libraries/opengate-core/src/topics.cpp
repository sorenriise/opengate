#include "opengate/topics.h"

#include <cstddef>
#include <vector>

#include "opengate/text.h"

namespace opengate {
namespace {

std::vector<std::string_view> split_levels(std::string_view text) {
  std::vector<std::string_view> levels;
  std::size_t start = 0;
  for (std::size_t i = 0; i <= text.size(); ++i) {
    if (i == text.size() || text[i] == '/') {
      levels.push_back(text.substr(start, i - start));
      start = i + 1;
    }
  }
  return levels;
}

bool is_well_formed_topic_text(std::string_view text) {
  return !text.empty() && text.size() <= 65535 && text.find('\0') == std::string_view::npos &&
         is_valid_utf8(text);
}

std::string join3(std::string_view a, std::string_view b, std::string_view c) {
  std::string out;
  out.reserve(a.size() + b.size() + c.size());
  out.append(a).append(b).append(c);
  return out;
}

}  // namespace

bool is_valid_identifier(std::string_view text) {
  if (text.empty() || text.size() > 64) {
    return false;
  }
  for (const char c : text) {
    const bool ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                    c == '_' || c == '-';
    if (!ok) {
      return false;
    }
  }
  return true;
}

bool is_reserved_node_id(std::string_view node_id) {
  static constexpr std::string_view kReserved[] = {"keypad", "actuator", "auth", "audit", "log",
                                                   "gate",   "system",   "qr",   "alpr",  "status"};
  for (const std::string_view reserved : kReserved) {
    if (node_id == reserved) {
      return true;
    }
  }
  return false;
}

std::string area_topic_root(std::string_view area) {
  return join3("hoa/gate/", area, "");
}

std::string status_topic(std::string_view area, std::string_view node_id) {
  return join3(area_topic_root(area), "/", node_id) + "/status";
}

std::string diagnostic_topic(std::string_view area, std::string_view node_id) {
  return join3(area_topic_root(area), "/log/", node_id);
}

std::string code_block_topic(std::string_view area) {
  return join3("hoa/gate/", area, "/auth/codes/block");
}

std::string keypad_event_topic(std::string_view area) {
  return join3("hoa/gate/", area, "/keypad/event");
}

std::string keypad_feedback_topic(std::string_view area) {
  return join3("hoa/gate/", area, "/keypad/feedback");
}

std::string open_command_topic(std::string_view area) {
  return join3("hoa/gate/", area, "/actuator/cmd/open");
}

std::string actuator_result_topic(std::string_view area) {
  return join3("hoa/gate/", area, "/actuator/result");
}

std::string actuator_state_topic(std::string_view area) {
  return join3("hoa/gate/", area, "/actuator/state");
}

std::string audit_keycode_topic(std::string_view area) {
  return join3("hoa/gate/", area, "/audit/keycode");
}

std::string inventory_topic(std::string_view area, std::string_view validator_id) {
  return join3(area_topic_root(area), "/auth/codes/inventory/", validator_id);
}

std::string inventory_filter(std::string_view area) {
  return inventory_topic(area, "+");
}

std::string_view inventory_topic_validator_id(std::string_view area, std::string_view topic) {
  const std::string prefix = inventory_topic(area, "");
  if (topic.size() <= prefix.size() || topic.substr(0, prefix.size()) != prefix) {
    return std::string_view();
  }
  const std::string_view id = topic.substr(prefix.size());
  return is_valid_identifier(id) ? id : std::string_view();
}

bool is_valid_publish_topic(std::string_view topic) {
  return is_well_formed_topic_text(topic) && topic.find('+') == std::string_view::npos &&
         topic.find('#') == std::string_view::npos;
}

bool is_valid_topic_filter(std::string_view filter) {
  if (!is_well_formed_topic_text(filter)) {
    return false;
  }
  const std::vector<std::string_view> levels = split_levels(filter);
  for (std::size_t i = 0; i < levels.size(); ++i) {
    const std::string_view level = levels[i];
    if (level == "#") {
      if (i + 1 != levels.size()) {
        return false;
      }
    } else if (level != "+" && (level.find('+') != std::string_view::npos ||
                                level.find('#') != std::string_view::npos)) {
      return false;
    }
  }
  return true;
}

bool topic_matches_filter(std::string_view filter, std::string_view topic) {
  if (!is_valid_topic_filter(filter) || !is_valid_publish_topic(topic)) {
    return false;
  }
  const std::vector<std::string_view> f = split_levels(filter);
  const std::vector<std::string_view> t = split_levels(topic);
  // Wildcards at the first level do not match topics starting with `$`.
  if (topic.front() == '$' && (f[0] == "+" || f[0] == "#")) {
    return false;
  }
  std::size_t i = 0;
  for (; i < f.size(); ++i) {
    if (f[i] == "#") {
      return true;  // also matches the parent level ("a/#" matches "a")
    }
    if (i >= t.size()) {
      return false;
    }
    if (f[i] != "+" && f[i] != t[i]) {
      return false;
    }
  }
  return i == t.size();
}

bool topic_filters_overlap(std::string_view first, std::string_view second) {
  if (!is_valid_topic_filter(first) || !is_valid_topic_filter(second)) {
    return false;
  }
  const std::vector<std::string_view> a = split_levels(first);
  const std::vector<std::string_view> b = split_levels(second);
  std::size_t i = 0;
  while (true) {
    const bool a_done = i >= a.size();
    const bool b_done = i >= b.size();
    if ((!a_done && a[i] == "#") || (!b_done && b[i] == "#")) {
      return true;  // `#` takes whatever the other filter has left, even nothing
    }
    if (a_done || b_done) {
      return a_done && b_done;
    }
    if (a[i] != "+" && b[i] != "+" && a[i] != b[i]) {
      return false;
    }
    ++i;
  }
}

}  // namespace opengate
