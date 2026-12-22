#include "../errors.hpp"
#include "../ffmpeg_reader.hpp"

#include "../doctest.h"

#include <cstdint>
#include <cstring>
#include <memory>

extern "C"
{
#include <libavutil/channel_layout.h>
#include <libavutil/frame.h>
#include <libavutil/samplefmt.h>
}

namespace macflim
{

namespace
{
struct frame_deleter
{
    void operator()(AVFrame *f) const
    {
        av_frame_free(&f);
    }
};
using frame_ptr = std::unique_ptr<AVFrame, frame_deleter>;

//  A stereo frame of 2 samples in the given format, with the left channel
//  holding `left` and the right channel holding `right` (raw sample values)
template <typename T> frame_ptr make_stereo_frame(AVSampleFormat format, T left0, T left1, T right0, T right1)
{
    frame_ptr f(av_frame_alloc());
    REQUIRE(f);
    f->format = format;
    f->nb_samples = 2;
    av_channel_layout_default(&f->ch_layout, 2);
    REQUIRE(av_frame_get_buffer(f.get(), 0) == 0);

    T left[2] = {left0, left1};
    T right[2] = {right0, right1};
    if (av_sample_fmt_is_planar(format))
    {
        std::memcpy(f->extended_data[0], left, sizeof(left));
        std::memcpy(f->extended_data[1], right, sizeof(right));
    }
    else
    {
        T interleaved[4] = {left0, right0, left1, right1};
        std::memcpy(f->extended_data[0], interleaved, sizeof(interleaved));
    }
    return f;
}

void check_stereo(const AVFrame *f, float l0, float l1, float r0, float r1)
{
    CHECK(audio_sample_as_float(f, 0, 0) == doctest::Approx(l0));
    CHECK(audio_sample_as_float(f, 0, 1) == doctest::Approx(l1));
    CHECK(audio_sample_as_float(f, 1, 0) == doctest::Approx(r0));
    CHECK(audio_sample_as_float(f, 1, 1) == doctest::Approx(r1));
}
} // namespace

TEST_CASE("audio sample: float planar (AAC)")
{
    auto f = make_stereo_frame<float>(AV_SAMPLE_FMT_FLTP, 0.5f, -0.25f, 1.0f, -1.0f);
    check_stereo(f.get(), 0.5f, -0.25f, 1.0f, -1.0f);
}

TEST_CASE("audio sample: float interleaved (Opus)")
{
    auto f = make_stereo_frame<float>(AV_SAMPLE_FMT_FLT, 0.5f, -0.25f, 1.0f, -1.0f);
    check_stereo(f.get(), 0.5f, -0.25f, 1.0f, -1.0f);
}

TEST_CASE("audio sample: 16-bit interleaved (PCM)")
{
    auto f = make_stereo_frame<int16_t>(AV_SAMPLE_FMT_S16, 16384, -8192, 32767, -32768);
    check_stereo(f.get(), 0.5f, -0.25f, 32767 / 32768.0f, -1.0f);
}

TEST_CASE("audio sample: 16-bit planar")
{
    auto f = make_stereo_frame<int16_t>(AV_SAMPLE_FMT_S16P, 16384, -8192, 32767, -32768);
    check_stereo(f.get(), 0.5f, -0.25f, 32767 / 32768.0f, -1.0f);
}

TEST_CASE("audio sample: 32-bit interleaved (FLAC 24-bit)")
{
    auto f = make_stereo_frame<int32_t>(AV_SAMPLE_FMT_S32, 1 << 30, -(1 << 29), INT32_MAX, INT32_MIN);
    check_stereo(f.get(), 0.5f, -0.25f, 1.0f, -1.0f);
}

TEST_CASE("audio sample: unsigned 8-bit")
{
    auto f = make_stereo_frame<uint8_t>(AV_SAMPLE_FMT_U8, 192, 96, 255, 0);
    check_stereo(f.get(), 0.5f, -0.25f, 127 / 128.0f, -1.0f);
}

TEST_CASE("audio sample: double planar")
{
    auto f = make_stereo_frame<double>(AV_SAMPLE_FMT_DBLP, 0.5, -0.25, 1.0, -1.0);
    check_stereo(f.get(), 0.5f, -0.25f, 1.0f, -1.0f);
}

TEST_CASE("audio sample: 64-bit planar")
{
    auto f =
        make_stereo_frame<int64_t>(AV_SAMPLE_FMT_S64P, INT64_C(1) << 62, -(INT64_C(1) << 61), INT64_MAX, INT64_MIN);
    check_stereo(f.get(), 0.5f, -0.25f, 1.0f, -1.0f);
}

} // namespace macflim
