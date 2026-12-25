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

    return [state]() -> std::optional<bitmap>
    {
        if (state->next >= state->frames.size())
            return std::nullopt;
        draw_frame(state->screen, state->fl, state->frames[state->next++]);
        return state->screen;
    };
}

} // namespace macflim
