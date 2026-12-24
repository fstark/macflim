#include "pass_encoder.hpp"

#include "common.hpp"
#include "encode_frame.hpp"

#include <cassert>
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
            &sound};
}

pass_encoder::pass_encoder(const encoding_settings &settings, const encoder_state &start)
    : settings_{settings}, targets_{start.dither_memory, settings.dithering, settings.subtitles}, screen_{start.screen}
{
}

double pass_encoder::add(const grayscale &image)
{
    double time = image_count_ / settings_.fps;
    return add_target(targets_.make(image, time));
}

double pass_encoder::add_target(const bitmap &target)
{
    //  The image is shown from its own time to the next image's time, rounded to ticks
    image_count_++;
    size_t next_tick = ticks_from_frame(image_count_, settings_.fps);
    size_t ticks = next_tick - tick_;
    assert(ticks > 0);

    //  Without grouping, each tick is a frame of its own: the Mac refines the same target
    //  tick after tick, each time with one tick of budget and one tick of sound. With
    //  grouping (fast Macs), the image is a single frame with the budget of all its ticks.
    size_t frame_ticks = settings_.group ? ticks : 1;
    size_t frame_count = ticks / frame_ticks;
    assert(frame_count * frame_ticks == ticks);

    for (size_t i = 0; i != frame_count; i++)
    {
        auto sound = next_sound(frame_ticks);
        auto step = encode_frame(screen_, target, settings_.codecs, settings_.byterate * frame_ticks);
        frames_.push_back(frame{target, frame_ticks, step.get_video_encoded_data(), sound, step.image()});
        log_progress();
    }

    tick_ = next_tick;
    return frames_.back().result->proximity(target);
}

double pass_encoder::add_tick(const bitmap &target)
{
    auto sound = next_sound(1);
    auto step = encode_frame(screen_, target, settings_.codecs, settings_.byterate);
    frames_.push_back(frame{target, 1, step.get_video_encoded_data(), sound, step.image()});
    tick_++;
    return frames_.back().result->proximity(target);
}

//  The sound for the next 'ticks' ticks. Past the end of the sound, ticks are silent.
std::vector<uint8_t> pass_encoder::next_sound(size_t ticks)
{
    std::vector<uint8_t> sound;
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
