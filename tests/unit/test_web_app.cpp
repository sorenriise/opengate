// The web interface's routes, login, anti-forgery checks and JSON API
// (REQ-ESP32-COMMON §4.2, §4.3 and §8), without sockets.
#include <fstream>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "opengate/web_app.h"
#include "opengate/web_page.h"
#include "simulated_esp32.h"

namespace {

using namespace opengate;
using namespace opengate::testing;

using Method = HttpRequest::Method;

Json example(const std::string& name) {
  std::ifstream in(std::string(OPENGATE_CONFIG_EXAMPLES_DIR) + "/" + name + ".json",
                   std::ios::binary);
  std::ostringstream out;
  out << in.rdbuf();
  return parse_json(out.str(), JsonLimits{65536, 16}).value;
}

class FakeBackend final : public WebBackend {
 public:
  Role web_role() override { return Role::Keypad; }
  std::optional<std::string> web_admin_password() override { return password; }
  Json web_overview() override { return Json{{"role", "keypad"}}; }
  Json web_stored_document() override { return stored; }
  const ScanReport& web_scan_report() override { return report; }
  ScanRequest web_request_scan() override {
    ++scans;
    return scan_answer;
  }
  SaveOutcome web_save(const NodeConfig& config) override {
    saved.push_back(config);
    return outcome;
  }
  void web_restart() override { ++restarts; }
  std::optional<std::string> web_locked() override { return locked; }

  std::optional<std::string> password = "correct horse battery";
  Json stored = example("keypad");
  ScanReport report;
  ScanRequest scan_answer = ScanRequest::Started;
  SaveOutcome outcome{true, ""};
  std::optional<std::string> locked;
  std::vector<NodeConfig> saved;
  int scans = 0;
  int restarts = 0;
};

std::string header(const HttpResponse& response, const std::string& name) {
  for (const auto& [key, value] : response.headers) {
    if (key == name) {
      return value;
    }
  }
  return "";
}

Json body_of(const HttpResponse& response) {
  return parse_json(response.content(), JsonLimits{65536, 16}).value;
}

struct Fixture {
  // A browser: keeps the cookie and the token the page got.
  HttpResponse get(const std::string& path) {
    HttpRequest request;
    request.path = path;
    request.host = "192.168.1.1";
    request.cookie = cookie;
    return remember(app.handle(request, now));
  }
  HttpRequest post_request(const std::string& path, const Json& body) const {
    HttpRequest request;
    request.method = Method::Post;
    request.path = path;
    request.host = "192.168.1.1";
    request.origin = "http://192.168.1.1";
    request.cookie = cookie;
    request.csrf_token = token;
    request.content_type = "application/json";
    request.body = to_compact_json(body);
    return request;
  }
  HttpResponse send(const HttpRequest& request) { return remember(app.handle(request, now)); }
  HttpResponse post(const std::string& path, const Json& body = Json::object()) {
    return send(post_request(path, body));
  }
  int login(const std::string& password = "correct horse battery") {
    return post("/api/login", Json{{"password", password}}).status;
  }
  HttpResponse remember(HttpResponse response) {
    const std::string set = header(response, "Set-Cookie");
    if (!set.empty()) {
      cookie = set.substr(0, set.find(';'));
      token = *json_string(body_of(response)["token"]);
    }
    return response;
  }

