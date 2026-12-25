#pragma once

#include "common.hpp"
#include "constants.hpp"
#include "grayscale.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <memory>
#include <string>

namespace macflim
{

/// A Macintosh formatted sound frame (370 bytes).
/// Wraps a fixed-size audio buffer for one tick (1/60th second) of audio playback.
class sound_frame_t
{
  public:
    static constexpr size_t size = constants::sound_frame_bytes;

  protected:
    std::array<uint8_t, size> data_;

  public:
    sound_frame_t()
    {
        for (int i = 0; i != size; i++)
            data_[i] = 128;
    }

    uint8_t &at(size_t i)
    {
        return data_[i];
    }

    std::array<uint8_t, size>::const_iterator begin() const
    {
        return std::cbegin(data_);
    }
    std::array<uint8_t, size>::const_iterator end() const
    {
        return std::cend(data_);
    }
};

//  Abstract class to read data from a source
//  Sources can be list of still images in the filesystem or a movie file
class input_reader
{
  public:
    virtual ~input_reader() {}

    //  Frame rate of the returned images
    [[nodiscard]] virtual double frame_rate() = 0;

    //  Return next grayscale until no more images are available
    [[nodiscard]] virtual std::unique_ptr<grayscale> next() = 0;
};

} // namespace macflim
