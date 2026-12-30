#include "credits.hpp"

#include "credits_font.hpp"
#include "protocol.hpp"

#include "../common.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <memory>
#include <utility>

namespace macflim
{

namespace
{

constexpr int FIRST = 5 * 60;     // From the start of the flim to the first credits
constexpr int LAST = 4 * 60;      // From the end of the last ones to the end of the flim
constexpr int BETWEEN = 20 * 60;  // Closer than that, once is enough
constexpr int LOGO_MARGIN = 14;   // The logo comes before the credits, and leaves after them
constexpr int LOGO_OPENING = 10;  // Ticks to open it, and to close it
constexpr int PATTERN_TICKS = 24; // The logo changes that often
constexpr int LEFT = 24;          // From the side of the screen to the first strip
constexpr int BOTTOM = 128;       // From the top of the first strip to the bottom of the screen
constexpr int TAIL = 32;          // Width of the pattern at the end of a strip
constexpr int PADDING = 12;       // On both sides of the text
constexpr int EDGE = 8;           // Strips grow by whole bytes of the screen
constexpr size_t MIN_WIDTH = 400; // Smaller screens have no room
constexpr size_t MIN_HEIGHT = 200;

struct area
{
    int left, top, right, bottom;
};

/// Draws in a part of a screen
class pen
{
    bitmap &screen_;
    area clip_;
    size_t row_bytes_;

  public:
    pen(bitmap &screen, const area &clip) : screen_{screen}, clip_{clip}, row_bytes_{screen.W() / 8}
    {
        clip_ = {std::max(clip.left, 0), std::max(clip.top, 0), std::min(clip.right, static_cast<int>(screen.W())),
                 std::min(clip.bottom, static_cast<int>(screen.H()))};
    }

    void dot(int x, int y, bool white)
    {
        if (x < clip_.left || x >= clip_.right || y < clip_.top || y >= clip_.bottom)
            return;
        auto &byte = screen_.bytes()[y * row_bytes_ + x / 8];
        const auto mask = static_cast<uint8_t>(0x80 >> (x % 8));
        byte = white ? byte & ~mask : byte | mask;
    }

    /// white tells the color of each pixel, from the top left of the box
    template <typename F> void pattern(int x, int y, int w, int h, F white)
    {
        for (int v = 0; v < h; ++v)
            for (int u = 0; u < w; ++u)
                dot(x + u, y + v, white(u, v));
    }

    void box(int x, int y, int w, int h, bool white)
    {
        pattern(x, y, w, h, [white](int, int) { return white; });
    }

