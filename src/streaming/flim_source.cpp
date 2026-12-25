#include "flim_source.hpp"

#include "../file_handle.hpp"
#include "../flim.hpp"
#include "../flim_reader.hpp"

#include <memory>
#include <vector>

namespace macflim
{

frame_source make_flim_source(std::string_view path)
{
    struct playback
    {
        flim fl;
        std::vector<movie_frame> frames;
        bitmap screen;
        size_t next = 0;
    };

    file_handle fh(path, "rb");
    flim fl;
    fl.read(fh);
    auto frames = index_movie(fl);
    auto screen = start_screen(fl);
    auto state = std::make_shared<playback>(playback{std::move(fl), std::move(frames), std::move(screen)});

    return [state]() -> std::optional<timed_image>
    {
        if (state->next >= state->frames.size())
            return std::nullopt;
        const auto &frame = state->frames[state->next++];
        draw_frame(state->screen, state->fl, frame);
        const auto *samples = state->fl.find_component_data(component_type::movie)->data() + frame.sound_offset;
        return timed_image{state->screen, frame.ticks, {samples, samples + frame.sound_size}};
    };
}

} // namespace macflim
