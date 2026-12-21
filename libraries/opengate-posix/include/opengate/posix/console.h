// Local service diagnostics on stderr (collected by systemd's journal), with
// secrets redacted. "Report locally" in the node specifications means this.
#ifndef OPENGATE_POSIX_CONSOLE_H
#define OPENGATE_POSIX_CONSOLE_H

#include <cstdio>
#include <mutex>
#include <string>
#include <string_view>

#include "opengate/redact.h"

namespace opengate::posix {

enum class LogLevel { Debug, Info, Warning, Error };

class Console {
 public:
  // `program` prefixes every line. `out` defaults to stderr.
  explicit Console(std::string program, std::FILE* out = stderr);

  // Secrets that must never appear in a line, e.g. config_secret_values().
  Redactor& redactor() { return redactor_; }

  void set_minimum_level(LogLevel level) { minimum_ = level; }

  // One line: "<program>: <level>: <text>". Control characters in `text` are
  // replaced, so a logged value cannot forge another line.
  void log(LogLevel level, std::string_view text);
  void info(std::string_view text) { log(LogLevel::Info, text); }
  void warning(std::string_view text) { log(LogLevel::Warning, text); }
  void error(std::string_view text) { log(LogLevel::Error, text); }

 private:
  std::string program_;
  std::FILE* out_;
  LogLevel minimum_ = LogLevel::Info;
  Redactor redactor_;
  std::mutex mutex_;
};

}  // namespace opengate::posix

#endif  // OPENGATE_POSIX_CONSOLE_H
