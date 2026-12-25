#pragma once

#include "grayscale.hpp"
#include "subtitles.hpp"

#include <cstddef>
#include <vector>

namespace macflim
{

/// Burns subtitles onto grayscale images at appropriate timestamps.
class subtitle_burner
{
    std::vector<subtitle> subtitles_; //  Copy of the subtitle list
    size_t current_index_ = 0;        //  Index of current subtitle

  public:
    subtitle_burner(const std::vector<subtitle> &subtitles) : subtitles_{subtitles} {}

    //  Burn the subtitle for time into the image
    void burn_into(grayscale &img, double time)
    {
        while (current_index_ < subtitles_.size() && time >= subtitles_[current_index_].stop)
            current_index_++;

        if (current_index_ < subtitles_.size() && time >= subtitles_[current_index_].start)
            burn_subtitle(img, subtitles_[current_index_].text);
    }
};

} // namespace macflim
