#include "stream_cv.hpp"

#include <cerrno>
#include <chrono>
#include <cstring>
#include <optional>
#include <utility>

#include <opencv2/opencv.hpp>

#ifdef __linux__
#include <fcntl.h>
#include <linux/videodev2.h>
#include <sys/ioctl.h>
#include <unistd.h>
#endif

#include "live.hpp"
#include "log.hpp"

namespace fcwt {

namespace {

constexpr char window_name[] = "Display Window";

void on_mouse(int event, int x, int y, int, void* data) {
  if (event != cv::EVENT_LBUTTONDOWN) return;

  auto const window = cv::getWindowImageRect(window_name);
  if (window.width <= 0 || window.height <= 0) return;
  auto const point_x = static_cast<int>(static_cast<float>(x) / window.width * (2 + focus_points_x));
  auto const point_y =
      static_cast<int>(static_cast<float>(y) / window.height * (2 + focus_points_y));

  // We are running on display thread
  auto& state = *static_cast<session*>(data);
  std::unique_lock const lock(state.mutex, std::chrono::milliseconds(10));
  if (!lock) {
    log(log_level::error, "Failed to get control mutex");
    return;
  }
  try {
    state.set_focus(point_x, point_y);
  } catch (std::exception const& error) {  // must not propagate through OpenCV
    log(log_level::error, "Failed to set the focus point: {}", error.what());
    state.cam.reset();
  }
}

void draw_focus_point(cv::Mat& image, auto_focus_point point, cv::Scalar const& color) {
  if (point.x == 0 || point.y == 0) return;
  auto const cell_width = static_cast<float>(image.cols) / (2 + focus_points_x);
  auto const cell_height = static_cast<float>(image.rows) / (2 + focus_points_y);
  cv::rectangle(image,
                cv::Rect(static_cast<int>(point.x * cell_width),
                         static_cast<int>(point.y * cell_height), static_cast<int>(cell_width),
                         static_cast<int>(cell_height)),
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

void stream_cv(std::stop_token stop, session& state, std::string const& v4l2_device) {
  cv::namedWindow(window_name, cv::WINDOW_AUTOSIZE);
  cv::setMouseCallback(window_name, on_mouse, &state);

#ifdef __linux__
  std::optional<v4l2_output> output;
#else
  if (!v4l2_device.empty()) log(log_level::warn, "v4l2 devices are only supported on Linux");
#endif

  // closing the window ends the stream as well
  std::stop_source closed;
  std::stop_callback const forward(stop, [&closed] { closed.request_stop(); });

  bool focus_locked = false;
  auto_focus_point requested, current;
  for_each_frame(closed.get_token(), [&](byte_view jpeg) {
    if (cv::getWindowProperty(window_name, cv::WND_PROP_AUTOSIZE) == -1) {
      closed.request_stop();
      return;
    }

    cv::Mat const raw(1, static_cast<int>(jpeg.size()), CV_8UC1,
                      const_cast<std::uint8_t*>(jpeg.data()));
    auto const image = cv::imdecode(raw, cv::IMREAD_COLOR);
    if (image.empty()) {
      log(log_level::warn, "couldn't decode image");
      return;
    }

    // keep the previous overlay while the shell is talking to the camera
    if (std::unique_lock const lock(state.mutex, std::try_to_lock); lock) {
      focus_locked =
          state.settings.get(property::focus_lock) == std::to_underlying(focus_lock::on);
      requested = state.requested_focus_point;
      current = auto_focus_point::from_raw(state.settings.get(property::focus_point));
    }
    auto display = image.clone();
    if (focus_locked) {
      draw_focus_point(display, requested, cv::Scalar(128, 128, 128));
      draw_focus_point(display, current, cv::Scalar(255, 255, 255));
    }
    cv::imshow(window_name, display);

#ifdef __linux__
    if (!v4l2_device.empty()) {
      if (!output) output.emplace(v4l2_device, image);
      output->write(image);
    }
#endif
    cv::waitKey(1);
  });

  cv::destroyAllWindows();
}

}  // namespace fcwt
