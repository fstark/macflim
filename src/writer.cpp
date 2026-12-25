#include "writer.hpp"

#include "errors.hpp"

#include <cstring>
#include <filesystem>
#include <format>
#include <iostream>
#include <random>
#include <vector>

extern "C"
{
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/avutil.h>
#include <libavutil/opt.h>
#include <libavutil/time.h>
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
            avformat_free_context(ctx);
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

using AVFormatContextPtr = std::unique_ptr<AVFormatContext, AVFormatContextDeleter>;
using AVCodecContextPtr = std::unique_ptr<AVCodecContext, AVCodecContextDeleter>;
using AVFramePtr = std::unique_ptr<AVFrame, AVFrameDeleter>;
} // namespace

class ffmpeg_writer final : public output_writer
{
    size_t W_; // Should be in output_writer
    size_t H_;

    /* check that a given sample format is supported by the encoder */
    static int check_sample_fmt(const AVCodec *codec, enum AVSampleFormat sample_fmt)
    {
#if LIBAVCODEC_VERSION_INT < AV_VERSION_INT(61, 13, 100)
        const enum AVSampleFormat *p = codec->sample_fmts;
#else
        const enum AVSampleFormat *p = nullptr;

        avcodec_get_supported_config(nullptr, codec, AV_CODEC_CONFIG_SAMPLE_FORMAT, 0,
                                     reinterpret_cast<const void **>(&p), nullptr);
#endif
        while (p && *p != AV_SAMPLE_FMT_NONE)
        {
            if (sDebug)
                std::clog << std::format("[{}] ", av_get_sample_fmt_name(*p));
            if (*p == sample_fmt)
                return 1;
            p++;
        }
        return 0;
    }

    AVFramePtr videoFrame;
    AVFramePtr audio_frame;
    AVCodecContextPtr video_context;
    AVCodecContextPtr audio_context;
    int frameCounter = 0;
    AVFormatContextPtr ofctx;
    const AVOutputFormat *oformat = nullptr;

    // The Mac sound is 370 samples per tick (22200 Hz), the mp4 one 735 (44100 Hz)
    static constexpr size_t audio_tick_samples = 735;
    static constexpr size_t audio_frame_samples = 1024; // What the encoder takes at once
    std::vector<float> pending_audio;                   // Not given to the encoder yet
    int audio_frame_counter = 0;

    void ensure_video_frame_allocated()
    {
        if (videoFrame)
            return;

        videoFrame.reset(av_frame_alloc());
        if (!videoFrame)
            throw flim_error("Failed to allocate video frame");

        videoFrame->format = AV_PIX_FMT_YUV420P;
        videoFrame->width = video_context->width;
        videoFrame->height = video_context->height;
        int err = av_frame_get_buffer(videoFrame.get(), 32);
        if (err < 0)
            throw ffmpeg_error("Failed to allocate picture buffer", err);

        av_frame_make_writable(videoFrame.get());
        memset(videoFrame->data[1], 128, H_ / 2 * videoFrame->linesize[1]);
        memset(videoFrame->data[2], 128, H_ / 2 * videoFrame->linesize[2]);
    }

    void render_video_frame(const grayscale &img)
    {
        ensure_video_frame_allocated();

        uint8_t *p = videoFrame->data[0];
        for (size_t y = 0; y != H_; y++)
            for (size_t x = 0; x != W_; x++)
                *p++ = img.at(x, y) <= 0.5 ? 0 : 255;
    }

    void encode_video_packet()
    {
        int err = avcodec_send_frame(video_context.get(), videoFrame.get());
        if (err < 0)
            throw ffmpeg_error("Failed to send video frame", err);

        AVPacket pkt;
        av_init_packet(&pkt);
        pkt.data = NULL;
        pkt.size = 0;
        pkt.flags |= AV_PKT_FLAG_KEY;
        if (avcodec_receive_packet(video_context.get(), &pkt) == 0)
        {
            av_interleaved_write_frame(ofctx.get(), &pkt);
            av_packet_unref(&pkt);
        }
    }

