// Tells the service's journal about its broker connection: every change, and
// why there is none. A service that cannot log in goes on trying and stays
// "running" for systemd, so the reason has to be in its journal.
#ifndef OPENGATE_POSIX_CONNECTION_REPORT_H
#define OPENGATE_POSIX_CONNECTION_REPORT_H

#include <string>
#include <vector>

#include "opengate/mqtt.h"
#include "opengate/posix/console.h"

namespace opengate::posix {

class ConnectionReport {
 public:
  // `while_away` is added to the message about a lost connection.
  explicit ConnectionReport(Console& console, std::string while_away = "");

  // Call it in every pass of the main loop. Without a connection each reason is
  // reported once, not at every attempt.
  void update(const MqttStatus& status);

 private:
  bool already_reported(MqttFailure failure) const;

  Console& console_;
  const std::string while_away_;
  bool connected_ = false;
  std::vector<MqttFailure> reported_;  // since the last connection
};

}  // namespace opengate::posix

#endif  // OPENGATE_POSIX_CONNECTION_REPORT_H
