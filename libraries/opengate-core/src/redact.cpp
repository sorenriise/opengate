#include "opengate/redact.h"

#include <algorithm>

namespace opengate {

void Redactor::add_secret(std::string_view secret) {
  if (secret.empty() || std::find(secrets_.begin(), secrets_.end(), secret) != secrets_.end()) {
    return;
  }
  secrets_.emplace_back(secret);
  // Longest first, so a secret that contains another is replaced whole.
  std::stable_sort(secrets_.begin(), secrets_.end(),
                   [](const std::string& a, const std::string& b) { return a.size() > b.size(); });
}

void Redactor::add_secrets(const std::vector<std::string>& secrets) {
  for (const std::string& secret : secrets) {
    add_secret(secret);
  }
}

std::string Redactor::redact(std::string_view text) const {
  std::string out;
  out.reserve(text.size());
  std::size_t i = 0;
  while (i < text.size()) {
    bool replaced = false;
    for (const std::string& secret : secrets_) {
      if (text.compare(i, secret.size(), secret) == 0) {
        out.append(kRedactedMarker);
        i += secret.size();
        replaced = true;
        break;
      }
    }
    if (!replaced) {
      out.push_back(text[i]);
      ++i;
    }
  }
  return out;
}

}  // namespace opengate
