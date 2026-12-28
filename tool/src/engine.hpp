#pragma once

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <stop_token>
#include <string>
#include <thread>
#include <vector>

#include "camera.hpp"

namespace fcwt {

// The request cannot be fulfilled, the connection is fine though.
struct command_error : std::runtime_error {
  using std::runtime_error::runtime_error;
};

enum class connection_state { disconnected, connecting, connected };

struct timelapse_status {
  unsigned total = 0;
  unsigned taken = 0;
  unsigned missed = 0;  // failed or not possible in time
  std::chrono::seconds next_in{0};
  bool active = false;
};

struct engine_status {
  connection_state state = connection_state::disconnected;
  std::string problem;   // last connection problem, empty if there is none
  std::string activity;  // what the camera is busy with, empty if idle
  std::vector<capability> capabilities;
  current_properties settings;
  timelapse_status timelapse;
  bool recording = false;
  bool save_pictures = false;
  std::uint64_t preview_id = 0;  // changes with every new preview
  std::string last_file;         // most recently downloaded picture
};

// Owns the camera. All communication happens in one thread that also keeps
// the settings up to date, reconnects and runs the time-lapse. Requests throw
// command_error or connection_error and can be used from any thread.
class engine {
 public:
  explicit engine(std::filesystem::path picture_directory);
  ~engine();
  engine(engine const&) = delete;
  engine& operator=(engine const&) = delete;

  // Connects and stays connected until disconnect is called. Throws if the
  // first attempt fails, further attempts are made in the background.
  void connect();
  void disconnect();

  engine_status status() const;
  bool is_connected() const;
  std::shared_ptr<byte_buffer const> preview() const;  // may be null

  current_properties refresh();
  void set(property code, std::uint32_t value);
  void step(adjustment what, direction where);
  // Steps until the value is reached or passed. Aperture in 1/100, shutter
  // speed in microseconds, exposure compensation in 1/1000 EV.
  void step_to(adjustment what, double target);
  void set_focus_point(auto_focus_point point);
  void unlock_focus();
  void start_record();
  void stop_record();

  void shutter();
  // Takes frames pictures, thirds/3 EV apart.
  void bracket(int frames, int thirds);
  void start_timelapse(unsigned total, std::chrono::seconds interval);
  // Stops the time-lapse and bracketing after the current picture.
  void cancel();

  // Downloads the latest picture in full size.
  std::filesystem::path download_latest();
  // Download every picture after it has been taken.
  void set_save_pictures(bool enabled);

 private:
  using clock = std::chrono::steady_clock;

  struct task {
    std::string activity;
    std::function<void()> body;
    std::promise<void> done;
  };
  struct timelapse {
    unsigned total;
    std::chrono::seconds interval;
    clock::time_point next;
    unsigned slot = 0;  // pictures that should have been taken by now
  };

  void submit(std::string activity, std::function<void()> body);

  // Everything below runs in the worker thread.
  void work(std::stop_token stop);
  void try_connect();
  void lost(std::string const& reason);
  void run(task& next);
  void run_timelapse();
  void refresh_settings();
  void require(bool success, char const* what);
  void do_step_to(adjustment what, double target);
  void take_picture();
  void do_bracket(int frames, int thirds);
  std::filesystem::path do_download();
  std::filesystem::path store(std::uint32_t number, photo_info const& info);
  double value_of(adjustment what) const;

  std::filesystem::path const picture_directory_;
  camera camera_;                           // worker thread only
  std::optional<std::uint32_t> record_id_;  // worker thread only
  clock::time_point retry_at_;              // worker thread only
  std::chrono::seconds retry_delay_{1};     // worker thread only

  mutable std::mutex mutex_;  // protects everything below
  std::condition_variable_any changed_;
  engine_status status_;
  std::shared_ptr<byte_buffer const> preview_;
  std::deque<task> tasks_;
  std::optional<timelapse> timelapse_;
  bool wanted_ = false;
  bool cancelled_ = false;
  unsigned attempts_ = 0;                        // finished connection attempts
  std::optional<clock::time_point> give_up_at_;  // when shutting down

  std::jthread worker_;  // last, so that it is joined first
};

}  // namespace fcwt
