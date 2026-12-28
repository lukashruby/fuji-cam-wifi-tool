#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <stdexcept>
#include <string>
#include <utility>

#include "bytes.hpp"

namespace fcwt {

inline constexpr std::uint16_t control_server_port = 55740;
inline constexpr std::uint16_t async_response_server_port = 55741;
inline constexpr std::uint16_t jpg_stream_server_port = 55742;

#ifdef _WIN32
using native_socket = std::uintptr_t;
#else
using native_socket = int;
#endif
inline constexpr native_socket invalid_socket = static_cast<native_socket>(-1);

// The connection could not be established or was lost.
struct connection_error : std::runtime_error {
  using std::runtime_error::runtime_error;
};

// The camera did not answer in time.
struct timeout_error : connection_error {
  using connection_error::connection_error;
};

// Returns true when a blocking operation should be given up.
using interrupt_check = std::function<bool()>;

// Owning TCP socket that speaks the camera's length prefixed framing.
class tcp_socket {
 public:
  tcp_socket() = default;
  explicit tcp_socket(native_socket fd) : fd_(fd) {}
  ~tcp_socket() { close(); }
  tcp_socket(tcp_socket&& other) noexcept;
  tcp_socket& operator=(tcp_socket&& other) noexcept;

  bool is_open() const { return fd_ != invalid_socket; }
  void close() noexcept;
  // Longest time without any received data, 0 waits forever.
  void set_timeout(std::chrono::milliseconds timeout) { timeout_ = timeout; }
  std::chrono::milliseconds timeout() const { return timeout_; }
  // Checked several times per second while waiting for data.
  void set_interrupt(interrupt_check check) { interrupt_ = std::move(check); }
  // Turn the raw TX/RX dump off, e.g. for video.
  void set_raw_log(bool enabled) { raw_log_ = enabled; }
  bool raw_log() const { return raw_log_; }

  // Returns false if nothing arrives in time.
  bool wait_readable(std::chrono::milliseconds timeout) const;

  // All of these throw connection_error when the connection is gone.
  void send_message(byte_view payload);
  byte_buffer receive_message();
  void receive_message(byte_buffer& payload);  // reuses the buffer

 private:
  void send_all(byte_view data);
  void receive_all(std::span<std::uint8_t> data);
  void log_raw(char const* direction, byte_view data) const;

  native_socket fd_ = invalid_socket;
  bool raw_log_ = true;
  std::chrono::milliseconds timeout_{0};
  interrupt_check interrupt_;
};

// 192.168.0.1 unless overridden by FCWT_CAMERA_IP (port forwarding, testing)
std::string camera_address();

// Throws connection_error on failure. The socket keeps using the check.
tcp_socket connect_to_camera(std::uint16_t port, interrupt_check interrupt = {});

}  // namespace fcwt
