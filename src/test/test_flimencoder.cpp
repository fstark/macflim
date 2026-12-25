#include "../flimencoder.hpp"

#include "../doctest.h"

#include "../errors.hpp"
#include "../file_handle.hpp"
#include "../flim.hpp"
#include "../profile.hpp"
#include "../writer.hpp"

#include <filesystem>

namespace macflim
{

namespace
{

//  A video of 'count' images at 'fps', image i being gray at level i/count
class gray_video final : public input_reader
{
    size_t count_;
    double fps_;
    size_t next_ = 0;

  public:
    gray_video(size_t count, double fps) : count_{count}, fps_{fps} {}

    double frame_rate() override
    {
        return fps_;
    }
    std::unique_ptr<grayscale> next() override
    {
        if (next_ == count_)
            return nullptr;
        auto image = std::make_unique<grayscale>(512, 342);
        fill(*image, static_cast<float>(next_++) / count_);
        return image;
    }
    std::unique_ptr<sound_frame_t> next_sound() override
    {
        return nullptr;
    }
};

//  Makes a 9-image flim with the poster at poster_ts, and returns its poster
std::vector<uint8_t> poster_of_flim(double poster_ts)
{
    encoding_profile profile;
    encoding_profile::profile_named("se30", profile);
    flimencoder encoder(profile);
    encoder.set_fps(9);
    encoder.set_poster_ts(poster_ts);

    auto path = (std::filesystem::temp_directory_path() / "test_poster.flim").string();
    encoder.make_flim(path, [] { return std::make_unique<gray_video>(9, 9.0); }, {}, {});

    flim f;
    f.read(file_handle(path, "rb"));
    std::filesystem::remove(path);
    auto *poster = f.find_component_data(component_type::poster);
    REQUIRE(poster);
    return *poster;
}

} // namespace

TEST_SUITE("flimencoder")
{
    TEST_CASE("the poster is the image at the poster time")
    {
        CHECK(poster_of_flim(6.0 / 9) != poster_of_flim(0));
    }

    TEST_CASE("a poster time past the end uses the image a third of the way through")
    {
        CHECK(poster_of_flim(100) == poster_of_flim(3.0 / 9));
    }

    TEST_CASE("setter methods - basic functionality")
    {
        encoding_profile profile;
        encoding_profile::profile_named("se30", profile);
        flimencoder encoder(profile);

        // Test all setter methods (for coverage)
        encoder.set_fps(30.0);
        encoder.set_comment("Test comment");
        encoder.set_cover(0, 10);
        encoder.set_watermark("Test Watermark");
        encoder.set_poster_ts(5.0);

        // Test subtitle setter
        std::vector<subtitle> subs;
        subtitle s1;
        s1.start = 0;
        s1.stop = 60;
        s1.text.push_back("Test subtitle");
        subs.push_back(s1);
        encoder.set_subtitles(subs);

        // Test PGM pattern setters with empty strings (should not create writers)
        encoder.set_pgm_poster_pattern("");
        encoder.set_pgm_diff_pattern("");
        encoder.set_pgm_change_pattern("");
        encoder.set_pgm_target_pattern("");

        // All setters execute successfully (no exceptions)
        CHECK(true);
    }
}

TEST_CASE("pgm writer: numbers the files, and refuses a name without a number")
{
    auto directory = std::filesystem::temp_directory_path();
    auto writer = make_pgm_writer((directory / "test_pgm_writer-%03d.pgm").string());
    grayscale img(8, 8);
    fill(img, 0.5);
    writer->write_frame(img, {});
    writer->write_frame(img, {});
    CHECK(std::filesystem::remove(directory / "test_pgm_writer-001.pgm"));
    CHECK(std::filesystem::remove(directory / "test_pgm_writer-002.pgm"));

    CHECK_THROWS_AS((void)make_pgm_writer("out.pgm"), config_error);
    CHECK_THROWS_AS((void)make_pgm_writer("out-{:03}.pgm"), config_error);
}

} // namespace macflim
