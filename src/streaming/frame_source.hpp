#pragma once

/// Abstract frame source: yields the images to show, and how long each one stays.
/// For option 2 (streaming .flim), the source replays pre-encoded frames.
/// For option 1 (future live encoding), the source reads video and dithers on the fly.

#include "../bitmap.hpp"

#include <cstddef>
#include <functional>
#include <optional>

namespace macflim
{

/// An image, and the number of ticks (1/60 s) it stays on screen
struct timed_image
{
    bitmap image;
    size_t ticks = 1;
};

/// Callable that returns the next image, or nullopt when the source is exhausted.
using frame_source = std::function<std::optional<timed_image>()>;

} // namespace macflim
