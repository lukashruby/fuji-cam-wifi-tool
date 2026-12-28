#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>

namespace fcwt {

struct http_request {
  std::string method;
  std::string path;                            // without the query
  std::string query;                           // without the question mark
  std::map<std::string, std::string> headers;  // names in lower case
  std::string body;

  std::string_view header(std::string const& name) const;  // empty if missing
};

struct http_response {
  int status = 200;
  std::string type = "text/plain; charset=utf-8";
  std::string body = {};
  std::map<std::string, std::string> headers = {};
  // Called after the header has been sent instead of sending the body, until
  // it returns false. Appends the next part of the body to its argument.
  std::function<bool(std::string& part)> stream = {};
};

// Small HTTP/1.1 server for this computer only, it listens on 127.0.0.1.
class http_server {
 public:
  using handler = std::function<http_response(http_request const&, std::stop_token)>;

  // Throws std::system_error if the port is not available.
  http_server(std::uint16_t port, handler on_request);
  ~http_server();

 private:
  void accept_clients(std::stop_token stop);
  void serve(std::stop_token stop, int fd) const;

  int listener_;
  handler on_request_;
  std::jthread worker_;
};

}  // namespace fcwt
