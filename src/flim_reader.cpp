#include "flim_reader.hpp"

#include "decoder.hpp"
#include "errors.hpp"
#include "imgcompress.hpp"

#include <algorithm>
#include <format>

namespace macflim
{

flim_info read_info(const flim &fl)
{
    auto *data = fl.find_component_data(component_type::info);
    if (!data)
        throw flim_error("flim has no info component");
    flim_info info;
    info.deserialize(data->data(), data->size());
    return info;
}

std::pair<size_t, size_t> flim_size(const flim &fl)
{
    auto info = read_info(fl);
    if (info.width == 0 || info.height == 0 || info.width % 32)
        throw flim_error(std::format("Unsupported flim size {}x{}", info.width, info.height));
    return {info.width, info.height};
}

std::vector<frame_location> frame_locations(const flim &fl)
{
    std::vector<frame_location> locations;
    auto *toc = fl.find_component_data(component_type::toc);
    if (!toc)
        return locations;

    const uint8_t *p = toc->data();
    size_t offset = 0;
    locations.reserve(toc->size() / 2);
    for (size_t i = 0; i < toc->size() / 2; i++)
    {
        size_t size = read2(p);
        locations.push_back({offset, size});
        offset += size;
    }
    return locations;
}

std::vector<movie_frame> index_movie(const flim &fl)
{
    auto *movie = fl.find_component_data(component_type::movie);
    if (!movie || !fl.find_component_data(component_type::toc))
        throw flim_error("flim has no toc or no movie component");

    std::vector<movie_frame> frames;
    size_t tick = 0;
    for (auto &location : frame_locations(fl))
    {
        movie_frame f;
        f.offset = location.offset;
        f.size = location.size;
        if (f.offset + f.size > movie->size() || f.size < 6)
            throw flim_error(std::format("Frame {} is outside the movie", frames.size()));

        const uint8_t *p = movie->data() + f.offset;
        const uint8_t *end = p + f.size;
        f.ticks = read2(p);
        size_t sound_size = read2(p);
        if (sound_size < 2 || p + sound_size > end) //  The size counts its own 2 bytes, then comes the video's
            throw flim_error(std::format("Sound of frame {} is outside the frame", frames.size()));
        constexpr size_t sound_header = 8; //  With the size
        if (sound_size > sound_header)
        {
            f.sound_offset = p + sound_header - 2 - movie->data();
            f.sound_size = sound_size - sound_header;
        }
        p += sound_size - 2;
        size_t video_field = read2(p);
        f.video_offset = p - movie->data();
        f.video_size = video_field >= 2 ? video_field - 2 : 0;
        if (p + f.video_size > end)
            throw flim_error(std::format("Video of frame {} is outside the frame", frames.size()));
        f.tick = tick;

        tick += f.ticks;
        frames.push_back(f);
    }
    return frames;
}

bitmap start_screen(const flim &fl)
{
    auto [W, H] = flim_size(fl);
    bitmap screen{W, H};
    screen.fill(0xff); //  Black, as the player clears the screen

    auto *data = fl.find_component_data(component_type::initial);
    if (!data || data->size() < 6)
        return screen;
    const uint8_t *p = data->data();
    uint16_t type = read2(p);
    size_t w = read2(p);
    size_t h = read2(p);
    //  Same rules as the player: anything it can't draw is a black screen
    if ((type & initial_format_mask) != initial_format_raw || w != W || h != H || data->size() < 6 + W * H / 8)
        return screen;
    std::copy(p, p + W * H / 8, screen.bytes().begin());
    return screen;
}

void draw_frame(bitmap &screen, const flim &fl, const movie_frame &f)
{
    apply_delta(screen, fl.find_component_data(component_type::movie)->data() + f.video_offset, f.video_size);
}

} // namespace macflim
