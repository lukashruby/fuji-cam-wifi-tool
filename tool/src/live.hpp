#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <stop_token>

#include "bytes.hpp"

namespace fcwt {

inline constexpr std::uint16_t live_http_port = 8899;

// Calls handler with every JPEG frame of the camera's live view until stop is
// requested. Throws connection_error when the connection is lost.
void for_each_frame(std::stop_token stop, std::function<void(byte_view jpeg)> const& handler);

// Stores every frame as directory/img_N.jpg
void save_frames(std::stop_token stop, std::filesystem::path const& directory);

// Serves the live view as MJPEG on http://127.0.0.1:8899/ and opens it in the
// browser on macOS.
void serve_live_view(std::stop_token stop);

}  // namespace fcwt
