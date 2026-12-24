#pragma once

#include "bitmap.hpp"
#include "grayscale.hpp"

#include <cstddef>

namespace macflim
{

/// What the encoder needs to know to continue encoding from a given moment.
///
/// The two parts are different pictures. The ditherer remembers its last output, and uses it to
/// keep dots where they were when the picture barely changes. The screen is what the Mac shows:
/// when the byte budget is too small, it lags behind the targets (see docs/ENCODER.md, "The lag").
/// Encoding a loop in two passes (#61) needs both, taken from the end of the first pass.
struct encoder_state
{
    bitmap screen;           //  What the Mac shows
    grayscale dither_memory; //  The ditherer's previous output

    /// A black screen, and a ditherer that has seen nothing yet
    static encoder_state black(size_t W, size_t H)
    {
        grayscale nothing(W, H);
        fill(nothing, 0);
        return {bitmap{nothing}, nothing};
    }
};

} // namespace macflim
