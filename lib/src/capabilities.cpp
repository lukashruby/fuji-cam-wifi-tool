#include "capabilities.hpp"

#include <algorithm>
#include <array>
#include <format>
#include <utility>

#include "log.hpp"
#include "settings.hpp"

namespace fcwt {

namespace {

constexpr auto property_names = std::to_array<std::pair<property, std::string_view>>({
    {property::white_balance, "White Balance"},
    {property::aperture, "Aperture"},
    {property::focus_mode, "Focus Mode"},
    {property::shooting_mode, "Shooting Mode"},
    {property::flash, "Flash"},
    {property::exposure_compensation, "Exposure Compensation"},
    {property::self_timer, "Self Timer"},
    {property::film_simulation, "Film Simulation"},
    {property::image_format, "Image Format"},
    {property::recmode_enable, "Recording Mode"},
    {property::f_ss_control, "Aperture/ShutterSpeed ctrl"},
    {property::iso, "ISO"},
    {property::movie_iso, "Movie ISO"},
    {property::focus_point, "Focus Point"},
    {property::focus_lock, "Focus Lock"},
    {property::device_error, "Device Error"},
    {property::image_space_sd, "Image Space on SD"},
    {property::movie_remaining_time, "Movie Time Remaining"},
    {property::shutter_speed, "Shutter Speed"},
    {property::image_aspect, "Image Aspect"},
    {property::battery_level, "Battery Level"},
    {property::unknown, "== Unknown Property =="},
});

/*
 * Capability messages are of the format:
 * --
 * 2 bytes          DevicePropertyCode
 * 2 bytes          DataType (3 (2bytes), 4 (2bytes) or 6 (4bytes))
 * --
 * 1 byte           GetSet (0: get only, 1: get and set)
 * --
 * N bytes          FactoryDefaultValue
 * N bytes          CurrentValue
 * --
 * 1 byte           FormFlag (1: range(min, max, step); 2: list)
 * --
 * --
 * N bytes          MinValue
 * N bytes          MaxValue
 * N bytes          StepSize
 * -- or --
 * 2 bytes          NumberOfValues
 * count * N bytes  Values
 * --
 * --
 *
 * N depends on the DataType field
 */
capability parse_capability(byte_view data) {
  byte_reader reader(data);
  capability cap;
  cap.code = static_cast<property>(reader.u16());
  cap.type = static_cast<data_type>(reader.u16());
  auto const size = size_of(cap.type);
  if (size == 0) throw protocol_error("unknown data type");

  cap.writable = reader.u8() != 0;
  cap.default_value = reader.read_uint(size);
  cap.current_value = reader.read_uint(size);
  cap.value_form = static_cast<form>(reader.u8());

  if (cap.value_form == form::range) {
    cap.min_value = reader.read_uint(size);
    cap.max_value = reader.read_uint(size);
    cap.step_size = reader.read_uint(size);
  } else if (cap.value_form == form::list) {
    auto const count = reader.u16();
    for (std::uint16_t i = 0; i < count; ++i) cap.values.push_back(reader.read_uint(size));
  }

  log(log_level::debug2, "capability: {}{}", hex_format(data), to_string(cap.code));
  return cap;
}

std::int32_t signed_value(data_type type, std::uint32_t value) {
  switch (type) {
    case data_type::int8: return static_cast<std::int8_t>(value);
    case data_type::int16: return static_cast<std::int16_t>(value);
    default: return static_cast<std::int32_t>(value);
  }
}

std::string describe_value(capability const& cap, std::uint32_t value) {
  switch (cap.code) {
    case property::exposure_compensation:
      // signed, although the camera declares it as uint16
      return std::format("{:.1f}", static_cast<std::int16_t>(value) / 1000.0);
    case property::aperture: return to_string(f_number{value});
    default: return std::format("{} ({})", to_string(cap.code, value), value);
  }
}

std::string_view value_flag(capability const& cap, std::uint32_t value) {
  bool const is_default = value == cap.default_value;
  bool const is_current = value == cap.current_value;
  if (is_default && is_current) return "(default/current)";
  if (is_default) return "(default)";
  if (is_current) return "(current)";
  return "";
}

}  // namespace

bool is_known(property code) {
  return std::ranges::find(property_names, code, &std::pair<property, std::string_view>::first) !=
         property_names.end();
}

std::string to_string(property code) {
  auto const it =
      std::ranges::find(property_names, code, &std::pair<property, std::string_view>::first);
  if (it == property_names.end()) return std::to_string(std::to_underlying(code));
  return std::string(it->second);
}

std::vector<capability> parse_capabilities(byte_view packet) {
  std::vector<capability> result;
  try {
    byte_reader reader(packet);
    reader.take(12);  // message header and 4 unknown bytes
    while (reader.remaining() > 0) {
      auto const size = reader.u32();
      if (size < 4) throw protocol_error(std::format("invalid capability size {}", size));
      auto const data = reader.take(size - 4);
      try {
        result.push_back(parse_capability(data));
      } catch (protocol_error const& error) {
        log(log_level::warn, "skipping capability {}: {}", hex_format(data), error.what());
      }
    }
  } catch (protocol_error const& error) {
    log(log_level::error, "inconsistent capabilities: {}", error.what());
  }
  return result;
}

std::string to_text(std::vector<capability> const& capabilities) {
  std::string out;
  out += "camera capabilities:\n";

  for (auto const& cap : capabilities) {
    out += std::format("\t{}{}:\n", to_string(cap.code), cap.writable ? "" : " (immutable)");

    switch (cap.code) {
      case property::exposure_compensation:
      case property::aperture:
      case property::self_timer:
      case property::flash:
      case property::film_simulation:
      case property::recmode_enable:
      case property::white_balance:
        for (auto const value : cap.values)
          out += std::format("\t\t{} {}\n", describe_value(cap, value), value_flag(cap, value));
        break;

      case property::iso:
        for (auto const value : cap.values)
          out += std::format("\t\t{}\n", to_string(iso_level{value}));
        break;

      case property::shutter_speed:
        out += std::format("\t\tvalue: {}\n", to_string(shutter_speed{cap.current_value}));
        break;

      default:
        if (cap.value_form == form::range) {
          out += std::format("\t\t    min: {}\n", signed_value(cap.type, cap.min_value));
          out += std::format("\t\t    max: {}\n", signed_value(cap.type, cap.max_value));
          out += std::format("\t\t    step: {}\n", signed_value(cap.type, cap.step_size));
        } else {
          for (auto const value : cap.values)
            out += std::format("\t\t{}\n", signed_value(cap.type, value));
        }
    }
  }
  return out;
}

}  // namespace fcwt
