#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <format>
#include <fstream>
#include <functional>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <stdexcept>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "linenoise.h"

#include "camera.hpp"
#include "live.hpp"
#include "log.hpp"
#include "session.hpp"
#ifdef WITH_OPENCV
#include "stream_cv.hpp"
#endif

namespace fcwt {

namespace {

// Decimal, hexadecimal (0x) or octal (0) integer
std::optional<long> parse_int(std::string const& text) {
  char* end = nullptr;
  errno = 0;
  long const value = std::strtol(text.c_str(), &end, 0);
  if (text.empty() || *end != '\0' || errno != 0) return std::nullopt;
  return value;
}

std::optional<std::uint32_t> parse_uint(std::string const& text) {
  auto const value = parse_int(text);
  if (!value || *value < 0 || std::cmp_greater(*value, std::numeric_limits<std::uint32_t>::max()))
    return std::nullopt;
  return static_cast<std::uint32_t>(*value);
}

std::optional<double> parse_double(std::string const& text) {
  char* end = nullptr;
  double const value = std::strtod(text.c_str(), &end);
  if (text.empty() || *end != '\0' || !std::isfinite(value)) return std::nullopt;
  return value;
}

// "2", "0.5" or "1/125"
std::optional<double> parse_fraction(std::string const& text) {
  auto const slash = text.find('/');
  if (slash == std::string::npos) return parse_double(text);
  auto const numerator = parse_double(text.substr(0, slash));
  auto const denominator = parse_double(text.substr(slash + 1));
  if (!numerator || !denominator || *denominator == 0) return std::nullopt;
  return *numerator / *denominator;
}

std::vector<std::string> split(std::string_view line) {
  constexpr std::string_view whitespace = " \t\r\n\v\f";
  std::vector<std::string> words;
  while (true) {
    auto const begin = line.find_first_not_of(whitespace);
    if (begin == std::string_view::npos) return words;
    line.remove_prefix(begin);
    auto const end = std::min(line.find_first_of(whitespace), line.size());
    words.emplace_back(line.substr(0, end));
    line.remove_prefix(end);
  }
}

// A stream that runs in its own thread, at most once at a time.
class background_stream {
 public:
  explicit background_stream(char const* name) : name_(name) {}

  void start(std::function<void(std::stop_token)> body) {
    if (running_) {
      log(log_level::info, "{} is already running", name_);
      return;
    }
    running_ = true;
    thread_ = std::jthread([this, body = std::move(body)](std::stop_token stop) {
      try {
        body(stop);
      } catch (std::exception const& error) {
        log(log_level::error, "{} stopped: {}", name_, error.what());
      }
      running_ = false;
    });
  }

  void stop() { thread_ = {}; }  // requests a stop and joins

 private:
  char const* name_;
  std::atomic<bool> running_ = false;
  std::jthread thread_;  // last, so that it is joined first
};

class shell {
 public:
  using arguments = std::span<std::string const>;

  void run(std::string_view line);
  void quit();

  struct command {
    std::string_view name;
    std::string_view usage;
    bool needs_connection;
    bool (shell::*handler)(arguments);  // false: wrong arguments
  };
  static std::span<command const> commands();

 private:
  bool connect(arguments);
  bool info(arguments);
  bool shutter(arguments);
  bool stream(arguments);
  bool live(arguments);
  bool set_iso(arguments args);
  bool set_aperture(arguments args);
  bool set_shutter_speed(arguments args);
  bool set_exposure_compensation(arguments args);
  template <adjustment What>
  bool step(arguments args);
  template <property Code>
  bool set_known(arguments args);
  bool focus_point(arguments args);
  bool unlock_focus(arguments);
  bool start_record(arguments);
  bool stop_record(arguments);
#ifdef WITH_OPENCV
  bool stream_cv(arguments args);
#endif

  void report(bool success, std::string_view action);
  // Steps until read() reaches target, stops moving or passes it. up is the
  // direction that makes the value bigger.
  void step_until(adjustment what, direction up, double target,
                  std::function<double()> const& read);

