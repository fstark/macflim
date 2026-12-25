#pragma once

#include "bitmap.hpp"
#include "codec_spec.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace macflim
{

/// Encapsulates the result of encoding a frame transition with a specific codec
/// Stores the encoded data, resulting bitmap, and quality metrics for comparison
class encoding_result
{
    const codec_spec &codec_;         //  Used codec
    bitmap image_;                    //  Resulting image
    const std::vector<uint8_t> data_; //  Resulting data
    const double quality_;            //  Resulting quality

  public:
    encoding_result(const codec_spec &codec, const bitmap &current, const bitmap &target, const size_t budget)
        : codec_{codec}, image_{current}, data_{codec_.coder->compress(image_, target, budget * codec_.penalty)},
          quality_{image_.proximity(target)}
    {
    }

    //  Encoded video with codec signature and trailer (#### why trailer?)
    [[nodiscard]] std::vector<uint8_t> get_video_encoded_data() const
    {
        std::vector<uint8_t> result(4 + data_.size());
        result[3] = codec_.signature;
        std::copy(std::begin(data_), std::end(data_), std::begin(result) + 4);
        return result;
    }

    [[nodiscard]] double quality() const
    {
        return quality_;
    }
    [[nodiscard]] const bitmap &image() const
    {
        return image_;
    }
};

} // namespace macflim
