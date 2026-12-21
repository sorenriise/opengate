#include "opengate/log_record.h"

#include "opengate/json.h"

namespace opengate {

const char* log_record_error_name(LogRecordError error) {
  switch (error) {
    case LogRecordError::None:
      return "none";
    case LogRecordError::TooLarge:
      return "too_large";
    case LogRecordError::NotJson:
      return "not_json";
    case LogRecordError::DuplicateMember:
      return "duplicate_member";
    case LogRecordError::NotObject:
      return "not_object";
    case LogRecordError::TooDeep:
      return "too_deep";
  }
  return "unknown";
}

LogRecord make_log_record(std::string_view payload, std::string_view site, std::size_t max_bytes) {
  LogRecord record;
  JsonLimits limits;
  limits.max_bytes = max_bytes;
  limits.max_depth = 64;  // producers' schemas are not the logger's business
  JsonParseResult parsed = parse_json(payload, limits);
  switch (parsed.error) {
    case JsonError::None:
      break;
    case JsonError::TooLarge:
      record.error = LogRecordError::TooLarge;
      return record;
    case JsonError::Syntax:
      record.error = LogRecordError::NotJson;
      return record;
    case JsonError::DuplicateMember:
      record.error = LogRecordError::DuplicateMember;
      return record;
    case JsonError::TooDeep:
      record.error = LogRecordError::TooDeep;
      return record;
  }
  if (!parsed.value.is_object()) {
    record.error = LogRecordError::NotObject;
    return record;
  }
  if (json_member(parsed.value, "site") == nullptr) {
    parsed.value["site"] = std::string(site);
  }
  record.line = to_compact_json(parsed.value);
  return record;
}

}  // namespace opengate
