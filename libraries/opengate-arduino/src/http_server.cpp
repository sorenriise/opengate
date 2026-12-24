#include "opengate/arduino/http_server.h"

#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#include <string>
#include <string_view>
#include <utility>

namespace opengate::arduino {

// Shared by the server's task and the main loop, whichever ends last.
struct HttpServer::Exchange {
  Exchange() : answered(xSemaphoreCreateBinary()) {}
  ~Exchange() {
    if (answered != nullptr) {
      vSemaphoreDelete(answered);
    }
  }
  Exchange(const Exchange&) = delete;
  Exchange& operator=(const Exchange&) = delete;

  HttpRequest request;
  HttpResponse response;
  SemaphoreHandle_t answered;
};

namespace {

// A browser that stops in the middle of a request holds up the others for at
// most kBodyTimeoutMs plus two of these.
constexpr std::uint16_t kSocketTimeoutS = 3;
constexpr std::int64_t kBodyTimeoutMs = 5000;
// The main loop answers within milliseconds, except while it writes flash or
// restarts the radio.
constexpr TickType_t kAnswerTimeout = pdMS_TO_TICKS(5000);

const char* status_line(int status) {
  switch (status) {
    case 200:
      return "200 OK";
    case 202:
      return "202 Accepted";
    case 400:
      return "400 Bad Request";
    case 401:
      return "401 Unauthorized";
    case 403:
      return "403 Forbidden";
    case 404:
      return "404 Not Found";
    case 405:
      return "405 Method Not Allowed";
    case 409:
      return "409 Conflict";
    case 413:
      return "413 Content Too Large";
    case 415:
      return "415 Unsupported Media Type";
    case 422:
      return "422 Unprocessable Content";
    case 429:
      return "429 Too Many Requests";
    case 503:
      return "503 Service Unavailable";
    default:
      return "500 Internal Server Error";
  }
}

esp_err_t send(httpd_req_t* request, const HttpResponse& response) {
  httpd_resp_set_status(request, status_line(response.status));
  httpd_resp_set_type(request, response.content_type.c_str());
  for (const auto& [name, value] : response.headers) {
    httpd_resp_set_hdr(request, name.c_str(), value.c_str());
  }
  const std::string_view content = response.content();
  return httpd_resp_send(request, content.data(), static_cast<ssize_t>(content.size()));
}

esp_err_t send_error(httpd_req_t* request, int status, const char* message) {
  HttpResponse response;
  response.status = status;
  response.body = std::string("{\"error\":\"http\",\"message\":\"") + message + "\"}";
  send(request, response);
  return ESP_FAIL;  // closes the connection, whatever is left unread
}

std::string header(httpd_req_t* request, const char* name) {
  std::string value(httpd_req_get_hdr_value_len(request, name), '\0');
  if (!value.empty() &&
      httpd_req_get_hdr_value_str(request, name, value.data(), value.size() + 1) != ESP_OK) {
    value.clear();
  }
  return value;
}

bool read_body(httpd_req_t* request, std::string& body) {
  const std::int64_t end_us = esp_timer_get_time() + kBodyTimeoutMs * 1000;
  body.resize(request->content_len);
  for (std::size_t have = 0; have < body.size();) {
    const int got = httpd_req_recv(request, body.data() + have, body.size() - have);
    if (got <= 0 || esp_timer_get_time() >= end_us) {
      return false;  // closed, or nothing for kSocketTimeoutS, or too slow
    }
    have += static_cast<std::size_t>(got);
  }
  return true;
}

}  // namespace

bool HttpServer::start() {
  if (server_ != nullptr) {
    return true;
  }
  httpd_config_t config = HTTPD_DEFAULT_CONFIG();
  config.stack_size = 6144;
  config.max_open_sockets = 5;
  config.lru_purge_enable = true;  // a new browser replaces a forgotten connection
  config.recv_wait_timeout = kSocketTimeoutS;
  config.send_wait_timeout = kSocketTimeoutS;
  config.uri_match_fn = httpd_uri_match_wildcard;
  if (httpd_start(&server_, &config) != ESP_OK) {
    server_ = nullptr;
    return false;
  }
  for (const httpd_method_t method : {HTTP_GET, HTTP_POST}) {
    httpd_uri_t any{};
    any.uri = "/*";
    any.method = method;
    any.handler = &HttpServer::on_request;
    any.user_ctx = this;
    httpd_register_uri_handler(server_, &any);
  }
  return true;
}

esp_err_t HttpServer::on_request(httpd_req_t* request) {
  return static_cast<HttpServer*>(request->user_ctx)->handle(request);
}

esp_err_t HttpServer::handle(httpd_req_t* request) {
  const auto method =
      request->method == HTTP_POST ? HttpRequest::Method::Post : HttpRequest::Method::Get;
  const std::string_view uri(request->uri);
  const std::string_view path = uri.substr(0, uri.find('?'));
  if (method == HttpRequest::Method::Get) {
    if (const std::optional<HttpResponse> page = static_page_response(method, path)) {
      return send(request, *page);
    }
  }
  if (request->content_len > kMaxHttpBodyBytes) {
    return send_error(request, 413, "The request is too large.");
  }

  const auto exchange = std::make_shared<Exchange>();
  if (exchange->answered == nullptr) {
    return send_error(request, 503, "The device is out of memory.");
  }
  HttpRequest& out = exchange->request;
  out.method = method;
  out.path = path;
  out.host = header(request, "Host");
  out.origin = header(request, "Origin");
  out.cookie = header(request, "Cookie");
  out.content_type = header(request, "Content-Type");
  out.csrf_token = header(request, kCsrfHeader);
  if (!read_body(request, out.body)) {
    return ESP_FAIL;
  }

  {
    const std::lock_guard<std::mutex> lock(mutex_);
    waiting_ = exchange;
  }
  if (xSemaphoreTake(exchange->answered, kAnswerTimeout) != pdTRUE) {
    const std::lock_guard<std::mutex> lock(mutex_);
    waiting_.reset();
    return send_error(request, 503, "The device is busy. Try again.");
  }
  return send(request, exchange->response);
}

void HttpServer::poll(const std::function<HttpResponse(const HttpRequest&)>& answer) {
  std::shared_ptr<Exchange> exchange;
  {
    const std::lock_guard<std::mutex> lock(mutex_);
    exchange = std::exchange(waiting_, nullptr);
  }
  if (exchange) {
    exchange->response = answer(exchange->request);
    xSemaphoreGive(exchange->answered);
  }
}

}  // namespace opengate::arduino
