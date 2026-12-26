#ifndef FUJI_CAM_WIFI_TOOL_LIVE_HPP
#define FUJI_CAM_WIFI_TOOL_LIVE_HPP

#include <atomic>

namespace fcwt {

const int live_http_port = 8899;

// Reads the camera's live view and serves it as MJPEG on
// http://127.0.0.1:8899/ until flag becomes false.
void live_view_main(std::atomic<bool>& flag);

}  // namespace fcwt

#endif
