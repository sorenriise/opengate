// The gate actuator as the role of an ESP32 node: the command logic
// (REQ-GATE-ACTUATOR) between the RF hardware and the common platform.
#ifndef OPENGATE_ACTUATOR_ROLE_H
#define OPENGATE_ACTUATOR_ROLE_H

#include <optional>
#include <string>
#include <vector>

#include "opengate/actuator_node.h"
#include "opengate/esp32_node.h"
#include "opengate/rf_player.h"

namespace opengate {

class ActuatorRole : public NodeRole {
 public:
  // `hardware` must outlive the role. Before start() only its cut() is used.
  explicit ActuatorRole(RfPulseHardware& hardware) : hardware_(hardware) {}

  Role role() const override { return Role::Actuator; }
  std::vector<MqttSubscription> subscriptions(const NodeConfig& config) override;
  void start(const NodeConfig& config, NodeServices services) override;
  void poll() override { node_->poll(); }
  void interrupt() override;
  bool idle() override;
  void force_safe() override;
  Json overview() override;
  std::vector<std::string> problems() override;

  const ActuatorNode* node() const { return node_ ? &*node_ : nullptr; }

 private:
  RfPulseHardware& hardware_;
  std::optional<RfPlayer> player_;
  std::optional<ActuatorNode> node_;
  std::optional<std::uint64_t> sequence_us_;  // as configured
};

}  // namespace opengate

#endif  // OPENGATE_ACTUATOR_ROLE_H
