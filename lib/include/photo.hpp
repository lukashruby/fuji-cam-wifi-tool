#pragma once

#include <cstdint>
#include <string>

#include "bytes.hpp"

namespace fcwt {

// Describes a file on the memory card.
struct photo_info {
  std::string name;      // e.g. DSCF0591.JPG
  std::string captured;  // e.g. 20160102T150136
  std::uint16_t format = 0;
  std::uint32_t size = 0;  // in bytes
  std::uint32_t width = 0;
  std::uint32_t height = 0;
};

// Parses the reply to image_info_by_index (a PTP ObjectInfo dataset), throws
// protocol_error.
photo_info parse_photo_info(byte_view packet);

}  // namespace fcwt
