#include "web_ui.hpp"

#include <fcntl.h>
#include <sys/stat.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <array>
#include <charconv>
#include <cstdlib>
#include <format>
#include <fstream>
#include <random>
#include <string_view>
#include <utility>

#include "commands.hpp"
#include "log.hpp"

extern char const web_page[];  // generated from web/index.html

namespace fcwt {

namespace {

using namespace std::chrono_literals;

constexpr std::string_view token_placeholder = "{{TOKEN}}";

std::string make_token() {
  std::random_device random;
  std::string token;
  for (int i = 0; i < 8; ++i) token += std::format("{:08x}", static_cast<std::uint32_t>(random()));
  return token;
}

std::filesystem::path token_path(std::uint16_t port) {
  char const* const home = std::getenv("HOME");
  auto const directory =
      home && *home ? std::filesystem::path(home) : std::filesystem::temp_directory_path();
  return directory / std::format(".fuji-cam-wifi-tool-{}", port);
}

void write_token(std::filesystem::path const& path, std::string const& token) {
  std::error_code ignored;
  std::filesystem::remove(path, ignored);
  int const fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL, S_IRUSR | S_IWUSR);
  bool const written = fd >= 0 && ::write(fd, token.data(), token.size()) == std::ssize(token);
  if (fd >= 0) ::close(fd);
  if (!written)
    log(log_level::warn, "cannot write {}, no commands from other programs", path.string());
}

std::string json(std::string_view text) {
  std::string out = "\"";
  for (char const c : text) {
    if (c == '"' || c == '\\')
      out += {'\\', c};
    else if (static_cast<unsigned char>(c) < 0x20)
      out += std::format("\\u{:04x}", static_cast<unsigned>(c));
    else
      out += c;
  }
  return out + "\"";
}

constexpr auto keys = std::to_array<std::pair<property, std::string_view>>({
    {property::iso, "iso"},
    {property::aperture, "aperture"},
    {property::shutter_speed, "shutter_speed"},
    {property::exposure_compensation, "exposure_compensation"},
    {property::white_balance, "white_balance"},
    {property::film_simulation, "film_simulation"},
    {property::flash, "flash"},
    {property::self_timer, "timer"},
    {property::shooting_mode, "shooting_mode"},
    {property::focus_mode, "focus_mode"},
    {property::focus_lock, "focus_lock"},
    {property::focus_point, "focus_point"},
    {property::battery_level, "battery"},
    {property::image_space_sd, "pictures_left"},
    {property::movie_remaining_time, "movie_seconds_left"},
    {property::image_format, "image_format"},
    {property::image_aspect, "image_aspect"},
    {property::device_error, "device_error"},
});

std::string item(property code, std::uint32_t value) {
  auto label = describe(code, value);
  label.erase(0, label.find_first_not_of(' '));
  return std::format("{{\"value\":{},\"label\":{}}}", value, json(label));
}

std::uint64_t query_number(std::string_view query, std::string_view name) {
  while (!query.empty()) {
    auto const end = std::min(query.find('&'), query.size());
    auto const pair = query.substr(0, end);
    query.remove_prefix(std::min(end + 1, query.size()));
    if (!pair.starts_with(name) || !pair.substr(name.size()).starts_with('=')) continue;
    auto const text = pair.substr(name.size() + 1);
    std::uint64_t value = 0;
    std::from_chars(text.data(), text.data() + text.size(), value);
    return value;
  }
  return 0;
}

std::string as_text(byte_buffer const& data) {
  return {reinterpret_cast<char const*>(data.data()), data.size()};
}

}  // namespace

web_ui::web_ui(engine& cam, live_view& live, std::uint16_t port)
    : cam_(cam),
      live_(live),
      port_(port),
      token_(make_token()),
      token_file_(token_path(port)),
      server_(port, [this](http_request const& request, std::stop_token stop) {
        return handle(request, stop);
      }) {
  write_token(token_file_, token_);  // only after the port turned out to be free
}

web_ui::~web_ui() {
  std::error_code ignored;
  std::filesystem::remove(token_file_, ignored);
}

std::string web_ui::url() const { return std::format("http://127.0.0.1:{}/", port_); }

// Any web page can make the browser send requests to this server.
bool web_ui::is_allowed(http_request const& request) const {
  auto const host = request.header("host");
  if (host != std::format("127.0.0.1:{}", port_) && host != std::format("localhost:{}", port_))
    return false;  // also protects from DNS rebinding
  if (auto const origin = request.header("origin");
      !origin.empty() && origin != std::format("http://{}", host))
    return false;
  if (request.method == "GET") {
    auto const site = request.header("sec-fetch-site");
    bool const foreign = site == "cross-site" || site == "same-site";
    return !foreign || (request.path == "/" && request.header("sec-fetch-mode") == "navigate");
  }
  return request.header("x-token") == token_;
}

