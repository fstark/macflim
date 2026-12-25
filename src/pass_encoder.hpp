#pragma once

#include "bitmap.hpp"
#include "codec_spec.hpp"
#include "dithering_parameters.hpp"
#include "encoder_state.hpp"
#include "frame.hpp"
#include "grayscale.hpp"
#include "profile.hpp"
#include "reader.hpp"
#include "subtitles.hpp"
#include "target_maker.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace macflim
{

/// Everything a pass needs to know about the flim being made. Built once, shared by every pass.
struct encoding_settings
{
    size_t W; //  Size of the flim
    size_t H;
    std::vector<codec_spec> codecs;          //  The codecs tried at each step
    size_t byterate;                         //  Bytes of video data per tick
    bool group;                              //  One frame per image (true), or one frame per tick (false)
    double fps;                              //  Images per second, after the fps ratio
    dithering_parameters dithering;          //  How images become targets
    std::vector<subtitle> subtitles;         //  Burned into the targets
    const std::vector<sound_frame_t> *sound; //  The flim's sound, one entry per tick (may be shorter than the video)
    bool keep_screens = false;               //  Keep the target and the result of each frame (diagnostics, tests)

    static encoding_settings from_profile(const encoding_profile &profile, const std::string &watermark, double fps,
                                          const std::vector<subtitle> &subtitles,
                                          const std::vector<sound_frame_t> &sound);
};

/// Encodes one pass: a series of images into frames, starting from a given state.
///
/// For each image, it makes the target, works out how many ticks the image is shown, and
/// encodes steps from the screen towards the target within the byte budget (see
/// docs/ENCODER.md). It knows nothing about starting images, loops, posters or files: the
/// caller chooses the starting state and what to do with the frames and the end state.
class pass_encoder
{
    const encoding_settings &settings_;
    target_maker targets_;
    bitmap screen_; //  What the Mac shows after the last frame

    size_t image_count_ = 0; //  Images (or extra targets) encoded so far
    size_t tick_ = 0;        //  Ticks covered by the frames so far
    size_t sound_index_ = 0; //  Next tick of sound to use
    std::vector<frame> frames_;

  public:
    pass_encoder(const encoding_settings &settings, const encoder_state &start);

    /// Encodes the next image of the video. Returns the quality reached (1 = target reached).
    /// Above 60 images per second, some images are shown for no tick at all: they are skipped.
    double add(const grayscale &image);

    /// Encodes a target given directly, without dithering (used to close a loop on an exact
    /// bitmap). It takes the time of one image. Returns the quality reached.
    double add_target(const bitmap &target);

    /// Adds a single one-tick frame towards a target, without advancing to the next image.
    /// Only after the last image: it makes the pass a tick longer. Returns the quality reached.
    double add_tick(const bitmap &target);

    [[nodiscard]] const std::vector<frame> &frames() const
    {
        return frames_;
    }

    /// Gives the frames away, once the pass is done
    [[nodiscard]] std::vector<frame> take_frames()
    {
        return std::move(frames_);
    }

    /// What the Mac shows after the last frame
    [[nodiscard]] const bitmap &screen() const
    {
        return screen_;
    }

    /// Where the pass ended: another pass can continue from here
    [[nodiscard]] encoder_state end_state() const
    {
        return {screen_, targets_.memory()};
    }

  private:
    [[nodiscard]] size_t next_image_ticks() const;
    void add_frame(const bitmap &target, size_t ticks);
    [[nodiscard]] std::vector<uint8_t> next_sound(size_t ticks);
    void log_progress() const;
};

} // namespace macflim
