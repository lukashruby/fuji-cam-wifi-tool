#include "message.hpp"

#include <algorithm>
#include <atomic>
#include <cassert>
#include <utility>

#include "log.hpp"

namespace fcwt {

namespace {

constexpr std::uint16_t response_index = 3;
constexpr std::uint16_t response_ok = 0x2001;

std::uint32_t generate_message_id() {
  static std::atomic<std::uint32_t> counter;
  return ++counter;
}

}  // namespace

std::string_view to_string(message_type type) {
  switch (type) {
    case message_type::start: return "start";
    case message_type::stop: return "stop";
    case message_type::image_info_by_index: return "image_info_by_index";
    case message_type::thumbnail_by_index: return "thumbnail_by_index";
    case message_type::shutter: return "shutter";
    case message_type::single_part: return "single_part";
    case message_type::two_part: return "two_part";
    case message_type::end_remote: return "end_remote";
    case message_type::full_image: return "full_image";
    case message_type::camera_remote: return "camera_remote";
    case message_type::start_record: return "start_record";
    case message_type::stop_record: return "stop_record";
    case message_type::camera_last_image: return "camera_last_image";
    case message_type::focus_point: return "focus_point";
    case message_type::focus_unlock: return "focus_unlock";
    case message_type::camera_capabilities: return "camera_capabilities";
    case message_type::shutter_speed: return "shutter_speed";
    case message_type::aperture: return "aperture";
    case message_type::exposure_correction: return "exposure_correction";
  }
  return "unknown";
}

byte_buffer message::serialize() const {
  byte_buffer out;
  out.reserve(8 + payload.size());
  append_le(out, index);
  append_le(out, std::to_underlying(type));
  append_le(out, id);
  out.insert(out.end(), payload.begin(), payload.end());
  return out;
}

message make_message(message_type type, byte_buffer payload) {
  return {.type = type, .id = generate_message_id(), .payload = std::move(payload)};
}

message make_followup(message const& first, byte_buffer payload) {
  assert(first.type == message_type::two_part);
  return {.index = static_cast<std::uint16_t>(first.index + 1),
          .type = first.type,
          .id = first.id,
          .payload = std::move(payload)};
}

bool is_response(byte_view packet) {
  return packet.size() >= 2 && byte_reader(packet).u16() == response_index;
}

bool is_success_response(std::uint32_t id, byte_view packet) {
  byte_buffer expected;
  append_le(expected, response_index);
  append_le(expected, response_ok);
  append_le(expected, id);
  if (std::ranges::equal(expected, packet)) return true;
  log(log_level::warn, "expected {}, received {}", hex_format(expected), hex_format(packet));
  return false;
}

}  // namespace fcwt
