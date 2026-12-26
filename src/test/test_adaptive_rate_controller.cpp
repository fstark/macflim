#include "../doctest.h"

#include "../streaming/adaptive_rate_controller.hpp"

#include <initializer_list>

namespace macflim
{

TEST_CASE("adaptive_rate_controller: starts below the maximum, and reaches it")
{
    adaptive_rate_controller rate(1000, 30);
    CHECK(rate.current_byterate() == 750);
    double now = 0;
    for (; now < 400; now += 6)
        rate.update(now, false);
    CHECK(rate.current_byterate() == 1000);
}

TEST_CASE("adaptive_rate_controller: danger lowers it, once per interval")
{
    adaptive_rate_controller rate(1000, 30);
    rate.update(29, true);
    CHECK(rate.current_byterate() == 750);
    rate.update(30, true);
    const auto lowered = rate.current_byterate();
    CHECK(lowered == 525);
    rate.update(36, true);
    rate.update(42, false);
    CHECK(rate.current_byterate() == lowered);
    rate.update(60, false);
    CHECK(rate.current_byterate() > lowered);
    CHECK(rate.current_byterate() < lowered * 11 / 10);
}

TEST_CASE("adaptive_rate_controller: always enough for the sound")
{
    for (const size_t max : std::initializer_list<size_t>{300, 1000})
    {
        adaptive_rate_controller rate(max, 30);
        for (double now = 0; now < 3000; now += 6)
            rate.update(now, true);
        CHECK(rate.current_byterate() == (max == 300 ? 300 : 500));
        for (double now = 3000; now < 6000; now += 6)
            rate.update(now, false);
        CHECK(rate.current_byterate() == max);
    }
}

} // namespace macflim
