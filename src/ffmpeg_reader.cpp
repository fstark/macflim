#include "ffmpeg_reader.hpp"

#include "errors.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <format>
#include <optional>

extern "C"
{
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/pixdesc.h>
#include <libavutil/samplefmt.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}

namespace macflim
{
extern bool sDebug;

// RAII wrappers for FFmpeg resources
namespace
{
struct AVFormatContextDeleter
{
    void operator()(AVFormatContext *ctx) const
    {
        if (ctx)
            avformat_close_input(&ctx);
    }
};

struct AVCodecContextDeleter
{
    void operator()(AVCodecContext *ctx) const
    {
        if (ctx)
            avcodec_free_context(&ctx);
    }
};

struct AVFrameDeleter
{
    void operator()(AVFrame *frame) const
    {
        if (frame)
            av_frame_free(&frame);
    }
};

struct AVPacketDeleter
{
    void operator()(AVPacket *pkt) const
    {
        if (pkt)
            av_packet_free(&pkt);
    }
};

struct SwsContextDeleter
{
    void operator()(SwsContext *ctx) const
    {
        sws_freeContext(ctx);
    }
};

struct SwrContextDeleter
{
    void operator()(SwrContext *ctx) const
    {
        swr_free(&ctx);
    }
};

using AVFormatContextPtr = std::unique_ptr<AVFormatContext, AVFormatContextDeleter>;
using AVCodecContextPtr = std::unique_ptr<AVCodecContext, AVCodecContextDeleter>;
using AVFramePtr = std::unique_ptr<AVFrame, AVFrameDeleter>;
using AVPacketPtr = std::unique_ptr<AVPacket, AVPacketDeleter>;
using SwsContextPtr = std::unique_ptr<SwsContext, SwsContextDeleter>;
using SwrContextPtr = std::unique_ptr<SwrContext, SwrContextDeleter>;

/// The time of the first image or sound of the file, in seconds. Most files start at 0, but some
/// don't (MPEG-TS): --from counts from the start of the file, whatever its timestamps are.
double start_time(const AVFormatContext *ctx)
{
    if (ctx->start_time == AV_NOPTS_VALUE || ctx->start_time < 0)
        return 0;
    return ctx->start_time / static_cast<double>(AV_TIME_BASE);
}

/// Moves to a key image before 'from', so everything can be decoded from there
void seek_before(AVFormatContext *ctx, timestamp_t from, const std::string &movie_path)
{
    double seconds = from - 10;
    if (seconds <= 0)
        return; //  Just opened: we're at the start

    int64_t to = (start_time(ctx) + seconds) * AV_TIME_BASE;
    int ret = avformat_seek_file(ctx, -1, INT64_MIN, to, to, 0);
    if (ret < 0)
        throw ffmpeg_error("Cannot seek in file", ret, movie_path);
}

int64_t frame_duration(const AVFrame *frame)
{
#if LIBAVUTIL_VERSION_INT >= AV_VERSION_INT(57, 30, 100)
    return frame->duration;
#else
    return frame->pkt_duration;
#endif
}
} // namespace

float audio_sample_as_float(const AVFrame *frame, int channel, int index)
{
    auto format = static_cast<AVSampleFormat>(frame->format);
    bool planar = av_sample_fmt_is_planar(format);
    int channels = frame->ch_layout.nb_channels;
    const uint8_t *base = planar ? frame->extended_data[channel] : frame->extended_data[0];
    int at = planar ? index : index * channels + channel;

    switch (av_get_packed_sample_fmt(format))
    {
    case AV_SAMPLE_FMT_U8:
        return (base[at] - 128) / 128.0f;
    case AV_SAMPLE_FMT_S16:
        return reinterpret_cast<const int16_t *>(base)[at] / 32768.0f;
    case AV_SAMPLE_FMT_S32:
        return reinterpret_cast<const int32_t *>(base)[at] / 2147483648.0f;
    case AV_SAMPLE_FMT_S64:
        return static_cast<float>(reinterpret_cast<const int64_t *>(base)[at] / 9223372036854775808.0);
    case AV_SAMPLE_FMT_FLT:
        return reinterpret_cast<const float *>(base)[at];
    case AV_SAMPLE_FMT_DBL:
        return static_cast<float>(reinterpret_cast<const double *>(base)[at]);
    default:
        throw flim_error(std::format("Unsupported audio sample format '{}'",
                                     av_get_sample_fmt_name(format) ? av_get_sample_fmt_name(format) : "unknown"));
    }
}

/// Changes the sample rate. Unlike picking the nearest samples, it removes the sounds too high for
/// the new rate, which would come back as noise.
static std::vector<float> resample(const std::vector<float> &samples, int from_rate, int to_rate)
{
    if (from_rate == to_rate || samples.empty())
        return samples;

    AVChannelLayout mono = AV_CHANNEL_LAYOUT_MONO;
    SwrContext *raw_ctx = nullptr;
    int ret = swr_alloc_set_opts2(&raw_ctx, &mono, AV_SAMPLE_FMT_FLT, to_rate, &mono, AV_SAMPLE_FMT_FLT, from_rate, 0,
                                  nullptr);
    SwrContextPtr ctx(raw_ctx);
    if (ret < 0)
        throw ffmpeg_error("Cannot convert the sound", ret);
    ret = swr_init(ctx.get());
    if (ret < 0)
        throw ffmpeg_error("Cannot convert the sound", ret);

    std::vector<float> result;
    std::vector<float> buffer(65536);
    auto convert = [&](const float *in, int count)
    {
        auto *in_data = reinterpret_cast<const uint8_t *>(in);
        auto *out_data = reinterpret_cast<uint8_t *>(buffer.data());
        int converted = swr_convert(ctx.get(), &out_data, buffer.size(), in ? &in_data : nullptr, count);
        if (converted < 0)
            throw ffmpeg_error("Cannot convert the sound", converted);
        result.insert(std::end(result), std::begin(buffer), std::begin(buffer) + converted);
        return converted;
    };

    constexpr size_t chunk = 16384;
    for (size_t i = 0; i < samples.size(); i += chunk)
        convert(samples.data() + i, std::min(chunk, samples.size() - i));
    while (convert(nullptr, 0) > 0) //  What the converter still holds
        ;

    //  The filter's tail goes a bit further than the sound
    size_t expected = std::ceil(samples.size() * static_cast<double>(to_rate) / from_rate);
    result.resize(std::min(result.size(), expected));
    return result;
}

std::vector<sound_frame_t> mac_sound_from(const std::vector<float> &samples, int sample_rate)
{
    auto sound = resample(samples, sample_rate, sound_frame_t::size * constants::ticks_per_second);

    //  As loud as possible. Silence stays in the middle, even when the sound isn't symmetrical
    float peak = 0;
    for (auto v : sound)
        peak = std::max(peak, std::abs(v));

    std::vector<sound_frame_t> result((sound.size() + sound_frame_t::size - 1) / sound_frame_t::size);
    if (peak > 0)
        for (size_t i = 0; i != sound.size(); i++)
            result[i / sound_frame_t::size].at(i % sound_frame_t::size) = 128 + std::lround(sound[i] / peak * 127);
    return result;
}

/// This stores a mono sound, as it is decoded
class sound_buffer
{
    std::vector<float> data_;
    int sample_rate_; //  # of samples per second

  public:
    explicit sound_buffer(int sample_rate) : sample_rate_{sample_rate} {}

    void append_silence(double duration)
    {
        data_.insert(std::end(data_), static_cast<size_t>(sample_rate_ * duration), 0);
    }

    //  Mixes all channels of a decoded frame down to mono
    void append_samples(const AVFrame *frame)
    {
        int channels = frame->ch_layout.nb_channels;
        for (int i = 0; i != frame->nb_samples; i++)
        {
            float v = 0;
            for (int j = 0; j != channels; j++)
                v += audio_sample_as_float(frame, j, i);
            data_.push_back(v / channels);
        }
    }

    [[nodiscard]] std::vector<sound_frame_t> mac_sound() const
    {
        return mac_sound_from(data_, sample_rate_);
    }
};

image_clock::image_clock(double fps, double from) : fps_{fps}, from_{from} {}

size_t image_clock::index_at(double time)
{
    if (!origin_)
    {
        //  The images of the flim start with the first image of the video, unless it comes late
        double late = (time - from_) * fps_;
        first_index_ = late > 1.05 ? static_cast<size_t>(late - 0.05) : 0;
        origin_ = time;
    }
    return first_index_ + std::lround(std::max(0.0, (time - *origin_) * fps_));
}

double constant_frame_rate(double nominal, double average)
{
    if (!(nominal > 0))
        nominal = average;
    if (!(nominal > 0))
        return 25;

    //  With a variable rate, 'nominal' is precise enough for the time of every image, and may be
    //  far above what the video really shows
    bool variable = average > 0 && std::abs(nominal - average) > nominal * 0.05;
    return variable ? std::min(nominal, 60.0) : nominal;
}

/// Lazy video-only reader: decodes the video as next() is called.
/// Audio is handled separately via the decode_audio() free function.
///
/// The images are returned at a constant rate, whatever the video does: when an image stays longer,
/// it's returned several times, and when several come at the same moment, only the last one is.
/// So, the picture always follows the sound.
class ffmpeg_reader final : public input_reader
{
    struct timed_image
    {
        std::unique_ptr<grayscale> image;
        size_t index; //  When it is shown
        size_t end;   //  When it ends, if nothing replaces it
    };

    AVFormatContextPtr format_context_;
    const AVCodec *video_decoder_;
    AVStream *video_stream_;
    AVCodecContextPtr video_codec_context_;
    SwsContextPtr converter_; //  For the formats we can't read directly
    AVFramePtr converted_;
    AVPacketPtr pkt_;
    AVFramePtr frame_;
    int ixv;                                   //  Video stream index
    std::unique_ptr<grayscale> video_image_;   //  Size of the video input
    std::unique_ptr<grayscale> default_image_; //  Size of our output
    std::vector<uint8_t> luma_;                //  Same size as video_image_
    double first_frame_second_;
    double fps_;
    size_t frame_to_extract_;
    std::optional<image_clock> clock_;
    double last_time_ = 0;     //  Time of the last decoded image
    size_t index_ = 0;         //  Next image to return
    timed_image current_ = {}; //  What the video shows at that time
    timed_image ahead_ = {};   //  What comes after
    bool started_ = false;

    /// Can we use the first plane of the image as it is?
    static bool has_luma_plane(int format)
    {
        const auto *desc = av_pix_fmt_desc_get(static_cast<AVPixelFormat>(format));
        constexpr auto others =
            AV_PIX_FMT_FLAG_RGB | AV_PIX_FMT_FLAG_PAL | AV_PIX_FMT_FLAG_BITSTREAM | AV_PIX_FMT_FLAG_HWACCEL;
        return desc && !(desc->flags & others) && desc->comp[0].plane == 0 && desc->comp[0].step == 1 &&
               desc->comp[0].offset == 0 && desc->comp[0].depth == 8;
    }

    /// The decoded image, in 8 bits luma and with the size of the first one
    const AVFrame *luma_frame()
    {
        int W = video_image_->W();
        int H = video_image_->H();
        if (has_luma_plane(frame_->format) && frame_->width == W && frame_->height == H)
            return frame_.get();

        converter_.reset(sws_getCachedContext(converter_.release(), frame_->width, frame_->height,
                                              static_cast<AVPixelFormat>(frame_->format), W, H, AV_PIX_FMT_YUV420P,
                                              SWS_BICUBIC, nullptr, nullptr, nullptr));
        if (!converter_)
        {
            const char *name = av_get_pix_fmt_name(static_cast<AVPixelFormat>(frame_->format));
            throw flim_error(std::format("Unsupported pixel format '{}'", name ? name : "unknown"));
        }

        if (!converted_)
        {
            converted_.reset(av_frame_alloc());
            if (!converted_)
                throw flim_error("Cannot allocate image buffer");
            converted_->format = AV_PIX_FMT_YUV420P;
            converted_->width = W;
            converted_->height = H;
            int ret = av_frame_get_buffer(converted_.get(), 0);
            if (ret < 0)
                throw ffmpeg_error("Cannot allocate image buffer", ret);
        }

        sws_scale(converter_.get(), frame_->data, frame_->linesize, 0, frame_->height, converted_->data,
                  converted_->linesize);
        return converted_.get();
    }

    /// The image in frame_, at the size of our output
    std::unique_ptr<grayscale> image_from_frame()
    {
        const AVFrame *source = luma_frame();
        size_t W = video_image_->W();
        for (size_t y = 0; y != video_image_->H(); y++)
            memcpy(luma_.data() + y * W, source->data[0] + static_cast<ptrdiff_t>(y) * source->linesize[0], W);
        video_image_->set_luma(luma_.data());

        auto image = std::make_unique<grayscale>(*default_image_);
        copy(*image, *video_image_, true, 0.5, 0.5);
        return image;
    }

    /// Decodes into frame_. Returns false at the end of the video
    bool decode_frame()
    {
        for (;;)
        {
            int ret = avcodec_receive_frame(video_codec_context_.get(), frame_.get());
            if (ret == 0)
                return true;
            if (ret == AVERROR_EOF)
                return false;
            if (ret != AVERROR(EAGAIN))
            {
                report("Error during video decoding", ret);
                return false;
            }

            //  The decoder needs more data
            do
                av_packet_unref(pkt_.get());
            while ((ret = av_read_frame(format_context_.get(), pkt_.get())) >= 0 && pkt_->stream_index != ixv);

            //  At the end of the file, it still has images to give
            ret = avcodec_send_packet(video_codec_context_.get(), ret >= 0 ? pkt_.get() : nullptr);
            av_packet_unref(pkt_.get());
            if (ret < 0 && ret != AVERROR_EOF)
            {
                report("Error sending video packet", ret);
                return false;
            }
        }
    }

    static void report(const char *message, int error)
    {
        char errbuf[AV_ERROR_MAX_STRING_SIZE];
        av_strerror(error, errbuf, AV_ERROR_MAX_STRING_SIZE);
        std::cerr << std::format("{}: {}\n", message, errbuf);
    }

    /// The next image of the video after the requested start time. No image at the end
    timed_image decode_image()
    {
        double time_base = av_q2d(video_stream_->time_base);
        while (decode_frame())
        {
            double time = last_time_ + 1 / fps_;
            if (frame_->best_effort_timestamp != AV_NOPTS_VALUE)
                time = frame_->best_effort_timestamp * time_base - start_time(format_context_.get());
            last_time_ = time;

            if (time < first_frame_second_)
                continue;

            size_t index = clock_->index_at(time);
            size_t length = std::lround(std::max<int64_t>(frame_duration(frame_.get()), 0) * time_base * fps_);
            return {image_from_frame(), index, index + std::max<size_t>(length, 1)};
        }
        return {};
    }

    void init_video_context()
    {
        video_codec_context_.reset(avcodec_alloc_context3(video_decoder_));
        if (!video_codec_context_)
            throw flim_error("Cannot allocate video codec context");

        int ret = avcodec_parameters_to_context(video_codec_context_.get(), video_stream_->codecpar);
        if (ret < 0)
            throw ffmpeg_error("Failed to copy video codec parameters", ret);

        video_codec_context_->thread_count = 0; //  As many as there are cores

        int ret2 = avcodec_open2(video_codec_context_.get(), video_decoder_, nullptr);
        if (ret2 < 0)
            throw ffmpeg_error("Cannot open video codec", ret2);

        if (sDebug)
        {
            const char *name = av_get_pix_fmt_name(video_codec_context_->pix_fmt);
            std::clog << std::format("VIDEO CODEC OPENED WITH PIXEL FORMAT {}\n", name ? name : "unknown");
        }
    }

    void open_media_file(const std::string &movie_path)
    {
        AVFormatContext *raw_ctx = nullptr;
        int ret = avformat_open_input(&raw_ctx, movie_path.c_str(), NULL, NULL);
        if (ret != 0)
            throw ffmpeg_error("Cannot open input file", ret, movie_path);
        format_context_.reset(raw_ctx);

        int ret2 = avformat_find_stream_info(format_context_.get(), NULL);
        if (ret2 < 0)
            throw ffmpeg_error("Cannot find stream information", ret2, movie_path);

        if (sDebug)
            std::clog << std::format("Searching for video in {} streams\n", format_context_->nb_streams);

        ixv = av_find_best_stream(format_context_.get(), AVMEDIA_TYPE_VIDEO, -1, -1, &video_decoder_, 0);

        if (ixv == AVERROR_STREAM_NOT_FOUND)
            throw ffmpeg_error("No video stream found in file", ixv, movie_path);
        if (ixv == AVERROR_DECODER_NOT_FOUND)
            throw ffmpeg_error("No suitable video decoder available", ixv, movie_path);

        if (sDebug)
            std::clog << std::format("Video stream index: {}\n", ixv);

        video_stream_ = format_context_->streams[ixv];
    }

    void seek_to_start(const std::string &movie_path, timestamp_t from, timestamp_t duration)
    {
        timestamp_t actual_duration = format_context_->duration / (double)AV_TIME_BASE;
        if (format_context_->duration > 0 && duration > actual_duration)
        {
            std::clog << std::format(
                "Warning: Requested duration ({}s) exceeds video length ({}s). Trimming to video length.\n", duration,
                actual_duration);
            duration = actual_duration;
        }

        seek_before(format_context_.get(), from, movie_path);

        fps_ = constant_frame_rate(av_q2d(video_stream_->r_frame_rate), av_q2d(video_stream_->avg_frame_rate));

        if (sDebug)
        {
            std::clog << std::format("Video: {}x{}@{} fps (average {}, used {}) timebase:{}\n",
                                     video_stream_->codecpar->width, video_stream_->codecpar->height,
                                     av_q2d(video_stream_->r_frame_rate), av_q2d(video_stream_->avg_frame_rate), fps_,
                                     av_q2d(video_stream_->time_base));
        }

        first_frame_second_ = from;
        frame_to_extract_ = duration * fps_;
        clock_.emplace(fps_, from);
    }

    void allocate_buffers()
    {
        int W = video_codec_context_->width;
        int H = video_codec_context_->height;
        if (W <= 0 || H <= 0)
            throw flim_error("The size of the video is unknown");

        video_image_ = std::make_unique<grayscale>(W, H);
        luma_.resize(static_cast<size_t>(W) * H);

        // Compute output dimensions preserving aspect ratio relative to 512x342
        double aspect = W / (double)H;
        if (aspect > 512 / 342.0)
            default_image_ = std::make_unique<grayscale>(342 * aspect, 342);
        else
            default_image_ = std::make_unique<grayscale>(512, 512 / aspect);

        frame_.reset(av_frame_alloc());
        pkt_.reset(av_packet_alloc());
        if (!frame_ || !pkt_)
            throw flim_error("Failed to allocate packet");
    }

  public:
    ffmpeg_reader(const std::string &movie_path, timestamp_t from, timestamp_t duration)
    {
        av_log_set_level(AV_LOG_WARNING);
        open_media_file(movie_path);
        seek_to_start(movie_path, from, duration);
        init_video_context();
        allocate_buffers();
    }

    double frame_rate() override
    {
        return fps_;
    }

    /// Lazily decode and return the next image, or nullptr when done.
    std::unique_ptr<grayscale> next() override
    {
        if (index_ >= frame_to_extract_)
            return nullptr;

        if (!started_)
        {
            started_ = true;
            ahead_ = decode_image();
            if (!ahead_.image)
                return nullptr;
        }

        //  If the video starts late, its first image is already there
        while (ahead_.image && (ahead_.index <= index_ || !current_.image))
        {
            current_ = std::move(ahead_);
            ahead_ = decode_image();
        }

        if (!ahead_.image && index_ >= current_.end)
            return nullptr;

        index_++;
        return std::make_unique<grayscale>(*current_.image);
    }

    /// Audio is handled by the separate decode_audio() function
    std::unique_ptr<sound_frame_t> next_sound() override
    {
        return nullptr;
    }
};

std::unique_ptr<input_reader> make_ffmpeg_reader(const std::string &movie_path, timestamp_t from, timestamp_t duration)
{
    return std::make_unique<ffmpeg_reader>(movie_path, from, duration);
}

/// Bundles the FFmpeg state needed to decode an audio stream.
struct audio_decode_context
{
    AVFormatContextPtr format_context;
    AVCodecContextPtr codec_context;
    AVStream *stream = nullptr;
    int stream_index = -1;
};

/// Open a media file and prepare its audio stream for decoding.
/// Returns nullopt if the file has no audio stream.
std::optional<audio_decode_context> open_audio_stream(const std::string &movie_path)
{
    av_log_set_level(AV_LOG_WARNING);

    AVFormatContext *raw_ctx = nullptr;
    int ret = avformat_open_input(&raw_ctx, movie_path.c_str(), NULL, NULL);
    if (ret != 0)
        throw ffmpeg_error("Cannot open input file for audio", ret, movie_path);
    AVFormatContextPtr format_context(raw_ctx);

    int ret2 = avformat_find_stream_info(format_context.get(), NULL);
    if (ret2 < 0)
        throw ffmpeg_error("Cannot find stream information for audio", ret2, movie_path);

    const AVCodec *audio_decoder = nullptr;
    int ixa = av_find_best_stream(format_context.get(), AVMEDIA_TYPE_AUDIO, -1, -1, &audio_decoder, 0);

    if (ixa == AVERROR_STREAM_NOT_FOUND)
    {
        std::cerr << std::format("NO SOUND -- INSERTING SILENCE\n");
        return std::nullopt;
    }
    if (ixa == AVERROR_DECODER_NOT_FOUND)
        throw ffmpeg_error("No suitable audio decoder available", ixa, movie_path);

    AVCodecContextPtr codec_context(avcodec_alloc_context3(audio_decoder));
    if (!codec_context)
        throw flim_error("Cannot allocate audio codec context");

    int ret3 = avcodec_parameters_to_context(codec_context.get(), format_context->streams[ixa]->codecpar);
    if (ret3 < 0)
        throw ffmpeg_error("Failed to copy audio codec parameters", ret3);

    int ret4 = avcodec_open2(codec_context.get(), audio_decoder, nullptr);
    if (ret4 < 0)
        throw ffmpeg_error("Cannot open audio codec", ret4);

    if (sDebug)
    {
        std::clog << std::format("AUDIO CODEC: {}\n", avcodec_get_name(codec_context->codec_id));
        std::clog << std::format("SAMPLE FORMAT: {}\n", av_get_sample_fmt_name(codec_context->sample_fmt));
        std::clog << std::format("# CHANNELS: {}\n", codec_context->ch_layout.nb_channels);
        std::clog << std::format("SAMPLE RATE: {}\n", codec_context->sample_rate);
    }

    audio_decode_context ctx;
    ctx.stream = format_context->streams[ixa];
    ctx.stream_index = ixa;
    ctx.format_context = std::move(format_context);
    ctx.codec_context = std::move(codec_context);
    return ctx;
}

/// Decode only the audio stream from a media file, normalize, and convert to Mac sound frames.
std::vector<sound_frame_t> decode_audio(const std::string &movie_path, timestamp_t from, timestamp_t duration)
{
    auto ctx_opt = open_audio_stream(movie_path);
    if (!ctx_opt)
        return {};

    auto &ctx = *ctx_opt;
    int n_channels = ctx.codec_context->ch_layout.nb_channels;
    sound_buffer sound(ctx.codec_context->sample_rate);

    std::clog << std::format("Audio stream: {}Hz, {} channel(s)\n", ctx.codec_context->sample_rate, n_channels);

    seek_before(ctx.format_context.get(), from, movie_path);

    AVFramePtr frame(av_frame_alloc());
    AVPacketPtr pkt(av_packet_alloc());
    if (!pkt)
        throw flim_error("Failed to allocate packet for audio");

    bool found_sound = false;
    double end_time = from + duration;
    double last_log_time = from;
    double start = start_time(ctx.format_context.get());

    // Shared logic: process a single decoded audio frame
    auto process_frame = [&](AVFrame *f) -> bool
    {
        double pts = f->best_effort_timestamp * av_q2d(ctx.stream->time_base) - start;
        if (pts >= end_time)
            return false; // signal caller to stop

        if (pts < from)
            return true; // skip, keep going

        if (pts - last_log_time >= 5.0)
        {
            std::clog << std::format("  Decoding audio: {:.1f}s / {:.1f}s ({:.0f}%)\r", pts, end_time,
                                     (pts - from) / duration * 100.0);
            std::clog.flush();
            last_log_time = pts;
        }

        if (!found_sound)
        {
            found_sound = true;
            auto skip = pts - from;
            if (skip > 0)
            {
                std::clog << std::format("Inserting {:.3f} seconds of silence\n", skip);
                sound.append_silence(skip);
            }
        }
        sound.append_samples(f);
        return true;
    };

    // Receive all available decoded frames from the codec
    auto drain_decoder = [&]() -> bool
    {
        while (true)
        {
            int r = avcodec_receive_frame(ctx.codec_context.get(), frame.get());
            if (r == AVERROR(EAGAIN) || r == AVERROR_EOF)
                return true;
            if (r < 0)
                return true;
            if (!process_frame(frame.get()))
                return false;
        }
    };

    // Decode all audio packets
    std::clog << std::format("Decoding audio...\n");
    bool keep_going = true;
    while (keep_going && av_read_frame(ctx.format_context.get(), pkt.get()) >= 0)
    {
        if (pkt->stream_index != ctx.stream_index)
        {
            av_packet_unref(pkt.get());
            continue;
        }
        int r = avcodec_send_packet(ctx.codec_context.get(), pkt.get());
        av_packet_unref(pkt.get());
        if (r < 0 && r != AVERROR(EAGAIN) && r != AVERROR_EOF)
            continue;
        keep_going = drain_decoder();
    }

    // Flush the decoder
    avcodec_send_packet(ctx.codec_context.get(), nullptr);
    drain_decoder();

    auto result = sound.mac_sound();
    std::clog << std::format("Audio: {} sound frames ({:.2f}s)\n", result.size(), result.size() / 60.0);
    return result;
}

} // namespace macflim
