#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "bytes.hpp"

namespace fcwt {

enum class property : std::uint16_t {
  unknown = 0,
  white_balance = 0x5005,
  aperture = 0x5007,
  focus_mode = 0x500a,
  shooting_mode = 0x500e,
  flash = 0x500c,
  exposure_compensation = 0x5010,
  self_timer = 0x5012,
  film_simulation = 0xd001,
  image_format = 0xd018,
  recmode_enable = 0xd019,
  f_ss_control = 0xd028,
  iso = 0xd02a,
  movie_iso = 0xd02b,
  focus_point = 0xd17c,
  focus_lock = 0xd209,
  device_error = 0xd21b,
  image_space_sd = 0xd229,
  movie_remaining_time = 0xd22a,
  shutter_speed = 0xd240,
  image_aspect = 0xd241,
  battery_level = 0xd242,
};

bool is_known(property code);
std::string to_string(property code);

enum class data_type : std::uint16_t {
  unknown = 0,
  int8 = 1,
  uint8 = 2,
  int16 = 3,
  uint16 = 4,
  int32 = 5,
  uint32 = 6,
};

// size of a value in bytes, 0 if the type is not known
constexpr std::size_t size_of(data_type type) {
  switch (type) {
    case data_type::int8:
    case data_type::uint8: return 1;
    case data_type::int16:
    case data_type::uint16: return 2;
    case data_type::int32:
    case data_type::uint32: return 4;
    case data_type::unknown: break;
  }
  return 0;
}

enum class form : std::uint8_t { none = 0, range = 1, list = 2 };

struct capability {
  property code = property::unknown;
  data_type type = data_type::unknown;
  bool writable = false;
  std::uint32_t default_value = 0;
  std::uint32_t current_value = 0;
  form value_form = form::none;
  std::uint32_t min_value = 0;  // min, max and step for form::range
  std::uint32_t max_value = 0;
  std::uint32_t step_size = 0;
  std::vector<std::uint32_t> values;  // for form::list
};

// Parses the camera's reply to message_type::camera_capabilities.
std::vector<capability> parse_capabilities(byte_view packet);

std::string to_text(std::vector<capability> const& capabilities);

// Property values.

// when querying settings from camera we get RAW + FINE even when it's in pure
// RAW mode so no extra raw
enum class image_format : std::uint16_t {
  fine = 2,
  normal = 3,
  fine_raw = 4,
  normal_raw = 5,
};

enum class image_aspect : std::uint16_t {
  s_3x2 = 2,
  s_16x9 = 3,
  s_1x1 = 4,
  m_3x2 = 6,
  m_16x9 = 7,
  m_1x1 = 8,
  l_3x2 = 10,
  l_16x9 = 11,
  l_1x1 = 12,
};

enum class focus_lock : std::uint16_t {
  off = 0,
  on = 1,
};

enum class focus_mode : std::uint16_t {
  manual = 1,
  single_auto = 32769,
  continuous_auto = 32770,
};

enum class self_timer : std::uint16_t {
  off = 0,
  after_1sec = 1,
  after_2sec = 2,
  after_5sec = 3,
  after_10sec = 4,
};

enum class film_simulation : std::uint16_t {
  provia = 1,
  velvia = 2,
  astia = 3,
  monochrome = 4,
  sepia = 5,
  pro_neg_hi = 6,
  pro_neg_std = 7,
  monochrome_y_filter = 8,
  monochrome_r_filter = 9,
  monochrome_g_filter = 10,
  classic_chrome = 11,
  acros = 12,
  acros_y = 13,
  acros_r = 14,
  acros_g = 15,
  eterna = 16,
};

enum class white_balance : std::uint16_t {
  automatic = 2,
  fine = 4,
  incandescent = 6,
  fluorescent_1 = 0x8001,
  fluorescent_2 = 0x8002,
  fluorescent_3 = 0x8003,
  shade = 0x8006,
  underwater = 0x800a,
  temperature = 0x800b,
  custom = 0x800c,
};

enum class movie_button : std::uint16_t {
  unavailable = 0,
  available = 1,
};

enum class shooting_mode : std::uint16_t {
  manual = 1,
  program = 2,
  aperture_priority = 3,
  shutter_priority = 4,
  automatic = 6,
};

enum class battery_level : std::uint16_t {
  critical = 1,
  one_bar = 2,
  two_bar = 3,
  full = 4,
  np_w126s_critical = 6,
  np_w126s_one_bar = 7,
  np_w126s_two_bar = 8,
  np_w126s_three_bar = 9,
  np_w126s_four_bar = 10,
  np_w126s_full = 11,
};

enum class flash_mode : std::uint16_t {
  automatic = 1,
  off = 2,
  fill = 3,
  redeye_auto = 4,
  redeye_fill = 5,
  external_sync = 6,
  on = 32769,
  redeye = 32770,
  redeye_on = 32771,
  redeye_sync = 32772,
  redeye_rear = 32773,
  slow_sync = 32774,
  rear_sync = 32775,
  commander = 32776,
  disable = 32777,
  enable = 32778,
};

enum class f_ss_control : std::uint16_t {
  both = 0,
  f = 1,
  ss = 2,
  none = 3,
};

enum class device_error : std::uint16_t {
  none = 0,
};

}  // namespace fcwt
