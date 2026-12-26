#pragma once

#include <stop_token>
#include <string>

#include "engine.hpp"
#include "live.hpp"

namespace fcwt {

// Shows the live view in a window, a click sets the focus point. On Linux the
// picture is also copied to a v4l2loopback device if one is given.
void stream_cv(std::stop_token stop, engine& cam, live_view& live, std::string const& v4l2_device);

}  // namespace fcwt
