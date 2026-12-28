#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "bytes.hpp"
#include "capabilities.hpp"

namespace fcwt {

bool is_known_value(property code, std::uint32_t value);
std::string to_string(property code, std::uint32_t value);

struct auto_focus_point {
  std::uint8_t x = 0;
  std::uint8_t y = 0;

  static constexpr auto_focus_point from_raw(std::uint32_t raw) {
    return {.x = static_cast<std::uint8_t>(raw >> 8), .y = static_cast<std::uint8_t>(raw)};
  }
};
std::string to_string(auto_focus_point point);

// Raw camera values, wrapped so that they cannot be mixed up.
struct f_number {
  std::uint32_t value = 0;
};
std::string to_string(f_number aperture);

struct iso_level {
  std::uint32_t value = 0;
};
std::string to_string(iso_level iso);

struct shutter_speed {
  std::uint32_t value = 0;
};
std::string to_string(shutter_speed speed);
double to_microseconds(shutter_speed speed);  // 0 if it is not known

struct current_properties {
  std::vector<property> camera_order;
  std::map<property, std::uint32_t> values;

  std::uint32_t get(property code) const;  // 0 if the camera did not report it
};

// Parses the camera's reply to a status request, throws protocol_error.
current_properties parse_settings(byte_view packet);

// The value as shown to the user, also for values that have no name.
std::string describe(property code, std::uint32_t value);
std::string to_text(current_properties const& settings);

}  // namespace fcwt
