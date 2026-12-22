// Access to the shared message fixtures in tests/fixtures.
#ifndef OPENGATE_TESTS_FIXTURE_FILES_H
#define OPENGATE_TESTS_FIXTURE_FILES_H

#include <algorithm>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

#include "opengate/json.h"
#include "temp_dir.h"

namespace opengate::testing {

// One payload, e.g. message_fixture("keypad-event/well-formed/four-digit-code").
inline std::string message_fixture(const std::string& name) {
  return read_text_file(std::string(OPENGATE_FIXTURE_DIR) + "/messages/" + name + ".json");
}

// (file name, payload) of every fixture in e.g. "keypad-event/malformed".
inline std::vector<std::pair<std::string, std::string>> message_fixtures(
    const std::string& directory) {
  std::vector<std::pair<std::string, std::string>> out;
  const std::string path = std::string(OPENGATE_FIXTURE_DIR) + "/messages/" + directory;
  for (const auto& entry : std::filesystem::directory_iterator(path)) {
    out.emplace_back(entry.path().filename().string(), read_text_file(entry.path().string()));
  }
  std::sort(out.begin(), out.end());
  return out;
}

// The cases of one section of time-boundaries.json.
inline std::vector<Json> time_boundary_cases(const std::string& section) {
  JsonLimits limits;
  limits.max_bytes = 1 << 20;
  const JsonParseResult file = parse_json(
      read_text_file(std::string(OPENGATE_FIXTURE_DIR) + "/time-boundaries.json"), limits);
  std::vector<Json> out;
  const Json* found = json_member(file.value, section);
  const Json* cases = found != nullptr ? json_member(*found, "cases") : nullptr;
  if (cases != nullptr) {
    for (const Json& item : *cases) {
      out.push_back(item);
    }
  }
  return out;
}

}  // namespace opengate::testing

#endif  // OPENGATE_TESTS_FIXTURE_FILES_H
