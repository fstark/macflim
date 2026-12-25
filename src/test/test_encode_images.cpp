#include "../encode_images.hpp"

#include "../decoder.hpp"
#include "../grayscale.hpp"
#include "../profile.hpp"

#include "../doctest.h"

#include <memory>
#include <vector>

namespace macflim
{

namespace
{

constexpr size_t W = 512;
constexpr size_t H = 342;

grayscale gray(float value)
{
    grayscale img(W, H);
    fill(img, value);
    return img;
}

//  Opens a fixed list of images, from the start each time
std::function<image_stream()> video_of(const std::vector<grayscale> &images)
{
    return [images]() -> image_stream
    {
        auto next = std::make_shared<size_t>(0);
        return [images, next]() -> std::optional<grayscale>
        {
            if (*next < images.size())
                return images[(*next)++];
            return std::nullopt;
        };
    };
}

encoding_settings settings_for(const char *profile_name, const std::vector<sound_frame_t> &sound,
                               const std::string &watermark = "", const std::vector<subtitle> &subtitles = {},
                               double fps = 30.0)
{
    encoding_profile prof;
    encoding_profile::profile_named(profile_name, prof);
    auto settings = encoding_settings::from_profile(prof, watermark, fps, subtitles, sound);
    settings.keep_screens = true;
    return settings;
}

} // namespace

TEST_CASE("encode_images: a simple sequence")
{
    std::vector<sound_frame_t> sound(300);
    auto settings = settings_for("se30", sound);
    std::vector<grayscale> images;
    for (int i = 0; i < 5; i++)
        images.push_back(gray(i * 0.2f));

    auto encoded = encode_images(settings, video_of(images), true, false);
    CHECK(encoded.image_count == 5);
    CHECK(encoded.frames.size() > 0);
    CHECK(encoded.frames.size() <= 10); //  5 images of 2 ticks at most
}

TEST_CASE("encode_images: no image gives no frame")
{
    std::vector<sound_frame_t> sound;
    auto settings = settings_for("se30", sound);
    auto encoded = encode_images(settings, video_of({}), true, false);
    CHECK(encoded.frames.empty());
    CHECK(encoded.image_count == 0);
}

TEST_CASE("encode_images: a single image")
{
    std::vector<sound_frame_t> sound(60);
    auto settings = settings_for("se30", sound);
    auto encoded = encode_images(settings, video_of({gray(0.5f)}), true, false);
    CHECK(encoded.frames.size() > 0);
}

TEST_CASE("encode_images: a starting image is stored only when asked for")
{
    std::vector<sound_frame_t> sound(180);
    auto settings = settings_for("se30", sound);
    auto video = video_of({gray(0.5f), gray(0.5f), gray(0.5f)});

    CHECK(encode_images(settings, video, true, false).starting_image.has_value());
    CHECK_FALSE(encode_images(settings, video, false, false).starting_image.has_value());
}

//  A white background with a black square moving across it
std::vector<grayscale> moving_square(size_t count)
{
    std::vector<grayscale> images;
    for (size_t i = 0; i < count; i++)
    {
        auto img = gray(1.0f);
        for (size_t y = 140; y < 200; y++)
            for (size_t x = 40 * i; x < 40 * i + 60; x++)
                img.at(x, y) = 0;
        images.push_back(img);
    }
    return images;
}

//  Replays the frames the way the Mac does, from the screen it starts with, and checks that
//  every frame leaves the screen the encoder believed it would
void check_replay(const encoded_images &encoded, bitmap screen)
{
    for (const auto &f : encoded.frames)
    {
        if (!f.video.empty())
            apply_delta(screen, f.video);
        REQUIRE(f.result.has_value());
        CHECK(screen == *f.result);
    }
}

TEST_CASE("encode_images: the Mac shows what the encoder believes, with or without a starting image")
{
    //  plus inverts the whole screen to go from black to white: with a starting image drawn
    //  first but encoding from black, the Mac ended with stripes on the background (#82)
    std::vector<sound_frame_t> sound(240);
    auto settings = settings_for("plus", sound, "", {}, 24.0);
    auto video = video_of(moving_square(10));

    auto with = encode_images(settings, video, true, false);
    REQUIRE(with.starting_image.has_value());
    check_replay(with, *with.starting_image);

    auto without = encode_images(settings, video, false, false);
    REQUIRE_FALSE(without.starting_image.has_value());
    grayscale black(W, H);
    fill(black, 0);
    check_replay(without, bitmap{black});
}

TEST_CASE("encode_images: the observer sees every image once")
{
    std::vector<sound_frame_t> sound(180);
    auto settings = settings_for("se30", sound);
    std::vector<size_t> seen;
    auto encoded = encode_images(settings, video_of({gray(0.1f), gray(0.2f), gray(0.3f)}), true, true,
                                 [&](size_t index, const grayscale &) { seen.push_back(index); });
    CHECK(seen == std::vector<size_t>{0, 1, 2});
}

TEST_CASE("encode_images: with a watermark and subtitles")
{
    std::vector<sound_frame_t> sound(300);
    auto settings = settings_for("se30", sound, "TEST", {subtitle{0.0, 1.0, {"Hello"}}, subtitle{1.0, 2.0, {"World"}}});
    std::vector<grayscale> images(5, gray(0.5f));
    auto encoded = encode_images(settings, video_of(images), true, false);
    CHECK(encoded.frames.size() > 0);
}

TEST_CASE("encode_images: a loop adds frames and has a starting image")
{
    std::vector<sound_frame_t> sound(300);
    auto settings = settings_for("se30", sound);
    auto encoded = encode_images(settings, video_of({gray(0.0f), gray(0.3f), gray(0.6f)}), true, true);
    CHECK(encoded.frames.size() >= 2);
    CHECK(encoded.starting_image.has_value());
}

TEST_CASE("encode_images: a loop ends exactly on the starting image")
{
    //  A gray gradient (its error diffusion dithering depends on the screen underneath),
    //  followed by a white screen
    grayscale gradient(W, H);
    for (size_t y = 0; y < H; y++)
        for (size_t x = 0; x < W; x++)
            gradient.at(x, y) = static_cast<float>(x) / W;
    std::vector<grayscale> images{gradient, gradient, gradient, gray(1), gray(1), gray(1)};

    std::vector<sound_frame_t> sound(300);
    auto settings = settings_for("se30", sound);
    auto encoded = encode_images(settings, video_of(images), true, true);

    //  The player restarts on the starting image: the last frame must leave exactly that
    //  bitmap on screen
    REQUIRE(encoded.starting_image.has_value());
    REQUIRE(!encoded.frames.empty());
    CHECK(*encoded.frames.back().result == *encoded.starting_image);
}

TEST_CASE("encode_images: a loop that closes in time lasts as long as the video")
{
    //  Three still images at 30 fps: 6 ticks, with no extra tick to close the loop
    std::vector<sound_frame_t> sound(300);
    auto settings = settings_for("se30", sound);
    auto encoded = encode_images(settings, video_of({gray(0.5f), gray(0.5f), gray(0.5f)}), true, true);
    size_t ticks = 0;
    for (auto &f : encoded.frames)
        ticks += f.ticks;
    CHECK(ticks == 6);
    CHECK(*encoded.frames.back().result == *encoded.starting_image);
}

TEST_CASE("encode_images: a loop always starts from the starting image")
{
    std::vector<sound_frame_t> sound(300);
    auto settings = settings_for("se30", sound);
    auto video = video_of({gray(0.5f), gray(0.5f), gray(0.5f)});
    auto frame_count = [&](bool with_starting_image, bool loop)
    { return encode_images(settings, video, with_starting_image, loop).frames.size(); };

    //  A loop has a starting image even when none is asked for
    auto looped = frame_count(true, true);
    CHECK(looped == frame_count(false, true));
    //  A still image is already back on its starting image: closing the loop adds nothing
    CHECK(looped == frame_count(true, false));
}

TEST_CASE("encode_images: other profiles")
{
    std::vector<sound_frame_t> sound(180);
    std::vector<grayscale> images(3, gray(0.4f));
    for (auto name : {"se30", "plus", "512k"})
    {
        auto settings = settings_for(name, sound);
        CHECK(encode_images(settings, video_of(images), true, false).frames.size() > 0);
    }
}

TEST_CASE("encode_images: at 60 fps each image is one tick")
{
    std::vector<sound_frame_t> sound(180);
    auto settings = settings_for("se30", sound, "", {}, 60.0);
    std::vector<grayscale> images(3, gray(0.5f));
    auto encoded = encode_images(settings, video_of(images), true, false);
    CHECK(encoded.frames.size() == 3);
}

} // namespace macflim
