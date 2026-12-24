// Runs the ESP32 nodes' web interface on this computer, to look at and to try
// it without hardware:
//
//   opengate-ui-preview [--role keypad|actuator] [--port 8080] [--configured]
//
// It is the same node logic, web API and page as in the firmware, on simulated
// hardware: access points that exist only here, flash in memory, and a broker
// that accepts everything. It listens on 127.0.0.1 only, connects to nothing
// and forgets everything when it ends. Without --configured it starts like a
// new device. A saved configuration "restarts" the device after a moment.
#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <memory>
#include <random>
#include <sstream>
#include <string>

#include "opengate/version.h"
#include "simulated_esp32.h"

namespace {

using namespace opengate;
using namespace opengate::testing;

constexpr char kMac[] = "A1B2C3D4E5F6";
constexpr char kPreviewPassword[] = "opengate-preview";

volatile std::sig_atomic_t stop_requested = 0;

std::int64_t system_utc_ms() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}

class SystemRandom final : public RandomSource {
 public:
  void fill(std::uint8_t* out, std::size_t size) override {
    std::generate(out, out + size, [this] { return static_cast<std::uint8_t>(device_()); });
  }

 private:
  std::random_device device_;
};

class PreviewDevice final : public NodeDevice {
 public:
  void restart() override { restart_requested = true; }
  void log(std::string_view line) override { std::cout << "[device] " << line << std::endl; }
  Json health() override {
    Json out = Json::object();
    out["free_heap_bytes"] = 182344;
    out["min_free_heap_bytes"] = 171020;
    return out;
  }
  bool firmware_on_trial() override { return false; }
  void confirm_firmware() override {}
  void reject_firmware() override {}

  bool restart_requested = false;
};

// Stands in for the keypad or actuator logic: the page shows its counters.
class PreviewRole final : public NodeRole {
 public:
  explicit PreviewRole(Role role) : role_(role) {}
  Role role() const override { return role_; }
  std::vector<MqttSubscription> subscriptions(const NodeConfig& config) override {
    return ActuatorNode::subscriptions(config.area);
  }
  void start(const NodeConfig&, NodeServices) override {}
  void poll() override {}
  bool idle() override { return true; }
  void force_safe() override {}
  Json overview() override {
    Json out = Json::object();
    out["simulated"] = true;
    return out;
  }
  std::vector<std::string> problems() override { return {}; }

 private:
  const Role role_;
};

class PreviewNode {
 public:
  explicit PreviewNode(Role role) : role_kind_(role) {
    radio_.add("OpenGate-LAN", 1, -58, "preview-wifi");
    radio_.add("OpenGate-LAN", 2, -71, "preview-wifi");
    radio_.add("Clubhouse", 3, -66, "preview-wifi", WifiSecurity::Wpa3);
    radio_.add("Pool <b>guest</b>", 4, -49, "", WifiSecurity::Open);
    radio_.add("", 5, -80, "", WifiSecurity::Wpa2);
    radio_.add("Caf\xC3\xA9 \xE2\x98\x95", 6, -84, "preview-wifi");
  }

  void store(const NodeConfig& config) {
    ConfigStore store(flash_, role_kind_);
    store.load();
    store.commit(config);
  }

  void boot() {
    node_.reset();
    transport_ = nullptr;
    accepted_ = granted_ = 0;
    booted_ = std::chrono::steady_clock::now();
    tick();
    radio_.restart();
    network_ = FakeNetworkServices{};
    updater_ = FakeUpdater{};
    device_.restart_requested = false;
    role_ = std::make_unique<PreviewRole>(role_kind_);
    Esp32Platform platform{monotonic_, wall_, flash_, radio_, random_, network_, updater_, device_,
                           [this](const MqttConnectOptions&) {
                             auto made = std::make_unique<FakeTransport>();
                             transport_ = made.get();
                             return made;
                           }};
    node_ = std::make_unique<Esp32Node>(
        std::move(platform),
        NodeIdentity{kMac, std::string(kVersion) + "-preview",
                     system_utc_ms() / 86400000 * 86400000, "software"},
        *role_);
    node_->begin();
  }

