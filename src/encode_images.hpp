#pragma once

#include "bitmap.hpp"
#include "frame.hpp"
#include "grayscale.hpp"
#include "pass_encoder.hpp"
#include "profile.hpp"

#include <cstddef>
#include <functional>
#include <optional>
#include <vector>

namespace macflim
{

/// The images of a video, one per call, until there are none left
using image_stream = std::function<std::optional<grayscale>()>;

/// Called with each image of the video and its index, to pick the poster or make thumbnails
using image_observer = std::function<void(size_t index, const grayscale &image)>;

/// What encoding produced: the frames, and the starting image if the flim has one
struct encoded_images
{
    std::vector<frame> frames;
    std::optional<bitmap> starting_image;
    size_t image_count = 0;
};

/// Encodes the images of a video into frames, applying the starting image and loop rules
/// (see docs/ENCODER.md, "Starting image, loop and poster").
///
/// open_images opens the video from its start each time it's called. The observer, if any, sees
/// every image once.
[[nodiscard]] encoded_images encode_images(const encoding_settings &settings,
                                           const std::function<image_stream()> &open_images, bool with_starting_image,
                                           bool loop, const image_observer &observer = {});

} // namespace macflim
