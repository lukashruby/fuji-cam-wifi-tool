#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string_view>
#include <vector>

#include "capabilities.hpp"
#include "comm.hpp"
#include "message.hpp"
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
  std::optional<std::vector<capability>> connect(std::string_view client_name);
  // Connects the channel that announces new pictures, optional.
  void connect_events();
  // Says goodbye to the camera and closes the connection.
  void disconnect();
  // Drops the connection.
  void reset() noexcept;

  std::optional<current_properties> current_settings();
  bool set(property code, std::uint32_t value);
  bool step(adjustment what, direction where);
  bool set_focus_point(auto_focus_point point);
  bool unlock_focus();

  // Takes a picture and stores its preview.
  bool shutter(std::filesystem::path const& thumbnail);

  // Returns an id that has to be passed to stop_record.
  std::optional<std::uint32_t> start_record();
  bool stop_record(std::uint32_t record_id);

 private:
  void send(message const& msg);
  bool command(message const& msg);
  bool command(message const& first, message const& second);
  std::optional<byte_buffer> query(message const& msg);

  tcp_socket control_;
  tcp_socket events_;
};

}  // namespace fcwt
