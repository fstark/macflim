#pragma once

#include "bitmap.hpp"
#include "profile.hpp"
#include "reader.hpp"
#include "subtitles.hpp"
#include "tags.hpp"
#include "writer.hpp"

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace macflim
{
struct frame;
} // namespace macflim

namespace macflim
{

extern bool sDebug;

/// Makes a flim from a video: reads the images, encodes them (see docs/ENCODER.md), and writes
/// the .flim file, the previews and the diagnostic images.
class flimencoder
{
    const encoding_profile &profile_;

    std::unique_ptr<output_writer> pgm_poster_writer_;
    std::unique_ptr<output_writer> pgm_diff_writer_;
    std::unique_ptr<output_writer> pgm_change_writer_;
    std::unique_ptr<output_writer> pgm_target_writer_;

    std::vector<subtitle> subtitles_;

    double fps_ = 24;
    double poster_ts_ = 0;

    std::string comment_;
    double seek_interval_ = 0; //  Seconds between seek points, 0 for none
    flim_tags tags_;

    std::string watermark_;

    size_t cover_begin_ = 0; /// First frame written as a cover image
    size_t cover_end_ = 0;   /// Frame after the last cover image (no covers by default)

    grayscale process_poster(const grayscale &poster_image);
    void write_diagnostic_pgms(const std::vector<frame> &frames);
    void write_flim_file(const std::string &pathname, const std::vector<frame> &frames, const grayscale &poster_bw,
                         const std::optional<bitmap> &starting_image);
    void write_output_frames(const std::vector<frame> &frames, const bitmap &start,
                             const std::vector<sound_frame_t> &audio_samples,
                             const std::vector<std::unique_ptr<output_writer>> &writers);
    void write_covers(const std::vector<frame> &frames, const bitmap &start);

  public:
    flimencoder(const encoding_profile &profile) : profile_{profile} {}

    void set_fps(double fps);
    void set_comment(const std::string &comment);
    void set_cover(size_t cover_begin, size_t cover_end);
    void set_watermark(const std::string &watermark);
    void set_pgm_poster_pattern(const std::string &pattern);
    void set_pgm_diff_pattern(const std::string &pattern);
    void set_pgm_change_pattern(const std::string &pattern);
    void set_pgm_target_pattern(const std::string &pattern);
    void set_poster_ts(double poster_ts);
    void set_subtitles(const std::vector<subtitle> &subtitles);
    void set_seek_interval(double seconds);
    void set_tags(const std::vector<tag> &tags);

    /// open_input opens the video from its start, each time it's called
    void make_flim(const std::string flim_pathname, const std::function<std::unique_ptr<input_reader>()> &open_input,
                   std::vector<sound_frame_t> audio_samples,
                   const std::vector<std::unique_ptr<output_writer>> &writers);
};

} // namespace macflim
