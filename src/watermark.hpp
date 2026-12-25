#pragma once

#include "grayscale.hpp"

#include <string>
#include <vector>

namespace macflim
{

void watermark(grayscale &img, const std::string &s);
void burn_subtitle(grayscale &img, const std::string &sub);

/// Several lines, the last one at the bottom of the image
void burn_subtitle(grayscale &img, const std::vector<std::string> &lines);

} // namespace macflim
