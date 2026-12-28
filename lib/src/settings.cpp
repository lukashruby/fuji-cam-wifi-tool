#include "settings.hpp"

#include <algorithm>
#include <array>
#include <format>
#include <optional>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>

#include "log.hpp"

namespace fcwt {

namespace {

constexpr std::string_view unknown_value = "== Unknown value! ==";

constexpr std::uint32_t iso_flag_auto = 1u << 31;
constexpr std::uint32_t iso_flag_emulated = 1u << 30;
constexpr std::uint32_t iso_value_mask = 0x00ffffff;
constexpr std::uint32_t shutter_flag_subsecond = 1u << 31;
constexpr std::uint32_t shutter_value_mask = 0x0fffffff;

struct value_name {
  template <typename Enum>
    requires std::is_enum_v<Enum>
  constexpr value_name(Enum enumerator, std::string_view text)
      : value(std::to_underlying(enumerator)), name(text) {}

  std::uint16_t value;
  std::string_view name;
};

constexpr auto white_balance_names = std::to_array<value_name>({
    {white_balance::automatic, "Auto"},
    {white_balance::fine, "Fine"},
    {white_balance::incandescent, "Incandescent"},
    {white_balance::fluorescent_1, "Fluorescent 1"},
    {white_balance::fluorescent_2, "Fluorescent 2"},
    {white_balance::fluorescent_3, "Fluorescent 3"},
    {white_balance::shade, "Shade"},
    {white_balance::underwater, "Underwater"},
    {white_balance::temperature, "Kelvin"},
    {white_balance::custom, "Custom"},
});

constexpr auto focus_mode_names = std::to_array<value_name>({
    {focus_mode::manual, "Manual"},
    {focus_mode::single_auto, "Single Autofocus"},
    {focus_mode::continuous_auto, "Continuous Autofocus"},
});

constexpr auto shooting_mode_names = std::to_array<value_name>({
    {shooting_mode::manual, "Manual"},
    {shooting_mode::program, "Program"},
    {shooting_mode::aperture_priority, "Aperture Priority"},
    {shooting_mode::shutter_priority, "Shutter Priority"},
    {shooting_mode::automatic, "Auto"},
});

constexpr auto flash_names = std::to_array<value_name>({
    {flash_mode::automatic, "Auto"},
    {flash_mode::off, "Off"},
    {flash_mode::fill, "Fill"},
    {flash_mode::redeye_auto, "Red Eye Auto"},
    {flash_mode::redeye_fill, "Red Eye Fill"},
    {flash_mode::external_sync, "External Sync"},
    {flash_mode::on, "On"},
    {flash_mode::redeye, "Red Eye"},
    {flash_mode::redeye_on, "Red eye On"},
    {flash_mode::redeye_sync, "Red Eye Sync"},
    {flash_mode::redeye_rear, "Red Eye Rear"},
    {flash_mode::slow_sync, "Slow Sync"},
    {flash_mode::rear_sync, "Rear Sync"},
    {flash_mode::commander, "Commander"},
    {flash_mode::disable, "Disabled"},
    {flash_mode::enable, "Enabled"},
});

constexpr auto self_timer_names = std::to_array<value_name>({
    {self_timer::off, "Off"},
    {self_timer::after_1sec, "1 Second"},
    {self_timer::after_2sec, "2 Seconds"},
    {self_timer::after_5sec, "5 Seconds"},
    {self_timer::after_10sec, "10 Seconds"},
});

constexpr auto film_simulation_names = std::to_array<value_name>({
    {film_simulation::provia, "Provia"},
    {film_simulation::velvia, "Velvia"},
    {film_simulation::astia, "Astia"},
    {film_simulation::monochrome, "Monochrome"},
    {film_simulation::sepia, "Sepia"},
    {film_simulation::pro_neg_hi, "Pro-Neg Hi"},
    {film_simulation::pro_neg_std, "Pro-Neg Standard"},
    {film_simulation::monochrome_y_filter, "Monochrome Y-filter"},
    {film_simulation::monochrome_r_filter, "Monochrome R-filter"},
    {film_simulation::monochrome_g_filter, "Monochrome G-filter"},
    {film_simulation::classic_chrome, "Classic Chrome"},
    {film_simulation::acros, "Acros"},
    {film_simulation::acros_y, "Acros Y"},
    {film_simulation::acros_r, "Acros R"},
    {film_simulation::acros_g, "Acros G"},
    {film_simulation::eterna, "Eterna"},
});

constexpr auto image_format_names = std::to_array<value_name>({
    {image_format::fine, "JPEG Fine"},
    {image_format::normal, "JPEG Normal"},
    {image_format::fine_raw, "RAW + JPEG Fine"},
    {image_format::normal_raw, "RAW + JPEG Normal"},
});

constexpr auto recmode_enable_names = std::to_array<value_name>({
    {movie_button::unavailable, "Unavailable"},
    {movie_button::available, "Available"},
});

constexpr auto f_ss_control_names = std::to_array<value_name>({
    {f_ss_control::both, "Aperture and ShutterSpeed adjustable"},
    {f_ss_control::f, "ShutterSpeed hit a min/max"},
    {f_ss_control::ss, "Aperture hit a min/max"},
    {f_ss_control::none, "ShutterSpeed and Aperture hit a min/max"},
});

constexpr auto focus_lock_names = std::to_array<value_name>({
    {focus_lock::off, "Off"},
    {focus_lock::on, "On"},
});

constexpr auto device_error_names = std::to_array<value_name>({
    {device_error::none, "Status OK"},
});

constexpr auto image_aspect_names = std::to_array<value_name>({
    {image_aspect::s_3x2, "Small 3:2"},
    {image_aspect::s_16x9, "Small 16:9"},
    {image_aspect::s_1x1, "Small 1:1"},
    {image_aspect::m_3x2, "Medium 3:2"},
    {image_aspect::m_16x9, "Medium 16:9"},
    {image_aspect::m_1x1, "Medium 1:1"},
    {image_aspect::l_3x2, "Large 3:2"},
    {image_aspect::l_16x9, "Large 16:9"},
    {image_aspect::l_1x1, "Large 1:1"},
});

constexpr auto battery_level_names = std::to_array<value_name>({
    {battery_level::critical, "Critical"},
    {battery_level::one_bar, "One bar"},
    {battery_level::two_bar, "Two bars"},
    {battery_level::full, "Full"},
    {battery_level::np_w126s_critical, "Critical"},
    {battery_level::np_w126s_one_bar, "One bar"},
    {battery_level::np_w126s_two_bar, "Two bars"},
    {battery_level::np_w126s_three_bar, "Three bars"},
    {battery_level::np_w126s_four_bar, "Four bars"},
    {battery_level::np_w126s_full, "Full"},
});

std::span<value_name const> names_of(property code) {
  switch (code) {
    case property::white_balance: return white_balance_names;
    case property::focus_mode: return focus_mode_names;
    case property::shooting_mode: return shooting_mode_names;
    case property::flash: return flash_names;
    case property::self_timer: return self_timer_names;
    case property::film_simulation: return film_simulation_names;
    case property::image_format: return image_format_names;
    case property::recmode_enable: return recmode_enable_names;
    case property::f_ss_control: return f_ss_control_names;
    case property::focus_lock: return focus_lock_names;
    case property::device_error: return device_error_names;
    case property::image_aspect: return image_aspect_names;
    case property::battery_level: return battery_level_names;
    default: return {};
  }
}

std::optional<std::string_view> find_name(property code, std::uint32_t value) {
  auto const names = names_of(code);
  auto const it = std::ranges::find(names, static_cast<std::uint16_t>(value), &value_name::value);
  if (it == names.end()) return std::nullopt;
  return it->name;
}

}  // namespace

std::string describe(property code, std::uint32_t value) {
  switch (code) {
    case property::iso:
    case property::movie_iso: return to_string(iso_level{value});
    case property::shutter_speed: return to_string(shutter_speed{value});
    case property::focus_point: return to_string(auto_focus_point::from_raw(value));
    case property::aperture: return to_string(f_number{value});
    case property::exposure_compensation:
      return std::format("{:.1f}", static_cast<std::int16_t>(value) / 1000.0);
    case property::movie_remaining_time:
    case property::image_space_sd: return std::format("{}", static_cast<std::int32_t>(value));
    default: break;
  }
  if (auto const name = find_name(code, value)) return std::string(*name);
  return std::format("{} ({} 0x{:x})", unknown_value, static_cast<std::int32_t>(value), value);
}

bool is_known_value(property code, std::uint32_t value) {
  return find_name(code, value).has_value();
}

std::string to_string(property code, std::uint32_t value) {
  return std::string(find_name(code, value).value_or(unknown_value));
}

std::string to_string(iso_level iso) {
  // movie iso auto is 0xffffffff
  if (iso.value == 0xffffffff) return "auto";

  std::string_view flag;
  if (iso.value & iso_flag_auto)
    flag = "(auto)";
  else if (iso.value & iso_flag_emulated)
    flag = "(emulated)";
  return std::format("{:6} {}", iso.value & iso_value_mask, flag);
}

std::string to_string(shutter_speed speed) {
  if (speed.value == 0xffffffff) return "----";
  double const value = (speed.value & shutter_value_mask) / 1000.0;
  return speed.value & shutter_flag_subsecond ? std::format("1/{:.1f}s", value)
                                              : std::format("{:.1f}s", value);
}

std::string to_string(auto_focus_point point) { return std::format("({}, {})", point.x, point.y); }

std::string to_string(f_number aperture) {
  if (aperture.value == 0xffff) return "---";
  if (aperture.value == 0) return "Auto";
  return std::format("{:.1f}f", aperture.value / 100.0);
}

double to_microseconds(shutter_speed speed) {
  if (speed.value == 0xffffffff || (speed.value & shutter_value_mask) == 0) return 0;
  if (speed.value & shutter_flag_subsecond)
    return 1000.0 * (1000000.0 / (speed.value & shutter_value_mask));
  return 1000.0 * speed.value;
}

current_properties parse_settings(byte_view packet) {
  byte_reader reader(packet);
  reader.take(8);  // message header
  current_properties settings;
  auto const count = reader.u16();
  for (std::uint16_t i = 0; i < count; ++i) {
    auto const code = static_cast<property>(reader.u16());
    auto const value = reader.u32();
    settings.camera_order.push_back(code);
    settings.values[code] = value;
  }
  return settings;
}

std::uint32_t current_properties::get(property code) const {
  auto const it = values.find(code);
  return it == values.end() ? 0 : it->second;
}

std::string to_text(current_properties const& settings) {
  std::string out;
  out += "camera settings:\n";

  for (auto const code : settings.camera_order) {
    auto const value = settings.get(code);
    if (is_known(code)) {
      out += std::format("\t{}: {}\n", to_string(code), describe(code, value));
    } else {
      byte_buffer raw_code;
      append_le(raw_code, std::to_underlying(code));
      out += std::format("\t{} ({}): {}\n", to_string(property::unknown), hex_format(raw_code),
                         hex_format(le_bytes(value)));
    }
  }
  return out;
}

}  // namespace fcwt
