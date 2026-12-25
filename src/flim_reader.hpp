#pragma once

//  Reads what is inside a flim: its info, where its frames are, and the screens it shows

#include "bitmap.hpp"
#include "flim.hpp"

#include <cstddef>
#include <utility>
#include <vector>

namespace macflim
{

/// The info component. Throws if there is none
[[nodiscard]] flim_info read_info(const flim &fl);

/// Width and height of a flim. Throws if the player can't show that size
[[nodiscard]] std::pair<size_t, size_t> flim_size(const flim &fl);

/// Where a frame is in the movie component
struct frame_location
{
    size_t offset = 0;
    size_t size = 0;
};

/// The frames as the toc component gives them, without looking at the movie. Empty if there is no toc
[[nodiscard]] std::vector<frame_location> frame_locations(const flim &fl);

/// Where a frame is in the movie component, and when it plays
struct movie_frame
{
    size_t offset = 0;       //  Offset of the frame in the movie component
    size_t size = 0;         //  Size of the frame
    size_t ticks = 0;        //  Number of ticks the frame is displayed
    size_t tick = 0;         //  Tick at which the frame is drawn
    size_t video_offset = 0; //  Offset of the video data (codec header) in the movie component
    size_t video_size = 0;   //  Size of the video data
    size_t sound_offset = 0; //  Offset of the samples in the movie component, after the header for the sound driver
    size_t sound_size = 0;   //  Number of samples. 0 without sound
};

/// Frames of a flim, from its toc and movie components. Throws if they don't match
[[nodiscard]] std::vector<movie_frame> index_movie(const flim &fl);

/// The screen a flim starts from: its initial frame, or black
[[nodiscard]] bitmap start_screen(const flim &fl);

/// Draws a frame on the screen left by the one before it
void draw_frame(bitmap &screen, const flim &fl, const movie_frame &f);

} // namespace macflim
