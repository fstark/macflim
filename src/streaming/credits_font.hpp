#pragma once

/// The letters of the credits, as pixels. Made by credits_font.js

#include <vector>

namespace macflim
{

struct letter
{
    char32_t code;
    int advance;       // From this letter to the next one
    int x, y;          // Where its pixels start, from the point on the base line where it's drawn
    int width, height; // Of its pixels
    const char *bits;  // Its lines, 4 pixels per hexadecimal digit
};

/// Sorted by code, except the few that aren't in Latin-1, at the end
[[nodiscard]] const std::vector<letter> &big_letters();
[[nodiscard]] const std::vector<letter> &medium_letters();
[[nodiscard]] const std::vector<letter> &small_letters();

} // namespace macflim
