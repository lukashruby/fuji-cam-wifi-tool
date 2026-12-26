// Parses replies recorded from a Fujifilm X-T100 and checks the wire format.

#include <algorithm>
#include <fstream>
#include <ios>
#include <iostream>
#include <string>
#include <string_view>

#include "capabilities.hpp"
#include "log.hpp"
#include "message.hpp"
#include "photo.hpp"
#include "settings.hpp"

namespace {

using namespace fcwt;

int failures = 0;

void check(bool ok, std::string_view what) {
  if (ok) return;
  std::cerr << "FAILED: " << what << '\n';
  ++failures;
}

byte_buffer load(std::string const& name) {
  std::ifstream file(std::string(TEST_DATA_DIR) + "/" + name);
  byte_buffer data;
  for (unsigned value = 0; file >> std::hex >> value;)
    data.push_back(static_cast<std::uint8_t>(value));
  return data;
}

capability find(std::vector<capability> const& all, property code) {
  auto const it = std::ranges::find(all, code, &capability::code);
  check(it != all.end(), "capability " + to_string(code));
  return it == all.end() ? capability{} : *it;
}

void test_capabilities() {
  auto const packet = load("x-t100-capabilities.hex");
  check(packet.size() == 430, "capabilities fixture");
  auto const all = parse_capabilities(packet);
  check(all.size() == 10, "number of capabilities");
  check(find(all, property::iso).values.size() == 29, "ISO values");
  check(find(all, property::film_simulation).values.size() == 11, "film simulations");
  check(find(all, property::focus_point).value_form == form::range, "focus point is a range");
  check(!find(all, property::recmode_enable).writable, "recording mode is read only");

  // must neither crash nor read out of bounds
  for (std::size_t size = 0; size < packet.size(); ++size)
    parse_capabilities(byte_view(packet).first(size));
}

void test_settings() {
  auto const packet = load("x-t100-status.hex");
  auto const settings = parse_settings(packet);
  check(settings.camera_order.size() == 23, "number of settings");
  check(to_string(f_number{settings.get(property::aperture)}) == "5.6f", "aperture");
  check(to_string(property::film_simulation, settings.get(property::film_simulation)) == "Provia",
        "film simulation");
  check(settings.get(property::battery_level) == 0, "missing property");

  bool thrown = false;
  try {
    parse_settings(byte_view(packet).first(packet.size() - 1));
  } catch (protocol_error const&) {
    thrown = true;
  }
  check(thrown, "truncated settings are rejected");
}

void test_photo_info() {
  auto const packet = load("object-info.hex");
  auto const info = parse_photo_info(packet);
  check(info.name == "DSCF0575.JPG", "file name");
  check(info.captured == "20160102T132620", "capture date");
  check(info.format == 0x3801, "file format");
  check(info.size == 645753, "file size");
  check(info.width == 1776 && info.height == 1184, "picture size");

  for (std::size_t size = 0; size < packet.size(); ++size) {
    try {
      parse_photo_info(byte_view(packet).first(size));
    } catch (protocol_error const&) {
    }
  }
}

void test_values() {
  check(to_string(shutter_speed{0x80000000u | 125000}) == "1/125.0s", "short exposure");
  check(to_string(shutter_speed{30000}) == "30.0s", "long exposure");
  check(to_microseconds(shutter_speed{0x80000000u | 1000000}) == 1000.0, "1/1000 s");
  check(to_string(iso_level{0x80000000u | 6400}) == "  6400 (auto)", "auto ISO");
  check(to_string(iso_level{0xffffffff}) == "auto", "movie auto ISO");
  check(is_known_value(property::white_balance, 0x8006), "known white balance");
  check(!is_known_value(property::white_balance, 99), "unknown white balance");
  auto const point = auto_focus_point::from_raw(0x03020704);
  check(point.x == 7 && point.y == 4, "focus point");
}

void test_messages() {
  message const first{.type = message_type::two_part, .id = 0x01020304, .payload = {0x2a, 0xd0}};
  check(first.serialize() == byte_buffer{1, 0, 0x16, 0x10, 4, 3, 2, 1, 0x2a, 0xd0}, "serialize");
  auto const second = make_followup(first, le_bytes(800));
  check(second.serialize() == byte_buffer{2, 0, 0x16, 0x10, 4, 3, 2, 1, 0x20, 3, 0, 0},
        "second part");
  check(make_message(message_type::stop).id != make_message(message_type::stop).id, "unique ids");

  check(response_code(0x01020304, byte_buffer{3, 0, 1, 0x20, 4, 3, 2, 1}) == response_ok, "ok");
  check(response_code(5, byte_buffer{3, 0, 0x19, 0x20, 5, 0, 0, 0}) == response_busy, "busy");
  // the X-T100 adds the size after a download
  check(response_code(5, byte_buffer{3, 0, 1, 0x20, 5, 0, 0, 0, 0x62, 0xe4, 4, 0}) == response_ok,
        "response with a parameter");
  bool thrown = false;
  try {
    response_code(6, byte_buffer{3, 0, 1, 0x20, 5, 0, 0, 0});
  } catch (protocol_error const&) {
    thrown = true;
  }
  check(thrown, "response to another message");
}

}  // namespace

int main() {
  set_log_level(log_level{0});  // broken input is expected here
  test_capabilities();
  test_settings();
  test_photo_info();
  test_values();
  test_messages();
  if (failures == 0) std::cout << "all tests passed\n";
  return failures == 0 ? 0 : 1;
}
