#include "comm.hpp"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <format>
#include <optional>
#include <system_error>
#include <utility>

#ifdef _WIN32
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include "log.hpp"

namespace fcwt {

namespace {

constexpr std::chrono::milliseconds connect_timeout{5000};
constexpr std::chrono::milliseconds interrupt_interval{100};
constexpr std::size_t max_message_size = 64 * 1024 * 1024;
constexpr std::size_t max_logged_bytes = 256;

#ifdef _WIN32

int last_error() { return WSAGetLastError(); }
constexpr int interrupted = WSAEINTR;

void init_socket_api() {
  struct winsock {
    winsock() {
      WSADATA data;
      if (int const error = WSAStartup(MAKEWORD(2, 2), &data); error != 0)
        throw connection_error(std::format("WSAStartup failed ({})", error));
    }
    ~winsock() { WSACleanup(); }
  };
  static winsock const instance;
}

void close_native(native_socket fd) { closesocket(fd); }

void set_nonblocking(native_socket fd, bool enabled) {
  u_long arg = enabled ? 1 : 0;
  ioctlsocket(fd, FIONBIO, &arg);
}

int poll_native(pollfd* fds, int timeout) { return WSAPoll(fds, 1, timeout); }

#else

int last_error() { return errno; }
constexpr int interrupted = EINTR;

void init_socket_api() {}

void close_native(native_socket fd) { ::close(fd); }

void set_nonblocking(native_socket fd, bool enabled) {
  int const flags = fcntl(fd, F_GETFL);
  fcntl(fd, F_SETFL, enabled ? flags | O_NONBLOCK : flags & ~O_NONBLOCK);
}

int poll_native(pollfd* fds, int timeout) { return ::poll(fds, 1, timeout); }

#endif

#ifdef MSG_NOSIGNAL
constexpr int send_flags = MSG_NOSIGNAL;
#else
constexpr int send_flags = 0;
#endif

std::string describe(int error) {
  return std::format("{} ({})", std::system_category().message(error), error);
}

// Waits in short slices so that an interrupt is noticed. No timeout waits forever.
bool wait_for(native_socket fd, short events, std::optional<std::chrono::milliseconds> timeout,
              interrupt_check const& interrupt) {
  using clock = std::chrono::steady_clock;
  auto const start = clock::now();
  while (true) {
    if (interrupt && interrupt()) throw connection_error("interrupted");
    auto slice = interrupt_interval;
    if (timeout) {
      auto const elapsed =
          std::chrono::duration_cast<std::chrono::milliseconds>(clock::now() - start);
      slice = std::clamp(*timeout - elapsed, std::chrono::milliseconds(0), slice);
    }
    pollfd waiting = {};
    waiting.fd = fd;
    waiting.events = events;
    int const ready = poll_native(&waiting, static_cast<int>(slice.count()));
    if (ready > 0) return true;
    if (ready < 0 && last_error() != interrupted)
      throw connection_error("waiting for the camera failed: " + describe(last_error()));
    if (timeout && clock::now() - start >= *timeout) return false;
  }
}

void log_local_address(native_socket fd) {
  sockaddr_in local = {};
  socklen_t length = sizeof(local);
  char ip[INET_ADDRSTRLEN] = {};
  if (getsockname(fd, reinterpret_cast<sockaddr*>(&local), &length) == 0 &&
      inet_ntop(AF_INET, &local.sin_addr, ip, sizeof(ip)))
    log(log_level::info, "local address {}:{}", ip, ntohs(local.sin_port));
}

}  // namespace

tcp_socket::tcp_socket(tcp_socket&& other) noexcept
    : fd_(std::exchange(other.fd_, invalid_socket)),
      raw_log_(other.raw_log_),
      timeout_(other.timeout_),
      interrupt_(std::move(other.interrupt_)) {}

tcp_socket& tcp_socket::operator=(tcp_socket&& other) noexcept {
  if (this != &other) {
    close();
    fd_ = std::exchange(other.fd_, invalid_socket);
    raw_log_ = other.raw_log_;
    timeout_ = other.timeout_;
    interrupt_ = std::move(other.interrupt_);
  }
  return *this;
}

void tcp_socket::close() noexcept {
  if (is_open()) close_native(std::exchange(fd_, invalid_socket));
}

bool tcp_socket::wait_readable(std::chrono::milliseconds timeout) const {
  return is_open() && wait_for(fd_, POLLIN, timeout, interrupt_);
}

void tcp_socket::log_raw(char const* direction, byte_view data) const {
  if (!raw_log_ || !log_enabled(log_level::debug2)) return;
  auto const shown = data.first(std::min(data.size(), max_logged_bytes));
  log(log_level::debug2, "{} fd={} {} bytes{} {} |{}|", direction, fd_, data.size(),
      shown.size() < data.size() ? std::format(" (first {})", max_logged_bytes) : "",
      hex_format(shown), ascii_format(shown));
}

void tcp_socket::send_all(byte_view data) {
  if (!is_open()) throw connection_error("not connected");
  log_raw("TX", data);
  while (!data.empty()) {
    auto const sent = ::send(fd_, reinterpret_cast<char const*>(data.data()),
#ifdef _WIN32
                             static_cast<int>(data.size()),
#else
                             data.size(),
#endif
                             send_flags);
    if (sent < 0) {
      int const error = last_error();
      if (error == interrupted) continue;
      throw connection_error("failed to send data: " + describe(error));
    }
    data = data.subspan(static_cast<std::size_t>(sent));
  }
}

void tcp_socket::receive_all(std::span<std::uint8_t> data) {
  if (!is_open()) throw connection_error("not connected");
  if (raw_log_) log(log_level::debug2, "RX fd={} waiting for {} bytes", fd_, data.size());
  auto const timeout = timeout_.count() > 0 ? std::optional(timeout_) : std::nullopt;
  while (!data.empty()) {
    if (!wait_for(fd_, POLLIN, timeout, interrupt_))
      throw timeout_error("the camera does not answer");
    auto const received = ::recv(fd_, reinterpret_cast<char*>(data.data()),
#ifdef _WIN32
                                 static_cast<int>(data.size()),
#else
                                 data.size(),
#endif
                                 0);
    if (received < 0) {
      int const error = last_error();
      if (error == interrupted) continue;
      throw connection_error("failed to read data: " + describe(error));
    }
    if (received == 0) throw connection_error("the camera closed the connection");
    log_raw("RX", data.first(static_cast<std::size_t>(received)));
    data = data.subspan(static_cast<std::size_t>(received));
  }
}

void tcp_socket::send_message(byte_view payload) {
  byte_buffer frame;
  frame.reserve(sizeof(std::uint32_t) + payload.size());
  append_le(frame, static_cast<std::uint32_t>(sizeof(std::uint32_t) + payload.size()));
  frame.insert(frame.end(), payload.begin(), payload.end());
  send_all(frame);
}

void tcp_socket::receive_message(byte_buffer& payload) {
  std::uint8_t prefix[4] = {};
  receive_all(prefix);
  std::size_t const size = byte_reader(prefix).u32();
  if (size < sizeof(prefix) || size > max_message_size)
    throw protocol_error(std::format("invalid message size {}", size));
  payload.resize(size - sizeof(prefix));
  receive_all(payload);
}

byte_buffer tcp_socket::receive_message() {
  byte_buffer payload;
  receive_message(payload);
  return payload;
}

std::string camera_address() {
  char const* const address = std::getenv("FCWT_CAMERA_IP");
  return address && *address ? address : "192.168.0.1";
}

tcp_socket connect_to_camera(std::uint16_t port, interrupt_check interrupt) {
  init_socket_api();

  auto const address = camera_address();
  sockaddr_in target = {};
  target.sin_family = AF_INET;
  target.sin_port = htons(port);
  if (inet_pton(AF_INET, address.c_str(), &target.sin_addr) != 1)
    throw connection_error(std::format("'{}' is not an IPv4 address", address));

  native_socket const fd = ::socket(AF_INET, SOCK_STREAM, 0);
  if (fd == invalid_socket)
    throw connection_error("failed to create socket: " + describe(last_error()));
  tcp_socket result(fd);

#ifdef SO_NOSIGPIPE
  int const on = 1;
  setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof(on));
#endif

  log(log_level::info, "connecting to {}:{}", address, port);
  set_nonblocking(fd, true);  // for the timeout
  ::connect(fd, reinterpret_cast<sockaddr const*>(&target), sizeof(target));

  if (!wait_for(fd, POLLOUT, connect_timeout, interrupt))
    throw timeout_error(std::format("connecting to {}:{} timed out", address, port));

  int error = 0;
  socklen_t length = sizeof(error);
  getsockopt(fd, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&error), &length);
  if (error != 0)
    throw connection_error(
        std::format("connecting to {}:{} failed: {}", address, port, describe(error)));

  set_nonblocking(fd, false);
  log(log_level::info, "Connection established {}:{} ({})", address, port, fd);
  log_local_address(fd);
  result.set_interrupt(std::move(interrupt));
  return result;
}

}  // namespace fcwt
