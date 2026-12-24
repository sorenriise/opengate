// A keypad and an actuator without hardware: the portable role logic the
// firmware uses, on a real MQTT library, with simulated keys and RF. These are
// adapters only; no state machine is reimplemented here.
#ifndef OPENGATE_TESTS_VIRTUAL_NODES_H
#define OPENGATE_TESTS_VIRTUAL_NODES_H

#include <atomic>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>

#include "integration.h"
#include "opengate/actuator_node.h"
#include "opengate/keypad_matrix.h"
#include "opengate/keypad_node.h"
#include "opengate/posix/clocks.h"
#include "opengate/posix/random_id.h"
#include "running_services.h"
#include "simulated_matrix.h"
#include "simulated_rf.h"

namespace opengate::testing {

// The system's UTC clock plus an offset.
class OffsetWallClock final : public WallClock {
 public:
  std::optional<std::int64_t> now_utc_ms() override {
    const std::optional<std::int64_t> now = system_.now_utc_ms();
    return valid && now ? std::optional<std::int64_t>(*now + offset_ms) : std::nullopt;
  }
  std::int64_t offset_ms = 0;
  bool valid = true;

 private:
  posix::SystemWallClock system_;
};

// What both virtual nodes have. `clock` can skip the role logic's elapsed time,
// for example to the end of a backlight pattern, while UTC and the MQTT client
// keep real time.
struct VirtualNode {
  VirtualNode(HarnessFactory factory, const std::string& area, const std::string& node_id,
              std::uint16_t port, std::vector<MqttSubscription> subscriptions,
              std::size_t queue_capacity)
      : mqtt(factory, test_options(area, node_id),
             with_queue(test_config(area, node_id, port, std::move(subscriptions)),
                        queue_capacity)),
        diagnostics(*mqtt.client, wall, clock, area, node_id) {}

  static ManagedMqttConfig with_queue(ManagedMqttConfig config, std::size_t capacity) {
    config.inbound_queue_capacity = capacity;
    return config;
  }
  bool ready() { return mqtt.client->status().subscriptions_active; }

  OffsetWallClock wall;
  SkippableClock clock;
  MqttNode mqtt;
  DiagnosticPublisher diagnostics;
};

struct VirtualKeypad : VirtualNode {
  VirtualKeypad(HarnessFactory factory, const std::string& area, const std::string& node_id,
                std::uint16_t port)
      : VirtualNode(factory, area, node_id, port, KeypadNode::subscriptions(area), 16),
        scanner(matrix),
        node(*mqtt.client, wall, clock, ids, diagnostics, area, node_id) {}

  // Closes one or more switches for 50 ms and releases them for 50 ms of scan
  // time, through the real scanner and debouncer.
  void press_mask(KeyMask keys) {
    for (const KeyMask closed : {keys, KeyMask{0}}) {
      matrix.closed = closed;
      for (int scans = 0; scans < 5;) {
        if (const std::optional<KeyMask> scan = scanner.step()) {
          ++scans;
          scan_ms += kKeyScanPeriodMs;
          if (const std::optional<KeyInput> input = debouncer.sample(*scan, scan_ms)) {
            node.poll(input);
          }
        }
      }
    }
  }
  void type(const std::string& keys) {
    for (const char key : keys) {
      press_mask(mask_of(key));
    }
  }

  posix::RandomIdGenerator ids;
  SimulatedMatrix matrix;
  MatrixScanner scanner;
  KeyDebouncer debouncer;
  std::uint64_t scan_ms = 1000;
  KeypadNode node;
};

struct VirtualActuator : VirtualNode {
  static ActuatorConfig default_config() {
    ActuatorConfig config;
    config.tx_gpio = 3;
    config.rf_key = 0xA5;  // synthetic
    return config;
  }
  // `uptime_ms`: how long ago the node booted. Commands issued before that, or
  // within a second after it, are refused.
  VirtualActuator(HarnessFactory factory, const std::string& area, std::uint16_t port,
                  std::uint64_t uptime_ms = 60000, std::size_t queue_capacity = 16)
      : VirtualNode(factory, area, "actuator-main", port, ActuatorNode::subscriptions(area),
                    queue_capacity),
        rf(clock) {
    clock.skip(uptime_ms);
    node = std::make_unique<ActuatorNode>(*mqtt.client, wall, clock, rf, diagnostics,
                                          default_config(), area);
  }

  SimulatedRf rf;
  std::unique_ptr<ActuatorNode> node;
};

}  // namespace opengate::testing

#endif  // OPENGATE_TESTS_VIRTUAL_NODES_H
