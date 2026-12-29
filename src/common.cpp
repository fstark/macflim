#include "common.hpp"

#include "errors.hpp"

#include <algorithm>
#include <cassert>
#include <filesystem>
#include <format>
#include <iomanip>
#include <iostream>
#include <sstream>

namespace macflim
{

/// Parse a width specifier from a format string (%Nd where N is width).
/// Advances iterator past the complete specifier and returns the width.
static int parse_width_specifier(std::string::const_iterator &it, std::string::const_iterator end)
{
    int width = 0;
    while (it != end && std::isdigit(*it))
    {
        width = width * 10 + (*it - '0');
        ++it;
    }

    if (it != end && *it == 'd')
        return width;

    throw std::runtime_error("Invalid format string %: expected 'd'");
}

bool same_file(const std::string &a, const std::string &b)
{
    std::error_code error;
    if (std::filesystem::equivalent(a, b, error))
        return true;

    //  At least one doesn't exist (yet): compare the names
    auto full_name = [](const std::string &path)
    {
        std::error_code error;
        auto res = std::filesystem::weakly_canonical(std::filesystem::absolute(path, error), error);
        return error ? std::filesystem::path(path) : res;
    };
    return full_name(a) == full_name(b);
}

/** Replaces the format by the value v
 * Format can use %d and %0nd (%01d, %02d, etc...)
 * Result is similar to sprintf
 */
std::string simplesprintf(const std::string &format, int v)
{
    std::ostringstream result;
    std::string::const_iterator it = format.begin();

    while (it != format.end())
    {
        if (*it == '%' && (it + 1) != format.end())
        {
            ++it;
            if (*it == 'd')
            {
                result << v;
            }
            else if (std::isdigit(*it))
            {
                ++it;
                int width = parse_width_specifier(it, format.end());
                result << std::setw(width) << std::setfill('0') << v;
            }
            else
            {
                throw std::runtime_error("Invalid format string: % must be followed by digit or 'd'");
            }
        }
        else
        {
            result << *it;
        }
        ++it;
    }

    return result.str();
}

std::vector<std::string> split(std::string_view s, std::string_view delimiter)
{
    size_t pos_start = 0, pos_end, delim_len = delimiter.length();
    std::string token;
    std::vector<std::string> res;

    while ((pos_end = s.find(delimiter, pos_start)) != std::string_view::npos)
    {
        token = std::string(s.substr(pos_start, pos_end - pos_start));
        pos_start = pos_end + delim_len;
        res.push_back(token);
    }

    res.push_back(std::string(s.substr(pos_start)));
    return res;
}

bool bool_from(std::string_view v)
{
    std::string lower(v);
    std::transform(std::begin(lower), std::end(lower), std::begin(lower), [](unsigned char c) { return tolower(c); });
    if (lower == "true" || lower == "yes" || lower == "1")
        return true;
    if (lower == "false" || lower == "no" || lower == "0")
        return false;
    throw config_error("Expected 'true' or 'false'", std::string(v));
}

std::string shell_quote(const std::string &s)
{
#ifdef _WIN32
    //  A file name can't contain a double quote
    if (s.find('"') != std::string::npos)
        throw config_error("Invalid character", s);
    return '"' + s + '"';
#else
    std::string result = "'";
    for (char c : s)
        if (c == '\'')
            result += "'\\''";
        else
            result += c;
    return result + "'";
#endif
}

bool ends_with(std::string_view value, std::string_view ending)
{
    if (ending.size() > value.size())
        return false;

    return std::equal(ending.rbegin(), ending.rend(), value.rbegin());
}

static int num_from_string(const char **s)
{
    int n = 0;
    while (**s >= '0' && **s <= '9')
    {
        n = n * 10 + (**s - '0');
        (*s)++;
    }
    return n;
}

timestamp_t seconds_from_string(std::string_view s)
{
    // Convert to temporary C string for pointer arithmetic
    std::string temp(s);
    const char *str = temp.c_str();

    double d = 0;
    for (;;)
    {
        if (*str >= '0' && *str <= '9')
            d = d * 60 + num_from_string(&str);
        if (*str != ':')
            break;
        str++;
    }
    if (!*str)
        return d;
    if (*str == '.')
    {
        double f = 1;
        str++;
        while (*str >= '0' && *str <= '9')
        {
            f /= 10;
            d += f * (*str++ - '0');
        }
    }
    return d;
}

void delete_files_of_pattern(const std::string &pattern)
{
    int i = 0;
    std::string filepath;
    std::clog << std::format("Deleting files of pattern [{}] ...", pattern) << std::flush;
    do
    {
        i++;
        filepath = simplesprintf(pattern, i);
    } while (!remove(filepath.c_str()));
    std::clog << std::format("{} files deleted\n", i);
}

char32_t next_utf8_character(std::string_view &s)
{
    const auto first = static_cast<uint8_t>(s.front());
    s.remove_prefix(1);
    if (first < 0x80)
        return first;
    const int more = first >= 0xF0 ? 3 : first >= 0xE0 ? 2 : first >= 0xC0 ? 1 : 0;
    char32_t c = first & (0x3F >> more);
    for (int i = 0; i < more; ++i)
    {
        if (s.empty() || (s.front() & 0xC0) != 0x80)
            return 0xFFFD;
        c = c << 6 | (s.front() & 0x3F);
        s.remove_prefix(1);
    }
    return more == 0 ? 0xFFFD : c;
}

} // namespace macflim
