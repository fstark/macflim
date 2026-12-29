#pragma once

#include "constants.hpp"

#include <cassert>
#include <cmath>
#include <string>
#include <string_view>
#include <vector>

namespace macflim
{

///  A timestamps in seconds
using timestamp_t = double;

///  Compare two timestamps
///  They are identical if they are within 1/22050 of a second
inline bool equals(timestamp_t a, timestamp_t b)
{
    return std::fabs(a - b) < 1.0 / 22050;
}

/// Convert frame number and fps to tick count (60 ticks per second)
constexpr size_t ticks_from_frame(size_t n, double fps)
{
    return n / fps * constants::ticks_per_second + .5;
}

/// Split a string by delimiter
std::vector<std::string> split(std::string_view s, std::string_view delimiter);

/// Alternate implementation of std::popcount, to support non compliant C++20 compilers (MacOS 10.15)
[[nodiscard]] constexpr int mypopcount(unsigned n)
{
    int count = 0;
    while (n)
    {
        count++;
        n &= n - 1;
    }
    return count;
}

/// Boolean from string
[[nodiscard]] bool bool_from(std::string_view v);

/// Quotes a string for the command line of system()
[[nodiscard]] std::string shell_quote(const std::string &s);

/// Check if string ends with suffix
[[nodiscard]] bool ends_with(std::string_view value, std::string_view ending);

/// Converts a timestamp into a second count
/// 42 => 42
/// 05:31 => 331
/// 2:4 => 124
/// 02:04.470 => 124.47
/// 1230.2 => 1230.2
/// 0001:1:1:3.1toto => 219663.1
timestamp_t seconds_from_string(std::string_view s);

///  Delete files matching pattern
void delete_files_of_pattern(const std::string &pattern);

/// True if both paths lead to the same file, even through links. The files don't have to exist.
[[nodiscard]] bool same_file(const std::string &a, const std::string &b);

/// Format string with integer (similar to sprintf but simpler)
/// Supports %d, %Nd (where N is width), %0Nd (zero-padded)
std::string simplesprintf(const std::string &format, int v);

/// The next character of an UTF-8 string, that loses it. 0xFFFD if it isn't UTF-8
char32_t next_utf8_character(std::string_view &s);

} // namespace macflim
