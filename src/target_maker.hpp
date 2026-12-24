#pragma once

#include "bitmap.hpp"
#include "ditherer.hpp"
#include "dithering_parameters.hpp"
#include "grayscale.hpp"
#include "subtitle_burner.hpp"
#include "subtitles.hpp"

#include <vector>

namespace macflim
{

/// Makes targets: turns each image of the video into the black and white bitmap we would like
/// the Mac to show. The ditherer resizes, filters, dithers and adds the watermark, then the
/// subtitle for that moment is burned in.
///
/// It has a memory: the ditherer keeps dots where they were when the picture barely changes,
/// so still areas don't flicker and cost no bytes. Targets must therefore be made in order.
class target_maker
{
    ditherer ditherer_;
    subtitle_burner subtitles_;

  public:
    /// dither_memory is the ditherer's previous output (black when starting from nothing)
    target_maker(const grayscale &dither_memory, const dithering_parameters &dp, const std::vector<subtitle> &subtitles)
        : ditherer_{dither_memory, dp}, subtitles_{subtitles}
    {
    }

    /// The target for an image shown at 'time' seconds (the time selects the subtitle)
    bitmap make(const grayscale &image, double time)
    {
        ditherer_.dither(image);

        //  Subtitles go into the target, not into the ditherer's memory, so they don't
        //  disturb the dithering of the following images
        grayscale target = ditherer_.current();
        subtitles_.burn_into(target, time);
        return bitmap{target};
    }

    /// The ditherer's memory, to continue from here later
    [[nodiscard]] grayscale memory() const
    {
        return ditherer_.current();
    }
};

} // namespace macflim
