#include "flimencoder.hpp"

#include "bitmap.hpp"
#include "decoder.hpp"
#include "ditherer.hpp"
#include "encode_images.hpp"
#include "encoder_state.hpp"
#include "errors.hpp"
#include "file_handle.hpp"
#include "flim.hpp"
#include "frame.hpp"
#include "pass_encoder.hpp"
#include "seek.hpp"

#include <algorithm>
#include <format>
#include <numeric>

namespace macflim
{

namespace
{

/// The images of the video, as the flim uses them: one out of every fps_ratio
class image_sequence
{
    std::unique_ptr<input_reader> reader_;
    size_t ratio_;
    size_t read_ = 0; //  Images read from the video, kept or not

  public:
    image_sequence(std::unique_ptr<input_reader> reader, size_t ratio) : reader_{std::move(reader)}, ratio_{ratio} {}

    std::optional<grayscale> next()
    {
        while (auto image = reader_->next())
            if (read_++ % ratio_ == 0)
                return *image;
        return std::nullopt;
    }
};

} // namespace

void flimencoder::set_fps(double fps)
{
    fps_ = fps;
}
void flimencoder::set_comment(const std::string &comment)
{
    comment_ = comment;
}
void flimencoder::set_cover(size_t cover_begin, size_t cover_end)
{
    cover_begin_ = cover_begin;
    cover_end_ = cover_end;
}
void flimencoder::set_watermark(const std::string &watermark)
{
    watermark_ = watermark;
}
void flimencoder::set_pgm_poster_pattern(const std::string &pattern)
{
    if (pattern != "")
        pgm_poster_writer_ = make_pgm_writer(pattern);
}
void flimencoder::set_pgm_diff_pattern(const std::string &pattern)
{
    if (pattern != "")
        pgm_diff_writer_ = make_pgm_writer(pattern);
}
void flimencoder::set_pgm_change_pattern(const std::string &pattern)
{
    if (pattern != "")
        pgm_change_writer_ = make_pgm_writer(pattern);
}
void flimencoder::set_pgm_target_pattern(const std::string &pattern)
{
    if (pattern != "")
        pgm_target_writer_ = make_pgm_writer(pattern);
}
void flimencoder::set_poster_ts(double poster_ts)
{
    poster_ts_ = poster_ts;
}
void flimencoder::set_subtitles(const std::vector<subtitle> &subtitles)
{
    subtitles_ = subtitles; /* yes, it is a copy */
}

//  Encode all the frames
void flimencoder::make_flim(const std::string flim_pathname,
                            const std::function<std::unique_ptr<input_reader>()> &open_input,
                            std::vector<sound_frame_t> audio_samples,
                            const std::vector<std::unique_ptr<output_writer>> &writers)
{
    double fps = fps_ / profile_.fps_ratio();
    std::clog << std::format("**** fps: {}/{}={}\n", fps_, profile_.fps_ratio(), fps);
    auto settings = encoding_settings::from_profile(profile_, watermark_, fps, subtitles_, audio_samples);
    settings.keep_screens = pgm_diff_writer_ || pgm_change_writer_ || pgm_target_writer_;

    auto open_images = [&]() -> image_stream
    {
        auto images = std::make_shared<image_sequence>(open_input(), profile_.fps_ratio());
        return [images]() { return images->next(); };
    };

    size_t poster_index = poster_ts_ * fps;
    std::clog << std::format("POSTER INDEX: {}\n", poster_index);
    grayscale poster_image(1, 1);
    auto observe = [&](size_t index, const grayscale &image)
    {
        //  The poster is the image at the --poster time
        if (index == poster_index)
            poster_image = image;

        //  --pgm-poster: what the poster would look like at each image, to choose a --poster time
        if (pgm_poster_writer_)
            pgm_poster_writer_->write_frame(process_poster(image), {});
    };

    auto encoded = encode_images(settings, open_images, profile_.starting_image(), profile_.loop(), observe);
    if (encoded.frames.empty())
        throw io_error("No image in the video", "");
    std::clog << std::format("\n**** # of input images: {}\n", encoded.image_count);

    //  Past the end (no --poster time, and no sound to take a default from): use the image a
    //  third of the way through, read again from the start
    if (poster_index >= encoded.image_count)
    {
        auto images = open_images();
        for (size_t i = 0; i <= encoded.image_count / 3; i++)
            if (auto image = images())
                poster_image = *image;
    }
    auto poster_bw = process_poster(poster_image);
    write_diagnostic_pgms(encoded.frames);
    write_flim_file(flim_pathname, encoded.frames, poster_bw, encoded.starting_image);

    //  The previews and covers replay the frames, as the Mac does
    auto start = encoded.starting_image.value_or(encoder_state::black(profile_.width(), profile_.height()).screen);
    write_output_frames(encoded.frames, start, audio_samples, writers);
    write_covers(encoded.frames, start);
}

grayscale flimencoder::process_poster(const grayscale &poster_image)
{
    auto filters_string = profile_.filters();
    grayscale poster_filtered = filter(poster_image, filters_string.c_str());

    grayscale poster_small(128, 86);
    copy(poster_small, poster_filtered, false, 0.5, 0.5);

    grayscale previous(poster_small.W(), poster_small.H());
    fill(previous, 0);

    grayscale poster_small_bw(poster_small.W(), poster_small.H());
    dither_image(poster_small_bw, poster_small, previous, dithering_parameters::from_profile(profile_, ""), 0);

    return poster_small_bw;
}

void flimencoder::write_diagnostic_pgms(const std::vector<frame> &frames)
{
    if (!pgm_diff_writer_ && !pgm_change_writer_ && !pgm_target_writer_)
        return;

    bitmap previous_frame{profile_.width(), profile_.height()};
    previous_frame.fill(0xff);

    for (auto &frame : frames)
    {
        if (pgm_diff_writer_)
        {
            auto logimg = (*frame.result ^ *frame.target).inverted().as_image();
            pgm_diff_writer_->write_frame(logimg, {});
        }
        if (pgm_change_writer_)
        {
            auto logimg = (*frame.result ^ previous_frame).inverted().as_image();
            pgm_change_writer_->write_frame(logimg, {});
            previous_frame = *frame.result;
        }
        if (pgm_target_writer_)
        {
            auto logimg = frame.target->as_image();
            pgm_target_writer_->write_frame(logimg, {});
        }
    }
}

void flimencoder::set_seek_interval(double seconds)
{
    seek_interval_ = seconds;
}

void flimencoder::write_flim_file(const std::string &pathname, const std::vector<frame> &frames,
                                  const grayscale &poster_bw, const std::optional<bitmap> &starting_image)
{
    flim ef{comment_};
    size_t total_ticks =
        std::accumulate(std::begin(frames), std::end(frames), 0, [](size_t a, const frame &f) { return a + f.ticks; });
    flim_info fi{profile_.width(), profile_.height(), profile_.silent(),
                 frames.size(),    total_ticks,       profile_.byterate()};
    ef.add(fi);
    ef.add(frames);
    ef.add_poster(poster_bw);

    if (starting_image)
        ef.add_initial(*starting_image, profile_.loop()); //  A looping flim ends on its starting image

    if (seek_interval_ > 0)
    {
        auto movie = index_movie(ef);
        auto seek_frames =
            choose_seek_frames(ef, movie, static_cast<size_t>(seek_interval_ * 60 + 0.5), seek_placement::regular);
        auto data = serialize_seek_points(make_seek_points(ef, movie, seek_frames));
        ef.set_component(component_type::seek, data);
        std::clog << std::format("{} seek points: {} bytes\n", seek_frames.size(), data.size());
    }

    file_handle movie_file(pathname, "wb");
    ef.write(movie_file);
}

void flimencoder::write_output_frames(const std::vector<frame> &frames, const bitmap &start,
                                      const std::vector<sound_frame_t> &audio_samples,
                                      const std::vector<std::unique_ptr<output_writer>> &writers)
{
    size_t total_ticks = 0;
    for (auto &frame : frames)
        total_ticks += frame.ticks;

    for (auto &writer : writers)
    {
        auto sound = std::begin(audio_samples);
        size_t tick_count = 0;
        bitmap screen = start;

        for (auto &frame : frames)
        {
            apply_delta(screen, frame.video);
            auto image = screen.as_image();
            for (size_t i = 0; i != frame.ticks; i++)
            {
                sound_frame_t snd;
                if (!profile_.silent())
                    if (sound < std::end(audio_samples))
                        snd = *sound++;
                writer->write_frame(image, snd);
                tick_count++;
                if (tick_count % 60 == 0 || tick_count == total_ticks)
                {
                    double secs = tick_count / 60.0;
                    int mins = (int)(secs / 60);
                    double rsecs = secs - mins * 60;
                    std::clog << std::format("Writing output: tick {}/{} ({}:{:05.2f}s) {}%\r", tick_count, total_ticks,
                                             mins, rsecs, tick_count * 100 / total_ticks);
                }
            }
        }
        std::clog << std::format("\n");
    }
}

void flimencoder::write_covers(const std::vector<frame> &frames, const bitmap &start)
{
    bitmap screen = start;
    for (size_t i = 0; i < std::min(cover_end_, frames.size()); i++)
    {
        apply_delta(screen, frames[i].video);
        if (i < cover_begin_)
            continue;
        std::clog << std::format("COVER {}\n", i);
        std::string buffer = std::format("cover-{:06}.pgm", i - cover_begin_ + 1);
        write_grayscale(buffer.c_str(), screen.as_image());
    }
}

} // namespace macflim
