#include "opengate/posix/connection_report.h"

#include <algorithm>
#include <utility>

namespace opengate::posix {
namespace {

const char* advice(MqttFailure failure) {
  switch (failure) {
    case MqttFailure::NotAuthorized:
      return "the broker refuses the login; check mqtt_username and mqtt_password";
    case MqttFailure::Network:
    case MqttFailure::Timeout:
      return "no answer from a broker; check that it is running, and mqtt_brokers";
    case MqttFailure::NameNotFound:
      return "the broker's name was not found; check mqtt_brokers";
    case MqttFailure::Refused:
      return "the broker refuses the connection; its log may say why";
    case MqttFailure::None:
    case MqttFailure::Subscribe:
      break;
  }
  return "the connection did not get ready";
}

}  // namespace

ConnectionReport::ConnectionReport(Console& console, std::string while_away)
    : console_(console), while_away_(std::move(while_away)) {}

void ConnectionReport::update(const MqttStatus& status) {
  if (status.connected) {
    if (!connected_) {
      connected_ = true;
      reported_.clear();
      console_.info("connected to the broker");
    }
    return;
  }
  const MqttFailure failure = status.last_failure;
  if (connected_) {
    connected_ = false;
    console_.warning(std::string("broker connection lost (") + mqtt_failure_name(failure) +
                     "); reconnecting" + while_away_);
    // An attempt to get it back that fails for the same reason says nothing new.
    reported_.push_back(failure);
    return;
  }
  if (failure == MqttFailure::None || already_reported(failure)) {
    return;
  }
  reported_.push_back(failure);
  console_.log(failure == MqttFailure::NotAuthorized ? LogLevel::Error : LogLevel::Warning,
               std::string("not connected to the broker (") + mqtt_failure_name(failure) +
                   "): " + advice(failure) + ". Trying again");
}

bool ConnectionReport::already_reported(MqttFailure failure) const {
  return std::find(reported_.begin(), reported_.end(), failure) != reported_.end();
}

}  // namespace opengate::posix
