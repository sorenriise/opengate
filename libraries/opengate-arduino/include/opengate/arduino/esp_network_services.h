// The node's name on the network (mDNS) and its clock (NTP).
#ifndef OPENGATE_ARDUINO_ESP_NETWORK_SERVICES_H
#define OPENGATE_ARDUINO_ESP_NETWORK_SERVICES_H

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "opengate/clock.h"
#include "opengate/esp32_node.h"

namespace opengate::arduino {

class EspNetworkServices final : public NetworkServices {
 public:
  // `clock` must outlive this object.
  explicit EspNetworkServices(MonotonicClock& clock) : clock_(clock) {}

  void start_time_sync(const NodeConfig& config) override;
  bool announce(const NodeConfig& config) override;
  void stop() override;
  std::optional<std::uint64_t> last_time_sync_ms() override;

 private:
  MonotonicClock& clock_;
  // The NTP client keeps pointers to these.
  std::vector<std::string> ntp_servers_;
};

}  // namespace opengate::arduino

#endif  // OPENGATE_ARDUINO_ESP_NETWORK_SERVICES_H
