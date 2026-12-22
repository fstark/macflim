#pragma once

#include "reader.hpp"

struct AVFrame;

namespace macflim
{

/// Sample `index` of `channel` in a decoded audio frame, as a float in [-1, 1].
/// Handles every FFmpeg sample format, planar or interleaved.
/// Throws flim_error for an unknown format.
float audio_sample_as_float(const AVFrame *frame, int channel, int index);

std::unique_ptr<input_reader> make_ffmpeg_reader(const std::string &movie_path, timestamp_t from, timestamp_t duration);

/// Decode audio from a media file and return pre-converted Mac sound frames.
/// Opens the file, decodes only audio packets, normalizes, and converts to 370-byte frames.
/// Returns an empty vector if the file has no audio stream.
std::vector<sound_frame_t> decode_audio(const std::string &movie_path, timestamp_t from, timestamp_t duration);

} // namespace macflim
