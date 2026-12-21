#include "opengate/posix/console.h"

#include <utility>

namespace opengate::posix {
namespace {

const char* level_name(LogLevel level) {
  switch (level) {
    case LogLevel::Debug:
      return "debug";
    case LogLevel::Info:
      return "info";
    case LogLevel::Warning:
      return "warning";
    case LogLevel::Error:
      return "error";
  }
  return "info";
}

}  // namespace

Console::Console(std::string program, std::FILE* out) : program_(std::move(program)), out_(out) {}

void Console::log(LogLevel level, std::string_view text) {
  if (level < minimum_) {
    return;
  }
  std::string line = redactor_.redact(text);
  for (char& c : line) {
    if (static_cast<unsigned char>(c) < 0x20 || c == 0x7F) {
      c = ' ';
    }
  }
  const std::lock_guard<std::mutex> lock(mutex_);
  std::fprintf(out_, "%s: %s: %s\n", program_.c_str(), level_name(level), line.c_str());
  std::fflush(out_);
}

}  // namespace opengate::posix
