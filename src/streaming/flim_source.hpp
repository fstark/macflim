#pragma once

/// Builds a frame_source from a .flim file by replaying all frame deltas.
/// The .flim is loaded in memory, and each frame is drawn when the source is asked for it.

#include "frame_source.hpp"

#include <string_view>

namespace macflim
{

/// Load a .flim file and return a frame_source that yields its images, with their durations.
[[nodiscard]] frame_source make_flim_source(std::string_view path);

} // namespace macflim
