#pragma once

#include <cstdint>
#include <string_view>

#include "bytes.hpp"

namespace fcwt {

enum class message_type : std::uint16_t {
  start = 0x1002,  // always the second message, don't know what it does yet
  stop = 0x1003,   // used before sending terminate

  image_info_by_index = 0x1008,  // PTP GetObjectInfo
  thumbnail_by_index = 0x100a,   // PTP GetThumb
  shutter = 0x100e,
  single_part = 0x1015,    // PTP GetDevicePropValue
  two_part = 0x1016,       // PTP SetDevicePropValue
  end_remote = 0x1018,     // PTP TerminateOpenCapture, needs the id of camera_remote
  full_image = 0x101b,     // PTP GetPartialObject
  camera_remote = 0x101c,  // PTP InitiateOpenCapture, last command before remote works

  start_record = 0x9020,  // start recording
  stop_record = 0x9021,   // stop recording video, needs the id of the start
                          // recording message to be passed as data

  camera_last_image = 0x9022,
  focus_point = 0x9026,          // updating focus point position
  focus_unlock = 0x9027,         // unlock the current focus point
  camera_capabilities = 0x902b,  // app uses it before camera_remote
  shutter_speed = 0x902c,        // relative adjustment of shutter speed
  aperture = 0x902d,             // relative adjustment of aperture by one third stop
  exposure_correction = 0x902e,  // relative adjustment of exposure correction
};

std::string_view to_string(message_type type);

struct message {
  std::uint16_t index = 1;  // 2 for the second half of a two_part message
  message_type type = {};
  std::uint32_t id = 0;
  byte_buffer payload;

  byte_buffer serialize() const;
};

// Creates a message with a fresh id.
message make_message(message_type type, byte_buffer payload = {});

// Creates the second half of a two_part message.
message make_followup(message const& first, byte_buffer payload);

// Is this packet a response (and not data)?
bool is_response(byte_view packet);

// Result codes, see PTP
inline constexpr std::uint16_t response_ok = 0x2001;
inline constexpr std::uint16_t response_busy = 0x2019;

// The result code of the response to message id, throws protocol_error if the
// packet is something else. Responses may have parameters, e.g. the size of a
// downloaded file.
std::uint16_t response_code(std::uint32_t id, byte_view packet);

}  // namespace fcwt
