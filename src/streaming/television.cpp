#include "television.hpp"

#include "protocol.hpp"

#include <algorithm>
#include <cassert>
#include <exception>
#include <format>
#include <iostream>
#include <memory>
#include <numeric>
#include <random>
#include <utility>
#include <vector>

namespace macflim
{

frame_source fit_screen(frame_source source, size_t width, size_t height)
{
    return [source = std::move(source), width, height]() -> std::optional<timed_image>
    {
        auto image = source();
        if (!image || (image->image.W() == width && image->image.H() == height))
            return image;
        const auto &small = image->image;
        assert(small.W() <= width && small.H() <= height);
        bitmap screen(width, height);
        screen.fill(0xFF); // Black
        const size_t row = small.W() / 8;
        const size_t left = (width - small.W()) / 2 / 8;
        const size_t top = (height - small.H()) / 2;
        for (size_t y = 0; y < small.H(); ++y)
            std::copy_n(small.bytes().begin() + y * row, row, screen.bytes().begin() + (top + y) * (width / 8) + left);
        image->image = std::move(screen);
        return image;
    };
}

frame_source make_television(size_t count, flim_opener open, uint32_t seed)
{
    struct channel
    {
        flim_opener open;
        std::mt19937 random;
        std::vector<size_t> order;
        size_t next;             // In this order
        frame_source flim = {};  // The one that plays, if any
        size_t failures = 0;     // Flims without a single image, since the last one that had some
        bool has_images = false; // The one that plays

        void start_next()
        {
            if (next == order.size())
            {
                const auto previous = order.back();
                std::ranges::shuffle(order, random);
                if (order.size() > 1 && order.front() == previous)
                    std::swap(order.front(), order.back());
                next = 0;
            }
            const auto number = order[next++];
            has_images = false;
            try
            {
                flim = open(number);
            }
            catch (const std::exception &e)
            {
                std::cerr << std::format("Skipping a flim: {}\n", e.what());
                flim = [] { return std::nullopt; };
            }
        }
    };
    auto state = std::make_shared<channel>(channel{std::move(open), std::mt19937{seed}, std::vector<size_t>(count), 0});
    std::iota(state->order.begin(), state->order.end(), size_t{0});
    std::ranges::shuffle(state->order, state->random);

    return [state]() -> std::optional<timed_image>
    {
        auto &s = *state;
        //  They can fail at the end of a round and again at the start of the next one
        while (s.failures < 2 * s.order.size())
        {
            if (!s.flim)
                s.start_next();
            if (auto image = s.flim())
            {
                s.has_images = true;
                s.failures = 0;
                return image;
            }
            s.flim = nullptr;
            if (!s.has_images)
            {
                ++s.failures;
                continue;
            }
            bitmap black(TELEVISION_WIDTH, TELEVISION_HEIGHT);
            black.fill(0xFF);
            return timed_image{std::move(black), TELEVISION_BREAK,
                               std::vector<uint8_t>(TELEVISION_BREAK * TICK_SAMPLES, 128)};
        }
        return std::nullopt;
    };
}

} // namespace macflim
