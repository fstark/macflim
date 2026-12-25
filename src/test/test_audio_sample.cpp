#include "../errors.hpp"
#include "../ffmpeg_reader.hpp"

#include "../doctest.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <numbers>
#include <vector>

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

static std::vector<float> tone(double frequency, int rate, double seconds, float volume = 0.5)
{
    std::vector<float> samples(rate * seconds);
    for (size_t i = 0; i != samples.size(); i++)
        samples[i] = volume * std::sin(2 * std::numbers::pi * frequency * i / rate);
    return samples;
}

static double loudness(const std::vector<sound_frame_t> &sound)
{
    double sum = 0;
    for (const auto &tick : sound)
        for (auto v : tick)
            sum += (v - 128.0) * (v - 128.0);
    return std::sqrt(sum / (sound.size() * sound_frame_t::size));
}

TEST_CASE("mac_sound_from - length, and as loud as possible")
{
    for (int rate : {8000, 22200, 44100, 48000})
    {
        auto sound = mac_sound_from(tone(440, rate, 1, 0.1), rate);
        CHECK(sound.size() == 60);
        CHECK(loudness(sound) == doctest::Approx(127 / std::sqrt(2)).epsilon(0.02));
    }
}

TEST_CASE("mac_sound_from - nothing, silence and constant sound")
{
    CHECK(mac_sound_from({}, 48000).empty());

    auto silence = mac_sound_from(std::vector<float>(48000), 48000);
    CHECK(silence.size() == 60);
    CHECK(loudness(silence) == 0);

    auto constant = mac_sound_from(std::vector<float>(22200, 0.25f), 22200);
    CHECK(constant[30].at(0) == 255);
}

TEST_CASE("mac_sound_from - silence stays at 128 when the sound isn't symmetrical")
{
    std::vector<float> samples(22200);
    samples[1000] = 0.9f;
    samples[2000] = -0.1f;
    auto sound = mac_sound_from(samples, 22200);
    CHECK(sound[0].at(0) == 128);
    CHECK(sound[1000 / 370].at(1000 % 370) == 255);
    CHECK(sound[2000 / 370].at(2000 % 370) == 114);
}

TEST_CASE("mac_sound_from - sounds too high for the Mac don't become noise")
{
    //  15 kHz can't exist at 22200 Hz: taking the nearest samples made it 7.2 kHz
    auto samples = tone(440, 48000, 1, 0.4);
    auto high = tone(15000, 48000, 1, 0.4);
    auto expected = mac_sound_from(samples, 48000);
    for (size_t i = 0; i != samples.size(); i++)
        samples[i] += high[i];
    auto sound = mac_sound_from(samples, 48000);

    int worst = 0;
    for (size_t t = 5; t != 55; t++)
        for (size_t i = 0; i != sound_frame_t::size; i++)
            worst = std::max(worst, std::abs(sound[t].at(i) - expected[t].at(i)));
    CHECK(worst <= 3);
}

TEST_CASE("image_clock - constant rate: one image after the other")
{
    //  Times rounded to 1 ms, as in mkv files, and starting between two images
    image_clock clock{24000 / 1001.0, 88};
    for (size_t i = 0; i != 10000; i++)
        CHECK(clock.index_at(std::round((88.03 + i * 1001 / 24000.0) * 1000) / 1000) == i);
}

TEST_CASE("image_clock - gaps, bursts, and a video that starts late")
{
    image_clock clock{30, 0};
    CHECK(clock.index_at(0) == 0);
    CHECK(clock.index_at(2) == 60);
    CHECK(clock.index_at(2.001) == 60);
    CHECK(clock.index_at(2.034) == 61);

    image_clock late{30, 10};
    CHECK(late.index_at(11) == 29);
    CHECK(late.index_at(12) == 59);
}

TEST_CASE("constant_frame_rate")
{
    CHECK(constant_frame_rate(24, 24) == 24);
    CHECK(constant_frame_rate(120, 120) == 120);
    CHECK(constant_frame_rate(30, 29.9) == 30);
    CHECK(constant_frame_rate(240, 30.04) == 60);
    CHECK(constant_frame_rate(60, 7.9) == 60);
    CHECK(constant_frame_rate(0, 12) == 12);
    CHECK(constant_frame_rate(0, 0) == 25);
}

} // namespace macflim
