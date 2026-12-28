#include "stream_cv.hpp"

#include <cerrno>
#include <chrono>
#include <cstring>
#include <format>
#include <optional>
#include <stdexcept>
#include <utility>

#include <opencv2/opencv.hpp>

#ifdef __linux__
#include <fcntl.h>
#include <linux/videodev2.h>
#include <sys/ioctl.h>
#include <unistd.h>
#endif

#include "commands.hpp"
#include "log.hpp"

namespace fcwt {

namespace {

constexpr char window_name[] = "Display Window";
constexpr int focus_columns = 15;  // 13 focus points and a border
constexpr int focus_rows = 9;

void on_mouse(int event, int x, int y, int, void* data) {
  if (event != cv::EVENT_LBUTTONDOWN) return;

  auto const window = cv::getWindowImageRect(window_name);
  if (window.width <= 0 || window.height <= 0) return;
  auto const point_x = static_cast<int>(static_cast<float>(x) / window.width * (focus_columns));
  auto const point_y = static_cast<int>(static_cast<float>(y) / window.height * (focus_rows));

  try {
    execute(*static_cast<engine*>(data), std::format("focus_point {} {}", point_x, point_y));
  } catch (std::runtime_error const& error) {  // must not propagate through OpenCV
    log(log_level::error, "{}", error.what());
  }
}

void draw_focus_point(cv::Mat& image, auto_focus_point point, cv::Scalar const& color) {
  if (point.x == 0 || point.y == 0) return;
  auto const cell_width = static_cast<float>(image.cols) / (focus_columns);
  auto const cell_height = static_cast<float>(image.rows) / (focus_rows);
  cv::rectangle(
      image,
      cv::Rect(static_cast<int>(point.x * cell_width), static_cast<int>(point.y * cell_height),
               static_cast<int>(cell_width), static_cast<int>(cell_height)),
      color);
}

#ifdef __linux__

class v4l2_output {
 public:
  v4l2_output(std::string const& device, cv::Mat const& image)
      : fd_(::open(device.c_str(), O_WRONLY)) {
    if (fd_ < 0) {
      log(log_level::error, "Error opening v4l2l device: {}", std::strerror(errno));
      return;
    }
    v4l2_format format = {};
    format.type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
    if (::ioctl(fd_, VIDIOC_G_FMT, &format) < 0) {
      fail("reading the v4l2l format");
      return;
    }
    format.fmt.pix.width = static_cast<__u32>(image.cols);
    format.fmt.pix.height = static_cast<__u32>(image.rows);
    format.fmt.pix.pixelformat = V4L2_PIX_FMT_BGR24;
    format.fmt.pix.sizeimage = static_cast<__u32>(image.total() * image.elemSize());
    if (::ioctl(fd_, VIDIOC_S_FMT, &format) < 0) fail("setting the v4l2l format");
  }
  ~v4l2_output() { close(); }
  v4l2_output(v4l2_output const&) = delete;
  v4l2_output& operator=(v4l2_output const&) = delete;

  void write(cv::Mat const& image) {
    if (fd_ >= 0 && ::write(fd_, image.data, image.total() * image.elemSize()) < 0)
      fail("writing to v4l2l");
  }

 private:
  void fail(char const* what) {
    log(log_level::error, "Error {}: {}", what, std::strerror(errno));
    close();
  }
  void close() {
    if (fd_ >= 0) ::close(std::exchange(fd_, -1));
  }

  int fd_;
};

#endif

}  // namespace

void stream_cv(std::stop_token stop, engine& cam, live_view& live, std::string const& v4l2_device) {
  cv::namedWindow(window_name, cv::WINDOW_AUTOSIZE);
  cv::setMouseCallback(window_name, on_mouse, &cam);

#ifdef __linux__
  std::optional<v4l2_output> output;
#else
  if (!v4l2_device.empty()) log(log_level::warn, "v4l2 devices are only supported on Linux");
#endif

  std::uint64_t previous = 0;
  while (!stop.stop_requested() &&
         cv::getWindowProperty(window_name, cv::WND_PROP_AUTOSIZE) != -1) {
    cv::waitKey(1);
    auto const frame = live.next(previous, std::chrono::milliseconds(100));
    if (!frame) continue;
    previous = frame->number;

    auto const image = cv::imdecode(frame->jpeg, cv::IMREAD_COLOR);
    if (image.empty()) {
      log(log_level::warn, "couldn't decode image");
      continue;
    }

    auto display = image.clone();
    auto const settings = cam.status().settings;
    if (settings.get(property::focus_lock) == std::to_underlying(focus_lock::on))
      draw_focus_point(display, auto_focus_point::from_raw(settings.get(property::focus_point)),
                       cv::Scalar(255, 255, 255));
    cv::imshow(window_name, display);

#ifdef __linux__
    if (!v4l2_device.empty()) {
      if (!output) output.emplace(v4l2_device, image);
      output->write(image);
    }
#endif
  }

  cv::destroyAllWindows();
}

}  // namespace fcwt
