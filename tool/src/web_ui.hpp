#pragma once

#include <cstdint>
#include <filesystem>
#include <string>

#include "engine.hpp"
#include "http_server.hpp"
#include "live.hpp"

namespace fcwt {

inline constexpr std::uint16_t default_http_port = 8899;

// Web page to control the camera, and the interface for other programs. It is
// only available on this computer. Commands need a token that changes with
// every start, so that other web pages cannot send any.
class web_ui {
 public:
  web_ui(engine& cam, live_view& live, std::uint16_t port);
  ~web_ui();

  std::string url() const;

 private:
  http_response handle(http_request const& request, std::stop_token stop);
  bool is_allowed(http_request const& request) const;
  std::string status_json() const;

  engine& cam_;
  live_view& live_;
  std::uint16_t const port_;
  std::string const token_;
  std::filesystem::path const token_file_;
  http_server server_;  // last, so that it is stopped first
};

// Sends a command to the web interface of a running instance, prints the
// result and returns the exit code.
int send_command(std::uint16_t port, std::string const& line);

}  // namespace fcwt
