#include "http_server.hpp"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <charconv>
#include <csignal>
#include <format>
#include <list>
#include <optional>
#include <system_error>
#include <utility>

#include "log.hpp"

namespace fcwt {

namespace {

constexpr std::size_t max_head = 16 * 1024;
constexpr std::size_t max_body = 64 * 1024;
constexpr std::size_t max_clients = 64;

class descriptor {
 public:
  explicit descriptor(int fd) : fd_(fd) {}
  descriptor(descriptor&& other) noexcept : fd_(std::exchange(other.fd_, -1)) {}
  descriptor& operator=(descriptor&&) = delete;
  ~descriptor() {
    if (fd_ >= 0) ::close(fd_);
  }
  int get() const { return fd_; }

 private:
  int fd_;
};

std::string_view reason(int status) {
  switch (status) {
    case 200: return "OK";
    case 204: return "No Content";
    case 400: return "Bad Request";
    case 403: return "Forbidden";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    case 409: return "Conflict";
    case 413: return "Content Too Large";
    default: return "Error";
  }
}

bool send_all(int fd, std::string_view data) {
  while (!data.empty()) {
    auto const sent = ::write(fd, data.data(), data.size());
    if (sent < 0 && errno == EINTR) continue;
    if (sent <= 0) return false;
    data.remove_prefix(static_cast<std::size_t>(sent));
  }
  return true;
}

std::string lower(std::string_view text) {
  std::string out(text);
  std::ranges::transform(out, out.begin(),
                         [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return out;
}

std::string_view trim(std::string_view text) {
  while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) text.remove_prefix(1);
  while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) text.remove_suffix(1);
  return text;
}

// Parses everything before the empty line.
std::optional<http_request> parse_head(std::string_view head) {
  http_request request;
  bool first = true;
  while (!head.empty()) {
    auto const end = std::min(head.find("\r\n"), head.size());
    auto const line = head.substr(0, end);
    head.remove_prefix(std::min(end + 2, head.size()));
    if (std::exchange(first, false)) {
      auto const space = line.find(' ');
      auto const second = line.rfind(' ');
      if (space == std::string_view::npos || second == space ||
          !line.substr(second + 1).starts_with("HTTP/1."))
        return std::nullopt;
      request.method = line.substr(0, space);
      auto const target = line.substr(space + 1, second - space - 1);
      auto const question = target.find('?');
      request.path = target.substr(0, question);
      if (question != std::string_view::npos) request.query = target.substr(question + 1);
    } else {
      auto const colon = line.find(':');
      if (colon == std::string_view::npos || colon == 0) return std::nullopt;
      auto const added =
          request.headers.emplace(lower(line.substr(0, colon)), trim(line.substr(colon + 1)));
      if (!added.second) return std::nullopt;  // nobody needs repeated headers here
    }
  }
  if (first) return std::nullopt;
  return request;
}

}  // namespace

std::string_view http_request::header(std::string const& name) const {
  auto const it = headers.find(name);
  return it == headers.end() ? std::string_view() : std::string_view(it->second);
}

http_server::http_server(std::uint16_t port, handler on_request)
    : listener_(::socket(AF_INET, SOCK_STREAM, 0)), on_request_(std::move(on_request)) {
  std::signal(SIGPIPE, SIG_IGN);  // clients may close the connection any time

  int const on = 1;
  setsockopt(listener_, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
  sockaddr_in address = {};
  address.sin_family = AF_INET;
  address.sin_port = htons(port);
  address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  if (::bind(listener_, reinterpret_cast<sockaddr const*>(&address), sizeof(address)) != 0 ||
      ::listen(listener_, 16) != 0) {
    int const error = errno;
    ::close(listener_);
    throw std::system_error(error, std::system_category(),
                            std::format("cannot listen on port {}", port));
  }
  worker_ = std::jthread([this](std::stop_token stop) { accept_clients(stop); });
}

http_server::~http_server() {
  worker_ = {};
  ::close(listener_);
}

void http_server::accept_clients(std::stop_token stop) {
  struct client {
    std::atomic<bool> done = false;
    std::jthread thread;
  };
  std::list<client> clients;

  while (!stop.stop_requested()) {
    clients.remove_if([](client const& c) { return c.done.load(); });
    pollfd waiting = {.fd = listener_, .events = POLLIN, .revents = 0};
    if (::poll(&waiting, 1, 200) != 1) continue;
    descriptor connection(::accept(listener_, nullptr, nullptr));
    if (connection.get() < 0 || clients.size() >= max_clients) continue;

    auto& added = clients.emplace_back();
    added.thread = std::jthread(
        [this, &done = added.done, socket = std::move(connection)](std::stop_token client_stop) {
          try {
            serve(client_stop, socket.get());
          } catch (std::exception const& error) {
            log(log_level::error, "HTTP request failed: {}", error.what());
          }
          done = true;
        });
  }
  for (auto& c : clients) c.thread.request_stop();
}

void http_server::serve(std::stop_token stop, int fd) const {
  timeval timeout = {};
  timeout.tv_sec = 5;
  setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));

