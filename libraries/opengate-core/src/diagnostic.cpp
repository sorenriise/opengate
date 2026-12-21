#include "opengate/diagnostic.h"

#include <utility>

#include "opengate/topics.h"

namespace opengate {

const char* diagnostic_level_name(DiagnosticLevel level) {
  switch (level) {
    case DiagnosticLevel::Debug:
      return "debug";
    case DiagnosticLevel::Info:
      return "info";
    case DiagnosticLevel::Warning:
      return "warning";
    case DiagnosticLevel::Error:
      return "error";
  }
  return "info";
}

std::optional<std::string> serialize_diagnostic(const Diagnostic& diagnostic) {
  if (diagnostic.node_id.empty() || diagnostic.event.empty() || diagnostic.message.empty() ||
      (diagnostic.details && !diagnostic.details->is_object()) ||
      (diagnostic.timestamp && *diagnostic.timestamp < 0)) {
    return std::nullopt;
  }
  Json out = Json::object();
  out["node_id"] = diagnostic.node_id;
  if (diagnostic.timestamp) {
    out["timestamp"] = *diagnostic.timestamp;
  }
  out["level"] = diagnostic_level_name(diagnostic.level);
  out["event"] = diagnostic.event;
  out["message"] = diagnostic.message;
  if (diagnostic.details) {
    out["details"] = *diagnostic.details;
  }
  if (diagnostic.uptime_ms) {
    out["uptime_ms"] = *diagnostic.uptime_ms;
  }
  if (diagnostic.site) {
    out["site"] = *diagnostic.site;
  }
  return to_compact_json(out);
}

DiagnosticPublisher::DiagnosticPublisher(MqttClient& client, WallClock& wall_clock,
                                         MonotonicClock& monotonic_clock, std::string_view area,
                                         std::string_view node_id)
    : client_(client),
      wall_clock_(wall_clock),
      monotonic_clock_(monotonic_clock),
      node_id_(node_id),
      topic_(diagnostic_topic(area, node_id)) {}

void DiagnosticPublisher::set_boot_record(std::string message, std::optional<Json> details) {
  boot_message_ = std::move(message);
  boot_details_ = std::move(details);
}

void DiagnosticPublisher::poll() {
  if (boot_reported_ || !client_.status().connected) {
    return;
  }
  const std::uint64_t dropped_before = dropped_;
  if (report(DiagnosticLevel::Info, "boot", boot_message_, boot_details_)) {
    boot_reported_ = true;
  } else {
    dropped_ = dropped_before;  // not dropped: retried on the next poll
  }
}

bool DiagnosticPublisher::report(DiagnosticLevel level, std::string_view event,
                                 std::string_view message, std::optional<Json> details) {
  Diagnostic diagnostic;
  diagnostic.node_id = node_id_;
  diagnostic.timestamp = wall_clock_.now_utc_ms();  // omitted while the clock is not valid
  diagnostic.level = level;
  diagnostic.event = std::string(event);
  diagnostic.message = std::string(message);
  diagnostic.details = std::move(details);
  diagnostic.uptime_ms = monotonic_clock_.now_ms();
  const std::optional<std::string> payload = serialize_diagnostic(diagnostic);
  if (!payload ||
      client_.publish(topic_, *payload, 1, /*retain=*/false) != PublishResult::Accepted) {
    ++dropped_;
    return false;
  }
  return true;
}

}  // namespace opengate
