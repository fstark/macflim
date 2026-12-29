#pragma once

/// The flims that the server offers, and what it tells about them.

#include "protocol.hpp"

#include "../flim.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace macflim
{

/// A flim that the server can play
struct served_flim
{
    std::string path;
    flim_info info;
    flim_entry entry;            // What the client sees
    std::vector<uint8_t> poster; // POSTER_SIZE bytes, or none
};

/// The title of a file, for an old Mac: its name without folder and extension, '_' as spaces, without
/// accents, and cut to what fits.
[[nodiscard]] std::string title_of(std::string_view path);

/// Reads flims, and all those of folders, sorted by name.
/// A file that isn't a flim is an error, except in a folder: it gives a warning. No flim at all is an error.
[[nodiscard]] std::vector<served_flim> load_catalogue(const std::vector<std::string> &paths);

} // namespace macflim
