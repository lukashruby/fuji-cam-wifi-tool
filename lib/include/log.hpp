#pragma once

#include <cstdint>
#include <cstdio>
#include <format>
#include <string>
#include <string_view>
#include <utility>

#include "bytes.hpp"

namespace fcwt {

enum class log_level : std::uint8_t { error = 1, warn, info, debug, debug2 };

void set_log_level(log_level level);
bool log_enabled(log_level level);
void log_line(log_level level, std::string_view text);

template <typename... Args>
void log(log_level level, std::format_string<Args...> format, Args&&... args) {
  if (log_enabled(level)) log_line(level, std::format(format, std::forward<Args>(args)...));
}

// Plain formatted output. std::print would do, but GCC 13 does not ship it.
template <typename... Args>
void print_out(std::format_string<Args...> format, Args&&... args) {
  std::fputs(std::format(format, std::forward<Args>(args)...).c_str(), stdout);
}

// Hides everything but warnings and errors of the current thread.
class quiet_scope {
 public:
  quiet_scope();
  ~quiet_scope();
  quiet_scope(quiet_scope const&) = delete;
  quiet_scope& operator=(quiet_scope const&) = delete;
};

std::string hex_format(byte_view data);
std::string ascii_format(byte_view data);

}  // namespace fcwt
