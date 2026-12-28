#include "message.hpp"

#include <atomic>
#include <cassert>
#include <utility>

#include "log.hpp"

namespace fcwt {

namespace {

constexpr std::uint16_t response_index = 3;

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

std::uint16_t response_code(std::uint32_t id, byte_view packet) {
  byte_reader reader(packet);
  auto const index = reader.u16();
  auto const code = reader.u16();
  if (index != response_index || reader.u32() != id)
    throw protocol_error("unexpected packet " + hex_format(packet));
  return code;
}

}  // namespace fcwt
