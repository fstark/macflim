#include "../doctest.h"

#include "../streaming/protocol.hpp"
#include "../streaming/television.hpp"

#include <memory>
#include <set>
#include <stdexcept>
#include <vector>

namespace macflim
{

namespace
{

/// Remembers which flims were opened. Each one has a single image of 5 ticks, that is all white
struct fake_flims
{
    std::vector<size_t> opened;
    std::set<size_t> broken; // Can't be opened
    std::set<size_t> empty;  // Have no image

    flim_opener opener()
    {
        return [this](size_t i) -> frame_source
        {
            opened.push_back(i);
            if (broken.contains(i))
                throw std::runtime_error("broken");
            return [left = empty.contains(i) ? 0 : 1]() mutable -> std::optional<timed_image>
            {
                if (left-- <= 0)
                    return std::nullopt;
                bitmap white(TELEVISION_WIDTH, TELEVISION_HEIGHT);
                white.fill(0);
                return timed_image{white, 5, std::vector<uint8_t>(5 * TICK_SAMPLES, 7)};
            };
        };
    }
};

} // namespace

TEST_CASE("television plays every flim once per round, and never twice in a row")
{
    for (uint32_t seed = 0; seed < 50; ++seed)
    {
        fake_flims flims;
        auto tv = make_television(4, flims.opener(), seed);
        for (int i = 0; i < 2 * 4 * 5; ++i) // A flim and a break, for 5 rounds
            REQUIRE(tv());
        REQUIRE(flims.opened.size() == 20);
        for (size_t i = 0; i < 20; i += 4)
            CHECK(std::set(flims.opened.begin() + i, flims.opened.begin() + i + 4).size() == 4);
        for (size_t i = 1; i < 20; ++i)
            CHECK(flims.opened[i] != flims.opened[i - 1]);
    }
}

TEST_CASE("television: a short black and silent break between two flims")
{
    fake_flims flims;
    auto tv = make_television(1, flims.opener(), 1);
    for (int round = 0; round < 3; ++round)
    {
        const auto flim = tv();
        REQUIRE(flim);
        CHECK(flim->ticks == 5);
        CHECK(flim->sound.front() == 7);
        const auto pause = tv();
        REQUIRE(pause);
        CHECK(pause->ticks == TELEVISION_BREAK);
        CHECK(pause->sound == std::vector<uint8_t>(TELEVISION_BREAK * TICK_SAMPLES, 128));
        bitmap black(TELEVISION_WIDTH, TELEVISION_HEIGHT);
        black.fill(0xFF);
        CHECK(pause->image == black);
    }
}

TEST_CASE("television skips the flims that don't work, and ends if none does")
{
    fake_flims flims;
    flims.broken = {0};
    flims.empty = {2};
    auto tv = make_television(3, flims.opener(), 1);
    for (int i = 0; i < 10; ++i)
    {
        const auto image = tv();
        REQUIRE(image);
        CHECK(image->ticks == (i % 2 ? TELEVISION_BREAK : 5));
    }

    flims.broken = {0, 1};
    while (tv())
        ;
    flims.opened.clear();
    CHECK(!tv());
    CHECK(flims.opened.empty());

    CHECK(!make_television(0, flims.opener(), 1)());
}

TEST_CASE("fit_screen puts a small image in the middle of a black screen")
{
    bitmap small(64, 10);
    small.fill(0);
    auto source = fit_screen([&]() -> std::optional<timed_image> { return timed_image{small, 3, {1, 2}}; }, 128, 20);
    const auto image = source();
    REQUIRE(image);
    CHECK(image->ticks == 3);
    CHECK(image->sound == std::vector<uint8_t>{1, 2});
    const auto &bytes = image->image.bytes();
    REQUIRE(bytes.size() == 16 * 20);
    for (size_t i = 0; i < bytes.size(); ++i)
    {
        const size_t x = i % 16, y = i / 16;
        CHECK(bytes[i] == (x >= 4 && x < 12 && y >= 5 && y < 15 ? 0 : 0xFF));
    }

    auto same = fit_screen([&]() -> std::optional<timed_image> { return timed_image{small, 3, {}}; }, 64, 10);
    CHECK(same()->image == small);
}

} // namespace macflim
