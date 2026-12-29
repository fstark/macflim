#include "../doctest.h"

#include "../poster.hpp"

#include <functional>

namespace macflim
{

namespace
{

grayscale make_image(size_t width, size_t height, const std::function<double(double, double)> &color)
{
    grayscale image(width, height);
    for (size_t y = 0; y != height; y++)
        for (size_t x = 0; x != width; x++)
            image.at(x, y) = color(x / double(width), y / double(height));
    return image;
}

/// How much white there is in some columns, from 0 to 1. Everything must be black or white
double white(const grayscale &poster, size_t first, size_t last)
{
    REQUIRE(poster.W() == POSTER_WIDTH);
    REQUIRE(poster.H() == POSTER_HEIGHT);
    double sum = 0;
    for (size_t y = 0; y != poster.H(); y++)
        for (size_t x = first; x != last; x++)
        {
            REQUIRE((poster.at(x, y) == 0 || poster.at(x, y) == 1));
            sum += poster.at(x, y);
        }
    return sum / (poster.H() * (last - first));
}

} // namespace

TEST_CASE("poster: plain images stay plain")
{
    CHECK(white(make_poster(make_image(640, 480, [](double, double) { return 0.0; }), ""), 0, 128) == 0);
    CHECK(white(make_poster(make_image(640, 480, [](double, double) { return 1.0; }), ""), 0, 128) == 1);
    //  Smaller than the poster, and very wide
    CHECK(white(make_poster(make_image(32, 20, [](double, double) { return 0.0; }), ""), 0, 128) == 0);
    CHECK(white(make_poster(make_image(1000, 100, [](double, double) { return 1.0; }), ""), 0, 128) == 1);
}

TEST_CASE("poster: a dark image gets all the contrast")
{
    //  From 5% to 35%, in three bands
    const auto image = make_image(640, 430, [](double x, double) { return x < 0.33 ? 0.05 : x < 0.66 ? 0.2 : 0.35; });
    const auto poster = make_poster(image, "g1.6bbscz");
    CHECK(white(poster, 2, 38) == 0);
    CHECK(white(poster, 90, 126) == 1);
    const auto middle = white(poster, 48, 80);
    CHECK(middle > 0.2);
    CHECK(middle < 0.5);
}

TEST_CASE("poster: only the filters that change what we see")
{
    const auto image = make_image(640, 430, [](double x, double) { return x < 0.4 ? 0.0 : 1.0; });
    CHECK(white(make_poster(image, "g1.6b5bq17k10scz32"), 2, 40) == 0);
    CHECK(white(make_poster(image, "g1.6bfs"), 2, 40) == 1); // Flip
    CHECK(white(make_poster(image, "g1.6bis"), 2, 40) == 1); // Invert
    CHECK(white(make_poster(image, ""), 48, 51) == 0);
    CHECK(white(make_poster(image, "bZ160"), 40, 45) == 1); // Zoom in: the border is at 30% of the width
}

} // namespace macflim
