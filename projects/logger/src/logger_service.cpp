#include "logger_service.h"

#include <cstring>

#include "opengate/log_record.h"
#include "opengate/topics.h"

namespace opengate::logger {

std::vector<MqttSubscription> logger_subscriptions(const LoggerConfig& config) {
  std::vector<MqttSubscription> subscriptions;
  for (const std::string& filter : config.log_topics) {
    subscriptions.push_back(MqttSubscription{filter, 1});
  }
  return subscriptions;
}

ManagedMqttConfig logger_mqtt_config(const NodeConfig& config) {
  ManagedMqttConfig mqtt = node_mqtt_config(config, logger_subscriptions(*config.logger));
  // Bounded, but generous: the Logger does nothing else with its memory.
  mqtt.inbound_queue_capacity = 256;
  return mqtt;
}

LoggerService::LoggerService(const NodeConfig& config, MqttClient& client,
                             posix::JsonlWriter& writer, posix::Console& console)
    : config_(config), logger_(*config.logger), client_(client), writer_(writer),
      console_(console) {}

void LoggerService::poll() {
  client_.poll();
  report_connection();
  MqttMessage message;
  while (client_.receive(message)) {
    handle(message);
  }
}

void LoggerService::report_connection() {
  const MqttStatus status = client_.status();
  if (status.connected != was_connected_) {
    was_connected_ = status.connected;
    if (status.connected) {
      console_.info("connected to the broker");
    } else {
      console_.warning(std::string("broker connection lost (") +
                       mqtt_failure_name(status.last_failure) + "); reconnecting");
    }
  }
  if (status.subscriptions_settled && status.generation != reported_generation_) {
    reported_generation_ = status.generation;
    if (status.subscriptions_refused > 0) {
      // A local fault: keep receiving the granted filters, never broaden.
      console_.error(std::to_string(status.subscriptions_refused) + " of " +
                     std::to_string(logger_.log_topics.size()) +
                     " subscriptions were refused by the broker; logging the others");
    } else {
      console_.info("subscribed to " + std::to_string(logger_.log_topics.size()) +
                    " topic filters");
    }
  }
}

void LoggerService::handle(const MqttMessage& message) {
  // Guard on the actual topic: only configured filters, never an excluded
  // topic, whatever the broker delivered.
  bool configured = false;
  for (const std::string& filter : logger_.log_topics) {
    configured = configured || topic_matches_filter(filter, message.topic);
  }
  if (!configured || logger_topic_is_excluded(config_.area, message.topic)) {
    ++counters_.skipped_topic;
    return;
  }

  const LogRecord record = make_log_record(message.payload, logger_.site, kMqttMaxPacketBytes);
  switch (record.error) {
    case LogRecordError::None:
      break;
    case LogRecordError::NotJson:
      ++counters_.skipped_not_json;
      return;
    case LogRecordError::NotObject:
      ++counters_.skipped_not_object;
      return;
    case LogRecordError::DuplicateMember:
      ++counters_.skipped_duplicate_member;
      return;
    case LogRecordError::TooLarge:
    case LogRecordError::TooDeep:
      ++counters_.skipped_too_large;
      return;
  }

  const posix::JsonlWriter::Result result = writer_.append(record.line);
  if (writer_.tail_bytes_removed() != reported_tail_bytes_) {
    console_.warning("removed " +
                     std::to_string(writer_.tail_bytes_removed() - reported_tail_bytes_) +
                     " bytes of an incomplete final record from the log file");
    reported_tail_bytes_ = writer_.tail_bytes_removed();
  }
  if (result != posix::JsonlWriter::Result::Ok) {
    // The delivery is discarded: no backlog is kept. Report once per outage,
    // without the payload.
    ++counters_.write_failures;
    ++lost_in_current_failure_;
    if (!writing_failed_) {
      writing_failed_ = true;
      console_.error(std::string("cannot ") +
                     (result == posix::JsonlWriter::Result::OpenFailed ? "open" : "write") +
                     " the log file (" + std::strerror(writer_.last_errno()) +
                     "); records are discarded until it works again");
    }
    return;
  }
  if (writing_failed_) {
    writing_failed_ = false;
    console_.info("log file is writable again; " + std::to_string(lost_in_current_failure_) +
                  " records were lost");
    lost_in_current_failure_ = 0;
  }
  ++counters_.logged;
}

std::string LoggerService::summary() const {
  const MqttCounters mqtt = client_.counters();
  return "logged " + std::to_string(counters_.logged) + ", not JSON " +
         std::to_string(counters_.skipped_not_json) + ", not an object " +
         std::to_string(counters_.skipped_not_object) + ", duplicate member " +
         std::to_string(counters_.skipped_duplicate_member) + ", too large " +
         std::to_string(counters_.skipped_too_large + mqtt.rejected_oversize) +
         ", unexpected topic " + std::to_string(counters_.skipped_topic) + ", write failures " +
         std::to_string(counters_.write_failures) + ", dropped (queue full) " +
         std::to_string(mqtt.dropped_queue_full) + ", discarded on disconnect " +
         std::to_string(mqtt.discarded_on_disconnect);
}

}  // namespace opengate::logger
