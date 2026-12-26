#include "camera.hpp"

#include <algorithm>
#include <format>
#include <thread>
#include <utility>

#include "log.hpp"

namespace fcwt {

namespace {

constexpr std::uint16_t init_fail_packet = 5;  // PTP/IP, a reason code follows

// The first message sent to the camera, it has no regular message header.
byte_buffer make_hello(std::string_view client_name) {
  constexpr std::size_t name_bytes = 54;
  constexpr std::size_t max_characters = name_bytes / 2 - 1;
  byte_buffer hello = {0x01, 0x00, 0x00, 0x00, 0xf2, 0xe4, 0x53, 0x8f, 0xad, 0xa5, 0x48, 0x5d,
                       0x87, 0xb2, 0x7f, 0x0b, 0xd3, 0xd5, 0xde, 0xd0, 0x02, 0x78, 0xa8, 0xc0};
  auto const size = hello.size() + name_bytes;
  for (char const c : client_name.substr(0, max_characters))  // UTF-16LE
    append_le(hello, static_cast<std::uint16_t>(static_cast<unsigned char>(c)));
  hello.resize(size);
  return hello;
}

#if 0
uint8_t message4_1[] =
{
  0x01, 0x00, 0x16, 0x10,
  0x03, 0x00, 0x00, 0x00,
  0x01, 0xdf, 0x00, 0x00
};

uint8_t message4_2[] =
{
   0x02, 0x00, 0x16, 0x10,
   0x03, 0x00, 0x00, 0x00,
   0x05, 0x00 // 'receive mode': 0x08, 'browse mode': 0x08, 'geo mode': 0x0a
};

uint8_t message5[] =
{
  0x01, 0x00, 0x15, 0x10,
  0x04, 0x00, 0x00, 0x00,
  0x24, 0xdf, 0x00, 0x00 // 'receive mode': 0x21, 'browse mode': 0x22, 'geo mode': 0x31
};

uint8_t message6_1[] =
{
  0x01, 0x00, 0x16, 0x10,
  0x05, 0x00, 0x00, 0x00,
  0x24, 0xdf, 0x00, 0x00 // 'receive mode': 0x21, 'browse mode': 0x22, 'geo mode': 0x31
};

uint8_t message6_2[] =
{
  0x02, 0x00, 0x16, 0x10,
  0x05, 0x00, 0x00, 0x00,
  0x02, 0x00, 0x02, 0x00 // 'receive mode', 'browse mode': 0x03 0x00 0x00 0x00, 'geo mode': 0x02, 0x00, 0x00, 0x00
};

// these two probably configure something for the camera remote mode, maybe one enables the jpg stream? TODO!
uint8_t message9[] =
{
  0x01, 0x00, 0x2b, 0x90,
  0x08, 0x00, 0x00, 0x00
};

uint8_t message10[] =
{
  0x01, 0x00, 0x1c, 0x10,
  0x09, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00
};
#endif

// geo mode send position part 1
// 10:00:00:00: 01:00:16:10: 08:00:00:00: 00:d5:00:00
// geo mode send position part 2
// some UTF16 string with coordinates
// 9d:00:00:00:02:00:16:10:08:00:00:00:48:35:00:32:00:32:00:39:00:2e:00:31:00
// :33:00:31:00:38:00:34:00:38:00:2c:00:4e:00:20:00:30:00:31:00:33:00:32:00:32
// :00:2e:00:38:00:34:00:32:00:39:00:37:00:32:00:2c:00:45:00:20:00:30:00:30:00
// :30:00:30:00:30:00:2e:00:30:00:30:00:2c:00:4d:00:20:00:30:00:30:00:30:00:2e
// :00:30:00:2c:00:4b:00:20:00:32:00:30:00:31:00:36:00:3a:00:30:00:31:00:3a:00
// :30:00:33:00:20:00:31:00:35:00:3a:00:34:00:31:00:3a:00:34:00:30:00:2e:00:31:00:33:00:30:00:00:00

// receive mode
// first response of "status" message:
//    1a:00:00:00: 02:00:15:10: 2b:00:00:00: 02:00:00:df: 08:00:00:00:
//    20:d2:01:00: 00:00
// after that request image info
//    10:00:00:00: 01:00:08:10: 2c:00:00:00: 01:00:00:00
// -> 9a:00:00:00: 02:00:08:10: 2c:00:00:00: 01:00:00:10: 01:38:00:00:
// 68:81:08:00:
// 01:b9:42:29:00:00:40:01:00:00:f0:00:00:00:f0:06:00:00:a0:04:00:00:00:00:00:00:00:00:00:00:00:00:00:00:00:00:00:00:00:00:0d:44:00:53:00:43:00:46:00:30:00:35:00:39:00:31:00:2e:00:4a:00:50:00:47:00:00:00:10:32:00:30:00:31:00:36:00:30:00:31:00:30:00:32:00:54:00:31:00:35:00:30:00:31:00:33:00:36:00:00:00:00:0e:4f:00:72:00:69:00:65:00:6e:00:74:00:61:00:74:00:69:00:6f:00:6e:00:3a:00:31:00:00:00
// get actual image in full size
//    18:00:00:00: 01:00:1b:10: 30:00:00:00: 01:00:00:00: 00:00:00:00:
//    68:81:08:00 // last one is image id?
// -> image data
// -> 10:00:00:00: 03:00:01:20: 30:00:00:00: 68:81:08:00 // image complete

// browse mode
//    10:00:00:00: 01:00:08:10: 0c:00:00:00: 09:00:00:00 // last int is image
//    omdex?
// -> 9a:00:00:00: 02:00:08:10: 0c:00:00:00: 01:00:00:10: 01:38:00:00:
// 00:90:01:00:
// 01:b9:82:2b:00:00:40:01:00:00:f0:00:00:00:80:0d:00:00:00:09:00:00:00:00:00:00:00:00:00:00:00:00:00:00:00:00:00:00:00:00:0d:44:00:53:00:43:00:46:00:30:00:35:00:38:00:33:00:2e:00:4a:00:50:00:47:00:00:00:10:32:00:30:00:31:00:36:00:30:00:31:00:30:00:32:00:54:00:31:00:33:00:35:00:30:00:34:00:38:00:00:00:00:0e:4f:00:72:00:69:00:65:00:6e:00:74:00:61:00:74:00:69:00:6f:00:6e:00:3a:00:31:00:00:00
// get thumbnail
//    10:00:00:00: 01:00:0a:10: 0e:00:00:00: 09:00:00:00
// -> success
// get non-thumbnail, not sure what first msg is about
//    10:00:00:00: 01:00:16:10: 8e:00:00:00: 26:d2:00:00
//    0e:00:00:00: 02:00:16:10: 8e:00:00:00: 01:00
// -> success
// request image info
//    10:00:00:00: 01:00:08:10: 8f:00:00:00: 11:00:00:00 // last int is image
//    index?
// -> 9a:00:00:00: 02:00:08:10: 8f:00:00:00: 01:00:00:10: 01:38:00:00:
// 79:da:09:00:
// 01:b9:82:33:00:00:40:01:00:00:f0:00:00:00:f0:06:00:00:a0:04:00:00:00:00:00:00:00:00:00:00:00:00:00:00:00:00:00:00:00:00:0d:44:00:53:00:43:00:46:00:30:00:35:00:37:00:35:00:2e:00:4a:00:50:00:47:00:00:00:10:32:00:30:00:31:00:36:00:30:00:31:00:30:00:32:00:54:00:31:00:33:00:32:00:36:00:32:00:30:00:00:00:00:0e:4f:00:72:00:69:00:65:00:6e:00:74:00:61:00:74:00:69:00:6f:00:6e:00:3a:00:31:00:00:00
// request image
//    18:00:00:00: 01:00:1b:10: 91:00:00:00: 11:00:00:00: 00:00:00:00:
//    79:da:09:00 // last int is image id?
// -> 10:00:00:00: 03:00:01:20: 91:00:00:00: 79:da:09:00 // image complete

using namespace std::chrono_literals;

constexpr auto answer_timeout = 10s;
constexpr auto confirmation_timeout = 60s;  // the user may have to press OK
constexpr auto preview_timeout = 15s;
constexpr auto busy_timeout = 8s;
constexpr auto busy_interval = 150ms;

// Properties and values that select what the connection is used for, the names
// are from libfuji (https://github.com/petabyt/libfuji, MIT).
constexpr std::uint16_t object_count = 0xd222;
constexpr std::uint16_t correct_file_size = 0xd227;  // report real instead of 100 kB sizes
constexpr std::uint16_t camera_state = 0xdf00;
constexpr std::uint16_t client_state = 0xdf01;
constexpr std::uint16_t remote_version = 0xdf24;
constexpr std::uint16_t remote_gallery_version = 0xdf25;

constexpr std::uint16_t camera_state_remote = 6;
constexpr std::uint16_t client_state_remote = 5;
constexpr std::uint16_t client_state_gallery = 11;
constexpr std::uint32_t supported_remote_version = 0x000200ff;
constexpr std::uint32_t supported_gallery_version = 5;

constexpr std::uint16_t event_preview_available = 0xc001;

byte_buffer le_bytes16(std::uint16_t value) {
  byte_buffer out;
  append_le(out, value);
  return out;
}

// Sets a timeout for the current scope.
class timeout_scope {
 public:
  timeout_scope(tcp_socket& socket, std::chrono::milliseconds timeout)
      : socket_(socket), previous_(socket.timeout()) {
    socket_.set_timeout(timeout);
  }
  ~timeout_scope() { socket_.set_timeout(previous_); }
  timeout_scope(timeout_scope const&) = delete;
  timeout_scope& operator=(timeout_scope const&) = delete;

