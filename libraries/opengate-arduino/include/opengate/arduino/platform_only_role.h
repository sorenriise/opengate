// Stands in for the keypad and the transmitter until their drivers exist
// (IMPLEMENTATION-PLAN M5). The node provisions, connects, shows its page and
// takes updates, but configures no GPIO, scans no keys and transmits nothing.
// It reports itself as not ready, so nobody mistakes it for a working node.
#ifndef OPENGATE_ARDUINO_PLATFORM_ONLY_ROLE_H
#define OPENGATE_ARDUINO_PLATFORM_ONLY_ROLE_H

#include <string>
#include <vector>

#include "opengate/esp32_node.h"

namespace opengate::arduino {

class PlatformOnlyRole final : public NodeRole {
 public:
  using Subscriptions = std::vector<MqttSubscription> (*)(const NodeConfig& config);

  PlatformOnlyRole(Role role, Subscriptions what_the_real_role_receives)
      : role_(role), subscriptions_(what_the_real_role_receives) {}

  Role role() const override { return role_; }
  std::vector<MqttSubscription> subscriptions(const NodeConfig& config) override {
    return subscriptions_(config);
  }
  void start(const NodeConfig&, NodeServices services) override { mqtt_ = &services.mqtt; }
  void poll() override {
    MqttMessage message;
    while (mqtt_->receive(message)) {
      ++ignored_;
    }
  }
  bool idle() override { return true; }
  void force_safe() override {}
  Json overview() override {
    Json out = Json::object();
    out["messages_received_and_ignored"] = ignored_;
    return out;
  }
  std::vector<std::string> problems() override {
    return {role_ == Role::Keypad
                ? "This firmware does not operate the keypad hardware yet."
                : "This firmware does not operate the transmitter hardware yet."};
  }

 private:
  const Role role_;
  const Subscriptions subscriptions_;
  MqttClient* mqtt_ = nullptr;
  std::uint32_t ignored_ = 0;
};

}  // namespace opengate::arduino

#endif  // OPENGATE_ARDUINO_PLATFORM_ONLY_ROLE_H