    void write_audio_packets()
    {
        AVPacket pkt;
        av_init_packet(&pkt);
        pkt.data = NULL;
        pkt.size = 0;

        int err;
        while ((err = avcodec_receive_packet(audio_context.get(), &pkt)) == 0)
        {
            pkt.stream_index = 1;
            av_packet_rescale_ts(&pkt, AVRational{1, 44100}, ofctx->streams[1]->time_base);
            av_interleaved_write_frame(ofctx.get(), &pkt);
            av_packet_unref(&pkt);
        }
        if (err != AVERROR(EAGAIN) && err != AVERROR_EOF)
            throw ffmpeg_error("Error encoding audio frame", err);
    }

    //  Encodes the pending sound, by complete frames
    void encode_audio()
    {
        size_t used = 0;
        for (; pending_audio.size() - used >= audio_frame_samples; used += audio_frame_samples)
        {
            int err = av_frame_make_writable(audio_frame.get());
            if (err < 0)
                throw ffmpeg_error("Error allocating an audio buffer", err);
            memcpy(audio_frame->data[0], pending_audio.data() + used, audio_frame_samples * sizeof(float));
            audio_frame->pts = audio_frame_counter * audio_frame_samples;
            audio_frame_counter++;

            err = avcodec_send_frame(audio_context.get(), audio_frame.get());
            if (err < 0)
                throw ffmpeg_error("Error sending the frame to the encoder", err);
            write_audio_packets();
        }
        pending_audio.erase(pending_audio.begin(), pending_audio.begin() + used);
    }

    void add_audio(const sound_frame_t &snd)
    {
        for (size_t i = 0; i != audio_tick_samples; i++)
            pending_audio.push_back((*(snd.begin() + i * sound_frame_t::size / audio_tick_samples) - 128.0) / 128);
        encode_audio();
    }

    void flush_audio()
    {
        if (!pending_audio.empty())
            pending_audio.resize(audio_frame_samples); // Ends with silence
        encode_audio();
        avcodec_send_frame(audio_context.get(), nullptr);
        write_audio_packets();
    }

    void pushFrame(const grayscale &img, const sound_frame_t &snd)
    {
        render_video_frame(img);
        videoFrame->pts = 1500 * frameCounter;
        encode_video_packet();
        add_audio(snd);
        frameCounter++;
    }

    static void dump_codecs()
    {
        void *i = 0;
        const AVCodec *p;

        while ((p = av_codec_iterate(&i)))
        {
            std::clog << std::format("{} ", p->name);
        }

        std::clog << std::format("\n");
    }

    void init_output_format(const std::string &filename)
    {
        oformat = av_guess_format(nullptr, filename.c_str(), nullptr);
        if (!oformat)
            throw io_error("Can't create output format", filename);

        AVFormatContext *raw_ofctx = nullptr;
        int err = avformat_alloc_output_context2(&raw_ofctx, oformat, nullptr, filename.c_str());
        if (err < 0)
            throw ffmpeg_error("Can't create output context", err, filename);
        ofctx.reset(raw_ofctx);
    }

    void init_video_stream()
    {
        const AVCodec *video_codec = avcodec_find_encoder(oformat->video_codec);
        if (!video_codec)
            throw flim_error("Can't create video codec");

        AVStream *stream = avformat_new_stream(ofctx.get(), video_codec);
        if (!stream)
            throw flim_error("Can't create video stream");

        video_context.reset(avcodec_alloc_context3(video_codec));
        if (!video_context)
            throw flim_error("Can't create video codec context");

        stream->codecpar->codec_id = oformat->video_codec;
        stream->codecpar->codec_type = AVMEDIA_TYPE_VIDEO;
        stream->codecpar->width = W_;
        stream->codecpar->height = H_;
        stream->codecpar->format = AV_PIX_FMT_YUV420P;
        stream->codecpar->bit_rate = 60 * 6000 * 8;

        int ret = avcodec_parameters_to_context(video_context.get(), stream->codecpar);
        if (ret < 0)
            throw ffmpeg_error("Failed to copy codec parameters to context", ret);

        video_context->time_base = (AVRational){1, 30};
        video_context->max_b_frames = 2;
        video_context->gop_size = 12;
        video_context->framerate = (AVRational){60, 1};

        if (stream->codecpar->codec_id == AV_CODEC_ID_H264)
            av_opt_set(video_context.get(), "preset", "ultrafast", 0);
        else if (stream->codecpar->codec_id == AV_CODEC_ID_H265)
            av_opt_set(video_context.get(), "preset", "ultrafast", 0);

        avcodec_parameters_from_context(stream->codecpar, video_context.get());

        int err = avcodec_open2(video_context.get(), video_codec, NULL);
        if (err < 0)
            throw ffmpeg_error("Failed to open codec", err);
    }