 private:
  tcp_socket& socket_;
  std::chrono::milliseconds previous_;
};

constexpr message_type message_for(adjustment what) {
  switch (what) {
    case adjustment::aperture: return message_type::aperture;
    case adjustment::shutter_speed: return message_type::shutter_speed;
    case adjustment::exposure_compensation: return message_type::exposure_correction;
  }
  std::unreachable();
}

}  // namespace

void camera::send(message const& msg) {
  auto const bytes = msg.serialize();
  log(log_level::debug, "send: {}({}) {}", to_string(msg.type), std::to_underlying(msg.type),
      hex_format(bytes));
  control_.send_message(bytes);
}

bool camera::succeeded(std::uint32_t id, byte_view packet) {
  last_result_ = response_code(id, packet);
  if (last_result_ != response_ok)
    log(log_level::debug, "message {} refused with 0x{:04x}", id, last_result_);
  return last_result_ == response_ok;
}

bool camera::wait_while_busy(std::chrono::steady_clock::time_point deadline) {
  if (last_result_ != response_busy || std::chrono::steady_clock::now() >= deadline) return false;
  if (interrupt_ && interrupt_()) throw connection_error("interrupted");
  std::this_thread::sleep_for(busy_interval);
  // The camera seems to update its state only when it is asked for it.
  quiet_scope const quiet;
  current_settings();
  return true;
}

bool camera::command(message_type type, byte_buffer payload) {
  auto const deadline = std::chrono::steady_clock::now() + busy_timeout;
  do {
    auto const msg = make_message(type, payload);
    send(msg);
    if (succeeded(msg.id, control_.receive_message())) return true;
  } while (wait_while_busy(deadline));
  return false;
}

// The camera answers with a data packet followed by a response.
std::optional<byte_buffer> camera::query(message const& msg) {
  send(msg);
  auto data = control_.receive_message();
  if (is_response(data)) {
    succeeded(msg.id, data);
    return std::nullopt;
  }
  if (!succeeded(msg.id, control_.receive_message())) return std::nullopt;
  return data;
}

std::optional<std::uint32_t> camera::get(std::uint16_t code) {
  auto const reply = query(make_message(message_type::single_part, le_bytes(code)));
  if (!reply || reply->size() <= 8) return std::nullopt;
  auto const value = byte_view(*reply).subspan(8);
  return byte_reader(value).read_uint(std::min<std::size_t>(value.size(), 4));
}

bool camera::set_raw(std::uint16_t code, byte_buffer value) {
  auto const deadline = std::chrono::steady_clock::now() + busy_timeout;
  do {
    auto const first = make_message(message_type::two_part, le_bytes(code));
    send(first);
    send(make_followup(first, value));
    if (succeeded(first.id, control_.receive_message())) return true;
  } while (wait_while_busy(deadline));
  return false;
}

std::optional<std::vector<capability>> camera::connect(std::string_view client_name,
                                                       interrupt_check interrupt) {
  reset();
  interrupt_ = std::move(interrupt);
  control_ = connect_to_camera(control_server_port, interrupt_);
  control_.set_timeout(answer_timeout);
  timeout_scope const patience(control_, confirmation_timeout);

  log(log_level::info, "send hello");
  control_.send_message(make_hello(client_name));
  auto const reply = control_.receive_message();
  log(log_level::info, "hello response: {} bytes {}", reply.size(), hex_format(reply));
  if (reply.size() < 4 || byte_reader(reply).u32() == init_fail_packet) {
    log(log_level::error, "Camera refused the registration, check its screen and retry");
    reset();
    return std::nullopt;
  }

  command(message_type::start, {0x01, 0x00, 0x00, 0x00});
  set_raw(client_state, le_bytes16(client_state_remote));
  get(remote_version);
  set_raw(remote_version, le_bytes(supported_remote_version));

  auto const capabilities = query(make_message(message_type::camera_capabilities));
  start_remote();
  return capabilities ? parse_capabilities(*capabilities) : std::vector<capability>{};
}

void camera::start_remote() {
  auto const request = make_message(message_type::camera_remote, byte_buffer(8));
  remote_id_ = request.id;
  send(request);
  if (!succeeded(request.id, control_.receive_message()))
    throw connection_error("the camera did not start remote control");
}

void camera::connect_events() {
  events_ = connect_to_camera(async_response_server_port, interrupt_);
  events_.set_timeout(answer_timeout);
}

void camera::disconnect() {
  if (!is_connected()) return;
  log(log_level::info, "disconnecting");
  command(message_type::stop);
  control_.send_message(le_bytes(0xffffffff));
  reset();
}

void camera::reset() noexcept {
  control_.close();
  events_.close();
}

std::optional<current_properties> camera::current_settings() {
  auto const reply = query(make_message(message_type::single_part, {0x12, 0xd2, 0x00, 0x00}));
  if (!reply) return std::nullopt;
  log(log_level::debug2, "Status: {} bytes {}", reply->size(), hex_format(*reply));
  return parse_settings(*reply);
}

bool camera::set(property code, std::uint32_t value) {
  return set_raw(std::to_underlying(code), le_bytes(value));
}

bool camera::step(adjustment what, direction where) {
  return command(message_for(what), le_bytes(where == direction::increment ? 1 : 0));
}

bool camera::set_focus_point(auto_focus_point point) {
  return command(message_type::focus_point, {point.y, point.x, 0x02, 0x03});
}

bool camera::unlock_focus() { return command(message_type::focus_unlock); }

std::optional<byte_buffer> camera::shutter(std::chrono::milliseconds exposure) {
  log(log_level::info, "shutter");
  // noise reduction can take as long as the exposure itself
  auto const patience = 2 * exposure + preview_timeout;
  timeout_scope const slow_control(control_, patience);

  while (events_.wait_readable(0ms)) events_.receive_message();  // leftovers
  if (!command(message_type::shutter, byte_buffer(8))) return std::nullopt;

  if (events_.is_open()) {
    // The preview is ready after the second event at the latest.
    auto const deadline = std::chrono::steady_clock::now() + patience;
    for (int received = 0; received < 2;) {
      auto const left = std::chrono::duration_cast<std::chrono::milliseconds>(
          deadline - std::chrono::steady_clock::now());
      if (!events_.wait_readable(std::max(left, std::chrono::milliseconds(0)))) {
        log(log_level::warn, "the camera did not announce a preview");
        return byte_buffer{};
      }
      auto const event = events_.receive_message();
      log(log_level::debug, "event {}", hex_format(event));
      ++received;
      if (event.size() >= 4 && (event[2] | event[3] << 8) == event_preview_available) break;
    }
  }

  auto image = query(make_message(message_type::camera_last_image));
  if (!image) return byte_buffer{};
  log(log_level::info, "received {} bytes (preview)", image->size());
  constexpr std::ptrdiff_t header = 8;
  image->erase(image->begin(),
               image->begin() + std::min<std::ptrdiff_t>(header, std::ssize(*image)));
  return image;
}

std::optional<std::uint32_t> camera::start_record() {
  log(log_level::info, "start_record");
  auto const request = make_message(message_type::start_record, byte_buffer(8));
  send(request);
  if (!succeeded(request.id, control_.receive_message())) return std::nullopt;
  return request.id;
}

bool camera::stop_record(std::uint32_t record_id) {
  log(log_level::info, "stop_record");
  return command(message_type::stop_record, le_bytes(record_id));
}

std::uint32_t camera::enter_gallery() {
  log(log_level::info, "switching to the gallery");
  current_settings();
  if (!command(message_type::end_remote, le_bytes(remote_id_)))
    log(log_level::warn, "the camera did not end remote control");
  set_raw(camera_state, le_bytes16(camera_state_remote));
  current_settings();
  auto settings = current_settings();
  if (!set_raw(client_state, le_bytes16(client_state_gallery)))
    throw connection_error("the camera did not switch to the gallery");
  if (auto const update = current_settings()) settings = update;
  get(remote_gallery_version);
  set_raw(remote_gallery_version, le_bytes(supported_gallery_version));
  if (auto const update = current_settings(); update && update->get(property{object_count}) != 0)
    settings = update;

  auto count = settings ? settings->get(property{object_count}) : 0;
  if (count == 0) count = get(object_count).value_or(0);
  set_raw(correct_file_size, le_bytes16(1));
  log(log_level::info, "{} pictures on the card", count);
  return count;
}

void camera::leave_gallery() {
  log(log_level::info, "switching back to remote control");
  set_raw(correct_file_size, le_bytes16(0));
  set_raw(camera_state, le_bytes16(camera_state_remote));
  current_settings();
  if (!set_raw(client_state, le_bytes16(client_state_remote)))
    throw connection_error("the camera did not switch back to remote control");
  get(remote_version);
  set_raw(remote_version, le_bytes(supported_remote_version));
  current_settings();
  query(make_message(message_type::camera_capabilities));
  start_remote();
}

std::optional<photo_info> camera::info(std::uint32_t number) {
  auto const reply = query(make_message(message_type::image_info_by_index, le_bytes(number)));
  if (!reply) return std::nullopt;
  log(log_level::debug, "picture {}: {}", number, hex_format(*reply));
  return parse_photo_info(*reply);
}

bool camera::download(std::uint32_t number, std::uint32_t size,
                      std::function<bool(byte_view chunk)> const& sink) {
  constexpr std::uint32_t max_chunk = 1024 * 1024;
  bool const raw_log = control_.raw_log();
  for (std::uint32_t offset = 0; offset < size;) {
    byte_buffer parameters = le_bytes(number);
    append_le(parameters, offset);
    append_le(parameters, std::min(max_chunk, size - offset));
    control_.set_raw_log(false);
    auto const reply = query(make_message(message_type::full_image, std::move(parameters)));
    control_.set_raw_log(raw_log);
    if (!reply || reply->size() <= 8) return false;
    auto const chunk = byte_view(*reply).subspan(8);
    if (chunk.size() > size - offset) throw protocol_error("the camera sent too much data");
    if (!sink(chunk)) return false;
    offset += static_cast<std::uint32_t>(chunk.size());
  }
  return true;
}

}  // namespace fcwt
