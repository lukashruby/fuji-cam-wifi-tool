#include "live.hpp"

#include <format>
#include <fstream>

#include "comm.hpp"
#include "log.hpp"

#ifndef _WIN32
#include <arpa/inet.h>
#include <cerrno>
#include <csignal>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <condition_variable>
#include <cstdlib>
#include <list>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#endif

namespace fcwt {

void for_each_frame(std::stop_token stop, std::function<void(byte_view jpeg)> const& handler) {
  // First 14 bytes like:
  // uint32_t 0
  // uint32_t frame_no (increments one each time a frame is sent)
  // rest are 0s
  constexpr std::size_t header = 14;

  auto camera = connect_to_camera(jpg_stream_server_port);
  std::stop_callback const wake_up(stop, [&camera] { camera.shutdown(); });

  byte_buffer packet;
  bool first = true;
  while (!stop.stop_requested()) {
    try {
      camera.receive_message(packet);
    } catch (connection_error const&) {
      if (stop.stop_requested()) return;
      throw;
    }

    bool const valid =
        packet.size() > header + 2 && packet[header] == 0xff && packet[header + 1] == 0xd8;
    if (first) {
      log(log_level::info, "live: first frame {} bytes, {}", packet.size(),
          valid ? "JPEG ok" : "NOT a JPEG");
      camera.set_raw_log(false);  // do not flood the log with every frame
      first = false;
    }
    if (valid) handler(byte_view(packet).subspan(header));
  }
}

void save_frames(std::stop_token stop, std::filesystem::path const& directory) {
  std::filesystem::create_directories(directory);
  log(log_level::info, "saving frames to {}", directory.string());
  unsigned image = 0;
  for_each_frame(stop, [&](byte_view jpeg) {
    auto const path = directory / std::format("img_{}.jpg", image++);
    std::ofstream file(path, std::ios::binary);
    file.write(reinterpret_cast<char const*>(jpeg.data()),
               static_cast<std::streamsize>(jpeg.size()));
    if (!file.flush()) log(log_level::warn, "failed to write {}", path.string());
  });
}

#ifdef _WIN32

void serve_live_view(std::stop_token) {
  log(log_level::error, "live is not supported on this platform");
}

#else

namespace {

constexpr std::string_view page =
    "HTTP/1.0 200 OK\r\nContent-Type: text/html\r\n\r\n"
    "<!doctype html><meta charset=utf-8><title>Fuji live view</title>"
    "<style>body{margin:0;background:#111;height:100vh}"
    "img{width:100%;height:100%;object-fit:contain}</style>"
    "<img src=/stream alt=''>";

constexpr std::string_view stream_head =
    "HTTP/1.0 200 OK\r\nCache-Control: no-store\r\n"
    "Content-Type: multipart/x-mixed-replace; boundary=frame\r\n\r\n";

class file_descriptor {
 public:
  explicit file_descriptor(int fd) : fd_(fd) {}
  file_descriptor(file_descriptor&& other) noexcept : fd_(std::exchange(other.fd_, -1)) {}
  file_descriptor& operator=(file_descriptor&&) = delete;
  ~file_descriptor() {
    if (fd_ >= 0) ::close(fd_);
  }
  int get() const { return fd_; }

 private:
  int fd_;
};

// Hands the most recent frame over to any number of readers.
class frame_buffer {
 public:
  using frame = std::shared_ptr<byte_buffer const>;

  void publish(byte_view jpeg) {
    auto next = std::make_shared<byte_buffer const>(jpeg.begin(), jpeg.end());
    {
      std::scoped_lock const lock(mutex_);
      latest_ = std::move(next);
    }
    changed_.notify_all();
  }

  // Waits for a frame other than previous, returns null when stopped.
  frame wait(std::stop_token stop, frame const& previous) {
    std::unique_lock lock(mutex_);
    if (!changed_.wait(lock, stop, [&] { return latest_ != previous; })) return nullptr;
    return latest_;
  }