    void frame(int x, int y, int w, int h, int thickness, bool white)
    {
        box(x, y, w, thickness, white);
        box(x, y + h - thickness, w, thickness, white);
        box(x, y, thickness, h, white);
        box(x + w - thickness, y, thickness, h, white);
    }
};

using letters = std::vector<letter>;

const letter &letter_of(const letters &font, char32_t c)
{
    const auto it = std::ranges::find(font, c, &letter::code);
    return it != font.end() ? *it : *std::ranges::find(font, U'?', &letter::code);
}

/// The characters to draw
std::u32string characters(std::string_view text)
{
    std::u32string result;
    while (!text.empty())
        //  macOS can write an accent after its letter: we can't put it above
        if (const auto c = next_utf8_character(text); c < 0x300 || c >= 0x370)
            result += c;
    return result;
}

int width_of(const letters &font, std::u32string_view text)
{
    int width = 0;
    for (const auto c : text)
        width += letter_of(font, c).advance;
    return width;
}

/// The text, or its beginning
std::u32string fit(const letters &font, std::u32string text, int max_width)
{
    if (width_of(font, text) <= max_width)
        return text;
    while (!text.empty() && width_of(font, text + U'…') > max_width)
        text.pop_back();
    while (!text.empty() && text.back() == U' ')
        text.pop_back();
    return text + U'…';
}

/// y is the base line
void draw_text(pen &p, const letters &font, std::u32string_view text, int x, int y, bool white)
{
    for (const auto c : text)
    {
        const auto &l = letter_of(font, c);
        const int digits = (l.width + 3) / 4;
        for (int v = 0; v < l.height; ++v)
            for (int u = 0; u < l.width; ++u)
            {
                const char digit = l.bits[v * digits + u / 4];
                if ((digit <= '9' ? digit - '0' : digit - 'a' + 10) & (8 >> (u % 4)))
                    p.dot(x + l.x + u, y + l.y + v, white);
            }
        x += l.advance;
    }
}

/// How far a movement is after some ticks, from 0 to 1: fast at the start, slow at the end
double progress(int ticks, int duration)
{
    const double left = 1 - std::clamp(static_cast<double>(ticks) / duration, 0., 1.);
    return 1 - left * left * left;
}

int whole_edges(double width)
{
    return static_cast<int>(std::floor(width / EDGE + 0.5)) * EDGE;
}

struct strip
{
    const letters &(*font)();
    int height;
    int base; // From the top to the base line
    bool white;
    bool (*tail)(int, int);
};

constexpr std::array<strip, 3> STRIPS{{
    {big_letters, 40, 31, true, [](int x, int y) { return (x + y) % 10 < 5; }},
    {medium_letters, 30, 22, false, [](int x, int y) { return (((x >> 3) + (y >> 3)) & 1) != 0; }},
    {small_letters, 24, 17, true, [](int x, int y) { return x % 8 < 3 && y % 8 < 3; }},
}};

/// tick is from the start of the credits
void draw_strips(bitmap &screen, const std::array<std::string, 3> &lines, int tick)
{
    int top = static_cast<int>(screen.H()) - BOTTOM;
    int shown = 0;
    for (size_t i = 0; i < STRIPS.size(); ++i)
    {
        const auto &s = STRIPS[i];
        if (lines[i].empty())
            continue;
        const auto &font = s.font();
        const auto text =
            fit(font, characters(lines[i]), static_cast<int>(screen.W()) - 2 * LEFT - 2 * PADDING - TAIL - EDGE);
        const int x = LEFT + shown * EDGE;
        const int paper = whole_edges(width_of(font, text) + 2 * PADDING + EDGE - 1);
        const int width = paper + TAIL;
        //  Each strip starts before the one above has arrived
        const int end = whole_edges(width * progress(tick - shown * 7, 18));
        const int start = whole_edges(width * progress(tick - credits::DURATION + 26 - shown * 5, 16));
        if (end > start)
        {
            pen p(screen, {x + start, top, x + end + 4, top + s.height + 4});
            p.box(x + 4, top + 4, width, s.height, false); // Its shadow
            p.box(x, top, paper, s.height, s.white);
            p.pattern(x + paper, top, TAIL, s.height, [&](int u, int v) { return s.tail(x + paper + u, top + v); });
            p.frame(x, top, width, s.height, 2, !s.white);
            draw_text(p, font, text, x + PADDING, top + s.base, !s.white);
            if (tick - shown * 7 < 18)
                p.box(x + end - EDGE, top, EDGE, s.height, true);
        }
        top += s.height + 2;
        ++shown;
    }
}

bool logo_pattern(int n, int x, int y)
{
    switch (n % 7)
    {
    case 0:
        return ((x + y) & 1) != 0;
    case 1:
        return (x % 4 < 2) != (y % 4 < 2);
    case 2:
        return y % 4 < 2;
    case 3:
        return (x + y) % 6 < 3;
    case 4:
        return x % 3 == 0 && y % 3 == 0;
    case 5:
        return (x - y + 90) % 8 >= 2;
    default:
        return (x % 6 < 3) != (((y >> 1) & 1) != 0);
    }
}

/// A small Mac with an antenna, which shows another pattern all the time. ticks: since it came, and before it leaves
void draw_logo(bitmap &screen, int ticks, int ticks_left)
{
    constexpr int width = 48, height = 58, top = 22, middle = top + height / 2;
    const int x = static_cast<int>(screen.W()) - 72;
    const int open = height * std::clamp(std::min(ticks, ticks_left), 0, LOGO_OPENING);
    const int lines = (open + LOGO_OPENING) / (2 * LOGO_OPENING);
    pen p(screen, {x - 4, middle - 2 - lines, x + width + 4, middle + lines + 4});

    for (int k = 0; k < 16; ++k)
        for (const int side : {-1, 1})
            for (int u = -1; u < 3; ++u)
                p.dot(x + 24 + side * k + u, top + 16 - k, u == 0 || u == 1);
    p.box(x + 4, top + 14, 40, 44, false);
    p.box(x + 6, top + 16, 36, 40, true);
    p.box(x + 10, top + 20, 28, 20, false);
    p.pattern(x + 12, top + 22, 24, 16,
              [&](int u, int v) { return logo_pattern(ticks / PATTERN_TICKS, u + 12, v + 22); });
    p.box(x + 26, top + 46, 12, 2, false);
    p.box(x + 10, top + 46, 4, 2, false);
    p.box(x + 6, top + 52, 36, 1, false);
}

} // namespace

credits::credits(const flim_tags &tags, size_t width, size_t height, size_t total_ticks)
{
    const auto artist = tags.first("artist");
    const auto title = tags.first("title");
    if (artist.empty() || title.empty() || width < MIN_WIDTH || height < MIN_HEIGHT)
        return;

    lines_[0] = artist;
    lines_[1] = "“" + title + "”";
    const std::pair<std::string, std::string> rest[] = {
        {"", tags.first("album")}, {" · ", tags.first("label")}, {", ", tags.first("year")}};
    for (const auto &[separator, text] : rest)
        if (!text.empty())
            lines_[2] += (lines_[2].empty() ? "" : separator) + text;

    const auto total = static_cast<int>(total_ticks);
    const int last = total - LAST - DURATION;
    if (last >= FIRST)
        starts_.push_back(FIRST);
    if (last >= FIRST + DURATION + BETWEEN)
        starts_.push_back(last);
}

bool credits::shows_at(size_t tick) const
{
    const auto t = static_cast<int>(tick);
    return std::ranges::any_of(starts_, [&](int start)
                               { return t > start - LOGO_MARGIN && t < start + DURATION + LOGO_MARGIN; });
}

void credits::draw(bitmap &screen, size_t tick) const
{
    for (const int start : starts_)
    {
        const int t = static_cast<int>(tick) - start;
        if (t <= -LOGO_MARGIN || t >= DURATION + LOGO_MARGIN)
            continue;
        if (t >= 0 && t < DURATION)
            draw_strips(screen, lines_, t);
        draw_logo(screen, t + LOGO_MARGIN, DURATION + LOGO_MARGIN - t);
    }
}

frame_source add_credits(frame_source source, credits c)
{
    struct playback
    {
        frame_source source;
        credits c;
        std::optional<timed_image> image; // The one we are cutting
        size_t used = 0;                  // Its ticks already given
        size_t tick = 0;                  // Of the next image we give
    };
    if (c.starts().empty())
        return source;
    auto state = std::make_shared<playback>(playback{std::move(source), std::move(c), std::nullopt});

    return [state]() -> std::optional<timed_image>
    {
        auto &s = *state;
        if (!s.image)
        {
            s.image = s.source();
            s.used = 0;
            if (!s.image)
                return std::nullopt;
        }

        const auto at = [&](size_t tick)
        {
            bitmap screen = s.image->image;
            s.c.draw(screen, tick);
            return screen;
        };
        const size_t left = std::max<size_t>(s.image->ticks, 1) - s.used;
        timed_image piece{at(s.tick), 1, {}};
        const bool shown = s.c.shows_at(s.tick);
        const auto same = [&](size_t tick)
        { return s.c.shows_at(tick) == shown && (!shown || at(tick) == piece.image); };
        while (piece.ticks < left && same(s.tick + piece.ticks))
            ++piece.ticks;

        const auto &sound = s.image->sound;
        const auto samples = [&](size_t ticks) { return sound.begin() + std::min(sound.size(), ticks * TICK_SAMPLES); };
        piece.sound.assign(samples(s.used), samples(s.used + piece.ticks));
        s.used += piece.ticks;
        s.tick += piece.ticks;
        if (piece.ticks == left)
            s.image.reset();
        return piece;
    };
}

} // namespace macflim
