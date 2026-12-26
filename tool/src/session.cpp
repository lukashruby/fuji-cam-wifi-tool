#include "session.hpp"

#include <utility>

#include "log.hpp"

namespace fcwt {

bool session::refresh() {
  auto current = cam.current_settings();
  if (!current) return false;
  settings = std::move(*current);
  return true;
}

void session::refresh_and_print() {
  if (refresh())
    print(settings);
  else
    log(log_level::error, "Failed to read the current settings");
}

bool session::set_focus(int x, int y) {
  if (x < 1 || x > focus_points_x || y < 1 || y > focus_points_y) {
    log(log_level::error, "The focus point has to be within 1-{} x 1-{}", focus_points_x,
        focus_points_y);
    return false;
  }

  // TODO: Refuse if not in AF-S or recording?
  requested_focus_point = {.x = static_cast<std::uint8_t>(x), .y = static_cast<std::uint8_t>(y)};
  log(log_level::debug, "Set focus point {} x {}", x, y);

  // TODO: Decode if it got focused or not successfully (red/green bracket)
  if (!cam.set_focus_point(requested_focus_point)) {
    log(log_level::error, "Failed to adjust focus point");
    return false;
  }
  refresh_and_print();
  return true;
}

}  // namespace fcwt
