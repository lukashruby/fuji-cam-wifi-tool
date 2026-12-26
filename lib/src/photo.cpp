#include "photo.hpp"

namespace fcwt {

namespace {

// Length in characters including the terminator, followed by UTF-16LE.
// Everything outside of printable ASCII is replaced.
std::string read_string(byte_reader& reader) {
  std::string text;
  auto const length = reader.u8();
  for (int i = 0; i < length; ++i) {
    auto const c = reader.u16();
    if (c != 0) text += c >= ' ' && c <= '~' ? static_cast<char>(c) : '_';
  }
  return text;
}

}  // namespace

photo_info parse_photo_info(byte_view packet) {
  byte_reader reader(packet);
  reader.take(8);  // message header
  photo_info info;
  reader.take(4);  // storage id
  info.format = reader.u16();
  reader.take(2);  // protection status
  info.size = reader.u32();
  reader.take(2 + 4 + 4 + 4);  // thumbnail format, size, width and height
  info.width = reader.u32();
  info.height = reader.u32();
  reader.take(4 + 4 + 2 + 4 + 4);  // depth, parent, association type and description, sequence
  info.name = read_string(reader);
  info.captured = read_string(reader);
  return info;
}

}  // namespace fcwt
