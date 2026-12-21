// Turns a received MQTT payload into one JSON Lines record for the stub
// Logger (REQ-ARCHIVE-NODE §3-§4). Schema-agnostic: any JSON object is a
// record, and nothing is added except a missing top-level `site`.
#ifndef OPENGATE_LOG_RECORD_H
#define OPENGATE_LOG_RECORD_H

#include <cstddef>
#include <string>
#include <string_view>

namespace opengate {

enum class LogRecordError {
  None,
  TooLarge,         // larger than the supported MQTT packet
  NotJson,          // not JSON, or invalid UTF-8
  DuplicateMember,  // ambiguous: a member name appears twice in an object
  NotObject,        // array, scalar or plain text such as `online`
  TooDeep,          // nested beyond the supported depth
};

const char* log_record_error_name(LogRecordError error);

struct LogRecord {
  std::string line;  // compact JSON object without the trailing newline
  LogRecordError error = LogRecordError::None;
  bool ok() const { return error == LogRecordError::None; }
};

// Numbers are kept by value: integers up to 64 bits exactly, other numbers as
// IEEE 754 doubles. Member order is kept; `site` is appended last when added.
LogRecord make_log_record(std::string_view payload, std::string_view site,
                          std::size_t max_bytes = 4096);

}  // namespace opengate

#endif  // OPENGATE_LOG_RECORD_H
