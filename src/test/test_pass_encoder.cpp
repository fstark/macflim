#include "../pass_encoder.hpp"

#include "../codec_spec.hpp"
#include "../encoder_state.hpp"
#include "../grayscale.hpp"
#include "../profile.hpp"

#include "../doctest.h"

#include "../frame.hpp"
#include <vector>

namespace macflim
{

namespace
{

constexpr size_t W = 512;
constexpr size_t H = 342;

//  se30 settings with a single z16 codec and a small budget, one frame per tick
encoding_settings test_settings(double fps, const std::vector<sound_frame_t> &sound,
                                const std::vector<subtitle> &subtitles = {})
{
    encoding_profile prof;
    encoding_profile::profile_named("se30", prof);
    auto settings = encoding_settings::from_profile(prof, "", fps, subtitles, sound);
    settings.codecs = {make_codec("z16", W, H)};
    settings.byterate = 1000;
    settings.group = false;
    settings.keep_screens = true;
    return settings;
}

grayscale gray(float value)
{
    grayscale img(W, H);
    fill(img, value);
    return img;
}

} // namespace

TEST_CASE("pass_encoder: an image at 30 fps is two one-tick frames")
{
    std::vector<sound_frame_t> sound(60);
    auto settings = test_settings(30.0, sound);
    pass_encoder pass{settings, encoder_state::black(W, H)};

    double quality = pass.add(gray(0.5));
    CHECK(quality >= 0.0);
    CHECK(quality <= 1.0);
    REQUIRE(pass.frames().size() == 2);
    CHECK(pass.frames()[0].ticks == 1);
}

TEST_CASE("pass_encoder: frames follow the images")
{
    std::vector<sound_frame_t> sound(300);
    auto settings = test_settings(30.0, sound);
    pass_encoder pass{settings, encoder_state::black(W, H)};

    for (int i = 0; i < 5; i++)
    {
        double q = pass.add(gray(i * 0.2f));
        CHECK(q >= 0.0);
        CHECK(q <= 1.0);
    }
    CHECK(pass.frames().size() == 10);
}

TEST_CASE("pass_encoder: grouping makes one frame per image")
{
    std::vector<sound_frame_t> sound(60);
    auto settings = test_settings(30.0, sound);
    settings.group = true;
    pass_encoder pass{settings, encoder_state::black(W, H)};

    pass.add(gray(0.5));
    REQUIRE(pass.frames().size() == 1);
    CHECK(pass.frames()[0].ticks == 2);
}

TEST_CASE("pass_encoder: at 60 fps an image is one tick")
{
    std::vector<sound_frame_t> sound(60);
    auto settings = test_settings(60.0, sound);
    pass_encoder pass{settings, encoder_state::black(W, H)};

    pass.add(gray(0.5));
    CHECK(pass.frames().size() == 1);
}

TEST_CASE("pass_encoder: works with every codec, alone or together")
{
    std::vector<sound_frame_t> sound(60);
    auto settings = test_settings(30.0, sound);

    SUBCASE("z32")
    {
        settings.codecs = {make_codec("z32", W, H)};
    }
    SUBCASE("several")
    {
        settings.codecs = {make_codec("null", W, H), make_codec("z16", W, H), make_codec("z32", W, H)};
    }
    SUBCASE("high byte rate")
    {
        settings.byterate = 5000;
    }

    pass_encoder pass{settings, encoder_state::black(W, H)};
    double quality = pass.add(gray(0.5));
    CHECK(quality >= 0.0);
    CHECK(quality <= 1.0);
    CHECK(pass.frames().size() > 0);
}

TEST_CASE("pass_encoder: sound is used tick by tick, then silence")
{
    std::vector<sound_frame_t> sound(3);
    for (size_t i = 0; i != sound.size(); i++)
        sound[i].at(0) = 10 + i;
    auto settings = test_settings(30.0, sound);
    pass_encoder pass{settings, encoder_state::black(W, H)};

    pass.add(gray(0.5));
    pass.add(gray(0.5));
    auto &frames = pass.frames();
    REQUIRE(frames.size() == 4);
    CHECK(frames[0].audio.size() == 370);
    CHECK(frames[0].audio[0] == 10);
    CHECK(frames[1].audio[0] == 11);
    CHECK(frames[2].audio[0] == 12);
    CHECK(frames[3].audio[0] == 128); //  Past the end of the sound: silence
}

TEST_CASE("pass_encoder: subtitles are burned into the target")
{
    std::vector<sound_frame_t> sound(120);
    auto plain = test_settings(30.0, sound);
    auto subtitled = test_settings(30.0, sound, {subtitle{0.0, 1.0, {"Test"}}});

    pass_encoder a{plain, encoder_state::black(W, H)};
    pass_encoder b{subtitled, encoder_state::black(W, H)};
    a.add(gray(0.5));
    b.add(gray(0.5));
    CHECK_FALSE(*a.frames()[0].target == *b.frames()[0].target);
}

TEST_CASE("pass_encoder: a screen already on target needs no change")
{
    std::vector<sound_frame_t> sound(60);
    auto settings = test_settings(30.0, sound);
    pass_encoder first{settings, encoder_state::black(W, H)};
    first.add(gray(0.5));
    auto target = *first.frames()[0].target;

    pass_encoder pass{settings, encoder_state{target, gray(0)}};
    CHECK(pass.add_target(target) == 1.0);
    CHECK(*pass.frames().back().result == target);
}

TEST_CASE("pass_encoder: a pass can continue from where another one ended")
{
    //  Splitting the images in two passes, the second starting from the end of the first,
    //  must give the same screens as a single pass
    std::vector<sound_frame_t> sound;
    auto settings = test_settings(30.0, sound);
    std::vector<grayscale> images{gray(0.2f), gray(0.5f), gray(0.7f), gray(0.4f)};

    pass_encoder whole{settings, encoder_state::black(W, H)};
    for (auto &img : images)
        whole.add(img);

    pass_encoder first{settings, encoder_state::black(W, H)};
    first.add(images[0]);
    first.add(images[1]);
    pass_encoder second{settings, first.end_state()};
    second.add(images[2]);
    second.add(images[3]);

    auto &all = whole.frames();
    auto &rest = second.frames();
    REQUIRE(all.size() == first.frames().size() + rest.size());
    for (size_t i = 0; i != rest.size(); i++)
    {
        CHECK(*rest[i].result == *all[first.frames().size() + i].result);
        CHECK(rest[i].video == all[first.frames().size() + i].video);
    }
}

TEST_CASE("pass_encoder: add_tick adds a one-tick frame")
{
    std::vector<sound_frame_t> sound;
    auto settings = test_settings(30.0, sound);
    settings.group = true;
    pass_encoder pass{settings, encoder_state::black(W, H)};
    pass.add(gray(0.5f));
    auto target = *pass.frames().back().target;
    pass.add_tick(target);
    REQUIRE(pass.frames().size() == 2);
    CHECK(pass.frames().back().ticks == 1);
}

TEST_CASE("pass_encoder: the end state is the last screen")
{
    std::vector<sound_frame_t> sound;
    auto settings = test_settings(30.0, sound);
    pass_encoder pass{settings, encoder_state::black(W, H)};
    pass.add(gray(0.3f));
    pass.add(gray(0.6f));
    CHECK(pass.end_state().screen == *pass.frames().back().result);
}

TEST_CASE("pass_encoder: above 60 images per second, images without a tick are skipped")
{
    std::vector<sound_frame_t> sound(300);
    for (double fps : {61.0, 90.0, 120.0, 240.0})
        for (bool group : {false, true})
        {
            auto settings = test_settings(fps, sound);
            settings.group = group;
            pass_encoder pass{settings, encoder_state::black(W, H)};
            for (int i = 0; i != 50; i++)
                pass.add(gray(i / 50.0f));

            size_t ticks = 0;
            for (const auto &f : pass.frames())
                ticks += f.ticks;
            CAPTURE(fps);
            CHECK(ticks == ticks_from_frame(50, fps));
        }
}

TEST_CASE("pass_encoder: long images are cut into frames MacFlim can read")
{
    std::vector<sound_frame_t> sound(1000);
    auto settings = test_settings(0.5, sound);
    settings.group = true;
    settings.byterate = 6000;
    settings.codecs = {make_codec("z32", W, H)};
    pass_encoder pass{settings, encoder_state::black(W, H)};

    bitmap target(W, H);
    target.randomize(42);
    pass.add_target(target);

    REQUIRE(pass.frames().size() == 120 / frame::max_ticks);
    for (const auto &f : pass.frames())
    {
        std::vector<uint8_t> data;
        f.serialize(data);
        CHECK(data.size() <= frame::max_size);
        CHECK(f.audio.size() == f.ticks * 370);
    }
    CHECK(pass.end_state().screen == target);
}

} // namespace macflim