 private:
  std::mutex mutex_;
  std::condition_variable_any changed_;
  frame latest_;
};

bool send_all(int fd, void const* data, std::size_t size) {
  auto const* position = static_cast<char const*>(data);
  while (size > 0) {
    auto const sent = ::write(fd, position, size);
    if (sent < 0 && errno == EINTR) continue;
    if (sent <= 0) return false;
    position += sent;
    size -= static_cast<std::size_t>(sent);
  }
  return true;
}

bool send_all(int fd, std::string_view text) { return send_all(fd, text.data(), text.size()); }

void send_frames(std::stop_token stop, int fd, frame_buffer& frames) {
  if (!send_all(fd, stream_head)) return;
  frame_buffer::frame current;
  while ((current = frames.wait(stop, current))) {
    auto const part = std::format(
        "--frame\r\nContent-Type: image/jpeg\r\nContent-Length: {}\r\n\r\n", current->size());
    if (!send_all(fd, part) || !send_all(fd, current->data(), current->size()) ||
        !send_all(fd, "\r\n"))
      return;
  }
}

void serve_client(std::stop_token stop, int fd, frame_buffer& frames) {
  timeval timeout = {};
  timeout.tv_sec = 5;
  setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
  setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));

  char buffer[2048];
  auto const size = ::read(fd, buffer, sizeof(buffer));
  if (size <= 0) return;
  std::string_view const request(buffer, static_cast<std::size_t>(size));
  if (request.starts_with("GET /stream "))
    send_frames(stop, fd, frames);
  else if (request.starts_with("GET / "))
    send_all(fd, page);
  else
    send_all(fd, "HTTP/1.0 404 Not Found\r\n\r\n");
}

file_descriptor listen_local() {
  file_descriptor listener(::socket(AF_INET, SOCK_STREAM, 0));
  int const on = 1;
  setsockopt(listener.get(), SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
  sockaddr_in address = {};
  address.sin_family = AF_INET;
  address.sin_port = htons(live_http_port);
  address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  if (::bind(listener.get(), reinterpret_cast<sockaddr const*>(&address), sizeof(address)) != 0 ||
      ::listen(listener.get(), 8) != 0)
    throw std::system_error(errno, std::system_category(),
                            std::format("cannot listen on port {}", live_http_port));
  return listener;
}

void accept_clients(std::stop_token stop, file_descriptor const& listener, frame_buffer& frames) {
  struct client {
    std::atomic<bool> done = false;
    std::jthread thread;
  };
  std::list<client> clients;  // stopped and joined on return

  while (!stop.stop_requested()) {
    clients.remove_if([](client const& c) { return c.done.load(); });
    pollfd waiting = {.fd = listener.get(), .events = POLLIN, .revents = 0};
    if (::poll(&waiting, 1, 200) != 1) continue;
    int const fd = ::accept(listener.get(), nullptr, nullptr);
    if (fd < 0) continue;

    auto& added = clients.emplace_back();
    added.thread = std::jthread(
        [&frames, &done = added.done, socket = file_descriptor(fd)](std::stop_token client_stop) {
          serve_client(client_stop, socket.get(), frames);
          done = true;
        });
  }
  for (auto& c : clients) c.thread.request_stop();
}

void open_browser([[maybe_unused]] std::string const& url) {
#ifdef __APPLE__
  if (!isatty(STDIN_FILENO)) return;
  if (std::system(("open " + url).c_str()) != 0) log(log_level::warn, "could not open the browser");
#endif
}

}  // namespace

void serve_live_view(std::stop_token stop) {
  std::signal(SIGPIPE, SIG_IGN);  // the browser may close the connection any time

  frame_buffer frames;
  auto const listener = listen_local();
  std::jthread const server(
      [&](std::stop_token server_stop) { accept_clients(server_stop, listener, frames); });

  bool announced = false;
  for_each_frame(stop, [&](byte_view jpeg) {
    frames.publish(jpeg);
    if (std::exchange(announced, true)) return;
    auto const url = std::format("http://127.0.0.1:{}/", live_http_port);
    log(log_level::info, "live view: {}", url);
    open_browser(url);
  });
}

#endif

}  // namespace fcwt