  FakeBackend backend;
  CountingRandom random;
  WebApp app{backend, random};
  std::uint64_t now = 1000;
  std::string cookie;
  std::string token;
};

TEST(WebApp, ServesThePageWithoutLoginAndWithAStrictPolicy) {
  Fixture f;
  const HttpResponse html = f.get("/");
  EXPECT_EQ(html.status, 200);
  EXPECT_EQ(html.content_type, "text/html; charset=utf-8");
  EXPECT_EQ(html.content(), web_page_html());
  const std::string policy = header(html, "Content-Security-Policy");
  EXPECT_NE(policy.find("default-src 'none'"), std::string::npos);
  EXPECT_EQ(policy.find("unsafe"), std::string::npos);
  EXPECT_NE(policy.find("frame-ancestors 'none'"), std::string::npos);
  EXPECT_EQ(f.get("/app.js").content(), web_page_js());
  EXPECT_EQ(f.get("/app.css").content(), web_page_css());
  for (const char* path : {"/", "/app.js", "/app.css", "/api/session", "/nothing"}) {
    const HttpResponse response = f.get(path);
    EXPECT_EQ(header(response, "X-Content-Type-Options"), "nosniff") << path;
    EXPECT_EQ(header(response, "Cache-Control"), "no-store") << path;
  }
  EXPECT_FALSE(static_page_response(Method::Get, "/api/session"));
  EXPECT_EQ(static_page_response(Method::Post, "/")->status, 405);
}

TEST(WebApp, ThePageUsesOnlyThisNodeAndNeverInsertsMarkup) {
  for (const std::string_view text : {web_page_html(), web_page_css(), web_page_js()}) {
    for (const char* address : {"https://", "src=\"//", "href=\"//", "@import", "url(//"}) {
      EXPECT_EQ(text.find(address), std::string_view::npos) << address;
    }
  }
  for (const char* unsafe : {"innerHTML", "outerHTML", "insertAdjacentHTML", "document.write",
                             "eval(", "new Function", "localStorage", "sessionStorage"}) {
    EXPECT_EQ(web_page_js().find(unsafe), std::string_view::npos) << unsafe;
  }
  EXPECT_EQ(web_page_html().find("<script>"), std::string_view::npos);
  for (const char* tab : {"Overview", "Wi-Fi Scan", "Configuration"}) {
    EXPECT_NE(web_page_html().find(tab), std::string_view::npos) << tab;
  }
}

TEST(WebApp, ThereIsNoRouteToOpenTheGate) {
  Fixture f;
  ASSERT_EQ(f.login(), 200);
  for (const char* path : {"/api/open", "/api/gate", "/api/transmit", "/open", "/api/key",
                           "/api/test", "/api/", "/api/config/", "/api/overview/x"}) {
    EXPECT_EQ(f.get(path).status, 404) << path;
    EXPECT_EQ(f.post(path).status, 404) << path;
  }
  EXPECT_EQ(f.get("/api/restart").status, 405);
  EXPECT_EQ(f.get("/api/login").status, 405);
  EXPECT_EQ(f.post("/api/overview").status, 405);
  HttpRequest other = f.post_request("/api/config", Json::object());
  other.method = Method::Other;
  EXPECT_EQ(f.send(other).status, 405);
}

TEST(WebApp, EverythingNeedsALogin) {
  Fixture f;
  EXPECT_EQ(body_of(f.get("/api/session")),
            (Json{{"role", "keypad"}, {"password_set", true}, {"logged_in", false}}));
  for (const char* path : {"/api/overview", "/api/scan", "/api/config"}) {
    EXPECT_EQ(f.get(path).status, 401) << path;
  }
  for (const char* path : {"/api/logout", "/api/scan", "/api/config", "/api/config/check",
                           "/api/restart"}) {
    EXPECT_EQ(f.post(path).status, 401) << path;
  }
  EXPECT_EQ(f.backend.scans + f.backend.restarts, 0);

  const HttpResponse response =
      f.post("/api/login", Json{{"password", "correct horse battery"}});
  ASSERT_EQ(response.status, 200);
  const std::string set = header(response, "Set-Cookie");
  EXPECT_NE(set.find("; HttpOnly"), std::string::npos);
  EXPECT_NE(set.find("; SameSite=Strict"), std::string::npos);
  for (const char* path : {"/api/overview", "/api/scan", "/api/config"}) {
    EXPECT_EQ(f.get(path).status, 200) << path;
  }
  EXPECT_EQ(body_of(f.get("/api/session"))["token"], Json(f.token));
  // The cookie among others, as browsers send it; a similar name is no match.
  const std::string cookie = f.cookie;
  f.cookie = "theme=dark; " + cookie + "; x=1";
  EXPECT_EQ(f.get("/api/overview").status, 200);
  f.cookie = "x" + cookie;
  EXPECT_EQ(f.get("/api/overview").status, 401);
  f.cookie = cookie;
  EXPECT_EQ(f.post("/api/logout").status, 200);
  EXPECT_EQ(f.get("/api/overview").status, 401);
}

TEST(WebApp, AWriteNeedsTokenOriginAndJson) {
  Fixture f;
  ASSERT_EQ(f.login(), 200);
  const HttpRequest good = f.post_request("/api/restart", Json::object());
  const auto status = [&](void (*change)(HttpRequest&)) {
    HttpRequest request = good;
    change(request);
    return f.send(request).status;
  };
  EXPECT_EQ(status([](HttpRequest& r) { r.csrf_token.clear(); }), 403);
  EXPECT_EQ(status([](HttpRequest& r) { r.csrf_token.back() ^= 1; }), 403);
  EXPECT_EQ(status([](HttpRequest& r) { r.origin = "http://evil.example"; }), 403);
  EXPECT_EQ(status([](HttpRequest& r) { r.origin = "null"; }), 403);
  EXPECT_EQ(status([](HttpRequest& r) { r.content_type = "text/plain"; }), 415);
  EXPECT_EQ(status([](HttpRequest& r) { r.content_type.clear(); }), 415);
  EXPECT_EQ(status([](HttpRequest& r) { r.content_type = "application/jsonx"; }), 415);
  EXPECT_EQ(status([](HttpRequest& r) { r.body.assign(kMaxHttpBodyBytes + 1, ' '); }), 413);
  EXPECT_EQ(f.backend.restarts, 0);
  EXPECT_EQ(status([](HttpRequest& r) { r.content_type = "application/json; charset=utf-8"; }),
            202);
  EXPECT_EQ(status([](HttpRequest& r) { r.origin.clear(); }), 202);  // e.g. curl
  EXPECT_EQ(f.backend.restarts, 2);
}

TEST(WebApp, FailedLoginsArePausedAndRevealNothing) {
  Fixture f;
  for (const char* wrong : {"", "correct horse batter", "correct horse battery ",
                            "Correct horse battery", "x"}) {
    EXPECT_EQ(f.login(wrong), 401) << wrong;
  }
  EXPECT_EQ(f.login(), 429) << "the right password waits too";
  f.now += 29999;
  EXPECT_EQ(f.login(), 429);
  f.now += 1;
  EXPECT_EQ(f.login("x"), 401);
  EXPECT_EQ(f.login(), 200);
  EXPECT_EQ(f.app.failed_logins(), 6u);
  EXPECT_EQ(f.post("/api/login").status, 400);
  HttpRequest garbage = f.post_request("/api/login", Json::object());
  garbage.body = "{\"password\":";
  EXPECT_EQ(f.send(garbage).status, 400);
  HttpRequest foreign = f.post_request("/api/login", Json{{"password", "correct horse battery"}});
  foreign.origin = "http://evil.example";
  EXPECT_EQ(f.send(foreign).status, 403);
}

TEST(WebApp, SessionsEndAfterHalfAnHourAndFourAreEnough) {
  Fixture f;
  ASSERT_EQ(f.login(), 200);
  const std::string first = f.cookie;
  f.now += 29 * 60 * 1000;
  EXPECT_EQ(f.get("/api/overview").status, 200);
  f.now += 30 * 60 * 1000;
  EXPECT_EQ(f.get("/api/overview").status, 401);

  std::set<std::string> cookies;
  for (int i = 0; i < 5; ++i) {
    f.now += 1000;
    ASSERT_EQ(f.login(), 200);
    cookies.insert(f.cookie);
  }
  EXPECT_EQ(cookies.size(), 5u);
  int valid = 0;
  for (const std::string& cookie : cookies) {
    f.cookie = cookie;
    valid += f.get("/api/overview").status == 200 ? 1 : 0;
  }
  EXPECT_EQ(valid, 4) << "the one unused for longest made room";
}

TEST(WebApp, FirstSetupNeedsNoPasswordButTheToken) {
  Fixture f;
  f.backend.password.reset();
  f.backend.stored = Json::object();
  EXPECT_EQ(f.login(), 409);
  EXPECT_EQ(f.get("/api/config").status, 401);
  const HttpResponse session = f.get("/api/session");
  EXPECT_EQ(body_of(session)["password_set"], Json(false));
  EXPECT_EQ(body_of(session)["logged_in"], Json(true));
  EXPECT_EQ(f.get("/api/config").status, 200);
  const std::string token = f.token;
  EXPECT_TRUE(header(f.get("/api/session"), "Set-Cookie").empty()) << "the same session again";
  f.token.clear();
  EXPECT_EQ(f.post("/api/scan").status, 403);
  f.token = token;
  EXPECT_EQ(f.post("/api/scan").status, 202);
}

TEST(WebApp, ReportsScans) {
  Fixture f;
  ASSERT_EQ(f.login(), 200);
  EXPECT_EQ(body_of(f.get("/api/scan")), (Json{{"state", "never"}, {"networks", Json::array()}}));
  EXPECT_EQ(f.post("/api/scan").status, 202);
  f.backend.report.state = ScanReport::State::Done;
  f.backend.report.finished_ms = f.now;
  f.backend.report.aps = {
      ScannedAp{"<img src=x>", bssid(1), -40, 6, WifiSecurity::Wpa2},
      ScannedAp{"", bssid(2), -50, 11, WifiSecurity::Wpa3},
      ScannedAp{"Open", bssid(3), -60, 1, WifiSecurity::Open}};
  f.now += 5000;
  const HttpResponse response = f.get("/api/scan");
  EXPECT_EQ(response.content_type, "application/json");
  const Json body = body_of(response);
  EXPECT_EQ(body["age_ms"], Json(5000));
  ASSERT_EQ(body["networks"].size(), 3u);
  EXPECT_EQ(body["networks"][0],
            (Json{{"ssid", "<img src=x>"}, {"bssid", bssid_text(bssid(1))}, {"rssi_dbm", -40},
                  {"channel", 6}, {"security", "WPA2"}, {"usable", true}}));
  EXPECT_EQ(body["networks"][1]["usable"], Json(false)) << "hidden";
  EXPECT_EQ(body["networks"][2]["usable"], Json(false)) << "open";
  f.backend.scan_answer = ScanRequest::Busy;
  EXPECT_EQ(f.post("/api/scan").status, 409);
}

TEST(WebApp, ChecksAndSavesAConfiguration) {
  Fixture f;
  ASSERT_EQ(f.login(), 200);
  Json submitted = f.backend.stored;
  for (const char* secret : {"mqtt_password", "ota_password", "web_admin_password",
                             "setup_ap_password"}) {
    submitted[secret] = nullptr;
  }
  submitted["wifi_candidates"][0]["password"] = nullptr;
  submitted["mdns_name"] = "north-keypad";
  const Json wrapped{{"config", submitted}};

  HttpResponse response = f.post("/api/config/check", wrapped);
  EXPECT_EQ(response.status, 200);
  EXPECT_EQ(body_of(response)["url"], Json("http://north-keypad.local/"));
  EXPECT_TRUE(f.backend.saved.empty());

  response = f.post("/api/config", wrapped);
  EXPECT_EQ(response.status, 200);
  EXPECT_EQ(body_of(response)["saved"], Json(true));
  ASSERT_EQ(f.backend.saved.size(), 1u);
  EXPECT_EQ(f.backend.saved[0].esp32->mdns_name, "north-keypad");
  EXPECT_EQ(f.backend.saved[0].mqtt_password, *json_string(f.backend.stored["mqtt_password"]));
  EXPECT_EQ(f.backend.saved[0].esp32->wifi_candidates[0].password,
            *json_string(f.backend.stored["wifi_candidates"][0]["password"]));

  f.backend.outcome = SaveOutcome{false, "Flash failed."};
  response = f.post("/api/config", wrapped);
  EXPECT_EQ(response.status, 500);
  EXPECT_EQ(body_of(response)["message"], Json("Flash failed."));
}

TEST(WebApp, NamesEveryInvalidSettingAndSavesNothing) {
  Fixture f;
  ASSERT_EQ(f.login(), 200);
  Json submitted = f.backend.stored;
  submitted["mqtt_brokers"] = Json::array({Json{{"host", "broker.local"}, {"port", 0}}});
  submitted["ota_password"] = "short-TELL";
  submitted["surprise"] = 1;
  const HttpResponse response = f.post("/api/config", Json{{"config", submitted}});
  EXPECT_EQ(response.status, 422);
  std::set<std::string> fields;
  const Json body = body_of(response);
  for (const Json& issue : body["issues"]) {
    fields.insert(*json_string(issue["field"]));
  }
  EXPECT_EQ(fields, (std::set<std::string>{"mqtt_brokers[0].host", "mqtt_brokers[0].port",
                                           "ota_password", "surprise"}));
  EXPECT_EQ(response.body.find("TELL"), std::string::npos) << "no value, least of all a secret";
  EXPECT_EQ(f.post("/api/config", Json::object()).status, 400);
  EXPECT_EQ(f.post("/api/config", Json{{"config", 1}}).status, 400);
  HttpRequest deep = f.post_request("/api/config", Json::object());
  deep.body = std::string(4000, '[');
  EXPECT_EQ(f.send(deep).status, 400);
  EXPECT_TRUE(f.backend.saved.empty());
}

TEST(WebApp, NoResponseContainsASecret) {
  Fixture f;
  f.backend.stored["mqtt_password"] = "SECRET-1";
  f.backend.stored["web_admin_password"] = "SECRET-2-long";
  f.backend.stored["ota_password"] = "SECRET-3-long";
  f.backend.stored["setup_ap_password"] = "SECRET-4";
  f.backend.stored["wifi_candidates"][0]["password"] = "SECRET-5";
  f.backend.password = "SECRET-2-long";
  std::string all;
  const auto collect = [&](const HttpResponse& response) {
    all += response.body;
    for (const auto& [name, value] : response.headers) {
      all += value;
    }
  };
  collect(f.post("/api/login", Json{{"password", "SECRET-wrong"}}));
  collect(f.post("/api/login", Json{{"password", "SECRET-2-long"}}));
  for (const char* path : {"/api/session", "/api/overview", "/api/scan", "/api/config"}) {
    collect(f.get(path));
  }
  Json submitted = f.backend.stored;
  collect(f.post("/api/config/check", Json{{"config", submitted}}));
  submitted["area"] = "not allowed/";
  collect(f.post("/api/config", Json{{"config", submitted}}));
  submitted = f.backend.stored;
  collect(f.post("/api/config", Json{{"config", submitted}}));
  EXPECT_EQ(all.find("SECRET"), std::string::npos) << all;
}

TEST(WebApp, LockedDuringAnUpdate) {
  Fixture f;
  ASSERT_EQ(f.login(), 200);
  f.backend.locked = "A firmware update is being installed.";
  for (const char* path : {"/api/scan", "/api/config", "/api/restart"}) {
    EXPECT_EQ(f.post(path).status, 409) << path;
  }
  EXPECT_EQ(f.backend.scans + f.backend.restarts, 0);
  EXPECT_TRUE(f.backend.saved.empty());
  EXPECT_EQ(f.get("/api/overview").status, 200);
}

TEST(WebApp, WatchingTheOverviewIsNoActivity) {
  Fixture f;
  EXPECT_FALSE(f.app.admin_active(f.now));
  ASSERT_EQ(f.login(), 200);
  EXPECT_TRUE(f.app.admin_active(f.now));
  for (int i = 0; i < 12; ++i) {
    f.now += 10000;
    f.get("/api/overview");
    f.get("/api/scan");
  }
  EXPECT_FALSE(f.app.admin_active(f.now));
  f.get("/api/config");
  EXPECT_TRUE(f.app.admin_active(f.now));
  f.post("/api/logout");
  EXPECT_FALSE(f.app.admin_active(f.now));
}

TEST(WebApp, ComparesWithoutEarlyExitCorrectly) {
  EXPECT_TRUE(constant_time_equal("", ""));
  EXPECT_TRUE(constant_time_equal("abc", "abc"));
  EXPECT_FALSE(constant_time_equal("abc", "abd"));
  EXPECT_FALSE(constant_time_equal("abc", ""));
  EXPECT_FALSE(constant_time_equal("", "abc"));
  EXPECT_FALSE(constant_time_equal("abab", "ab")) << "a repeated password is another one";
}

}  // namespace
