#pragma once

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <stop_token>
#include <thread>

#include "bytes.hpp"

namespace fcwt {

struct live_frame {
  std::uint64_t number = 0;
  byte_buffer jpeg;
};

// Receives the camera's live view and hands the most recent frame over to any
// number of readers. Starts with the first reader and then runs as long as the
// camera is connected, because it is not known whether cameras accept a second
// connection.
class live_view {
 public:
  explicit live_view(std::function<bool()> is_connected);

  // Waits for a frame other than number previous, returns null if there is
  // none in time.
  std::shared_ptr<live_frame const> next(std::uint64_t previous, std::chrono::milliseconds timeout);

 private:
  void work(std::stop_token stop);
  void receive(std::stop_token stop);

  std::function<bool()> const is_connected_;
  std::mutex mutex_;
  std::condition_variable_any changed_;
  std::shared_ptr<live_frame const> latest_;
  bool requested_ = false;
  std::jthread worker_;  // last, so that it is joined first
};

// Stores every frame as directory/img_N.jpg
void save_frames(std::stop_token stop, live_view& live, std::filesystem::path const& directory);

}  // namespace fcwt
