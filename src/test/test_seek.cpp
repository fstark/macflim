#include "../seek.hpp"

#include "../decoder.hpp"
#include "../encode_images.hpp"
#include "../file_handle.hpp"
#include "../grayscale.hpp"
#include "../profile.hpp"
#include "../streaming/flim_source.hpp"

#include "../doctest.h"

#include <filesystem>
#include <memory>
#include <random>
#include <vector>

namespace macflim
{

namespace
{

constexpr size_t W = 512;
constexpr size_t H = 342;

//  Opens a fixed list of images, from the start each time
std::function<image_stream()> images_of(const std::vector<grayscale> &images)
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

//  A gray square moving on a black background that never changes, with a cut to white
//  (plus encodes it with an inversion) and back
std::vector<grayscale> scenes(size_t count)
{
    std::vector<grayscale> images;
    for (size_t i = 0; i < count; i++)
    {
        grayscale img(W, H);
        bool cut = i >= count / 3 && i < 2 * count / 3;
        fill(img, cut ? 1.0f : 0.0f);
        for (size_t y = 100; y < 220; y++)
            for (size_t x = 8 * i; x < 8 * i + 120 && x < W; x++)
                img.at(x, y) = cut ? 0.0f : 0.6f;
        images.push_back(img);
    }
    return images;
}

struct test_flim
{
    flim fl;
    std::vector<frame> frames;
};

test_flim encode_flim(const char *profile_name, size_t count, bool starting_image)
{
    std::vector<sound_frame_t> sound(count * 2 + 60);
    encoding_profile prof;
    encoding_profile::profile_named(profile_name, prof);
    auto settings = encoding_settings::from_profile(prof, "", 30.0, {}, sound);
    settings.keep_screens = true;
    auto encoded = encode_images(settings, images_of(scenes(count)), starting_image, false);

    test_flim result;
    size_t ticks = 0;
    for (auto &f : encoded.frames)
        ticks += f.ticks;
    result.fl.add(flim_info{W, H, false, encoded.frames.size(), ticks, 1500});
    result.fl.add(encoded.frames);
    result.fl.add_poster(bitmap{128, 86});
    if (encoded.starting_image)
        result.fl.add_initial(*encoded.starting_image);
    result.frames = encoded.frames;
    return result;
}

} // namespace

TEST_CASE("seek: PackBits as the Mac toolbox")
{
    //  The example of Apple's technical note 1023
    std::vector<uint8_t> unpacked{0xaa, 0xaa, 0xaa, 0x80, 0x00, 0x2a, 0xaa, 0xaa, 0xaa, 0xaa, 0x80, 0x00,
                                  0x2a, 0x22, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa};
    std::vector<uint8_t> packed{0xfe, 0xaa, 0x02, 0x80, 0x00, 0x2a, 0xfd, 0xaa,
                                0x03, 0x80, 0x00, 0x2a, 0x22, 0xf7, 0xaa};
    CHECK(pack_bits(unpacked) == packed);
    CHECK(unpack_bits(packed.data(), packed.size(), unpacked.size()) == unpacked);

    std::mt19937 rng(1);
    for (int i = 0; i < 50; i++)
    {
        std::vector<uint8_t> data(rng() % 2000);
        for (auto &b : data)
            b = (rng() % 3) ? 0 : rng() & 0xff;
        auto p = pack_bits(data);
        CHECK(unpack_bits(p.data(), p.size(), data.size()) == data);
    }
}

TEST_CASE("seek: the replay draws what the Mac draws")
{
    for (const char *profile_name : {"plus", "se30"})
        for (bool starting_image : {true, false})
        {
            auto t = encode_flim(profile_name, 90, starting_image);
            bitmap screen = start_screen(t.fl);
            auto frames = index_movie(t.fl);
            REQUIRE(frames.size() == t.frames.size());
            for (size_t i = 0; i < frames.size(); i++)
            {
                draw_frame(screen, t.fl, frames[i]);
                REQUIRE(t.frames[i].result.has_value());
                CHECK(screen == *t.frames[i].result);
            }
        }
}

TEST_CASE("flim_source: gives the screen of each frame, then ends")
{
    auto t = encode_flim("plus", 20, true);
    auto path = (std::filesystem::temp_directory_path() / "test_flim_source.flim").string();
    t.fl.write(file_handle(path, "wb"));

    auto source = make_flim_source(path);
    for (auto &f : t.frames)
    {
        auto next = source();
        REQUIRE(next.has_value());
        CHECK(next->image == *f.result);
        CHECK(next->ticks == f.ticks);
    }
    CHECK_FALSE(source().has_value());
    CHECK_FALSE(source().has_value());
    std::filesystem::remove(path);
}

TEST_CASE("index_movie: a frame whose sound goes past its end is refused")
{
    auto t = encode_flim("plus", 5, false);
    auto movie = *t.fl.find_component_data(component_type::movie);
    movie[2] = 0x7f; //  Size of the sound of the first frame
    t.fl.set_component(component_type::movie, movie);
    CHECK_THROWS_AS((void)index_movie(t.fl), flim_error);
}

TEST_CASE("seek: a flim without initial frame starts from black, as the player clears the screen")
{
    auto t = encode_flim("plus", 10, false);
    //  On the Mac, black is 1
    CHECK(start_screen(t.fl).bytes() == std::vector<uint8_t>(W * H / 8, 0xff));
}

TEST_CASE("seek: the movie index finds every frame")
{
    auto t = encode_flim("plus", 30, false);
    auto frames = index_movie(t.fl);
    REQUIRE(frames.size() == t.frames.size());
    size_t tick = 0;
    for (size_t i = 0; i < frames.size(); i++)
    {
        CHECK(frames[i].ticks == t.frames[i].ticks);
        CHECK(frames[i].tick == tick);
        CHECK(frames[i].video_size == t.frames[i].video.size());
        tick += frames[i].ticks;
    }
}

TEST_CASE("seek: seeking anywhere gives the screen of a normal playback")
{
    for (bool starting_image : {true, false})
        for (auto placement : {seek_placement::regular, seek_placement::smallest})
        {
            auto t = encode_flim("plus", 150, starting_image);
            auto frames = index_movie(t.fl);
            auto seek_frames = choose_seek_frames(t.fl, frames, 20, placement);
            REQUIRE(seek_frames.size() > 3);

            //  Through the component, as a player reads it
            t.fl.set_component(component_type::seek,
                               serialize_seek_points(make_seek_points(t.fl, frames, seek_frames)));
            auto points = deserialize_seek_points(*t.fl.find_component_data(component_type::seek));
            REQUIRE(points.size() == seek_frames.size());

            std::mt19937 rng(7);
            bitmap playing = start_screen(t.fl);
            for (size_t n = 0; n < frames.size(); n++)
            {
                bitmap seeking{W, H};
                for (auto &b : seeking.bytes())
                    b = rng() & 0xff;
                size_t replayed = 0;
                seek_to(t.fl, frames, points, n, seeking, &replayed);
                CHECK(seeking == playing);

                //  At most two segments: seek points are at most 20 ticks apart, a frame lasts a tick
                CHECK(replayed <= 40);

                apply_delta(playing, t.frames[n].video);
            }
        }
}

TEST_CASE("seek: a static background is not written, so it is in the seek points")
{
    auto t = encode_flim("plus", 150, true);
    auto frames = index_movie(t.fl);
    auto points = make_seek_points(t.fl, frames, choose_seek_frames(t.fl, frames, 20, seek_placement::regular));
    REQUIRE(!points.empty());
    for (auto &p : points)
    {
        CHECK(p.video.size() >= 8);
        CHECK(p.video[3] == 0x02);
    }
}

TEST_CASE("seek: the seek point to draw is the one before the last one passed")
{
    std::vector<seek_point> points{{10, 0, {}}, {20, 0, {}}, {30, 0, {}}};
    CHECK(seek_point_for(points, 0) == -1);
    CHECK(seek_point_for(points, 15) == -1);
    CHECK(seek_point_for(points, 20) == 0);
    CHECK(seek_point_for(points, 29) == 0);
    CHECK(seek_point_for(points, 30) == 1);
    CHECK(seek_point_for(points, 1000) == 1);
}

TEST_CASE("seek: a flim without initial frame gets an empty one before its seek points")
{
    auto t = encode_flim("plus", 10, false);
    REQUIRE(t.fl.component_count() == 4);
    t.fl.set_component(component_type::seek, {0, 0, 0, 0, 0, 0, 0, 0});
    REQUIRE(t.fl.component_count() == 6);
    CHECK(t.fl.component(4).type == static_cast<uint16_t>(component_type::initial));
    CHECK(t.fl.component(4).size == 0);
    CHECK(t.fl.component(5).type == static_cast<uint16_t>(component_type::seek));
    CHECK_FALSE(t.fl.initial_type().has_value());

    //  Replacing keeps the place
    t.fl.set_component(component_type::seek, {0, 0, 0, 0, 0, 0, 0, 0, 0, 0});
    CHECK(t.fl.component_count() == 6);
    CHECK(t.fl.component(5).size == 10);
}

} // namespace macflim
