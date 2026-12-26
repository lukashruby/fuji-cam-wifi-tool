#pragma once

#include <chrono>
#include <cstdint>
#include <functional>
#include <optional>
#include <string_view>
#include <vector>

#include "capabilities.hpp"
#include "comm.hpp"
#include "message.hpp"
#include "photo.hpp"
#include "settings.hpp"

namespace fcwt {

// Settings that can only be changed one step at a time.
enum class adjustment { aperture, shutter_speed, exposure_compensation };
enum class direction { decrement, increment };

// Remote control session. Commands return false (or nullopt) when the camera
// refuses them and throw connection_error or protocol_error when the
// connection is not usable any more; call reset() and connect() again then.
class camera {
 public:
  bool is_connected() const { return control_.is_open(); }

  // Registers with the camera and switches it to remote mode. The user has to
  // confirm a new client name on the camera.
  std::optional<std::vector<capability>> connect(std::string_view client_name,
                                                 interrupt_check interrupt = {});
  // Connects the channel that announces new pictures, optional.
  void connect_events();
  // Says goodbye to the camera and closes the connection.
  void disconnect();
  // Drops the connection.
  void reset() noexcept;

  // Why the last command was refused, e.g. response_busy.
  std::uint16_t last_result() const { return last_result_; }

  std::optional<current_properties> current_settings();
  bool set(property code, std::uint32_t value);
  bool step(adjustment what, direction where);
  bool set_focus_point(auto_focus_point point);
  bool unlock_focus();

  // Takes a picture and returns its preview, which is empty if the camera did
  // not provide one in time. exposure is the expected exposure time.
  std::optional<byte_buffer> shutter(std::chrono::milliseconds exposure);

  // Returns an id that has to be passed to stop_record.
  std::optional<std::uint32_t> start_record();
  bool stop_record(std::uint32_t record_id);

  // Stops remote control to give access to the pictures on the card and returns
  // their number. Pictures are numbered from 1. Other commands are only allowed
  // again after leave_gallery. The sequence is the one used by libfuji.
  std::uint32_t enter_gallery();
  void leave_gallery();
  std::optional<photo_info> info(std::uint32_t number);
  // Passes the file to sink in chunks, sink returns false to cancel.
  // Returns true if the whole file has been received.
  bool download(std::uint32_t number, std::uint32_t size,
                std::function<bool(byte_view chunk)> const& sink);

 private:
  void start_remote();
  std::optional<std::uint32_t> get(std::uint16_t code);
  bool set_raw(std::uint16_t code, byte_buffer value);

  void send(message const& msg);
  // Commands are repeated for a while if the camera is busy, which it is after
  // changing a setting or while focusing.
  bool command(message_type type, byte_buffer payload = {});
  bool wait_while_busy(std::chrono::steady_clock::time_point deadline);
  bool succeeded(std::uint32_t id, byte_view packet);
  std::optional<byte_buffer> query(message const& msg);

  tcp_socket control_;
  tcp_socket events_;
  interrupt_check interrupt_;
  std::uint16_t last_result_ = response_ok;
  std::uint32_t remote_id_ = 0;  // id of the camera_remote message
};

}  // namespace fcwt
