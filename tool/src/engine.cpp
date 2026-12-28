#include "engine.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <format>
#include <fstream>
#include <iterator>
#include <tuple>
#include <utility>

#include "log.hpp"

namespace fcwt {

namespace {

using namespace std::chrono_literals;

constexpr char client_name[] = "HackedClient";
constexpr auto poll_interval = 1s;
constexpr auto max_retry_delay = 10s;
constexpr auto shutdown_patience = 3s;
constexpr std::uint16_t jpeg_format = 0x3801;

std::int32_t to_thirds(double millis) {
  return static_cast<std::int32_t>(std::lround(millis * 3 / 1000));
}
double from_thirds(int thirds) { return std::round(thirds * 1000.0 / 3); }

// The name comes from the camera, do not let it escape the directory.
std::string safe_name(std::string name) {
  std::ranges::replace_if(
      name, [](unsigned char c) { return !std::isalnum(c) && c != '.' && c != '_' && c != '-'; },
      '_');
  if (name.empty() || name.front() == '.') name.insert(0, "picture");
  return name;
}

}  // namespace

engine::engine(std::filesystem::path picture_directory)
    : picture_directory_(std::move(picture_directory)),
      worker_([this](std::stop_token stop) { work(stop); }) {}

engine::~engine() {
  {
    std::scoped_lock const lock(mutex_);
    give_up_at_ = clock::now() + shutdown_patience;
    cancelled_ = true;
  }
  worker_.request_stop();
}

void engine::connect() {
  std::unique_lock lock(mutex_);
  wanted_ = true;
  if (status_.state == connection_state::connected) return;
  auto const attempts = attempts_;
  changed_.notify_all();
  changed_.wait(lock, [&] { return attempts_ != attempts || !wanted_; });
  if (status_.state != connection_state::connected)
    throw command_error(status_.problem + ", trying again in the background");
}

void engine::disconnect() {
  std::unique_lock lock(mutex_);
  wanted_ = false;
  cancelled_ = true;
  timelapse_.reset();
  status_.timelapse.active = false;
  changed_.notify_all();
  changed_.wait(lock, [&] { return wanted_ || status_.state == connection_state::disconnected; });
}

engine_status engine::status() const {
  std::scoped_lock const lock(mutex_);
  auto status = status_;
  if (timelapse_)
    status.timelapse.next_in =
        std::max(0s, std::chrono::ceil<std::chrono::seconds>(timelapse_->next - clock::now()));
  return status;
}

bool engine::is_connected() const {
  std::scoped_lock const lock(mutex_);
  return status_.state == connection_state::connected;
}

std::shared_ptr<byte_buffer const> engine::preview() const {
  std::scoped_lock const lock(mutex_);
  return preview_;
}

void engine::submit(std::string activity, std::function<void()> body) {
  std::future<void> done;
  {
    std::scoped_lock const lock(mutex_);
    if (status_.state != connection_state::connected || give_up_at_)
      throw command_error("Not connected, use connect first");
    tasks_.push_back({.activity = std::move(activity), .body = std::move(body), .done = {}});
    done = tasks_.back().done.get_future();
  }
  changed_.notify_all();
  done.get();
}

current_properties engine::refresh() {
  submit("", [this] { refresh_settings(); });
  return status().settings;
}

void engine::set(property code, std::uint32_t value) {
  submit("changing settings", [=, this] {
    require(camera_.set(code, value), "change the setting");
    refresh_settings();
  });
}

void engine::step(adjustment what, direction where) {
  submit("changing settings", [=, this] {
    require(camera_.step(what, where), "change the setting");
    refresh_settings();
  });
}

void engine::step_to(adjustment what, double target) {
  submit("changing settings", [=, this] { do_step_to(what, target); });
}

void engine::set_focus_point(auto_focus_point point) {
  submit("focusing", [=, this] {
    require(camera_.set_focus_point(point), "focus");
    refresh_settings();
  });
}

void engine::unlock_focus() {
  submit("", [this] {
    require(camera_.unlock_focus(), "unlock the focus");
    refresh_settings();
  });
}

void engine::start_record() {
  submit("", [this] {
    if (record_id_) throw command_error("Already recording, issue stop_record first");
    record_id_ = camera_.start_record();
    require(record_id_.has_value(), "start recording");
    std::scoped_lock const lock(mutex_);
    status_.recording = true;
  });
}

void engine::stop_record() {
  submit("", [this] {
    if (!record_id_) throw command_error("Not recording, issue start_record first");
    require(camera_.stop_record(*record_id_), "stop recording");
    record_id_.reset();
    std::scoped_lock const lock(mutex_);
    status_.recording = false;
  });
}

void engine::shutter() {
  submit("taking a picture", [this] { take_picture(); });
}

void engine::bracket(int frames, int thirds) {
  if (frames < 3 || frames > 9 || frames % 2 == 0 || thirds < 1)
    throw command_error("Bracketing needs 3, 5, 7 or 9 pictures at least 1/3 EV apart");
  {
    std::scoped_lock const lock(mutex_);
    cancelled_ = false;
  }
  submit("bracketing", [=, this] { do_bracket(frames, thirds); });
}

void engine::start_timelapse(unsigned total, std::chrono::seconds interval) {
  if (total == 0 || interval < 1s || interval > 24h)
    throw command_error("The time-lapse needs at least one picture and an interval of 1-86400 s");
  std::scoped_lock const lock(mutex_);
  if (status_.state != connection_state::connected)
    throw command_error("Not connected, use connect first");
  if (timelapse_) throw command_error("A time-lapse is already running, use cancel first");
  timelapse_ = {.total = total, .interval = interval, .next = clock::now()};
  status_.timelapse = {.total = total, .active = true};
  changed_.notify_all();
}

void engine::cancel() {
  std::scoped_lock const lock(mutex_);
  cancelled_ = true;
  timelapse_.reset();
  status_.timelapse.active = false;
  changed_.notify_all();
}

std::filesystem::path engine::download_latest() {
  std::filesystem::path path;
  submit("downloading", [&, this] { path = do_download(); });
  return path;
}

void engine::set_save_pictures(bool enabled) {
  std::scoped_lock const lock(mutex_);
  status_.save_pictures = enabled;
}

void engine::work(std::stop_token stop) {
  auto next_poll = clock::now();
  std::unique_lock lock(mutex_);
  while (!stop.stop_requested()) {
    bool const connected = status_.state == connection_state::connected;
    if (connected && !wanted_) {
      lock.unlock();
      try {
        camera_.disconnect();
      } catch (std::runtime_error const& error) {
        log(log_level::warn, "disconnect failed: {}", error.what());
      }
      lost("");
      lock.lock();
    } else if (!connected && !wanted_) {
      if (status_.state != connection_state::disconnected) {
        status_.state = connection_state::disconnected;
        changed_.notify_all();
      }
      changed_.wait(lock, stop, [this] { return wanted_; });
    } else if (!connected) {
      if (clock::now() < retry_at_) {
        changed_.wait_until(lock, stop, retry_at_, [this] { return !wanted_; });
        continue;
      }
      status_.state = connection_state::connecting;
      lock.unlock();
      try_connect();
      next_poll = clock::now() + poll_interval;
      lock.lock();
    } else if (!tasks_.empty()) {
      auto next = std::move(tasks_.front());
      tasks_.pop_front();
      status_.activity = next.activity;
      lock.unlock();
      run(next);
      next_poll = clock::now() + poll_interval;
      lock.lock();
      status_.activity.clear();
    } else if (timelapse_ && clock::now() >= timelapse_->next) {
      status_.activity = "taking a picture";
      lock.unlock();
      run_timelapse();
      lock.lock();
      status_.activity.clear();
    } else if (clock::now() >= next_poll) {
      lock.unlock();
      try {
        quiet_scope const quiet;
        refresh_settings();
      } catch (command_error const& error) {
        log(log_level::warn, "{}", error.what());
      } catch (std::runtime_error const& error) {
        lost(error.what());
      }
      next_poll = clock::now() + poll_interval;
      lock.lock();
    } else {
      auto const wake_up = timelapse_ ? std::min(next_poll, timelapse_->next) : next_poll;
      changed_.wait_until(lock, stop, wake_up, [this] {
        return !tasks_.empty() || !wanted_ ||
               (timelapse_ && timelapse_->slot == 0 && clock::now() >= timelapse_->next);
      });
    }
  }
  bool const connected = status_.state == connection_state::connected;
  lock.unlock();
  if (connected) {
    try {
      camera_.disconnect();
    } catch (std::runtime_error const& error) {
      log(log_level::warn, "disconnect failed: {}", error.what());
    }
  }
  {
    std::scoped_lock const final_lock(mutex_);
    wanted_ = false;
  }
  lost("");
}

void engine::try_connect() {
  std::string problem;
  try {
    auto capabilities = camera_.connect(client_name, [this] {
      std::scoped_lock const lock(mutex_);
      if (give_up_at_) return clock::now() >= *give_up_at_;
      return !wanted_ && status_.state == connection_state::connecting;
    });
    if (capabilities) {
      auto settings = camera_.current_settings();
      try {
        camera_.connect_events();
      } catch (connection_error const& error) {
        log(log_level::warn, "no event channel: {}", error.what());
      }
      std::scoped_lock const lock(mutex_);
      status_.capabilities = std::move(*capabilities);
      if (settings) status_.settings = std::move(*settings);
      status_.state = connection_state::connected;
      status_.problem.clear();
      retry_delay_ = 1s;
      ++attempts_;
      changed_.notify_all();
      log(log_level::info, "connected to the camera");
      return;
    }
    problem = "The camera refused the registration, check its screen";
  } catch (std::runtime_error const& error) {
    problem = std::format("No connection: {}", error.what());
  }
  lost(problem);
}

void engine::lost(std::string const& reason) {
  camera_.reset();
  record_id_.reset();

  std::deque<task> abandoned;
  {
    std::scoped_lock const lock(mutex_);
    abandoned.swap(tasks_);
    status_.state = wanted_ ? connection_state::connecting : connection_state::disconnected;
    status_.problem = reason;
    status_.recording = false;
    ++attempts_;
    retry_at_ = clock::now() + retry_delay_;
    retry_delay_ = std::min<std::chrono::seconds>(2 * retry_delay_, max_retry_delay);
    if (!wanted_) retry_at_ = {}, retry_delay_ = 1s;
  }
  changed_.notify_all();
  if (!reason.empty()) log(log_level::error, "{}", reason);
  for (auto& t : abandoned)
    t.done.set_exception(std::make_exception_ptr(connection_error("the connection was lost")));
}

void engine::run(task& next) {
  try {
    next.body();
    next.done.set_value();
  } catch (command_error const&) {
    next.done.set_exception(std::current_exception());
  } catch (std::filesystem::filesystem_error const& error) {
    next.done.set_exception(std::make_exception_ptr(command_error(error.what())));
  } catch (std::runtime_error const& error) {  // connection_error, protocol_error
    auto const problem = std::current_exception();
    lost(std::format("Connection lost: {}", error.what()));
    next.done.set_exception(problem);
  }
}

void engine::run_timelapse() {
  bool taken = false;
  std::optional<std::string> connection_problem;
  try {
    take_picture();
    taken = true;
  } catch (command_error const& error) {
    log(log_level::warn, "time-lapse: {}", error.what());
  } catch (std::filesystem::filesystem_error const& error) {
    log(log_level::error, "time-lapse: {}", error.what());
    taken = true;  // it is still on the card
  } catch (std::runtime_error const& error) {
    connection_problem = std::format("Connection lost: {}", error.what());
  }
  {
    std::scoped_lock const lock(mutex_);
    if (timelapse_) {  // not cancelled in the meantime
      auto& job = *timelapse_;
      ++(taken ? status_.timelapse.taken : status_.timelapse.missed);
      ++job.slot;
      job.next += job.interval;
      // Keep the rhythm if the picture took longer than the interval.
      while (job.slot < job.total && job.next < clock::now()) {
        ++status_.timelapse.missed;
        ++job.slot;
        job.next += job.interval;
      }
      if (job.slot >= job.total) {
        log(log_level::info, "time-lapse finished: {} taken, {} missed", status_.timelapse.taken,
            status_.timelapse.missed);
        timelapse_.reset();
        status_.timelapse.active = false;
      }
    }
  }
  if (connection_problem) lost(*connection_problem);
}

void engine::refresh_settings() {
  auto settings = camera_.current_settings();
  require(settings.has_value(), "read the settings");
  std::scoped_lock const lock(mutex_);
  status_.settings = std::move(*settings);
}

void engine::require(bool success, char const* what) {
  if (success) return;
  if (camera_.last_result() == response_busy)
    throw command_error(std::format("The camera is too busy to {}", what));
  throw command_error(
      std::format("The camera refused to {} (0x{:04x})", what, camera_.last_result()));
}

double engine::value_of(adjustment what) const {
  std::scoped_lock const lock(mutex_);
  auto const& settings = status_.settings;
  switch (what) {
    case adjustment::aperture: return settings.get(property::aperture);
    case adjustment::shutter_speed:
      return to_microseconds(shutter_speed{settings.get(property::shutter_speed)});
    case adjustment::exposure_compensation:
      return static_cast<std::int16_t>(settings.get(property::exposure_compensation));
  }
  std::unreachable();
}

void engine::do_step_to(adjustment what, double target) {
  refresh_settings();
  double current = value_of(what);
  if (current == target) return;

  bool const upwards = target > current;
  // incrementing the shutter speed makes the exposure time shorter
  bool const increment = upwards != (what == adjustment::shutter_speed);
  auto const where = increment ? direction::increment : direction::decrement;
  while (true) {
    require(camera_.step(what, where), "change the setting");
    refresh_settings();
    double const previous = std::exchange(current, value_of(what));
    if (current == previous || current == target || (target > current) != upwards) return;
  }
}

void engine::take_picture() {
  auto const exposure = std::chrono::milliseconds(
      static_cast<std::int64_t>(value_of(adjustment::shutter_speed) / 1000));
  auto preview = camera_.shutter(exposure);
  require(preview.has_value(), "take a picture, maybe it cannot focus");

  bool save = false;
  {
    std::scoped_lock const lock(mutex_);
    if (!preview->empty()) {
      preview_ = std::make_shared<byte_buffer const>(std::move(*preview));
      ++status_.preview_id;
    }
    save = status_.save_pictures;
  }
  if (save) do_download();
  refresh_settings();
}

void engine::do_bracket(int frames, int thirds) {
  refresh_settings();
  std::uint32_t mode = 0;
  {
    std::scoped_lock const lock(mutex_);
    mode = status_.settings.get(property::shooting_mode);
  }
  if (mode == std::to_underlying(shooting_mode::manual))
    throw command_error("Bracketing uses the exposure compensation, choose P, A or S");

  int const base = to_thirds(value_of(adjustment::exposure_compensation));
  int const reach = frames / 2 * thirds;
  if (base - reach < -15 || base + reach > 15)
    throw command_error("Bracketing would exceed the range of -5 to +5 EV");

  auto const adjust = [this](int target) {
    do_step_to(adjustment::exposure_compensation, from_thirds(target));
    if (to_thirds(value_of(adjustment::exposure_compensation)) != target)
      throw command_error("The camera did not accept the exposure compensation");
  };
  try {
    for (int i = 0; i < frames; ++i) {
      {
        std::scoped_lock const lock(mutex_);
        if (cancelled_) throw command_error("Cancelled");
      }
      int const distance = (i + 1) / 2 * thirds;  // 0, -1, +1, -2, +2, ...
      adjust(i % 2 == 1 ? base - distance : base + distance);
      take_picture();
    }
  } catch (command_error const&) {
    adjust(base);
    throw;
  }
  adjust(base);
}

std::filesystem::path engine::do_download() {
  auto const count = camera_.enter_gallery();
  std::filesystem::path path;
  std::exception_ptr problem;
  try {
    if (count == 0) throw command_error("There are no pictures on the card");

    // It is not documented on which end new pictures are added.
    std::uint32_t best = 0;
    photo_info best_info;
    auto const rank = [](photo_info const& info, std::uint32_t number) {
      return std::tuple(info.captured, info.format == jpeg_format, number);
    };
    std::vector<std::uint32_t> candidates = {1, 2, count - 1, count};
    std::ranges::sort(candidates);
    auto const duplicates = std::ranges::unique(candidates);
    candidates.erase(duplicates.begin(), duplicates.end());
    for (auto const number : candidates) {
      if (number < 1 || number > count) continue;
      auto info = camera_.info(number);
      if (info && (best == 0 || rank(*info, number) > rank(best_info, best))) {
        best = number;
        best_info = std::move(*info);
      }
    }
    if (best == 0) throw command_error("The camera did not describe its pictures");
    path = store(best, best_info);
  } catch (command_error const&) {
    problem = std::current_exception();
  } catch (std::filesystem::filesystem_error const&) {
    problem = std::current_exception();
  }
  camera_.leave_gallery();
  if (problem) std::rethrow_exception(problem);
  return path;
}

std::filesystem::path engine::store(std::uint32_t number, photo_info const& info) {
  std::filesystem::create_directories(picture_directory_);
  std::filesystem::path const name = safe_name(info.name);
  auto path = picture_directory_ / name;
  for (int i = 1; std::filesystem::exists(path); ++i) {
    if (std::filesystem::file_size(path) == info.size) {
      log(log_level::info, "{} has already been downloaded", path.string());
      return path;
    }
    path = picture_directory_ /
           std::format("{}-{}{}", name.stem().string(), i, name.extension().string());
  }

  // Programs that watch the directory must not see incomplete files.
  auto partial = path;
  partial += ".part";
  std::ofstream file(partial, std::ios::binary | std::ios::trunc);
  bool const complete = camera_.download(number, info.size, [&](byte_view chunk) {
    file.write(reinterpret_cast<char const*>(chunk.data()),
               static_cast<std::streamsize>(chunk.size()));
    return file.good();
  });
  file.close();
  if (!complete || !file) {
    std::filesystem::remove(partial);
    throw command_error(std::format("Failed to download {}", name.string()));
  }
  std::filesystem::rename(partial, path);
  log(log_level::info, "downloaded {} ({} bytes)", path.string(), info.size);

  std::scoped_lock const lock(mutex_);
  status_.last_file = path.filename().string();
  return path;
}

}  // namespace fcwt