  void poll() {
    tick();
    node_->poll();
    if (node_->wifi().online()) {
      network_.synced_ms = network_.synced_ms.value_or(monotonic_.now);
    }
    if (transport_ != nullptr) {
      accept_mqtt();
    }
    if (device_.restart_requested) {
      std::cout << "[device] ---- restart ----" << std::endl;
      boot();
    }
  }

  HttpResponse handle(const HttpRequest& request) { return node_->handle_web(request); }

 private:
  void tick() {
    monotonic_.now = static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() -
                                                              booted_)
            .count());
    wall_.now = system_utc_ms();
  }
  void accept_mqtt() {
    if (transport_->connects.size() > accepted_) {
      accepted_ = transport_->connects.size();
      granted_ = transport_->subscriptions.size();
      transport_->sink().on_transport_connected(transport_->current_attempt);
    }
    for (; granted_ < transport_->subscriptions.size(); ++granted_) {
      transport_->sink().on_transport_suback(transport_->current_attempt,
                                             static_cast<std::uint16_t>(granted_ + 1), 1);
    }
  }

  const Role role_kind_;
  FakeMonotonicClock monotonic_;
  FakeWallClock wall_;
  SimulatedRadio radio_{monotonic_};
  MemoryConfigFlash flash_;
  SystemRandom random_;
  FakeNetworkServices network_;
  FakeUpdater updater_;
  PreviewDevice device_;
  FakeTransport* transport_ = nullptr;
  std::unique_ptr<PreviewRole> role_;
  std::unique_ptr<Esp32Node> node_;
  std::size_t accepted_ = 0;
  std::size_t granted_ = 0;
  std::chrono::steady_clock::time_point booted_;
};

// --- the smallest HTTP server that a local browser needs ----------------------

std::string lower(std::string text) {
  std::transform(text.begin(), text.end(), text.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return text;
}

// Reads one request; false when the browser sent none in time.
bool read_request(int fd, HttpRequest& out) {
  std::string data;
  std::size_t head_end = std::string::npos;
  std::size_t length = 0;
  char buffer[4096];
  while (head_end == std::string::npos || data.size() < head_end + 4 + length) {
    pollfd waiting{fd, POLLIN, 0};
    if (data.size() > 65536 || ::poll(&waiting, 1, 1000) <= 0) {
      return false;
    }
    const ssize_t got = ::recv(fd, buffer, sizeof buffer, 0);
    if (got <= 0) {
      return false;
    }
    data.append(buffer, static_cast<std::size_t>(got));
    if (head_end != std::string::npos || (head_end = data.find("\r\n\r\n")) == std::string::npos) {
      continue;
    }
    std::istringstream head(data.substr(0, head_end));
    std::string method, target, line;
    head >> method >> target;
    out.method = method == "GET"    ? HttpRequest::Method::Get
                 : method == "POST" ? HttpRequest::Method::Post
                                    : HttpRequest::Method::Other;
    out.path = target.substr(0, target.find('?'));
    std::getline(head, line);
    while (std::getline(head, line)) {
      const std::size_t colon = line.find(':');
      if (colon == std::string::npos) {
        continue;
      }
      const std::string name = lower(line.substr(0, colon));
      std::string value = line.substr(colon + 1);
      value.erase(0, value.find_first_not_of(' '));
      value.erase(value.find_last_not_of("\r ") + 1);
      if (name == "content-length") {
        length = static_cast<std::size_t>(std::strtoul(value.c_str(), nullptr, 10));
      } else if (name == "host") {
        out.host = value;
      } else if (name == "origin") {
        out.origin = value;
      } else if (name == "cookie") {
        out.cookie = value;
      } else if (name == "content-type") {
        out.content_type = value;
      } else if (name == lower(kCsrfHeader)) {
        out.csrf_token = value;
      }
    }
  }
  out.body = data.substr(head_end + 4, length);
  return true;
}

void send_response(int fd, const HttpResponse& response) {
  std::ostringstream out;
  out << "HTTP/1.1 " << response.status << " -\r\nContent-Type: " << response.content_type
      << "\r\nContent-Length: " << response.content().size() << "\r\nConnection: close\r\n";
  for (const auto& [name, value] : response.headers) {
    out << name << ": " << value << "\r\n";
  }
  out << "\r\n" << response.content();
  const std::string data = out.str();
  for (std::size_t sent = 0; sent < data.size();) {
    const ssize_t n = ::send(fd, data.data() + sent, data.size() - sent, 0);
    if (n <= 0) {
      return;
    }
    sent += static_cast<std::size_t>(n);
  }
}

int listen_on(std::uint16_t port) {
  const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
  const int yes = 1;
  ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof yes);
  sockaddr_in address{};
  address.sin_family = AF_INET;
  address.sin_port = htons(port);
  address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  if (fd < 0 || ::bind(fd, reinterpret_cast<const sockaddr*>(&address), sizeof address) != 0 ||
      ::listen(fd, 16) != 0) {
    std::cerr << "cannot listen on 127.0.0.1:" << port << ": " << std::strerror(errno) << "\n";
    std::exit(1);
  }
  return fd;
}

