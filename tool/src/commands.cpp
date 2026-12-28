#include "commands.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <format>
#include <limits>
#include <optional>
#include <utility>

namespace fcwt {

namespace {

// On X-T100 at least the auto-focus points are specified with these ranges.
// Not sure how we get the ranges from the camera..
//
// The area around misses a selection of each of those points
//
// Needs to be in AF-S mode not manual
constexpr int focus_points_x = 13;
constexpr int focus_points_y = 7;

using arguments = std::span<std::string const>;

struct usage_error {};

// Decimal, hexadecimal (0x) or octal (0) integer
std::optional<long> parse_int(std::string const& text) {
  char* end = nullptr;
  errno = 0;
  long const value = std::strtol(text.c_str(), &end, 0);
  if (text.empty() || *end != '\0' || errno != 0) return std::nullopt;
  return value;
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

long int_argument(arguments args, std::size_t index, long min, long max) {
  auto const value = index < args.size() ? parse_int(args[index]) : std::nullopt;
  if (!value || *value < min || *value > max) throw usage_error{};
  return *value;
}

void expect(arguments args, std::size_t count) {
  if (args.size() != count) throw usage_error{};
}

bool same_text(std::string_view a, std::string_view b) {
  return std::ranges::equal(
      a, b, [](unsigned char x, unsigned char y) { return std::tolower(x) == std::tolower(y); });
}

// A number or a name like "Classic Chrome"
template <property Code>
std::string set_known(engine& cam, arguments args) {
  if (args.empty()) throw usage_error{};
  std::string text = args[0];
  for (auto const& word : args.subspan(1)) text += " " + word;

  std::optional<std::uint32_t> value;
  if (auto const number = parse_int(text)) {
    if (std::in_range<std::uint16_t>(*number) &&
        is_known_value(Code, static_cast<std::uint32_t>(*number)))
      value = static_cast<std::uint32_t>(*number);
  } else {
    for (auto const& cap : cam.status().capabilities) {
      if (cap.code != Code) continue;
      for (auto const candidate : cap.values)
        if (same_text(text, to_string(Code, candidate))) value = candidate;
    }
  }
  if (!value) throw command_error(std::format("Failed to set {} {}", to_string(Code), text));
  cam.set(Code, *value);
  return "";
}

template <adjustment What>
std::string step(engine& cam, arguments args) {
  expect(args, 1);
  long const steps = int_argument(args, 0, -100, 100);
  if (steps == 0) throw usage_error{};
  cam.step(What, steps < 0 ? direction::decrement : direction::increment);
  return "";
}

std::string connect(engine& cam, arguments) {
  if (cam.is_connected()) return "already connected\n";
  cam.connect();
  auto const status = cam.status();
  return to_text(status.capabilities) + to_text(status.settings);
}

std::string disconnect(engine& cam, arguments) {
  cam.disconnect();
  return "";
}

std::string info(engine& cam, arguments) { return to_text(cam.refresh()); }

std::string shutter(engine& cam, arguments) {
  cam.shutter();
  return "";
}

// includes the flags for auto and emulated values
constexpr long max_iso =
    static_cast<long>(std::min<long long>(std::numeric_limits<long>::max(), 0xffffffffLL));

std::string set_iso(engine& cam, arguments args) {
  expect(args, 1);
  auto const iso = int_argument(args, 0, 0, max_iso);
  cam.set(property::iso, static_cast<std::uint32_t>(iso));
  return "";
}

std::string set_iso_auto(engine& cam, arguments args) {
  expect(args, 1);
  auto const limit = int_argument(args, 0, 100, 0xffffff);
  cam.set(property::iso, 0x80000000u | static_cast<std::uint32_t>(limit));
  return "";
}

std::string set_aperture(engine& cam, arguments args) {
  auto const aperture = args.size() == 1 ? parse_double(args[0]) : std::nullopt;
  if (!aperture || *aperture <= 0 || *aperture >= 64) throw usage_error{};
  cam.step_to(adjustment::aperture, std::round(*aperture * 100));
  return "";
}

std::string set_shutter_speed(engine& cam, arguments args) {
  auto const seconds = args.size() == 1 ? parse_fraction(args[0]) : std::nullopt;
  if (!seconds || *seconds <= 0) throw usage_error{};
  cam.step_to(adjustment::shutter_speed, *seconds * 1'000'000);
  return "";
}

// the camera works in thirds: 0.7 is 667
std::optional<int> parse_thirds(std::string const& text) {
  auto const ev = parse_double(text);
  if (!ev || std::abs(*ev) > 5) return std::nullopt;
  return static_cast<int>(std::lround(*ev * 3));
}

std::string set_exposure_compensation(engine& cam, arguments args) {
  auto const thirds = args.size() == 1 ? parse_thirds(args[0]) : std::nullopt;
  if (!thirds) throw usage_error{};
  cam.step_to(adjustment::exposure_compensation, std::round(*thirds * 1000.0 / 3));
  return "";
}

std::string focus_point(engine& cam, arguments args) {
  expect(args, 2);
  auto const x = int_argument(args, 0, 1, focus_points_x);
  auto const y = int_argument(args, 1, 1, focus_points_y);
  cam.set_focus_point({.x = static_cast<std::uint8_t>(x), .y = static_cast<std::uint8_t>(y)});
  return "";
}

std::string unlock_focus(engine& cam, arguments) {
  cam.unlock_focus();
  return "";
}

std::string start_record(engine& cam, arguments) {
  cam.start_record();
  return "";
}

std::string stop_record(engine& cam, arguments) {
  cam.stop_record();
  return "";
}

std::string timelapse(engine& cam, arguments args) {
  expect(args, 2);
  auto const count = int_argument(args, 0, 1, 100'000);
  auto const interval = int_argument(args, 1, 1, 86'400);
  cam.start_timelapse(static_cast<unsigned>(count), std::chrono::seconds(interval));
  return std::format("Taking {} pictures, one every {} s. Stop with cancel.\n", count, interval);
}

std::string bracket(engine& cam, arguments args) {
  expect(args, 2);
  auto const frames = int_argument(args, 0, 3, 9);
  auto const thirds = parse_thirds(args[1]);
  if (!thirds || *thirds < 1) throw usage_error{};
  cam.bracket(static_cast<int>(frames), *thirds);
  return "";
}

std::string cancel(engine& cam, arguments) {
  cam.cancel();
  return "";
}

std::string download(engine& cam, arguments) { return cam.download_latest().string() + "\n"; }

std::string save_pictures(engine& cam, arguments args) {
  expect(args, 1);
  if (args[0] != "on" && args[0] != "off") throw usage_error{};
  cam.set_save_pictures(args[0] == "on");
  return "";
}

// Tries everything that has only been tested with a simulated camera.
std::string selftest(engine& cam, arguments) {
  if (cam.refresh().get(property::shooting_mode) == std::to_underlying(shooting_mode::manual))
    throw command_error("Select P, A or S on the camera first");
  std::string report = "Self test:\n";
  auto const attempt = [&](std::string_view name, auto&& body) {
    try {
      std::string const detail = body();
      report += std::format("  OK      {}{}{}\n", name, detail.empty() ? "" : ": ", detail);
    } catch (std::runtime_error const& error) {
      report += std::format("  FAILED  {}: {}\n", name, error.what());
    }
  };
  auto const setting = [&](property code) { return cam.status().settings.get(code); };

  attempt("change the ISO and back", [&] {
    auto const original = setting(property::iso);
    std::uint32_t const other = original == 400 ? 800 : 400;
    cam.set(property::iso, other);
    bool const changed = setting(property::iso) == other;
    cam.set(property::iso, original);
    if (!changed) throw command_error("the value did not change");
    return std::string();
  });
  attempt("change the exposure compensation and back", [&] {
    double const original = static_cast<std::int16_t>(setting(property::exposure_compensation));
    bool const up = original < 0;
    cam.step(adjustment::exposure_compensation, up ? direction::increment : direction::decrement);
    bool const changed =
        original != static_cast<std::int16_t>(setting(property::exposure_compensation));
    cam.step_to(adjustment::exposure_compensation, original);
    if (!changed) throw command_error("the value did not change");
    return std::string();
  });
  attempt("take a picture", [&] {
    auto const before = cam.status().preview_id;
    cam.shutter();
    return std::string(cam.status().preview_id == before ? "without preview" : "with preview");
  });
  attempt("download it in full size", [&] { return cam.download_latest().string(); });
  attempt("take a picture after returning from the gallery", [&] {
    cam.shutter();
    return std::string();
  });
  attempt("bracketing", [&] {
    cam.bracket(3, 1);
    return std::string();
  });
  return report;
}

struct entry : command_info {
  std::string (*handler)(engine&, arguments);
};

constexpr auto entries = std::to_array<entry>({
    {{"connect", "", "connect and stay connected"}, connect},
    {{"disconnect", "", "end the connection"}, disconnect},
    {{"info", "", "show the current settings"}, info},
    {{"current_settings", "", "same as info"}, info},
    {{"shutter", "", "take a picture"}, shutter},
    {{"timelapse", "<pictures> <seconds>", "take pictures at regular intervals"}, timelapse},
    {{"bracket", "<3|5|7|9> <ev>", "take pictures with different exposures"}, bracket},
    {{"cancel", "", "stop the time-lapse or bracketing"}, cancel},
    {{"download", "", "download the latest picture in full size"}, download},
    {{"save_pictures", "<on|off>", "download every picture"}, save_pictures},
    {{"start_record", "", "start recording a movie"}, start_record},
    {{"stop_record", "", "stop recording"}, stop_record},
    {{"set_iso", "<iso>", "e.g. 800"}, set_iso},
    {{"set_iso_auto", "<highest iso>", "e.g. 6400"}, set_iso_auto},
    // this doesnt seem to work on x-t100
    {{"set_aperture", "<f-number>", "e.g. 5.6"}, set_aperture},
    {{"aperture", "<1|-1>", "one step"}, step<adjustment::aperture>},
    {{"set_shutter_speed", "<seconds, e.g. 2 or 1/125>", "exposure time"}, set_shutter_speed},
    {{"shutter_speed", "<1|-1>", "one step"}, step<adjustment::shutter_speed>},
    {{"set_exposure_compensation", "<ev>", "e.g. -0.7"}, set_exposure_compensation},
    {{"exposure_compensation", "<1|-1>", "one step"}, step<adjustment::exposure_compensation>},
    {{"white_balance", "<value>", "number or name"}, set_known<property::white_balance>},
    {{"film_simulation", "<value>", "number or name"}, set_known<property::film_simulation>},
    {{"flash", "<value>", "number or name"}, set_known<property::flash>},
    {{"timer", "<value>", "number or name"}, set_known<property::self_timer>},
    {{"focus_point", "<x 1-13> <y 1-7>", "focus on a point"}, focus_point},
    {{"unlock_focus", "", "release the focus"}, unlock_focus},
    {{"selftest", "", "take pictures to test this tool with your camera"}, selftest},
});

}  // namespace

std::span<command_info const> all_commands() {
  static auto const infos = [] {
    std::vector<command_info> result;
    for (auto const& e : entries) result.push_back(e);
    return result;
  }();
  return infos;
}

std::vector<std::string> split_words(std::string_view line) {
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

std::string execute(engine& cam, std::string_view line) {
  auto const words = split_words(line);
  if (words.empty()) return "";
  auto const it = std::ranges::find(entries, std::string_view(words[0]), &entry::name);
  if (it == entries.end()) throw command_error(std::format("Unrecognized command: {}", words[0]));
  try {
    auto const args = arguments(words).subspan(1);
    if (it->usage.empty()) expect(args, 0);
    return it->handler(cam, args);
  } catch (usage_error const&) {
    throw command_error(std::format("Usage: {} {}", it->name, it->usage));
  }
}

}  // namespace fcwt
