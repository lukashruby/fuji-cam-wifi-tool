#pragma once

#include <stop_token>
#include <string>

#include "session.hpp"

namespace fcwt {

// Shows the live view in a window, a click sets the focus point. On Linux the
// picture is also copied to a v4l2loopback device if one is given.
void stream_cv(std::stop_token stop, session& state, std::string const& v4l2_device);

}  // namespace fcwt
