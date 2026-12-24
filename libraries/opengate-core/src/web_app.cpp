#include "opengate/web_app.h"

#include <algorithm>
#include <iterator>

#include "opengate/config_form.h"
#include "opengate/hex.h"
#include "opengate/web_page.h"

namespace opengate {
namespace {

constexpr char kCookieName[] = "opengate_session";
constexpr std::uint64_t kSessionIdleMs = 30 * 60 * 1000;
constexpr std::uint64_t kAdminActiveMs = 2 * 60 * 1000;
constexpr std::uint32_t kFreeLoginFailures = 5;
constexpr std::uint64_t kLoginPauseMs = 30 * 1000;

HttpResponse json_response(int status, const Json& body) {
  HttpResponse response;
  response.status = status;
  response.body = to_compact_json(body);
  return response;
}

HttpResponse error_response(int status, std::string_view code, std::string_view message) {
  Json body = Json::object();
  body["error"] = std::string(code);
  body["message"] = std::string(message);
  return json_response(status, body);
}

void add_common_headers(HttpResponse& response) {
  response.headers.emplace_back("Cache-Control", "no-store");
  response.headers.emplace_back("X-Content-Type-Options", "nosniff");
  response.headers.emplace_back("Referrer-Policy", "no-referrer");
}

// The value of our cookie in a Cookie header.
std::string_view session_cookie(std::string_view header) {
  const std::string_view name(kCookieName);
  while (!header.empty()) {
    const std::size_t end = header.find(';');
    std::string_view item = header.substr(0, end);
    header = end == std::string_view::npos ? std::string_view{} : header.substr(end + 1);
    while (!item.empty() && item.front() == ' ') {
      item.remove_prefix(1);
    }
    if (item.size() > name.size() && item.substr(0, name.size()) == name &&
        item[name.size()] == '=') {
      return item.substr(name.size() + 1);
    }
  }
  return {};
}

// A browser names the page that sends a request. Another site's page is
// refused even before the token is checked.
bool same_origin(const HttpRequest& request) {
  return request.origin.empty() || request.origin == "http://" + request.host;
}

bool is_json(std::string_view content_type) {
  constexpr std::string_view kJson = "application/json";
  return content_type.substr(0, kJson.size()) == kJson &&
         (content_type.size() == kJson.size() || content_type[kJson.size()] == ';' ||
          content_type[kJson.size()] == ' ');
}

// The body as a JSON object, or nullopt.
std::optional<Json> json_body(const HttpRequest& request) {
  JsonLimits limits;
  limits.max_bytes = kMaxHttpBodyBytes;
  JsonParseResult parsed = parse_json(request.body, limits);
  if (!parsed.ok() || !parsed.value.is_object()) {
    return std::nullopt;
  }
  return std::move(parsed.value);
}

}  // namespace

bool constant_time_equal(std::string_view a, std::string_view b) {
  // The length may show; the content may not.
  std::uint8_t difference = a.size() == b.size() ? 0 : 1;
  for (std::size_t i = 0; i < a.size(); ++i) {
    const char other = b.empty() ? '\0' : b[i % b.size()];
    difference = static_cast<std::uint8_t>(
        difference | (static_cast<std::uint8_t>(a[i]) ^ static_cast<std::uint8_t>(other)));
  }
  return difference == 0;
}

std::optional<HttpResponse> static_page_response(HttpRequest::Method method,
                                                 std::string_view path) {
  HttpResponse response;
  if (path == "/") {
    response.content_type = "text/html; charset=utf-8";
    response.static_body = web_page_html();
    // Only this node's own files, no inline script: text from the air (network
    // names) can never run.
    response.headers.emplace_back(
        "Content-Security-Policy",
        "default-src 'none'; script-src 'self'; style-src 'self'; connect-src 'self'; "
        "img-src 'self' data:; form-action 'none'; base-uri 'none'; frame-ancestors 'none'");
  } else if (path == "/app.js") {
    response.content_type = "text/javascript; charset=utf-8";
    response.static_body = web_page_js();
  } else if (path == "/app.css") {
    response.content_type = "text/css; charset=utf-8";
    response.static_body = web_page_css();
  } else {
    return std::nullopt;
  }
  if (method != HttpRequest::Method::Get) {
    response = error_response(405, "method_not_allowed", "Use GET.");
  }
  add_common_headers(response);
  return response;
}

WebApp::WebApp(WebBackend& backend, RandomSource& random, ConfigLimits limits)
    : backend_(backend), random_(random), limits_(std::move(limits)) {}

bool WebApp::admin_active(std::uint64_t now_ms) const {
  return last_admin_activity_ms_ && now_ms - *last_admin_activity_ms_ < kAdminActiveMs;
}

HttpResponse WebApp::handle(const HttpRequest& request, std::uint64_t now_ms) {
  if (std::optional<HttpResponse> page = static_page_response(request.method, request.path)) {
    return std::move(*page);
  }
  HttpResponse response = route(request, now_ms);
  add_common_headers(response);
  return response;
}

HttpResponse WebApp::route(const HttpRequest& request, std::uint64_t now_ms) {
  const std::string_view path = request.path;
  const bool get = request.method == HttpRequest::Method::Get;
  const bool post = request.method == HttpRequest::Method::Post;
  static constexpr std::string_view kGetPaths[] = {"/api/session", "/api/overview", "/api/scan",
                                                   "/api/config"};
  static constexpr std::string_view kPostPaths[] = {
      "/api/login",  "/api/logout",       "/api/scan",
      "/api/config", "/api/config/check", "/api/restart"};
  const auto listed = [&](const auto& paths) {
    return std::find(std::begin(paths), std::end(paths), path) != std::end(paths);
  };
  if (!listed(kGetPaths) && !listed(kPostPaths)) {
    return error_response(404, "not_found", "There is no such page.");
  }
  if (!(get && listed(kGetPaths)) && !(post && listed(kPostPaths))) {
    return error_response(405, "method_not_allowed", "This address does not take that method.");
  }

  if (get) {
    if (path == "/api/session") {
      return session_info(request, now_ms);
    }
    if (find_session(request, now_ms) == nullptr) {
      return error_response(401, "login_required", "Log in first.");
    }
    if (path == "/api/overview") {
      return overview();  // refreshes itself, so it does not count as activity
    }
    if (path == "/api/scan") {
      return scan_results(now_ms);
    }
    last_admin_activity_ms_ = now_ms;
    return config_form();
  }

  // Every POST: the same checks, in this order.
  if (request.body.size() > kMaxHttpBodyBytes) {
    return error_response(413, "too_large", "The request is too large.");
  }
  if (!same_origin(request)) {
    return error_response(403, "wrong_origin", "The request came from another site.");
  }
  if (!is_json(request.content_type)) {
    return error_response(415, "json_required", "The request must be JSON.");
  }
  if (path == "/api/login") {
    return login(request, now_ms);
  }
  Session* session = find_session(request, now_ms);
  if (session == nullptr) {
    return error_response(401, "login_required", "Log in first.");
  }
  if (!constant_time_equal(session->csrf, request.csrf_token)) {
    return error_response(403, "bad_token", "Reload the page and try again.");
  }
  last_admin_activity_ms_ = now_ms;
  if (path == "/api/logout") {
    *session = Session{};
    last_admin_activity_ms_.reset();
    return json_response(200, Json::object());
  }
  if (path == "/api/config/check") {
    return submit_config(request, /*save=*/false);
  }
  if (const std::optional<std::string> reason = backend_.web_locked()) {
    return error_response(409, "locked", *reason);
  }
  if (path == "/api/scan") {
    return start_scan();
  }
  if (path == "/api/config") {
    return submit_config(request, /*save=*/true);
  }
  backend_.web_restart();
  Json body = Json::object();
  body["restarting"] = true;
  return json_response(202, body);
}

// --- sessions ----------------------------------------------------------------

std::string WebApp::random_hex() {
  std::array<std::uint8_t, 16> bytes{};
  random_.fill(bytes.data(), bytes.size());
  return to_hex_lower(bytes.data(), bytes.size());
}

WebApp::Session* WebApp::find_session(const HttpRequest& request, std::uint64_t now_ms) {
  const std::string_view id = session_cookie(request.cookie);
  Session* found = nullptr;
  for (Session& session : sessions_) {
    if (!session.id.empty() && now_ms - session.last_used_ms >= kSessionIdleMs) {
      session = Session{};
    }
    if (!session.id.empty() && constant_time_equal(session.id, id)) {
      found = &session;
    }
  }
  if (found != nullptr) {
    found->last_used_ms = now_ms;
  }
  return found;
}

WebApp::Session& WebApp::new_session(std::uint64_t now_ms) {
  Session* slot = &sessions_[0];
  for (Session& session : sessions_) {
    if (session.id.empty()) {
      slot = &session;
      break;
    }
    if (session.last_used_ms < slot->last_used_ms) {
      slot = &session;  // otherwise the one unused for longest
    }
  }
  slot->id = random_hex();
  slot->csrf = random_hex();
  slot->last_used_ms = now_ms;
  return *slot;
}

HttpResponse WebApp::session_info(const HttpRequest& request, std::uint64_t now_ms) {
  const bool password_set = backend_.web_admin_password().has_value();
  Session* session = find_session(request, now_ms);
  bool created = false;
  if (session == nullptr && !password_set) {
    // First setup: whoever knows the access point's password may configure the
    // node. The session exists for the anti-forgery token.
    session = &new_session(now_ms);
    created = true;
  }
  Json body = Json::object();
  body["role"] = role_name(backend_.web_role());
  body["password_set"] = password_set;
  body["logged_in"] = session != nullptr;
  if (session != nullptr) {
    body["token"] = session->csrf;
  }
  HttpResponse response = json_response(200, body);
  if (created) {
    response.headers.emplace_back("Set-Cookie", std::string(kCookieName) + "=" + session->id +
                                                    "; Path=/; HttpOnly; SameSite=Strict");
  }
  return response;
}

HttpResponse WebApp::login(const HttpRequest& request, std::uint64_t now_ms) {
  const std::optional<std::string> password = backend_.web_admin_password();
  if (!password) {
    return error_response(409, "no_password", "No administrator password has been set yet.");
  }
  if (now_ms < login_blocked_until_ms_) {
    return error_response(429, "wait", "Too many failed logins. Wait 30 seconds.");
  }
  const std::optional<Json> body = json_body(request);
  const Json* given = body ? json_member(*body, "password") : nullptr;
  const std::optional<std::string> text = given != nullptr ? json_string(*given) : std::nullopt;
  if (!text) {
    return error_response(400, "bad_request", "The request has no password.");
  }
  if (!constant_time_equal(*password, *text)) {
    ++failed_logins_total_;
    if (++failed_logins_ >= kFreeLoginFailures) {
      failed_logins_ = 0;
      login_blocked_until_ms_ = now_ms + kLoginPauseMs;
    }
    return error_response(401, "wrong_password", "That password is not right.");
  }
  failed_logins_ = 0;
  last_admin_activity_ms_ = now_ms;
  const Session& session = new_session(now_ms);  // never the one the browser proposed
  Json out = Json::object();
  out["token"] = session.csrf;
  HttpResponse response = json_response(200, out);
  response.headers.emplace_back("Set-Cookie", std::string(kCookieName) + "=" + session.id +
                                                  "; Path=/; HttpOnly; SameSite=Strict");
  return response;
}

// --- pages -------------------------------------------------------------------

HttpResponse WebApp::overview() {
  return json_response(200, backend_.web_overview());
}

HttpResponse WebApp::scan_results(std::uint64_t now_ms) {
  const ScanReport& report = backend_.web_scan_report();
  Json body = Json::object();
  body["state"] = scan_report_state_name(report.state);
  if (report.state == ScanReport::State::Done) {
    body["age_ms"] = now_ms - report.finished_ms;
  }
  Json list = Json::array();
  for (const ScannedAp& ap : report.aps) {
    Json entry = Json::object();
    entry["ssid"] = ap.ssid;
    entry["bssid"] = bssid_text(ap.bssid);
    entry["rssi_dbm"] = ap.rssi_dbm;
    entry["channel"] = ap.channel;
    entry["security"] = wifi_security_name(ap.security);
    entry["usable"] = !ap.ssid.empty() && wifi_security_supported(ap.security);
    list.push_back(std::move(entry));
  }
  body["networks"] = std::move(list);
  return json_response(200, body);
}

HttpResponse WebApp::start_scan() {
  if (backend_.web_request_scan() == ScanRequest::Busy) {
    return error_response(409, "busy",
                          "The node is handling an entry or a command. Try again in a moment.");
  }
  Json body = Json::object();
  body["state"] = "running";
  return json_response(202, body);
}

HttpResponse WebApp::config_form() {
  const Role role = backend_.web_role();
  Json body = config_public_view(backend_.web_stored_document(), role);
  body["fields"] = config_fields_to_json(role);
  return json_response(200, body);
}

HttpResponse WebApp::submit_config(const HttpRequest& request, bool save) {
  const std::optional<Json> body = json_body(request);
  const Json* submitted = body ? json_member(*body, "config") : nullptr;
  if (submitted == nullptr || !submitted->is_object()) {
    return error_response(400, "bad_request", "The request has no configuration.");
  }
  const Role role = backend_.web_role();
  const ConfigParseResult parsed =
      parse_node_config(merge_submitted_config(*submitted, backend_.web_stored_document(), role),
                        role, Platform::Esp32, limits_);
  if (!parsed.ok()) {
    Json out = Json::object();
    out["error"] = "invalid";
    out["message"] = "Some settings are not valid. Nothing was changed.";
    Json issues = Json::array();
    for (const ConfigIssue& issue : parsed.issues) {
      Json entry = Json::object();
      entry["field"] = issue.field;
      entry["message"] = issue.message;  // names the rule, never the value
      issues.push_back(std::move(entry));
    }
    out["issues"] = std::move(issues);
    return json_response(422, out);
  }
  Json out = Json::object();
  out["url"] = "http://" + parsed.config->esp32->mdns_name + ".local/";
  if (!save) {
    out["valid"] = true;
    return json_response(200, out);
  }
  const SaveOutcome outcome = backend_.web_save(*parsed.config);
  if (!outcome.saved) {
    return error_response(500, "not_saved", outcome.error);
  }
  out["saved"] = true;
  out["restarting"] = true;
  return json_response(200, out);
}

}  // namespace opengate
