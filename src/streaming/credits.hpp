#pragma once

/// Music television credits: three strips with the artist, the title and the album shoot out over the picture near the
/// start of a flim and before its end, with a logo in the corner. They come from the tags of the flim.

#include "frame_source.hpp"

#include "../bitmap.hpp"
#include "../tags.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace macflim
{

class credits
{
  public:
    /// Credits stay that long
    static constexpr int DURATION = 8 * 60;

    /// For a flim of that length. Without artist and title, or in a flim that is too short, they never show
    credits(const flim_tags &tags, size_t width, size_t height, size_t total_ticks);

    /// Is there something to draw at that tick?
    [[nodiscard]] bool shows_at(size_t tick) const;

    /// Draws them over the screen of that tick
    void draw(bitmap &screen, size_t tick) const;

    /// The ticks where they start
    [[nodiscard]] const std::vector<int> &starts() const
    {
        return starts_;
    }

  private:
    std::array<std::string, 3> lines_; // From top to bottom. Empty ones aren't shown
    std::vector<int> starts_;
};

/// The same images with the credits. The ones that they change several times are cut in shorter ones
[[nodiscard]] frame_source add_credits(frame_source source, credits c);

} // namespace macflim