  std::string received;
  // Returns false if the client is gone or idle for too long.
  auto const receive_more = [&] {
    for (int slice = 0; slice < 150; ++slice) {
      if (stop.stop_requested()) return false;
      pollfd waiting = {.fd = fd, .events = POLLIN, .revents = 0};
      int const ready = ::poll(&waiting, 1, 100);
      if (ready < 0 && errno != EINTR) return false;
      if (ready <= 0) continue;
      char buffer[4096];
      auto const size = ::read(fd, buffer, sizeof(buffer));
      if (size <= 0) return false;
      received.append(buffer, static_cast<std::size_t>(size));
      return true;
    }
    return false;
  };
  auto const respond = [&](http_response const& response, bool keep_alive) {
    auto head = std::format("HTTP/1.1 {} {}\r\nContent-Type: {}\r\nCache-Control: no-store\r\n",
                            response.status, reason(response.status), response.type);
    for (auto const& [name, value] : response.headers)
      head += std::format("{}: {}\r\n", name, value);
    if (!response.stream) head += std::format("Content-Length: {}\r\n", response.body.size());
    head += keep_alive ? "\r\n" : "Connection: close\r\n\r\n";
    return send_all(fd, head) && send_all(fd, response.body);
  };

  while (!stop.stop_requested()) {
    std::size_t end = 0;
    while ((end = received.find("\r\n\r\n")) == std::string::npos) {
      if (received.size() > max_head) {
        respond({.status = 413, .body = "too large\n"}, false);
        return;
      }
      if (!receive_more()) return;
    }

    auto request = parse_head(std::string_view(received).substr(0, end));
    received.erase(0, end + 4);
    if (!request || !request->header("transfer-encoding").empty()) {
      respond({.status = 400, .body = "bad request\n"}, false);
      return;
    }

    std::size_t length = 0;
    if (auto const text = request->header("content-length"); !text.empty()) {
      auto const [last, error] = std::from_chars(text.data(), text.data() + text.size(), length);
      if (error != std::errc() || last != text.data() + text.size() || length > max_body) {
        respond({.status = 413, .body = "too large\n"}, false);
        return;
      }
    }
    while (received.size() < length)
      if (!receive_more()) return;
    request->body = received.substr(0, length);
    received.erase(0, length);

    auto const response = on_request_(*request, stop);
    bool const keep_alive = !response.stream && lower(request->header("connection")) != "close";
    if (!respond(response, keep_alive)) return;
    if (response.stream) {
      std::string part;
      while (!stop.stop_requested() && response.stream(part)) {
        if (!send_all(fd, part)) return;
        part.clear();
      }
    }
    if (!keep_alive) return;
  }
}

}  // namespace fcwt
