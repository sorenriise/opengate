// The ESP32 nodes' web interface behind the HTTP server (REQ-ESP32-COMMON
// §4.2 and §4.3): routes, login, anti-forgery check, and the JSON API used by
// the page.
//
// Portable and free of sockets: the platform's HTTP server turns a request
// into an HttpRequest, calls handle() from the node's main loop, and sends the
// response. What the interface shows and does is behind WebBackend.
//
//   GET  /  /app.js  /app.css     the page (web_page.h); no login needed
//   GET  /api/session             login state; anti-forgery token
//   POST /api/login  /api/logout
//   GET  /api/overview
//   GET  /api/scan                last Wi-Fi scan;  POST starts one
//   GET  /api/config              fields and values, never a secret
//   POST /api/config/check        validates only
//   POST /api/config              validates, saves, restarts
//   POST /api/restart             restarts without saving
//
// There is no way to open the gate or to transmit from here.
#ifndef OPENGATE_WEB_APP_H
#define OPENGATE_WEB_APP_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "opengate/config.h"
#include "opengate/json.h"
#include "opengate/random.h"
#include "opengate/station_manager.h"

namespace opengate {

// Room for the largest configuration. The HTTP server refuses a longer body
// before reading it.
inline constexpr std::size_t kMaxHttpBodyBytes = 8192;
inline constexpr char kCsrfHeader[] = "X-OpenGate-Token";

struct HttpRequest {
  enum class Method { Get, Post, Other };
  Method method = Method::Get;
  std::string path;  // without the query
  std::string body;
  // Header values; empty when absent.
  std::string host;
  std::string origin;
  std::string cookie;
  std::string content_type;
  std::string csrf_token;
};

struct HttpResponse {
  int status = 200;
  std::string content_type = "application/json";
  std::string body;
  // For the page's own files: refers to constant data and is sent instead of
  // `body`.
  std::string_view static_body;
  std::vector<std::pair<std::string, std::string>> headers;

  std::string_view content() const {
    return static_body.empty() ? std::string_view(body) : static_body;
  }
};

// The page itself, or nullopt for another path. Needs no state, so an HTTP
// server can call it from its own task.
std::optional<HttpResponse> static_page_response(HttpRequest::Method method,
                                                 std::string_view path);

struct SaveOutcome {
  bool saved = false;
  std::string error;  // when not saved; safe to show
};

class WebBackend {
 public:
  virtual ~WebBackend() = default;
  virtual Role web_role() = 0;
  // The web administrator password, or nullopt while none is configured: the
  // interface is then only reachable on the protected setup access point.
  virtual std::optional<std::string> web_admin_password() = 0;
  virtual Json web_overview() = 0;
  virtual Json web_stored_document() = 0;  // with secrets; never sent
  virtual const ScanReport& web_scan_report() = 0;
  virtual ScanRequest web_request_scan() = 0;
  // Stores a validated configuration and schedules the restart.
  virtual SaveOutcome web_save(const NodeConfig& config) = 0;
  virtual void web_restart() = 0;
  // A reason to refuse every change right now, e.g. a firmware update.
  virtual std::optional<std::string> web_locked() = 0;
};

class WebApp {
 public:
  // Both must outlive the app.
  WebApp(WebBackend& backend, RandomSource& random, ConfigLimits limits = ConfigLimits{});

  HttpResponse handle(const HttpRequest& request, std::uint64_t now_ms);

  // Someone has opened the interface and did something other than watch the
  // overview within the last two minutes.
  bool admin_active(std::uint64_t now_ms) const;

  std::uint32_t failed_logins() const { return failed_logins_total_; }

 private:
  struct Session {
    std::string id;  // empty: free
    std::string csrf;
    std::uint64_t last_used_ms = 0;
  };

  HttpResponse route(const HttpRequest& request, std::uint64_t now_ms);
  Session* find_session(const HttpRequest& request, std::uint64_t now_ms);
  Session& new_session(std::uint64_t now_ms);
  std::string random_hex();
  HttpResponse session_info(const HttpRequest& request, std::uint64_t now_ms);
  HttpResponse login(const HttpRequest& request, std::uint64_t now_ms);
  HttpResponse overview();
  HttpResponse scan_results(std::uint64_t now_ms);
  HttpResponse start_scan();
  HttpResponse config_form();
  HttpResponse submit_config(const HttpRequest& request, bool save);

  WebBackend& backend_;
  RandomSource& random_;
  const ConfigLimits limits_;
  std::array<Session, 4> sessions_;
  std::optional<std::uint64_t> last_admin_activity_ms_;
  std::uint32_t failed_logins_ = 0;  // since the last success or pause
  std::uint32_t failed_logins_total_ = 0;
  std::uint64_t login_blocked_until_ms_ = 0;
};

// Compares without revealing by timing where two texts differ.
bool constant_time_equal(std::string_view a, std::string_view b);

}  // namespace opengate

#endif  // OPENGATE_WEB_APP_H
