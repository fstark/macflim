#include "poster.hpp"

#include <algorithm>
#include <string>
#include <vector>

namespace macflim
{

namespace
{

/// The filters that change what we see, with their arguments
std::string poster_filters(std::string_view filters)
{
    std::string result;
    bool keep = false;
    for (const char c : filters)
    {
        if ((c < '0' || c > '9') && c != '.')
            keep = c == 'f' || c == 'i' || c == 'Z';
        if (keep)
            result += c;
    }
    return result;
}

/// The middle of the image, at the size of the poster. Each pixel is the average of those that it replaces
grayscale shrink(const grayscale &image)
{
    const double scale = std::min(image.W() / double(POSTER_WIDTH), image.H() / double(POSTER_HEIGHT));
    const double left = (image.W() - scale * POSTER_WIDTH) / 2;
    const double top = (image.H() - scale * POSTER_HEIGHT) / 2;
    //  From a poster pixel to the image pixels [first, last)
    const auto range = [scale](double origin, size_t i, size_t size)
    {
        const auto first = std::min(static_cast<size_t>(origin + i * scale), size - 1);
        const auto last = std::min(static_cast<size_t>(origin + (i + 1) * scale), size);
        return std::pair{first, std::max(last, first + 1)};
    };

    grayscale result(POSTER_WIDTH, POSTER_HEIGHT);
    for (size_t y = 0; y != POSTER_HEIGHT; y++)
    {
        const auto [y0, y1] = range(top, y, image.H());
        for (size_t x = 0; x != POSTER_WIDTH; x++)
        {
            const auto [x0, x1] = range(left, x, image.W());
            double sum = 0;
            for (size_t v = y0; v != y1; v++)
                for (size_t u = x0; u != x1; u++)
                    sum += image.at(u, v);
            result.at(x, y) = sum / ((y1 - y0) * (x1 - x0));
        }
    }
    return result;
}

/// The darkest pixels become black and the lightest ones white. Not completely if the image is almost plain:
/// this would only show its noise
void stretch_contrast(grayscale &image)
{
    constexpr double IGNORED = 0.02; // Of the pixels, at each end
    constexpr float MIN_RANGE = 0.2f;

    std::vector<float> values;
    values.reserve(image.W() * image.H());
    for (size_t y = 0; y != image.H(); y++)
        for (size_t x = 0; x != image.W(); x++)
            values.push_back(image.at(x, y));
    std::ranges::sort(values);
    const auto ignored = static_cast<size_t>(values.size() * IGNORED);
    float low = values[ignored];
    const float high = values[values.size() - 1 - ignored];
    float range = high - low;
    if (range < MIN_RANGE)
    {
        low = std::clamp((low + high - MIN_RANGE) / 2, 0.0f, 1.0f - MIN_RANGE);
        range = MIN_RANGE;
    }

    for (size_t y = 0; y != image.H(); y++)
        for (size_t x = 0; x != image.W(); x++)
            image.at(x, y) = std::clamp((image.at(x, y) - low) / range, 0.0f, 1.0f);
}

} // namespace

grayscale make_poster(const grayscale &image, std::string_view filters)
{
    auto small = shrink(filter(image, poster_filters(filters).c_str()));
    stretch_contrast(small);
    small = filter(small, "g1.6s");

    grayscale previous(small.W(), small.H());
    fill(previous, 0);
    grayscale result(small.W(), small.H());
    error_diffusion(result, small, previous, 0, *get_error_diffusion_by_name("floyd"), 1.0f, true);
    return result;
}

} // namespace macflim