    void init_audio_stream()
    {
        auto audio_codec = avcodec_find_encoder(oformat->audio_codec);
        if (!audio_codec)
            throw flim_error("Audio codec not found");

        audio_context.reset(avcodec_alloc_context3(audio_codec));
        if (!audio_context)
            throw flim_error("Could not allocate audio codec context");

        audio_context->sample_fmt = AV_SAMPLE_FMT_FLTP;
        if (!check_sample_fmt(audio_codec, audio_context->sample_fmt))
            throw flim_error("Encoder does not support FLT planar samples");

        audio_context->sample_rate = 44100;
        audio_context->ch_layout = (AVChannelLayout)AV_CHANNEL_LAYOUT_MONO;
        audio_context->ch_layout.nb_channels = 1;

        int ret = avcodec_open2(audio_context.get(), audio_codec, NULL);
        if (ret < 0)
            throw ffmpeg_error("Could not open audio codec", ret);

        AVStream *audio_stream = avformat_new_stream(ofctx.get(), audio_codec);
        if (!audio_stream)
            throw flim_error("Cannot create audio stream");

        audio_stream->id = 1;
        audio_stream->time_base = (AVRational){1, 44100};
        avcodec_parameters_from_context(audio_stream->codecpar, audio_context.get());

        audio_frame.reset(av_frame_alloc());
        if (!audio_frame)
            throw flim_error("Error allocating an audio frame");

        audio_frame->format = audio_context->sample_fmt;
        audio_frame->ch_layout = audio_context->ch_layout;
        audio_frame->sample_rate = audio_context->sample_rate;
        audio_frame->nb_samples = audio_frame_samples;
        int err = av_frame_get_buffer(audio_frame.get(), 0);
        if (err < 0)
            throw ffmpeg_error("Error allocating an audio buffer", err);

        if (sDebug)
        {
            std::clog << std::format("Line size = {}\n", audio_frame->linesize[0]);
            std::clog << std::format("Frame size = {}\n", audio_context->frame_size);
        }
    }

    void open_output_file(const std::string &filename)
    {
        if (!(oformat->flags & AVFMT_NOFILE))
        {
            int err = avio_open(&ofctx->pb, filename.c_str(), AVIO_FLAG_WRITE);
            if (err < 0)
                throw ffmpeg_error("Failed to open file", err, filename);
        }

        int err = avformat_write_header(ofctx.get(), NULL);
        if (err < 0)
        {
            char buffer[1025];
            av_strerror(err, buffer, 1024);
            std::cerr << std::format("{}: {}\n", err, buffer);
            throw ffmpeg_error("Failed to write header", err, filename);
        }

        av_dump_format(ofctx.get(), 0, filename.c_str(), 1);
    }

    void flush_delayed_video_frames()
    {
        AVPacket pkt;
        av_init_packet(&pkt);
        pkt.data = NULL;
        pkt.size = 0;

        for (;;)
        {
            avcodec_send_frame(video_context.get(), NULL);
            if (avcodec_receive_packet(video_context.get(), &pkt) == 0)
            {
                av_interleaved_write_frame(ofctx.get(), &pkt);
                av_packet_unref(&pkt);
            }
            else
            {
                break;
            }
        }
    }

  public:
    ffmpeg_writer(const std::string filename, size_t W, size_t H) : W_(W), H_(H)
    {
        init_output_format(filename);
        init_video_stream();
        init_audio_stream();
        open_output_file(filename);
    }

