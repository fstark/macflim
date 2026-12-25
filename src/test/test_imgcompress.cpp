#include "../doctest.h"

#include "../imgcompress.hpp"

#include <cstring>
#include <vector>

using namespace macflim;

// --- pack<uint32_t> tests (migrated from imgcompress.cpp) ---

TEST_CASE("pack uint32: basic runs")
{
    std::vector<uint32_t> data = {0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000001, 0x00000002,
                                  0x00000003, 0x00000000, 0x00000000, 0x00000005, 0x00000006, 0x00000007};
    std::vector<bool> mask = {false, false, false, false, true, true, true, false, false, true, true, true};
    std::vector<run<uint32_t>> expected = {run<uint32_t>{4, {1, 2, 3}}, run<uint32_t>{9, {5, 6, 7}}};

    auto result = pack<uint32_t>(std::begin(data), std::begin(mask), std::end(mask), 1024, 1, 100);
    CHECK(result == expected);
}
