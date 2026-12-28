#pragma once

#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "engine.hpp"

namespace fcwt {

// The commands shared by the shell, the web page and the command line.
struct command_info {
  std::string_view name;
  std::string_view usage;
  std::string_view help;
};
std::span<command_info const> all_commands();

std::vector<std::string> split_words(std::string_view line);

// Runs a command and returns its output. Throws command_error or
// connection_error.
std::string execute(engine& cam, std::string_view line);

}  // namespace fcwt
