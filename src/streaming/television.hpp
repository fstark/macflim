#pragma once

/// Television: flims that play one after the other, for ever, as a single stream.
/// The client doesn't know: for it, this is a flim that never ends.

#include "frame_source.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>

namespace macflim
{

/// A television channel has the size of the screen of the compact Macs. Larger flims can't be on it
constexpr size_t TELEVISION_WIDTH = 512;
constexpr size_t TELEVISION_HEIGHT = 342;

/// Black and silent ticks between two flims
constexpr size_t TELEVISION_BREAK = 20;

/// The same images in the middle of a larger black screen
[[nodiscard]] frame_source fit_screen(frame_source source, size_t width, size_t height);

/// Starts one of the flims, by number. Throws if it can't
using flim_opener = std::function<frame_source(size_t)>;

/// Plays `count` flims in a random order, then again in another one. Each one plays once per round, and never twice in
/// a row. Skips those that can't be opened. Ends only if none can.
[[nodiscard]] frame_source make_television(size_t count, flim_opener open, uint32_t seed);

} // namespace macflim
