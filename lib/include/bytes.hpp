#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <vector>

namespace fcwt {

using byte_buffer = std::vector<std::uint8_t>;
using byte_view = std::span<std::uint8_t const>;

// The peer sent something that does not follow the protocol.
struct protocol_error : std::runtime_error {
  using std::runtime_error::runtime_error;
};

// Everything on the wire is little endian, independent of the host.
template <std::unsigned_integral T>
void append_le(byte_buffer& out, T value) {
  for (std::size_t i = 0; i < sizeof(T); ++i)
    out.push_back(static_cast<std::uint8_t>(value >> (8 * i)));
}

inline byte_buffer le_bytes(std::uint32_t value) {
  byte_buffer out;
  append_le(out, value);
  return out;
}

// Bounds checked little endian reader.
class byte_reader {
 public:
  explicit byte_reader(byte_view data) : data_(data) {}

  std::size_t remaining() const { return data_.size(); }

  byte_view take(std::size_t count) {
    if (count > data_.size()) throw protocol_error("message is too short");
    auto const head = data_.first(count);
    data_ = data_.subspan(count);
    return head;
  }

  // reads an unsigned integer that is `width` (at most 4) bytes wide
  std::uint32_t read_uint(std::size_t width) {
    std::uint32_t value = 0;
    std::size_t shift = 0;
    for (auto const byte : take(width)) {
      value |= static_cast<std::uint32_t>(byte) << shift;
      shift += 8;
    }
    return value;
  }

  std::uint8_t u8() { return static_cast<std::uint8_t>(read_uint(1)); }
  std::uint16_t u16() { return static_cast<std::uint16_t>(read_uint(2)); }
  std::uint32_t u32() { return read_uint(4); }

 private:
  byte_view data_;
};

}  // namespace fcwt