    ~ffmpeg_writer()
    {
        if (sDebug)
            std::clog << std::format("~ffmpeg_writer()\n");

        flush_delayed_video_frames();
        try
        {
            flush_audio();
        }
        catch (const std::exception &error)
        {
            std::cerr << std::format("The end of the sound is missing: {}\n", error.what());
        }

        av_write_trailer(ofctx.get());
        if (!(oformat->flags & AVFMT_NOFILE))
        {
            int err = avio_close(ofctx->pb);
            if (err < 0)
            {
                std::cerr << std::format("Failed to close file: {}\n", err);
            }
        }

        // Smart pointers automatically clean up videoFrame, audio_frame, video_context, audio_context, ofctx

        if (sDebug)
            std::clog << std::format("#### End of video stream\n");
    }

    void write_frame(const grayscale &img, const sound_frame_t &snd) override
    {
        pushFrame(img, snd);
    }
};

class gif_writer final : public output_writer
{
    size_t count_ = 0;
    size_t num_ = 0;
    std::string filename_;
    std::filesystem::path directory_; //  Our own, for the images

  public:
    gif_writer(const std::string filename) : filename_{filename}
    {
        std::random_device random;
        do
            directory_ = std::filesystem::temp_directory_path() / std::format("flimmaker-gif-{:08x}", random());
        while (!std::filesystem::create_directory(directory_));
    }

    void write_frame(const grayscale &img, [[maybe_unused]] const sound_frame_t &snd) override
    {
        if ((count_ % 3) == 0)
        {
            write_grayscale((directory_ / std::format("{:06}.pgm", num_)).string(), img);
            num_++;
        }
        count_++;
    }

    ~gif_writer()
    {
        std::clog << std::format("GENERATING GIF FILE\n");
        try
        {
            //  ImageMagick finds the images by itself: no need for the shell to do it
            std::string command = std::format("convert -delay 5 -loop 0 {} {}",
                                              shell_quote((directory_ / "*.pgm").string()), shell_quote(filename_));
            int res = system(command.c_str());
            if (res != 0)
                std::cerr << std::format("**** FAILED TO GENERATE GIF FILE (retcode={})\n", res);
        }
        catch (const std::exception &error)
        {
            std::cerr << std::format("**** FAILED TO GENERATE GIF FILE ({})\n", error.what());
        }
        std::clog << std::format("DONE\n");

        std::error_code error;
        std::filesystem::remove_all(directory_, error);
    }
};

std::unique_ptr<output_writer> make_ffmpeg_writer(const std::string &movie_path, size_t w, size_t h)
{
    return std::make_unique<ffmpeg_writer>(movie_path, w, h);
}

std::unique_ptr<output_writer> make_gif_writer(const std::string &movie_path, [[maybe_unused]] size_t w,
                                               [[maybe_unused]] size_t h)
{
    return std::make_unique<gif_writer>(movie_path);
}

class pgm_writer final : public output_writer
{
    std::string pattern_;
    size_t frame_num_ = 1;

  public:
    pgm_writer(const std::string &pattern) : pattern_{pattern}
    {
        if (simplesprintf(pattern_, 1) == simplesprintf(pattern_, 2))
            throw config_error("The name of pgm files must contain '%d' or '%06d', for the number of the image",
                               pattern_);

        // Clean up old files matching this pattern
        delete_files_of_pattern(pattern_);
    }

    void write_frame(const grayscale &img, [[maybe_unused]] const sound_frame_t &snd) override
    {
        std::string buffer = simplesprintf(pattern_, frame_num_);
        write_grayscale(buffer.c_str(), img);
        frame_num_++;
    }
};

std::unique_ptr<output_writer> make_pgm_writer(const std::string &pattern)
{
    return std::make_unique<pgm_writer>(pattern);
}

class null_writer final : public output_writer
{
  public:
    void write_frame([[maybe_unused]] const grayscale &img, [[maybe_unused]] const sound_frame_t &snd) override {}
};

std::unique_ptr<output_writer> make_null_writer()
{
    return std::make_unique<null_writer>();
}

} // namespace macflim