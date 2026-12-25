#pragma once

#include "reader.hpp"

#include <cstddef>
#include <string>
#include <vector>

namespace macflim
{

/// Reads at most 'count' pgm images, from the one numbered 'from_index'. Stops at the first missing
/// one. The name must contain '%d' or '%06d'.
std::unique_ptr<input_reader> make_filesystem_reader(const std::string &file_pattern, double fps, size_t from_index,
                                                     size_t count);

/// Images can be numbered from 0 or 1. Throws if there are none.
[[nodiscard]] size_t first_image_index(const std::string &file_pattern);

/// Reads a sound already in the format of the Mac (8 bits unsigned, 22200 Hz, no header)
[[nodiscard]] std::vector<sound_frame_t> read_raw_sound(const std::string &path, timestamp_t from,
                                                        timestamp_t duration);

} // namespace macflim