  session state_;
  std::optional<std::uint32_t> record_id_;
  background_stream save_stream_{"stream"};
  background_stream live_stream_{"live"};
#ifdef WITH_OPENCV
  background_stream cv_stream_{"stream_cv"};
#endif
};

std::span<shell::command const> shell::commands() {
  static constexpr auto table = std::to_array<command>({
      {"connect", "", false, &shell::connect},
      {"info", "", true, &shell::info},
      {"current_settings", "", true, &shell::info},
      {"shutter", "", true, &shell::shutter},
      {"stream", "", true, &shell::stream},
      {"live", "", true, &shell::live},
#ifdef WITH_OPENCV
      {"stream_cv", "[v4l2 device]", true, &shell::stream_cv},
#endif
      {"set_iso", "<iso>", true, &shell::set_iso},
      // this doesnt seem to work on x-t100
      {"set_aperture", "<f-number>", true, &shell::set_aperture},
      {"aperture", "<1|-1>", true, &shell::step<adjustment::aperture>},
      {"set_shutter_speed", "<seconds, e.g. 2 or 1/125>", true, &shell::set_shutter_speed},
      {"shutter_speed", "<1|-1>", true, &shell::step<adjustment::shutter_speed>},
      {"set_exposure_compensation", "<ev>", true, &shell::set_exposure_compensation},
      {"exposure_compensation", "<1|-1>", true, &shell::step<adjustment::exposure_compensation>},
      {"white_balance", "<value>", true, &shell::set_known<property::white_balance>},
      {"film_simulation", "<value>", true, &shell::set_known<property::film_simulation>},
      {"flash", "<value>", true, &shell::set_known<property::flash>},
      {"timer", "<value>", true, &shell::set_known<property::self_timer>},
      {"focus_point", "<x> <y>", true, &shell::focus_point},
      {"unlock_focus", "", true, &shell::unlock_focus},
      {"start_record", "", true, &shell::start_record},
      {"stop_record", "", true, &shell::stop_record},
  });
  return table;
}

void shell::run(std::string_view line) {
  auto const words = split(line);
  if (words.empty()) return;

  auto const it = std::ranges::find(commands(), std::string_view(words[0]), &command::name);
  if (it == commands().end()) {
    log(log_level::error, "Unrecognized command: {}", line);
    return;
  }

  std::scoped_lock const lock(state_.mutex);
  if (it->needs_connection && !state_.cam.is_connected()) {
    log(log_level::error, "Not connected, use connect first");
    return;
  }
  try {
    if (!(this->*it->handler)(arguments(words).subspan(1)))
      log(log_level::error, "Usage: {} {}", it->name, it->usage);
  } catch (std::runtime_error const& error) {  // connection_error, protocol_error
    log(log_level::error, "{} failed: {}", it->name, error.what());
    log(log_level::error, "Disconnected, use connect to try again");
    state_.cam.reset();
    record_id_.reset();
  }
}

void shell::quit() {
  save_stream_.stop();
  live_stream_.stop();
#ifdef WITH_OPENCV
  cv_stream_.stop();
#endif
  std::scoped_lock const lock(state_.mutex);
  try {
    state_.cam.disconnect();
  } catch (std::runtime_error const& error) {
    log(log_level::warn, "disconnect failed: {}", error.what());
  }
}

void shell::report(bool success, std::string_view action) {
  if (success)
    state_.refresh_and_print();
  else
    log(log_level::error, "Failed to {}", action);
}

void shell::step_until(adjustment what, direction up, double target,
                       std::function<double()> const& read) {
  if (!state_.refresh()) return;
  double current = read();
  if (current == target) return;

  auto const down = up == direction::increment ? direction::decrement : direction::increment;
  bool const upwards = target > current;
  while (state_.cam.step(what, upwards ? up : down) && state_.refresh()) {
    double const previous = std::exchange(current, read());
    if (current == previous || current == target || (target > current) != upwards) break;
  }
  print(state_.settings);
}

bool shell::connect(arguments) {
  if (state_.cam.is_connected()) {
    log(log_level::info, "already connected");
    return true;
  }
  record_id_.reset();
  auto const capabilities = state_.cam.connect("HackedClient");
  if (!capabilities) return true;  // the reason has been logged

  log(log_level::info, "Received camera capabilities");
  print(*capabilities);
  state_.refresh_and_print();
  try {
    state_.cam.connect_events();
  } catch (connection_error const& error) {
    log(log_level::warn, "no event channel: {}", error.what());
  }
  return true;
}

bool shell::info(arguments) {
  state_.refresh_and_print();
  return true;
}

bool shell::shutter(arguments) {
  auto const exposure =
      to_microseconds(shutter_speed{state_.settings.get(property::shutter_speed)});
  auto const preview =
      state_.cam.shutter(std::chrono::milliseconds(static_cast<long>(exposure / 1000)));
  if (!preview) {
    log(log_level::error, "Failed to take a picture");
  } else if (!preview->empty()) {
    std::ofstream file("thumb.jpg", std::ios::binary);
    file.write(reinterpret_cast<char const*>(preview->data()), std::ssize(*preview));
    if (!file.flush()) log(log_level::error, "Failed to write thumb.jpg");
  }
  return true;
}

bool shell::stream(arguments) {
  save_stream_.start([](std::stop_token stop) { save_frames(stop, "out"); });
  return true;
}

bool shell::live(arguments) {
  live_stream_.start(serve_live_view);
  return true;
}

#ifdef WITH_OPENCV
bool shell::stream_cv(arguments args) {
  cv_stream_.start([this, device = args.empty() ? std::string() : args[0]](std::stop_token stop) {
    fcwt::stream_cv(stop, state_, device);
  });
  return true;
}
#endif

bool shell::set_iso(arguments args) {
  auto const iso = args.size() == 1 ? parse_uint(args[0]) : std::nullopt;
  if (!iso) return false;
  report(state_.cam.set(property::iso, *iso), std::format("set ISO {}", *iso));
  return true;
}

bool shell::set_aperture(arguments args) {
  auto const aperture = args.size() == 1 ? parse_double(args[0]) : std::nullopt;
  if (!aperture || *aperture <= 0 || *aperture >= 64) return false;
  step_until(adjustment::aperture, direction::increment, std::round(*aperture * 100),
             [this] { return static_cast<double>(state_.settings.get(property::aperture)); });
  return true;
}

bool shell::set_shutter_speed(arguments args) {
  auto const seconds = args.size() == 1 ? parse_fraction(args[0]) : std::nullopt;
  if (!seconds || *seconds <= 0) return false;
  // incrementing the speed makes the exposure time shorter
  step_until(adjustment::shutter_speed, direction::decrement, *seconds * 1'000'000, [this] {
    return to_microseconds(shutter_speed{state_.settings.get(property::shutter_speed)});
  });
  return true;
}

bool shell::set_exposure_compensation(arguments args) {
  auto const ev = args.size() == 1 ? parse_double(args[0]) : std::nullopt;
  if (!ev) return false;
  // the camera works in thirds: 0.7 is 667
  double const target = std::round(std::round(*ev * 3) * 1000 / 3);
  step_until(adjustment::exposure_compensation, direction::increment, target, [this] {
    return static_cast<double>(
        static_cast<std::int16_t>(state_.settings.get(property::exposure_compensation)));
  });
  return true;
}

template <adjustment What>
bool shell::step(arguments args) {
  auto const steps = args.size() == 1 ? parse_int(args[0]) : std::nullopt;
  if (!steps || *steps == 0) return false;
  report(state_.cam.step(What, *steps < 0 ? direction::decrement : direction::increment),
         "adjust the setting");
  return true;
}

template <property Code>
bool shell::set_known(arguments args) {
  auto const value = args.size() == 1 ? parse_uint(args[0]) : std::nullopt;
  if (!value) return false;
  bool const known =
      *value <= std::numeric_limits<std::uint16_t>::max() && is_known_value(Code, *value);
  report(known && state_.cam.set(Code, *value), std::format("set {} {}", to_string(Code), *value));
  return true;
}

bool shell::focus_point(arguments args) {
  if (args.size() != 2) return false;
  auto const x = parse_int(args[0]);
  auto const y = parse_int(args[1]);
  if (!x || !y || !std::in_range<int>(*x) || !std::in_range<int>(*y)) return false;
  state_.set_focus(static_cast<int>(*x), static_cast<int>(*y));
  return true;
}

bool shell::unlock_focus(arguments) {
  report(state_.cam.unlock_focus(), "unlock focus");
  return true;
}

bool shell::start_record(arguments) {
  if (record_id_) {
    log(log_level::error, "Already recording, issue stop_record first");
    return true;
  }
  record_id_ = state_.cam.start_record();
  report(record_id_.has_value(), "start recording");
  return true;
}

bool shell::stop_record(arguments) {
  if (!record_id_) {
    log(log_level::error, "Not recording, issue start_record first");
    return true;
  }
  bool const stopped = state_.cam.stop_record(*record_id_);
  if (stopped) record_id_.reset();
  report(stopped, "stop recording");
  return true;
}

void complete(char const* text, linenoiseCompletions* completions) {
  for (auto const& command : shell::commands())
    if (command.name.starts_with(text))
      linenoiseAddCompletion(completions, std::string(command.name).c_str());
}

std::optional<std::string> read_line() {
  struct deleter {
    void operator()(char* text) const { std::free(text); }
  };
  std::unique_ptr<char, deleter> const line(linenoise("fcwt> "));
  if (!line) return std::nullopt;
  return std::string(line.get());
}

int run(std::span<char const* const> args) {
  set_log_level(log_level::debug2);
  if (args.size() > 1) {
    std::string_view const option = args[1];
    auto const level = args.size() == 3 && (option == "-l" || option == "--log-level")
                           ? parse_int(args[2])
                           : std::nullopt;
    if (!level || *level < 0 || *level > std::to_underlying(log_level::debug2)) {
      std::fputs("Usage: fuji_cam_wifi_tool [-l|--log-level 0-5]\n", stderr);
      return 2;
    }
    set_log_level(static_cast<log_level>(*level));
  }

  linenoiseSetCompletionCallback(complete);

  shell sh;
  while (auto const line = read_line()) {
    linenoiseHistoryAdd(line->c_str());
    sh.run(*line);
  }
  sh.quit();
  return 0;
}

}  // namespace

}  // namespace fcwt

int main(int argc, char const* argv[]) {
  return fcwt::run(std::span(argv, static_cast<std::size_t>(argc)));
}
