#include "filesystem_reader.hpp"

#include "common.hpp"
#include "errors.hpp"
#include "file_handle.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <filesystem>

namespace macflim
{

/// Reads numbered pgm images
class filesystem_reader final : public input_reader
{
    std::string file_pattern_;
    double frame_rate_;
    size_t next_index_;
    size_t remaining_;

  public:
    filesystem_reader(const std::string &file_pattern, double frame_rate, size_t from_index, size_t count)
        : file_pattern_{file_pattern}, frame_rate_{frame_rate}, next_index_{from_index}, remaining_{count}
    {
    }

    double frame_rate() override
    {
        return frame_rate_;
    }

    std::unique_ptr<grayscale> next() override
    {
        if (remaining_ == 0)
            return nullptr;

        auto image = std::make_unique<grayscale>(1, 1);
        if (!read_grayscale(*image, simplesprintf(file_pattern_, next_index_)))
        {
            remaining_ = 0; //  That was the last one
            return nullptr;
        }

        next_index_++;
        remaining_--;
        std::clog << "." << std::flush;
        return image;
    }

    /// The sound comes from another file, see read_raw_sound() and decode_audio()
    std::unique_ptr<sound_frame_t> next_sound() override
    {
        return nullptr;
    }
};

std::unique_ptr<input_reader> make_filesystem_reader(const std::string &file_pattern, double fps, size_t from_index,
                                                     size_t count)
{
    return std::make_unique<filesystem_reader>(file_pattern, fps, from_index, count);
}

size_t first_image_index(const std::string &file_pattern)
{
    if (simplesprintf(file_pattern, 1) == simplesprintf(file_pattern, 2))
        throw config_error("The name of pgm files must contain '%d' or '%06d', for the number of the image",
                           file_pattern);

    for (size_t index : {0, 1})
        if (std::filesystem::exists(simplesprintf(file_pattern, index)))
            return index;

    throw io_error("Cannot find the first image, numbered 0 or 1", simplesprintf(file_pattern, 1));
}

std::vector<sound_frame_t> read_raw_sound(const std::string &path, timestamp_t from, timestamp_t duration)
{
    file_handle f(path, "rb");

    size_t first_tick = from * constants::ticks_per_second + .5;
    size_t tick_count = duration * constants::ticks_per_second + .5;

    std::vector<sound_frame_t> result;
    for (size_t tick = 0; tick < first_tick + tick_count; tick++)
    {
        std::array<uint8_t, sound_frame_t::size> samples;
        samples.fill(128); //  Silence after the end
        if (fread(samples.data(), 1, samples.size(), f.get()) == 0)
            break;
        if (tick < first_tick)
            continue;
        result.emplace_back();
        for (size_t i = 0; i != samples.size(); i++)
            result.back().at(i) = samples[i];
    }
    return result;
}

} // namespace macflim
