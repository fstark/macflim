#include "../doctest.h"

#include "../streaming/credits.hpp"
#include "../streaming/protocol.hpp"

#include <optional>
#include <string>
#include <vector>

namespace macflim
{

namespace
{

constexpr size_t W = 512, H = 342;

flim_tags song(const std::string &title = "Sweet Dreams (Are Made of This)")
{
    flim_tags tags;
    tags.set({{"artist", "Eurythmics"}, {"title", title}, {"album", "Sweet Dreams"}, {"label", "RCA"}});
    return tags;
}

/// A screen with all its pixels black, or white
bitmap plain(bool black)
{
    bitmap b{W, H};
    b.fill(black ? 0xff : 0);
    return b;
}

} // namespace

TEST_CASE("credits: near the start and before the end")
{
    CHECK(credits(song(), W, H, 60 * 180).starts() == std::vector<int>{300, 60 * 180 - 240 - 480});
    CHECK(credits(song(), W, H, 60 * 30).starts() == std::vector<int>{300}); // Twice would be too close
    CHECK(credits(song(), W, H, 60 * 10).starts().empty());                  // Too short
    CHECK(credits(song(), 256, 171, 60 * 180).starts().empty());             // Too small
    CHECK(credits(song(""), W, H, 60 * 180).starts().empty());               // No title
    CHECK(credits({}, W, H, 60 * 180).starts().empty());
}

TEST_CASE("credits: nothing is drawn outside their time")
{
    const credits c(song(), W, H, 60 * 180);
    for (const size_t tick : {0, 280, 800, 5000, 10799})
    {
        bitmap screen = plain(true);
        CHECK_FALSE(c.shows_at(tick));
        c.draw(screen, tick);
        CHECK(screen == plain(true));
    }
}

TEST_CASE("credits: the strips hide the picture, and leave the rest alone")
{
    const credits c(song(), W, H, 60 * 180);
    bitmap on_black = plain(true), on_white = plain(false);
    c.draw(on_black, 500);
    c.draw(on_white, 500);
    const auto byte = [](const bitmap &b, size_t x, size_t y) { return b.bytes()[y * W / 8 + x / 8]; };
    CHECK(byte(on_black, 32, 220) == byte(on_white, 32, 220)); // In the first strip
    CHECK(byte(on_black, 48, 262) == byte(on_white, 48, 262)); // In the second
    CHECK(byte(on_black, 0, 0) == 0xff);
    CHECK(byte(on_white, 0, 0) == 0);
    CHECK(byte(on_black, 256, 100) == 0xff);
    CHECK(byte(on_white, 256, 100) == 0);
}

TEST_CASE("credits: any text, at any tick")
{
    for (const auto &title :
         {std::string(500, 'W'), std::string("\xE6\x97\xA5\xE6\x9C\xAC e\xCC\x81"), std::string("\xFF")})
    {
        const credits c(song(title), W, H, 60 * 180);
        bitmap screen = plain(true);
        for (size_t tick = 280; tick < 800; ++tick)
            c.draw(screen, tick);
        CHECK(screen.bytes()[200 * W / 8] == 0xff); // Above the strips
    }
}

TEST_CASE("credits: added to a flim, they change neither its length nor its sound")
{
    constexpr size_t images = 120, ticks = 9;
    const auto source = [&, n = size_t{0}]() mutable -> std::optional<timed_image>
    {
        if (n == images)
            return std::nullopt;
        return timed_image{plain(n % 2 != 0), ticks,
                           std::vector<uint8_t>(ticks * TICK_SAMPLES, static_cast<uint8_t>(n++))};
    };
    const credits c(song(), W, H, images * ticks);
    REQUIRE(c.starts() == std::vector<int>{300});

    auto with = add_credits(source, c);
    size_t tick = 0, pieces = 0;
    bool right = true;
    while (const auto image = with())
    {
        REQUIRE(image->sound.size() == image->ticks * TICK_SAMPLES);
        for (size_t i = 0; i < image->ticks; ++i, ++tick)
        {
            bitmap expected = plain((tick / ticks) % 2 != 0);
            c.draw(expected, tick);
            right = right && image->image == expected && image->sound[i * TICK_SAMPLES] == tick / ticks &&
                    image->sound[(i + 1) * TICK_SAMPLES - 1] == tick / ticks;
        }
        ++pieces;
    }
    CHECK(right);
    CHECK(tick == images * ticks);
    CHECK(pieces > images);     // Cut where the credits move
    CHECK(pieces < images * 2); // And only there
}

} // namespace macflim
