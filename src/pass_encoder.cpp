#include "pass_encoder.hpp"

#include "common.hpp"
#include "encode_frame.hpp"

#include <algorithm>
#include <format>
#include <iostream>
#include <iterator>

namespace macflim
{

encoding_settings encoding_settings::from_profile(const encoding_profile &profile, const std::string &watermark,
                                                  double fps, const std::vector<subtitle> &subtitles,
                                                  const std::vector<sound_frame_t> &sound)
{
    std::vector<codec_spec> codecs;
    for (const auto &spec : profile.codec_specs())
        codecs.push_back(make_codec(spec, profile.width(), profile.height()));

    return {profile.width(),
            profile.height(),
            std::move(codecs),
            profile.byterate(),
            profile.group(),
            fps,
            dithering_parameters::from_profile(profile, watermark),
            subtitles,
            &sound,
            false};
}

pass_encoder::pass_encoder(const encoding_settings &settings, const encoder_state &start)
    : settings_{settings}, targets_{start.dither_memory, settings.dithering, settings.subtitles}, screen_{start.screen}
{
}

//  The next image is shown from its own time to the following image's time, rounded to ticks
size_t pass_encoder::next_image_ticks() const
{
    return ticks_from_frame(image_count_ + 1, settings_.fps) - tick_;
}

double pass_encoder::add(const grayscale &image)
{
    if (next_image_ticks() == 0)
    {
        image_count_++;
        return 1;
    }

    double time = image_count_ / settings_.fps;
    return add_target(targets_.make(image, time));
}

double pass_encoder::add_target(const bitmap &target)
{
    size_t ticks = next_image_ticks();
    image_count_++;

    //  Without grouping, each tick is a frame of its own: the Mac refines the same target
    //  tick after tick, each time with one tick of budget and one tick of sound. With
    //  grouping (fast Macs), the image is a single frame with the budget of all its ticks,
    //  unless it's too long for one frame.
    while (ticks > 0)
    {
        size_t frame_ticks = settings_.group ? std::min(ticks, frame::max_ticks) : 1;
        add_frame(target, frame_ticks);
        ticks -= frame_ticks;
        log_progress();
    }

    return screen_.proximity(target);
}

double pass_encoder::add_tick(const bitmap &target)
{
    add_frame(target, 1);
    return screen_.proximity(target);
}

void pass_encoder::add_frame(const bitmap &target, size_t ticks)
{
    size_t budget = std::min(settings_.byterate * ticks, frame::max_video_size(ticks));
    auto step = encode_frame(screen_, target, settings_.codecs, budget);
    frame f;
    f.ticks = ticks;
    f.video = step.get_video_encoded_data();
    f.audio = next_sound(ticks);
    if (settings_.keep_screens)
    {
        f.target = target;
        f.result = screen_;
    }
    frames_.push_back(std::move(f));
    tick_ += ticks;
}

//  The sound for the next 'ticks' ticks. Past the end of the sound, ticks are silent.
std::vector<uint8_t> pass_encoder::next_sound(size_t ticks)
{
    std::vector<uint8_t> sound;
    sound.reserve(ticks * sound_frame_t::size);
    for (size_t i = 0; i != ticks; i++)
    {
        sound_frame_t tick_sound; //  Silence
        if (sound_index_ < settings_.sound->size())
            tick_sound = (*settings_.sound)[sound_index_++];
        std::copy(tick_sound.begin(), tick_sound.end(), std::back_inserter(sound));
    }
    return sound;
}

void pass_encoder::log_progress() const
{
    double time_s = tick_ / 60.0;
    int min = static_cast<int>(time_s / 60);
    double sec = time_s - min * 60;
    std::clog << std::format("Encoded frame {} ({}:{:05.2f}s)\r", frames_.size(), min, sec);
}

} // namespace macflim
