#include "log.hpp"

#include <atomic>
#include <chrono>
#include <ctime>
#include <mutex>

namespace fcwt {

namespace {

std::atomic<log_level> current_level{log_level::debug};

thread_local int quiet_scopes = 0;

constexpr std::string_view name(log_level level) {
  switch (level) {
    case log_level::error: return "ERROR";
    case log_level::warn: return "WARN";
    case log_level::info: return "INFO";
    case log_level::debug: return "DEBUG";
    case log_level::debug2: return "DEBUG2";
  }
  return "?";
}

}  // namespace

void set_log_level(log_level level) { current_level = level; }

bool log_enabled(log_level level) {
  if (quiet_scopes > 0 && level > log_level::warn) return false;
  return level <= current_level.load();
}

quiet_scope::quiet_scope() { ++quiet_scopes; }
quiet_scope::~quiet_scope() { --quiet_scopes; }

void log_line(log_level level, std::string_view text) {
  if (!log_enabled(level)) return;

  using namespace std::chrono;
  auto const now = system_clock::now();
  auto const time = system_clock::to_time_t(now);
  auto const ms = duration_cast<milliseconds>(now.time_since_epoch()).count() % 1000;

  static std::mutex mutex;  // localtime() is not thread safe
  std::scoped_lock const lock(mutex);
  char stamp[16] = {};
  std::strftime(stamp, sizeof(stamp), "%H:%M:%S", std::localtime(&time));
  print_out("{}.{:03} [{}] {}\n", stamp, ms, name(level), text);
  std::fflush(stdout);
}

std::string hex_format(byte_view data) {
  std::string out = "[";
  for (std::size_t i = 0; i < data.size(); ++i) {
    if (i > 0) out += i % 4 == 0 ? ' ' : ':';
    out += std::format("{:02X}", data[i]);
  }
  return out + "]";
}

std::string ascii_format(byte_view data) {
  std::string out;
  for (auto const byte : data) out += byte >= ' ' && byte <= '~' ? static_cast<char>(byte) : '.';
  return out;
}

}  // namespace fcwt
