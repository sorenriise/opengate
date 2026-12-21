// Node diagnostic records on hoa/gate/<area>/log/<node_id>
// (REQ-ARCHIVE-NODE §5): QoS 1, not retained, the node's own topic only.
#ifndef OPENGATE_DIAGNOSTIC_H
#define OPENGATE_DIAGNOSTIC_H

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "opengate/clock.h"
#include "opengate/json.h"
#include "opengate/mqtt.h"

namespace opengate {

enum class DiagnosticLevel { Debug, Info, Warning, Error };

const char* diagnostic_level_name(DiagnosticLevel level);

struct Diagnostic {
  std::string node_id;
  std::optional<std::int64_t> timestamp;  // UTC ms; omitted without a valid clock
  DiagnosticLevel level = DiagnosticLevel::Info;
  std::string event;    // stable name, e.g. "boot"
  std::string message;  // short, human readable, no secrets
  std::optional<Json> details;  // optional JSON object; never credentials or raw payloads
  std::optional<std::uint64_t> uptime_ms;
  std::optional<std::string> site;
};

// The record as compact JSON, or nullopt when it breaks the contract: empty
// node_id, event or message, or details that are not an object.
std::optional<std::string> serialize_diagnostic(const Diagnostic& diagnostic);

// Publishes a node's diagnostics. Nothing is queued: a record that cannot be
// sent now is dropped and counted, except the boot record, which is sent once
// on the first connection after start.
class DiagnosticPublisher {
 public:
  // All references must outlive the publisher.
  DiagnosticPublisher(MqttClient& client, WallClock& wall_clock, MonotonicClock& monotonic_clock,
                      std::string_view area, std::string_view node_id);

  // What the boot record says. `details` may carry a reset reason.
  void set_boot_record(std::string message, std::optional<Json> details = std::nullopt);

  // Call from the main loop after MqttClient::poll(). Sends the boot record on
  // the first connection of this boot, and never again after a reconnect.
  void poll();

  // Publishes now; false when not connected or refused.
  bool report(DiagnosticLevel level, std::string_view event, std::string_view message,
              std::optional<Json> details = std::nullopt);

  bool boot_reported() const { return boot_reported_; }
  std::uint64_t dropped() const { return dropped_; }
  const std::string& topic() const { return topic_; }

 private:
  MqttClient& client_;
  WallClock& wall_clock_;
  MonotonicClock& monotonic_clock_;
  std::string node_id_;
  std::string topic_;
  std::string boot_message_ = "Node started";
  std::optional<Json> boot_details_;
  bool boot_reported_ = false;
  std::uint64_t dropped_ = 0;
};

}  // namespace opengate

#endif  // OPENGATE_DIAGNOSTIC_H
