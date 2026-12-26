#include "live.hpp"

#include "comm.hpp"
#include "log.hpp"

#if FCWT_USE_BSD_SOCKETS
#include <arpa/inet.h>
#include <errno.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>

#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace fcwt {

namespace {

struct live_state {
  std::mutex mutex;
  std::condition_variable changed;
  std::vector<uint8_t> jpeg;
  uint64_t frame = 0;
  bool running = true;
};

char const page[] =
    "<!doctype html><meta charset=utf-8><title>Fuji live view</title>"
    "<style>body{margin:0;background:#111;height:100vh}"
    "img{width:100%;height:100%;object-fit:contain}</style>"
    "<img src=/stream alt=''>";

bool send_all(int fd, void const* data, size_t size) {
  char const* p = static_cast<char const*>(data);
  while (size > 0) {
    ssize_t const n = ::write(fd, p, size);
    if (n < 0 && errno == EINTR) continue;
    if (n <= 0) return false;
    p += n;
    size -= n;
  }
  return true;
}

void send_frames(int fd, live_state& state) {
  std::string const head =
      "HTTP/1.0 200 OK\r\nCache-Control: no-store\r\n"
      "Content-Type: multipart/x-mixed-replace; boundary=frame\r\n\r\n";
  if (!send_all(fd, head.data(), head.size())) return;

  uint64_t seen = 0;
  std::vector<uint8_t> jpeg;
  for (;;) {
    {
      std::unique_lock<std::mutex> lock(state.mutex);
      state.changed.wait(lock, [&] { return !state.running || state.frame != seen; });
      if (!state.running) return;
      seen = state.frame;
      jpeg = state.jpeg;
    }
    std::string const part = string_format(
        "--frame\r\nContent-Type: image/jpeg\r\nContent-Length: %zu\r\n\r\n", jpeg.size());
    if (!send_all(fd, part.data(), part.size()) ||
        !send_all(fd, jpeg.data(), jpeg.size()) || !send_all(fd, "\r\n", 2))
      return;
  }
}

void serve_client(int fd, std::shared_ptr<live_state> state) {
  timeval tv = {};
  tv.tv_sec = 5;
  setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
  setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

  char request[2048];
  ssize_t const n = ::read(fd, request, sizeof(request) - 1);
  if (n > 0) {
    request[n] = 0;
    if (strncmp(request, "GET /stream ", 12) == 0) {
      send_frames(fd, *state);
    } else if (strncmp(request, "GET / ", 6) == 0) {
      std::string const res =
          std::string("HTTP/1.0 200 OK\r\nContent-Type: text/html\r\n\r\n") + page;
      send_all(fd, res.data(), res.size());
    } else {
      std::string const res = "HTTP/1.0 404 Not Found\r\n\r\n";
      send_all(fd, res.data(), res.size());
    }
  }
  ::close(fd);
}

void serve(int listener, std::shared_ptr<live_state> state) {
  for (;;) {
    {
      std::lock_guard<std::mutex> lock(state->mutex);
      if (!state->running) break;
    }
    fd_set fds;
    FD_ZERO(&fds);
    FD_SET(listener, &fds);
    timeval tv = {};
    tv.tv_usec = 200000;
    if (select(listener + 1, &fds, nullptr, nullptr, &tv) != 1) continue;
    int const fd = accept(listener, nullptr, nullptr);
    if (fd >= 0) std::thread(serve_client, fd, state).detach();
  }
  ::close(listener);
}

int listen_local() {
  int const fd = socket(AF_INET, SOCK_STREAM, 0);
  if (fd < 0) return -1;
  int const on = 1;
  setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
  sockaddr_in sa = {};
  sa.sin_family = AF_INET;
  sa.sin_port = htons(live_http_port);
  sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  if (bind(fd, reinterpret_cast<sockaddr*>(&sa), sizeof(sa)) != 0 || listen(fd, 8) != 0) {
    log(LOG_ERROR, string_format("live: cannot listen on port %d: %s", live_http_port, strerror(errno)));
    ::close(fd);
    return -1;
  }
  return fd;
}

}  // namespace

void live_view_main(std::atomic<bool>& flag) {
  signal(SIGPIPE, SIG_IGN);  // the browser may close the connection any time

  sock const camera = connect_to_camera(jpg_stream_server_port);
  if (camera <= 0) return;
  int const listener = listen_local();
  if (listener < 0) return;

  auto const state = std::make_shared<live_state>();
  std::thread server(serve, listener, state);

  log(LOG_INFO, string_format("live view: http://127.0.0.1:%d/", live_http_port));
#ifdef __APPLE__
  if (isatty(STDIN_FILENO)) {
    std::string const cmd = string_format("open http://127.0.0.1:%d/", live_http_port);
    if (system(cmd.c_str()) != 0) log(LOG_WARN, "live: could not open the browser");
  }
#endif

  std::vector<uint8_t> buffer(4 * 1024 * 1024);
  size_t const header = 14;  // frame counter etc., the JPEG follows
  bool first = true;
  while (flag) {
    size_t const size = fuji_receive(camera, buffer.data(), buffer.size());
    if (size > buffer.size()) {
      log(LOG_ERROR, string_format("live: frame too big (%zu bytes)", size));
      break;
    }
    bool const valid = size > header + 2 && buffer[header] == 0xff && buffer[header + 1] == 0xd8;
    if (first) {
      log(LOG_INFO, string_format("live: first frame %zu bytes, %s", size,
                                  valid ? "JPEG ok" : "NOT a JPEG"));
      first = false;
      raw_log_enabled = false;  // do not flood the log with every frame
    }
    if (!valid) continue;
    {
      std::lock_guard<std::mutex> lock(state->mutex);
      state->jpeg.assign(buffer.begin() + header, buffer.begin() + size);
      ++state->frame;
    }
    state->changed.notify_all();
  }

  {
    std::lock_guard<std::mutex> lock(state->mutex);
    state->running = false;
  }
  state->changed.notify_all();
  server.join();
}

}  // namespace fcwt

#else

namespace fcwt {
void live_view_main(std::atomic<bool>&) { log(LOG_ERROR, "live is not supported on this platform"); }
}  // namespace fcwt

#endif
