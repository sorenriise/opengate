// The stub Logger's behavior (docs/REQ-ARCHIVE-NODE.md), separate from
// main() so that tests can run it against a fake or a real MQTT client.
#ifndef OPENGATE_LOGGER_SERVICE_H
#define OPENGATE_LOGGER_SERVICE_H

#include <cstdint>
#include <string>
#include <vector>

#include "opengate/config.h"
#include "opengate/mqtt_client.h"
#include "opengate/posix/connection_report.h"
#include "opengate/posix/console.h"
#include "opengate/posix/jsonl_writer.h"

namespace opengate::logger {

struct LoggerCounters {
  std::uint64_t logged = 0;
  // Deliveries that are not log records. Their content is never copied
  // anywhere, including diagnostics.
  std::uint64_t skipped_not_json = 0;          // plain text, invalid JSON or UTF-8
  std::uint64_t skipped_not_object = 0;        // JSON array or scalar
  std::uint64_t skipped_duplicate_member = 0;
  std::uint64_t skipped_too_large = 0;         // also: nested too deeply
  std::uint64_t skipped_topic = 0;             // not configured, or an excluded topic
  std::uint64_t write_failures = 0;            // records lost because the file could not be written
};

// QoS 1 subscriptions for the configured filters.
std::vector<MqttSubscription> logger_subscriptions(const LoggerConfig& config);
// The Logger's MQTT settings: its filters and a larger inbound queue.
ManagedMqttConfig logger_mqtt_config(const NodeConfig& config);

class LoggerService {
 public:
  // `config` must be a valid logger configuration. All references must
  // outlive the service.
  LoggerService(const NodeConfig& config, MqttClient& client, posix::JsonlWriter& writer,
                posix::Console& console);

  // One turn of the service loop: drives the connection and writes every
  // delivery that is waiting. Never blocks on the broker.
  void poll();

  const LoggerCounters& counters() const { return counters_; }
  // One line with the counters, for the service log.
  std::string summary() const;

 private:
  void handle(const MqttMessage& message);
  void report_connection();

  const NodeConfig& config_;
  const LoggerConfig& logger_;
  MqttClient& client_;
  posix::JsonlWriter& writer_;
  posix::Console& console_;
  posix::ConnectionReport connection_;
  LoggerCounters counters_;

  std::uint32_t reported_generation_ = 0;
  bool writing_failed_ = false;
  std::uint64_t lost_in_current_failure_ = 0;
  std::uint64_t reported_tail_bytes_ = 0;
};

}  // namespace opengate::logger

#endif  // OPENGATE_LOGGER_SERVICE_H
