#pragma once

#include "grayscale.hpp"

#include <string_view>

namespace macflim
{

constexpr size_t POSTER_WIDTH = 128;
constexpr size_t POSTER_HEIGHT = 86;

/// The poster of a flim, in black and white, from an image of the video.
/// It is a still picture, so it doesn't follow the profile: no blur nor regular dots to save bytes, but as
/// much contrast as possible. Of the filters, it only keeps those that change what we see: flip, invert, zoom in.
[[nodiscard]] grayscale make_poster(const grayscale &image, std::string_view filters);

} // namespace macflim
