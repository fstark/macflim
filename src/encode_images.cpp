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
/// must leave exactly that bitmap on screen. Adds one-tick frames until it does: each one makes
/// the loop a tick longer, so they should be as few as possible. Returns how many were added.
int close_loop(pass_encoder &pass, const bitmap &loop_point)
{
    constexpr int max_ticks = 600;
    int ticks = 0;
    auto closed = [&]() { return !pass.frames().empty() && pass.screen() == loop_point; };
    while (!closed() && ticks < max_ticks)
    {
        pass.add_tick(loop_point);
        ticks++;
    }

    if (ticks == max_ticks)
        std::clog << std::format("Warning: the loop could not be closed in {} ticks\n", max_ticks);
    else if (ticks > 0)
        std::clog << std::format("Loop closed with {} extra tick(s)\n", ticks);
    return ticks;
}

/// Encodes a loop, once the first pass is done (#61).
///
/// The first pass started from a fully drawn starting image, but the end of a flim is never
/// fully drawn: the screen lags behind the targets. Restarting on that starting image meant
/// catching up all the lag at once, which showed as a pause at the loop point.
///
/// This second pass starts where the first one ended instead (screen and ditherer memory): it's
/// where the loop naturally arrives. That state becomes the starting image, and the last image
/// aims directly at it instead of at its own target, so the loop usually closes in the time of a
/// normal image. More passes don't bring the end closer: error diffusion gives a different dot
/// pattern for the same image after a different history.
encoded_images encode_loop(const encoding_settings &settings, const std::function<image_stream()> &open_images,
                           const encoder_state &loop_point)
{
    encoded_images result;
    result.starting_image = loop_point.screen;
    pass_encoder pass{settings, loop_point};

    //  Reads one image ahead, to know which one is the last
    auto images = open_images();
    auto image = images();
    while (image)
    {
        auto next = images();
        result.image_count++;
        if (next)
            pass.add(*image);
        else
            pass.add_target(loop_point.screen);
        image = std::move(next);
    }

    close_loop(pass, loop_point.screen);
    result.frames = pass.take_frames();
    return result;
}

} // namespace

encoded_images encode_images(const encoding_settings &settings, const std::function<image_stream()> &open_images,
                             bool with_starting_image, bool loop, const image_observer &observer)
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

    //  A loop needs a starting image: that's what the screen shows each time the flim restarts
    if (loop)
        with_starting_image = true;

    //  Encoding must start from the screen the player starts from: the player draws the
    //  starting image if there is one, and starts from black otherwise. Anything else leaves
    //  wrong pixels on the Mac wherever the encoder believes the screen is already right (#82).
    auto start = encoder_state::black(settings.W, settings.H);
    if (with_starting_image)
    {
        start = starting_state(settings, *first);
        result.starting_image = start.screen;
    }

    //  The first image is encoded like the others, even when it's already on screen as the
    //  starting image: it still lasts its ticks, and carries its sound
    pass_encoder pass{settings, start};
    pass.add(*first);
    while (auto image = images())
    {
        if (observer)
            observer(result.image_count, *image);
        result.image_count++;
        pass.add(*image);
    }

    //  A loop is encoded a second time, starting from where this pass ended
    if (loop)
    {
        (void)pass.take_frames(); //  Not used: give the memory back
        auto looped = encode_loop(settings, open_images, pass.end_state());
        looped.image_count = result.image_count;
        return looped;
    }

    result.frames = pass.take_frames();
    return result;
}

} // namespace macflim
