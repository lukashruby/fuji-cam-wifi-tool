#pragma once

#include <mutex>

#include "camera.hpp"

namespace fcwt {

// Camera state shared by the shell and the OpenCV window. Hold the mutex while
// using any of the members.
struct session {
  std::timed_mutex mutex;
  camera cam;
  current_properties settings;
  auto_focus_point requested_focus_point;

  bool refresh();            // reads the current settings
  void refresh_and_print();
  bool set_focus(int x, int y);
};

// On X-T100 at least the auto-focus points are specified with these ranges.
// Not sure how we get the ranges from the camera..
//
// The area around misses a selection of each of those points
//
// Needs to be in AF-S mode not manual
inline constexpr int focus_points_x = 13;
inline constexpr int focus_points_y = 7;

}  // namespace fcwt