std::optional<NodeConfig> example_config(Role role) {
  std::ifstream in(std::string(OPENGATE_CONFIG_EXAMPLES_DIR) + "/" + role_name(role) + ".json",
                   std::ios::binary);
  std::ostringstream text;
  text << in.rdbuf();
  Json document = parse_json(text.str(), JsonLimits{65536, 16}).value;
  if (!document.is_object()) {
    return std::nullopt;
  }
  document["web_admin_password"] = kPreviewPassword;
  document["wifi_candidates"] =
      Json::array({Json{{"ssid", "OpenGate-LAN"}, {"password", "preview-wifi"}}});
  return parse_node_config(document, role, Platform::Esp32).config;
}

}  // namespace

int main(int argc, char** argv) {
  Role role = Role::Keypad;
  int port = 8080;
  bool configured = false;
  for (int i = 1; i < argc; ++i) {
    const std::string argument = argv[i];
    const std::string value = i + 1 < argc ? argv[i + 1] : "";
    if (argument == "--configured") {
      configured = true;
    } else if (argument == "--port" && std::atoi(value.c_str()) > 0) {
      port = std::atoi(value.c_str());
      ++i;
    } else if (argument == "--role" && (value == "keypad" || value == "actuator")) {
      role = value == "keypad" ? Role::Keypad : Role::Actuator;
      ++i;
    } else {
      std::cerr << "usage: opengate-ui-preview [--role keypad|actuator] [--port 8080] "
                   "[--configured]\n";
      return 2;
    }
  }
  std::signal(SIGPIPE, SIG_IGN);  // a browser that went away is no reason to end
  std::signal(SIGINT, [](int) { stop_requested = 1; });
  std::signal(SIGTERM, [](int) { stop_requested = 1; });

  PreviewNode node(role);
  if (configured) {
    const std::optional<NodeConfig> config = example_config(role);
    if (!config) {
      std::cerr << "the example configuration is not valid\n";
      return 1;
    }
    node.store(*config);
  }
  const int listener = listen_on(static_cast<std::uint16_t>(port));
  std::cout << "Simulated " << role_name(role) << ": http://127.0.0.1:" << port << "/\n"
            << "Simulated networks use the password preview-wifi.\n";
  if (configured) {
    std::cout << "Administrator password: " << kPreviewPassword << "\n";
  }
  node.boot();
  while (stop_requested == 0) {
    node.poll();
    pollfd waiting{listener, POLLIN, 0};
    if (::poll(&waiting, 1, 10) <= 0) {
      continue;
    }
    const int client = ::accept(listener, nullptr, nullptr);
    if (client < 0) {
      continue;
    }
    HttpRequest request;
    if (read_request(client, request)) {
      send_response(client, node.handle(request));
    }
    ::close(client);
  }
  ::close(listener);
  return 0;
}
