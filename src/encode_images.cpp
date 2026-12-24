#include "encode_images.hpp"

#include "encoder_state.hpp"
#include "target_maker.hpp"

#include <format>
#include <iostream>

namespace macflim
{

namespace
{

/// The starting image is the first image, dithered on its own from nothing, without subtitles
/// (it's on screen before the flim starts). Returns it as a state encoding can start from.
encoder_state starting_state(const encoding_settings &settings, const grayscale &first_image)
{
    auto nothing = encoder_state::black(settings.W, settings.H);
    target_maker targets{nothing.dither_memory, settings.dithering, {}};
    bitmap starting_image = targets.make(first_image, 0);
    return {starting_image, targets.memory()};
}

/// A looping flim restarts on its starting image without clearing the screen, so its last frame
/// must leave exactly that bitmap on screen. Because of the lag, the screen is usually not there
/// yet: extra frames are added until it is. Dithering the first image again would not do, as it
/// would give a different bitmap.
void close_loop(pass_encoder &pass, const bitmap &starting_image)
{
    constexpr int max_extra_frames = 100;
    int extra_frames = 0;
    double quality = 0.0;
    do
    {
        quality = pass.add_target(starting_image);
        extra_frames++;
    } while (quality < 1.0 && extra_frames < max_extra_frames);

    if (quality < 1.0)
        std::clog << std::format(
            "Warning: Loop did not achieve perfect quality after {} trailing frames (quality: {})\n", max_extra_frames,
            quality);
    else
        std::clog << std::format("Added {} trailing frames for perfect loop\n", extra_frames);
}

} // namespace

encoded_images encode_images(const encoding_settings &settings, const std::function<image_stream()> &open_images,
                             initial_frame_mode mode, bool loop, const image_observer &observer)
{
    encoded_images result;

    auto images = open_images();
    auto first = images();
    if (!first)
    {
        std::clog << std::format("Warning: no input images\n");
        return result;
    }
    if (observer)
        observer(0, *first);
    result.image_count = 1;

    //  A loop needs a starting image, and must start encoding from it: that's what the screen
    //  shows each time the flim restarts
    if (loop)
        mode = initial_frame_mode::required;

    auto start = encoder_state::black(settings.W, settings.H);
    if (mode != initial_frame_mode::none)
    {
        auto drawn = starting_state(settings, *first);
        result.starting_image = drawn.screen;

        //  'optional' only stores it, for players since 2.1.0. Encoding still assumes a black
        //  screen, as players before 2.1.0 ignore the starting image.
        if (mode == initial_frame_mode::required)
            start = drawn;
    }

    //  When encoding starts from the starting image, the first image is already on screen
    pass_encoder pass{settings, start};
    if (mode != initial_frame_mode::required)
        pass.add(*first);
    while (auto image = images())
    {
        if (observer)
            observer(result.image_count, *image);
        result.image_count++;
        pass.add(*image);
    }

    if (loop)
        close_loop(pass, *result.starting_image);

    result.frames = pass.frames();
    return result;
}

} // namespace macflim
