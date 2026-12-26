#include "live.hpp"

#include <format>
#include <fstream>
#include <utility>

#include "comm.hpp"
#include "log.hpp"

namespace fcwt {

using namespace std::chrono_literals;

live_view::live_view(std::function<bool()> is_connected)
    : is_connected_(std::move(is_connected)),
      worker_([this](std::stop_token stop) { work(stop); }) {}

std::shared_ptr<live_frame const> live_view::next(std::uint64_t previous,
                                                  std::chrono::milliseconds timeout) {
  std::unique_lock lock(mutex_);
  if (!std::exchange(requested_, true)) changed_.notify_all();
  if (!changed_.wait_for(lock, timeout,
                         [&] { return latest_ != nullptr && latest_->number != previous; }))
    return nullptr;
  return latest_;
}

void live_view::work(std::stop_token stop) {
  while (!stop.stop_requested()) {
    bool requested = false;
    {
      std::unique_lock lock(mutex_);
      changed_.wait(lock, stop, [this] { return requested_; });
      requested = requested_;
    }
    if (requested && is_connected_()) {
      try {
        receive(stop);
      } catch (std::runtime_error const& error) {
        if (!stop.stop_requested() && is_connected_())
          log(log_level::warn, "live view interrupted: {}", error.what());
      }
      std::scoped_lock const lock(mutex_);
      latest_.reset();
    }
    // do not hurry, the camera may be about to disappear
    std::unique_lock lock(mutex_);
    changed_.wait_for(lock, stop, 500ms, [] { return false; });
  }
}

void live_view::receive(std::stop_token stop) {
  // First 14 bytes like:
  // uint32_t 0
  // uint32_t frame_no (increments one each time a frame is sent)
  // rest are 0s
  constexpr std::size_t header = 14;

  auto camera = connect_to_camera(
      jpg_stream_server_port, [this, stop] { return stop.stop_requested() || !is_connected_(); });

  static std::uint64_t number = 0;  // unique across connections, one worker only
  byte_buffer packet;
  bool first = true;
  while (true) {
    camera.receive_message(packet);
    bool const valid =
        packet.size() > header + 2 && packet[header] == 0xff && packet[header + 1] == 0xd8;
    if (std::exchange(first, false)) {
      log(log_level::info, "live: first frame {} bytes, {}", packet.size(),
          valid ? "JPEG ok" : "NOT a JPEG");
      camera.set_raw_log(false);  // do not flood the log with every frame
    }
    if (!valid) continue;

    auto const jpeg = byte_view(packet).subspan(header);
    auto frame = std::make_shared<live_frame const>(
        live_frame{.number = ++number, .jpeg = byte_buffer(jpeg.begin(), jpeg.end())});
    {
      std::scoped_lock const lock(mutex_);
      latest_ = std::move(frame);
    }
    changed_.notify_all();
  }
}

void save_frames(std::stop_token stop, live_view& live, std::filesystem::path const& directory) {
  std::filesystem::create_directories(directory);
  log(log_level::info, "saving frames to {}", directory.string());
  std::uint64_t previous = 0;
  for (unsigned image = 0; !stop.stop_requested();) {
    auto const frame = live.next(previous, 200ms);
    if (!frame) continue;
    previous = frame->number;
    auto const path = directory / std::format("img_{}.jpg", image++);
    std::ofstream file(path, std::ios::binary);
    file.write(reinterpret_cast<char const*>(frame->jpeg.data()), std::ssize(frame->jpeg));
    if (!file.flush()) throw std::runtime_error("failed to write " + path.string());
  }
}

}  // namespace fcwt
