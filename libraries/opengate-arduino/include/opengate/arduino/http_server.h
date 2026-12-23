// The web interface's HTTP server on port 80 (ESP-IDF's esp_http_server).
//
// It runs in its own task, so a slow or stuck browser never delays the node's
// main loop. The page's constant files are answered right there. Every other
// request is handed to the main loop, which owns all of the node's state:
// poll() answers one that waits.
#ifndef OPENGATE_ARDUINO_HTTP_SERVER_H
#define OPENGATE_ARDUINO_HTTP_SERVER_H

#include <esp_http_server.h>

#include <functional>
#include <memory>
#include <mutex>

#include "opengate/web_app.h"

namespace opengate::arduino {

class HttpServer {
 public:
  HttpServer() = default;
  HttpServer(const HttpServer&) = delete;
  HttpServer& operator=(const HttpServer&) = delete;

  // Once the network stack is up. It listens on every interface and keeps
  // listening while Wi-Fi changes. False when it could not start; call again.
  bool start();
  bool running() const { return server_ != nullptr; }

  // From the main loop.
  void poll(const std::function<HttpResponse(const HttpRequest&)>& answer);

 private:
  struct Exchange;

  static esp_err_t on_request(httpd_req_t* request);
  esp_err_t handle(httpd_req_t* request);

  httpd_handle_t server_ = nullptr;
  std::mutex mutex_;
  std::shared_ptr<Exchange> waiting_;  // the server handles one request at a time
};

}  // namespace opengate::arduino

#endif  // OPENGATE_ARDUINO_HTTP_SERVER_H