http_response web_ui::handle(http_request const& request, std::stop_token stop) {
  if (!is_allowed(request)) return {.status = 403, .body = "forbidden\n"};

  if (request.path == "/api/command") {
    if (request.method != "POST") return {.status = 405, .body = "use POST\n"};
    log(log_level::info, "command: {}", request.body);
    try {
      return {.body = execute(cam_, request.body)};
    } catch (std::runtime_error const& error) {
      return {.status = 409, .body = std::string(error.what()) + "\n"};
    }
  }
  if (request.method != "GET") return {.status = 405, .body = "use GET\n"};

  if (request.path == "/") {
    std::string page = web_page;
    if (auto const at = page.find(token_placeholder); at != std::string::npos)
      page.replace(at, token_placeholder.size(), token_);
    return {.type = "text/html; charset=utf-8",
            .body = std::move(page),
            .headers = {{"X-Frame-Options", "DENY"},
                        {"Content-Security-Policy",
                         "default-src 'none'; img-src 'self' blob:; connect-src 'self'; "
                         "style-src 'unsafe-inline'; script-src 'unsafe-inline'"}}};
  }
  if (request.path == "/api/status") return {.type = "application/json", .body = status_json()};
  if (request.path == "/api/preview") {
    auto const preview = cam_.preview();
    if (!preview) return {.status = 404, .body = "no preview\n"};
    return {.type = "image/jpeg", .body = as_text(*preview)};
  }
  if (request.path == "/api/frame") {
    auto const frame = live_.next(query_number(request.query, "after"), 2000ms);
    if (!frame) return {.status = 204};
    return {.type = "image/jpeg",
            .body = as_text(frame->jpeg),
            .headers = {{"X-Frame-Number", std::to_string(frame->number)}}};
  }
  if (request.path == "/stream") {
    return {.type = "multipart/x-mixed-replace; boundary=frame",
            .stream = [this, stop, previous = std::uint64_t{0}](std::string& part) mutable {
              std::shared_ptr<live_frame const> frame;
              while (!(frame = live_.next(previous, 200ms)))
                if (stop.stop_requested()) return false;
              previous = frame->number;
              part =
                  std::format("--frame\r\nContent-Type: image/jpeg\r\nContent-Length: {}\r\n\r\n",
                              frame->jpeg.size()) +
                  as_text(frame->jpeg) + "\r\n";
              return true;
            }};
  }
  return {.status = 404, .body = "not found\n"};
}

std::string web_ui::status_json() const {
  auto const status = cam_.status();
  std::string settings, options;
  for (auto const& [code, key] : keys) {
    if (auto const it = status.settings.values.find(code); it != status.settings.values.end())
      settings +=
          std::format("{}{}:{}", settings.empty() ? "" : ",", json(key), item(code, it->second));
    for (auto const& cap : status.capabilities) {
      if (cap.code != code || cap.values.empty() || !cap.writable) continue;
      std::string list;
      for (auto const value : cap.values) list += (list.empty() ? "" : ",") + item(code, value);
      options += std::format("{}{}:[{}]", options.empty() ? "" : ",", json(key), list);
    }
  }
  auto const focus = auto_focus_point::from_raw(status.settings.get(property::focus_point));
  constexpr std::array<std::string_view, 3> states = {"disconnected", "connecting", "connected"};
  auto const& lapse = status.timelapse;
  return std::format(
      R"({{"state":{},"problem":{},"activity":{},"settings":{{{}}},"options":{{{}}},)"
      R"("focus":{{"x":{},"y":{},"locked":{}}},"recording":{},"save_pictures":{},"preview":{},)"
      R"("last_file":{},"timelapse":{{"active":{},"total":{},"taken":{},"missed":{},"next_in":{}}}}})",
      json(states[static_cast<std::size_t>(status.state)]), json(status.problem),
      json(status.activity), settings, options, focus.x, focus.y,
      status.settings.get(property::focus_lock) == std::to_underlying(focus_lock::on),
      status.recording, status.save_pictures, status.preview_id, json(status.last_file),
      lapse.active, lapse.total, lapse.taken, lapse.missed, lapse.next_in.count());
}

int send_command(std::uint16_t port, std::string const& line) {
  std::string token;
  std::ifstream(token_path(port)) >> token;
  int const fd = ::socket(AF_INET, SOCK_STREAM, 0);
  sockaddr_in address = {};
  address.sin_family = AF_INET;
  address.sin_port = htons(port);
  address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  if (token.empty() ||
      ::connect(fd, reinterpret_cast<sockaddr const*>(&address), sizeof(address)) != 0) {
    ::close(fd);
    std::fputs("Not running, start it with: fuji_cam_wifi_tool serve\n", stderr);
    return 2;
  }

  auto const request = std::format(
      "POST /api/command HTTP/1.1\r\nHost: 127.0.0.1:{}\r\nX-Token: {}\r\n"
      "Content-Length: {}\r\nConnection: close\r\n\r\n{}",
      port, token, line.size(), line);
  bool const sent = ::write(fd, request.data(), request.size()) == std::ssize(request);
  std::string response;
  char buffer[4096];
  for (ssize_t size = 0; sent && (size = ::read(fd, buffer, sizeof(buffer))) > 0;)
    response.append(buffer, static_cast<std::size_t>(size));
  ::close(fd);

  auto const body = response.find("\r\n\r\n");
  bool const ok = response.starts_with("HTTP/1.1 200 ");
  if (body == std::string::npos)
    std::fputs("No answer\n", stderr);
  else
    std::fputs(response.c_str() + body + 4, ok ? stdout : stderr);
  return ok ? 0 : 1;
}

}  // namespace fcwt
