#include <algorithm>
#include <atomic>
#include <charconv>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <format>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

#ifndef _WIN32
#include <signal.h>
#include <unistd.h>
#endif

#include "linenoise.h"

#include "commands.hpp"
#include "engine.hpp"
#include "live.hpp"
#include "log.hpp"
#ifndef _WIN32
#include "web_ui.hpp"
#endif
#ifdef WITH_OPENCV
#include "stream_cv.hpp"
#endif

namespace fcwt {

namespace {

struct options {
  std::optional<log_level> level;
  std::uint16_t port = 8899;
  std::filesystem::path pictures = "pictures";
  bool open_browser = true;
  std::string command;  // empty for the interactive shell
};

constexpr std::string_view shell_commands[] = {
    "live",
    "stream",
#ifdef WITH_OPENCV
    "stream_cv",
#endif
    "help",
};

std::string help() {
  std::string text =
      "Usage: fuji_cam_wifi_tool [options]            interactive shell\n"
      "       fuji_cam_wifi_tool [options] serve      control the camera in the browser\n"
      "       fuji_cam_wifi_tool [options] <command>  send a command to a running instance\n"
      "\nOptions:\n"
      "  -l, --log-level <0-5>  5 logs all traffic, default 3, in the shell 5\n"
      "  --port <port>          of the web interface, default 8899\n"
      "  --pictures <dir>       for downloaded pictures, default ./pictures\n"
      "  --no-browser           do not open the browser\n"
      "\nCommands:\n";
  for (auto const& command : all_commands())
    text += std::format("  {:<52} {}\n", std::format("{} {}", command.name, command.usage),
                        command.help);
  text +=
      "\nOnly in the shell:\n"
      "  live                                                 control the camera in the browser\n"
      "  stream                                               save the live view to ./out\n";
  return text;
}

template <typename T>
std::optional<T> parse_number(std::string_view text) {
  T value = 0;
  auto const [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
  if (error != std::errc() || end != text.data() + text.size()) return std::nullopt;
  return value;
}

std::optional<options> parse_options(std::span<char const* const> args) {
  options result;
  std::size_t i = 1;
  for (; i < args.size() && std::string_view(args[i]).starts_with('-'); ++i) {
    std::string_view const name = args[i];
    if (name == "--no-browser") {
      result.open_browser = false;
      continue;
    }
    if (i + 1 >= args.size()) return std::nullopt;
    std::string_view const value = args[++i];
    if (name == "-l" || name == "--log-level") {
      auto const level = parse_number<unsigned>(value);
      if (!level || *level > std::to_underlying(log_level::debug2)) return std::nullopt;
      result.level = static_cast<log_level>(*level);
    } else if (name == "--port") {
      auto const port = parse_number<std::uint16_t>(value);
      if (!port || *port == 0) return std::nullopt;
      result.port = *port;
    } else if (name == "--pictures") {
      result.pictures = value;
    } else {
      return std::nullopt;
    }
  }
  for (; i < args.size(); ++i) {
    if (!result.command.empty()) result.command += ' ';
    result.command += args[i];
  }
  return result;
}

void open_browser([[maybe_unused]] std::string const& url) {
#ifdef __APPLE__
  if (std::system(("open " + url).c_str()) != 0) log(log_level::warn, "could not open the browser");
#endif
}

// A job that runs in its own thread, at most once at a time.
class background_job {
 public:
  explicit background_job(char const* name) : name_(name) {}

  void start(std::function<void(std::stop_token)> body) {
    if (running_) throw command_error(std::format("{} is already running", name_));
    running_ = true;
    thread_ = std::jthread([this, body = std::move(body)](std::stop_token stop) {
      try {
        body(stop);
      } catch (std::exception const& error) {
        log(log_level::error, "{} stopped: {}", name_, error.what());
      }
      running_ = false;
    });
  }

 private:
  char const* name_;
  std::atomic<bool> running_ = false;
  std::jthread thread_;  // last, so that it is joined first
};

class shell {
 public:
  explicit shell(options opts) : options_(std::move(opts)), cam_(options_.pictures) {}

  void run(std::string const& line) {
    try {
      auto const words = split_words(line);
      if (words.empty()) return;
      if (words[0] == "help") {
        print_out("{}", help());
      } else if (words[0] == "live") {
        start_web();
      } else if (words[0] == "stream") {
        save_stream_.start([this](std::stop_token stop) { save_frames(stop, live_, "out"); });
#ifdef WITH_OPENCV
      } else if (words[0] == "stream_cv") {
        cv_stream_.start([this, device = words.size() > 1 ? words[1] : std::string()](
                             std::stop_token stop) { stream_cv(stop, cam_, live_, device); });
#endif
      } else {
        auto const output = execute(cam_, line);
        print_out("{}", output);
        // show what a command has changed
        if (output.empty() && cam_.is_connected()) print_out("{}", to_text(cam_.status().settings));
      }
    } catch (std::runtime_error const& error) {
      log(log_level::error, "{}", error.what());
    }
    std::fflush(stdout);
  }

 private:
  void start_web() {
#ifdef _WIN32
    throw command_error("live is not supported on this platform");
#else
    if (!web_) web_ = std::make_unique<web_ui>(cam_, live_, options_.port);
    log(log_level::info, "live view: {}", web_->url());
    if (options_.open_browser && isatty(STDIN_FILENO)) open_browser(web_->url());
#endif
  }

  options const options_;
  engine cam_;
  live_view live_{[this] { return cam_.is_connected(); }};
#ifndef _WIN32
  std::unique_ptr<web_ui> web_;
#endif
  background_job save_stream_{"stream"};
#ifdef WITH_OPENCV
  background_job cv_stream_{"stream_cv"};
#endif
};

void complete(char const* text, linenoiseCompletions* completions) {
  auto const add = [&](std::string_view name) {
    if (name.starts_with(text)) linenoiseAddCompletion(completions, std::string(name).c_str());
  };
  for (auto const& command : all_commands()) add(command.name);
  for (auto const name : shell_commands) add(name);
}

std::optional<std::string> read_line() {
  struct deleter {
    void operator()(char* text) const { std::free(text); }
  };
  std::unique_ptr<char, deleter> const line(linenoise("fcwt> "));
  if (!line) return std::nullopt;
  return std::string(line.get());
}

int run_shell(options const& opts) {
  set_log_level(opts.level.value_or(log_level::debug2));
  linenoiseSetCompletionCallback(complete);
  shell sh(opts);
  while (auto const line = read_line()) {
    linenoiseHistoryAdd(line->c_str());
    sh.run(*line);
  }
  return 0;
}

#ifdef _WIN32

int serve(options const&) {
  std::fputs("The web interface is not supported on this platform\n", stderr);
  return 2;
}

int send_command(std::uint16_t, std::string const&) { return serve({}); }

#else

int serve(options const& opts) {
  set_log_level(opts.level.value_or(log_level::info));
  sigset_t signals;
  sigemptyset(&signals);
  sigaddset(&signals, SIGINT);
  sigaddset(&signals, SIGTERM);
  pthread_sigmask(SIG_BLOCK, &signals, nullptr);  // inherited by all threads

  engine cam(opts.pictures);
  live_view live([&cam] { return cam.is_connected(); });
  web_ui const web(cam, live, opts.port);
  log(log_level::info, "open {}, stop with Ctrl-C", web.url());
  if (opts.open_browser && isatty(STDIN_FILENO)) open_browser(web.url());

  std::jthread const connecting([&cam] {
    try {
      cam.connect();
    } catch (command_error const& error) {
      log(log_level::info, "{}", error.what());
    }
  });
  int signal = 0;
  sigwait(&signals, &signal);
  log(log_level::info, "stopping");
  cam.disconnect();
  return 0;
}

#endif

}  // namespace

int run(std::span<char const* const> args) {
  if (args.size() == 2 &&
      (std::string_view(args[1]) == "--help" || std::string_view(args[1]) == "-h")) {
    print_out("{}", help());
    return 0;
  }
  auto const opts = parse_options(args);
  if (!opts) {
    std::fputs(help().c_str(), stderr);
    return 2;
  }
  if (opts->command.empty()) return run_shell(*opts);
  if (opts->command == "serve") return serve(*opts);
  return send_command(opts->port, opts->command);
}

}  // namespace fcwt

int main(int argc, char const* argv[]) {
  try {
    return fcwt::run(std::span(argv, static_cast<std::size_t>(argc)));
  } catch (std::exception const& error) {
    std::fprintf(stderr, "%s\n", error.what());
    return 1;
  }
}
