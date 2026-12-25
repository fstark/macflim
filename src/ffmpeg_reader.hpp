#pragma once

#include "reader.hpp"

#include <cstddef>
#include <optional>
#include <vector>

struct AVFrame;

namespace macflim
{

/// Sample `index` of `channel` in a decoded audio frame, as a float in [-1, 1].
/// Handles every FFmpeg sample format, planar or interleaved.
/// Throws flim_error for an unknown format.
float audio_sample_as_float(const AVFrame *frame, int channel, int index);

/// Converts a mono sound to the sound of the Mac: 8 bits, 22200 Hz, as loud as possible
std::vector<sound_frame_t> mac_sound_from(const std::vector<float> &samples, int sample_rate);

/// Places the images of a video, which can come at any time, in a series at a constant rate
class image_clock
{
    double fps_;
    double from_; //  Time of the start of the flim
    std::optional<double> origin_;
    size_t first_index_ = 0;

  public:
    image_clock(double fps, double from);

    /// Index in the series of an image shown at 'time'. The first call must be for the first image
    [[nodiscard]] size_t index_at(double time);
};

/// The rate to use for a video, from its nominal and average rates. They differ when the rate is
/// variable (phones, screen recordings)
[[nodiscard]] double constant_frame_rate(double nominal, double average);

std::unique_ptr<input_reader> make_ffmpeg_reader(const std::string &movie_path, timestamp_t from, timestamp_t duration);

/// Decode audio from a media file and return pre-converted Mac sound frames.
/// Opens the file, decodes only audio packets, and converts them with mac_sound_from().
/// Returns an empty vector if the file has no audio stream.
std::vector<sound_frame_t> decode_audio(const std::string &movie_path, timestamp_t from, timestamp_t duration);

} // namespace macflim
