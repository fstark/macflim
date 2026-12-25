#include "grayscale.hpp"

#include "constants.hpp"
#include "errors.hpp"
#include "file_handle.hpp"

#include <cctype>
#include <cmath>
#include <format>
#include <iostream>

namespace macflim
{

//  ------------------------------------------------------------------
//  Copy image (#### : is operator=?)
//  ------------------------------------------------------------------
void copy_grayscale(grayscale &dest, const grayscale &source)
{
    dest = source;
}

void copy_scale(grayscale &destination, const grayscale &source, double scale, double anchor_x = 0.5,
                double anchor_y = 0.5)
{
    for (size_t y = 0; y != destination.H(); y++)
        for (size_t x = 0; x != destination.W(); x++)
        {
            int fromx = anchor_x * (source.W() - scale * destination.W()) + (int)x * scale;
            int fromy = anchor_y * (source.H() - scale * destination.H()) + (int)y * scale;

            if (fromx < 0 || (int)source.W() <= fromx || fromy < 0 || (int)source.H() <= fromy)
                destination.at(x, y) = 0; // #### Should be settable (used by --bars)
            else
                destination.at(x, y) = source.at(fromx, fromy);
        }
}

//  ------------------------------------------------------------------
//  Resize an image
//  ------------------------------------------------------------------
void copy(grayscale &destination, const grayscale &source, bool black_bars, double anchor_x, double anchor_y)
{
    if (destination.W() == source.W() && destination.H() == source.H())
    {
        copy_grayscale(destination, source);
        return;
    }

    double scalex = source.W() / (double)destination.W();
    double scaley = source.H() / (double)destination.H();

    //  This one is also an interesting compromise
    // copy_scale( destination, source, (scalex + scaley)/2 );

    if (!black_bars)
        copy_scale(destination, source, std::min(scalex, scaley), anchor_x, anchor_y);
    else
        copy_scale(destination, source, std::max(scalex, scaley), anchor_x, anchor_y);
}

//  ------------------------------------------------------------------
//  Fills grayscale with constant color, 50% gray by default
//  ------------------------------------------------------------------
void fill(grayscale &img, float value)
{
    std::fill(img.begin(), img.end(), value);
}

//  ------------------------------------------------------------------
//  Applies a NxN kernel, except on the borders of the image, which don't change
//
//  Goes line by line, adding one element of the kernel at a time for the whole line, which the
//  compiler vectorises. The elements are added column by column: another order would round
//  differently, and change the flims.
//  ------------------------------------------------------------------
template <size_t N> static grayscale convolve(const grayscale &src, const float (&kernel)[N][N])
{
    constexpr size_t border = N / 2;
    auto res = src;
    if (src.W() < N || src.H() < N)
        return res;

    const size_t count = src.W() - 2 * border;
    std::vector<float> sums(count);

    for (size_t y = border; y != src.H() - border; y++)
    {
        std::fill(sums.begin(), sums.end(), 0.0f);
        for (size_t x0 = 0; x0 != N; x0++)
            for (size_t y0 = 0; y0 != N; y0++)
            {
                const float k = kernel[x0][y0];
                const float *from = src.line(y + y0 - border) + x0;
                float *to = sums.data();
                if (k != 0)
                    for (size_t x = 0; x != count; x++)
                        to[x] += from[x] * k;
            }
        std::copy(sums.begin(), sums.end(), res.line(y) + border);
    }

    return res;
}

//  ------------------------------------------------------------------
//  Sharpens the image
//  ------------------------------------------------------------------
grayscale sharpen(const grayscale &src)
{
    static constexpr float kernel[3][3] = {
        {0.0, -1.0, 0.0},
        {-1.0, 5.0, -1.0},
        {0.0, -1.0, 0.0},
    };
    return convolve(src, kernel);
}

//  ------------------------------------------------------------------
//  Blurs the grayscale with a 3x3 kernel
//  ------------------------------------------------------------------
grayscale blur3(const grayscale &src)
{
    static constexpr float kernel[3][3] = {
        {1.0 / 9, 1.0 / 9, 1.0 / 9},
        {1.0 / 9, 1.0 / 9, 1.0 / 9},
        {1.0 / 9, 1.0 / 9, 1.0 / 9},
    };
    auto res = convolve(src, kernel);

    for (size_t y = 1; y + 1 < res.H(); y++)
        for (size_t x = 1; x + 1 < res.W(); x++)
            res.line(y)[x] = std::clamp(res.line(y)[x], 0.0f, 1.0f);
    return res;
}

//  ------------------------------------------------------------------
//  Blurs the grayscale more with a 5x5 kernel
//  ------------------------------------------------------------------
grayscale blur5(const grayscale &src)
{
    static constexpr float kernel[5][5] = {
        {1.0 / 256, 4.0 / 256, 6.0 / 256, 4.0 / 256, 1.0 / 256},
        {4.0 / 256, 16.0 / 256, 24.0 / 256, 16.0 / 256, 4.0 / 256},
        {6.0 / 256, 24.0 / 256, 36.0 / 256, 24.0 / 256, 6.0 / 256},
        {4.0 / 256, 16.0 / 256, 24.0 / 256, 16.0 / 256, 4.0 / 256},
        {1.0 / 256, 4.0 / 256, 6.0 / 256, 4.0 / 256, 1.0 / 256},
    };
    return convolve(src, kernel);
}

//  ------------------------------------------------------------------
//  Horizontal flip the image
//  ------------------------------------------------------------------
grayscale flip(const grayscale &src)
{
    grayscale res = src;

    for (size_t y = 0; y != res.H(); y++)
        std::reverse(res.line(y), res.line(y) + res.W());

    return res;
}

//  ------------------------------------------------------------------
//  Inverts the image
//  ------------------------------------------------------------------
grayscale invert(const grayscale &src)
{
    grayscale res = src;

    for (float &v : res)
        v = 1 - v;

    return res;
}

//  ------------------------------------------------------------------
//  Adds a debug border aroudn the image
//  ------------------------------------------------------------------

grayscale debug_filter(const grayscale &src)
{
    grayscale res = src;

    for (size_t x = 0; x != src.W(); x++)
    {
        res.at(x, 0) = 1;
        res.at(x, 1) = 0;
        res.at(x, src.H() - 1) = 1;
        res.at(x, src.H() - 2) = 0;
    }

    for (size_t y = 1; y != src.H() - 1; y++)
    {
        res.at(0, y) = 1;
        res.at(1, y) = 0;
        res.at(src.W() - 1, y) = 1;
        res.at(src.W() - 2, y) = 0;
    }

    return res;
}

//  ------------------------------------------------------------------
//  Removes all a precentage of black pixels, scales the rest
//  ------------------------------------------------------------------
grayscale black(const grayscale &src, double percent)
{
    grayscale res = src;

    percent /= 100;

    //  1/16 -> 0
    //  1 -> 1
    for (float &pixel : res)
    {
        double v = pixel;
        v = (v - percent) / (1 - percent);
        if (v < 0)
            v = 0;
        pixel = v;
    }

    return res;
}

//  ------------------------------------------------------------------
//  Removes all a precentage of white pixels, scales the rest
//  ------------------------------------------------------------------
grayscale white(const grayscale &src, double percent)
{
    grayscale res = src;

    percent /= 100;

    for (float &pixel : res)
    {
        double v = pixel;
        v = v * (1 + percent);
        if (v > 1)
            v = 1;
        pixel = v;
    }

    return res;
}

//  ------------------------------------------------------------------
//  Gamma corrects the image
//  ------------------------------------------------------------------
grayscale gamma(const grayscale &src, double gamma)
{
    grayscale res = src;

    //  pow is slow. When gamma is the first filter, there are only the 256 levels of the video
    const auto &levels = grayscale::levels();
    std::array<float, 256> corrected;
    std::transform(levels.begin(), levels.end(), corrected.begin(), [=](float v) { return pow(v, gamma); });

    for (float &v : res)
    {
        size_t level = v >= 0 && v <= 1 ? static_cast<size_t>(v * 255 + 0.5f) : 0;
        v = levels[level] == v ? corrected[level] : static_cast<float>(pow(v, gamma));
    }

    return res;
}

//  ------------------------------------------------------------------
grayscale zoom_out(const grayscale &src, double bx)
{
    // If zoom parameter is too large, return black image
    if (bx * 2 >= src.W())
    {
        grayscale res = src;
        fill(res, 0);
        return res;
    }

    const double a = ((src.W() / 2) - bx) / (src.W() / 2);
    const double by = src.H() / 2 - a * (src.H() / 2);

    grayscale res = src;
    for (size_t y = 0; y != src.H(); y++)
        for (size_t x = 0; x != src.W(); x++)
        {
            int from_x = (x - bx) / a;
            int from_y = (y - by) / a;

            if (from_x > 0 && from_x < (int)src.W() && from_y > 0 && from_y < (int)src.H())
                res.at(x, y) = src.at(from_x, from_y);
            else
                res.at(x, y) = 0;
        }

    return res;
}

grayscale zoom_in(const grayscale &src, size_t pixels) //  #### Not wise
{
    const double bx = pixels;
    const double a = ((src.W() / 2) - bx) / (src.W() / 2);

    grayscale res = src;
    for (size_t y = 0; y != src.H(); y++)
        for (size_t x = 0; x != src.W(); x++)
        {
            int from_x = ((int)x - (int)src.W() / 2) * a + src.W() / 2;
            int from_y = ((int)y - (int)src.H() / 2) * a + src.H() / 2;

            // (512-256)*(256-32)/256+256

            // std::clog << x << "->" << from_x << " (" << a << ") " << (x-(int)src.W()/2) << " " << std::flush;

            if (from_x >= 0 && from_x < (int)src.W() && from_y >= 0 && from_y < (int)src.H())
                res.at(x, y) = src.at(from_x, from_y);
            else
                res.at(x, y) = 0;
        }

    return res;
}

//  ------------------------------------------------------------------
//  Adds a pixel in the 4 corners of the image
//  ------------------------------------------------------------------
void plot4(grayscale &img, int x, int y, int c)
{
    img.at(x, y) = c;
    img.at(img.W() - 1 - x, y) = c;
    img.at(x, img.H() - 1 - y) = c;
    img.at(img.W() - 1 - x, img.H() - 1 - y) = c;
}

//  ------------------------------------------------------------------
//  Draw a horizonal line in the 4 corners of the image
//  ------------------------------------------------------------------
void hlin4(grayscale &img, int x0, int x1, int y, int c)
{
    while (x0 < x1)
        plot4(img, x0++, y, c);
}

//  ------------------------------------------------------------------
//  As Steve Jobs asked for Mac desktops to have round corners, forces rounded corners on generated flims.
//  ------------------------------------------------------------------
void round_corners(grayscale &img)
{
    hlin4(img, 0, 5, 0, 0);
    hlin4(img, 0, 3, 1, 0);
    hlin4(img, 0, 2, 2, 0);
    hlin4(img, 0, 1, 3, 0);
    hlin4(img, 0, 1, 4, 0);
}

grayscale round_corners(const grayscale &img)
{
    grayscale res = img;
    round_corners(res);
    return res;
}

grayscale quantize(const grayscale &img, int n)
{
    grayscale res = img;

    for (size_t y = 0; y != res.H(); y++)
        for (size_t x = 0; x != res.W(); x++)
            res.at(x, y) = ((int)(img.at(x, y) * (n - 1) + .5)) / (double)(n - 1);

    return res;
}

//  ------------------------------------------------------------------
//  Apply a filter on an image
//  ------------------------------------------------------------------
enum class filter_type : char
{
    blur = 'b',
    sharpen = 's',
    gamma = 'g',
    round_corners = 'c',
    zoom_out = 'z',
    zoom_in = 'Z',
    quantize16 = 'q',
    flip = 'f',
    invert = 'i',
    black = 'k', //  Remove the darkest x%
    white = 'w', //  Remove the whitest x%
    debug = '@'
};

grayscale filter(const grayscale &from, filter_type filter, double arg = 0)
{
    switch (filter)
    {
    case filter_type::blur:
    {
        if (!arg || arg == 3)
            return blur3(from);
        if (arg == 5)
            return blur5(from);
        throw config_error("Blur filter can have 3 or 5 as an argument", std::to_string((int)arg));
    }
    case filter_type::sharpen:
        return sharpen(from);
    case filter_type::gamma:
        return gamma(from, arg ? arg : 1.6);
    case filter_type::round_corners:
        return round_corners(from);
    case filter_type::zoom_out:
        return zoom_out(from, arg ? arg : 32);
    case filter_type::zoom_in:
        return zoom_in(from, arg ? arg : 32);
    case filter_type::quantize16:
        if (arg && arg < 2)
            throw config_error("Quantize filter needs at least 2 levels", std::to_string((int)arg));
        return quantize(from, arg ? arg : 17);
    case filter_type::flip:
        return flip(from);
    case filter_type::invert:
        return invert(from);
    case filter_type::black:
        return black(from, arg ? arg : 6.25); //  1/16, in percent
    case filter_type::white:
        return white(from, arg ? arg : 6.25);
    case filter_type::debug:
        return debug_filter(from);
    }
    std::cerr << std::format("**** ERROR: filter ['{}'] ({}) unknown\n", static_cast<char>(filter),
                             static_cast<int>(filter));
    throw config_error("Unknown filter", std::string(1, static_cast<char>(filter)));
}

inline bool extract_filter(const char *&p, char &f, double &arg)
{
    arg = 0;
    if (!*p)
        return 0;

    //  Filter name
    f = *p++;

    //  Filter argument (int)
    while (*p >= '0' && *p <= '9')
        arg = arg * 10 + (*p++) - '0';

    //  Decimal part of filter argument
    if (*p == '.')
    {
        p++;
        double scale = 0.1;
        while (*p >= '0' && *p <= '9')
        {
            arg += ((*p++) - '0') * scale;
            scale /= 10;
        }
    }

    return true;
}

//  ------------------------------------------------------------------
//  Apply a sequence of filters
//  ------------------------------------------------------------------

grayscale filter(const grayscale &from, const char *filters)
{
    grayscale res = from;
    char f;
    double arg;

    while (extract_filter(filters, f, arg))
        res = filter(res, static_cast<filter_type>(f), arg);

    return res;
}

//  ------------------------------------------------------------------
//  Reads an grayscale from a binary PGM file
//  ------------------------------------------------------------------
inline int correct(int v)
{
    if (v <= constants::pixel_min_threshold)
        v = constants::pixel_min;
    if (v >= constants::pixel_max_threshold)
        v = constants::pixel_max;
    return v;
}

//  Next number of the header. There can be comments, from # to the end of the line
static size_t read_pgm_number(FILE *f, std::string_view file)
{
    int c = fgetc(f);
    while (isspace(c) || c == '#')
    {
        if (c == '#')
            while (c != '\n' && c != EOF)
                c = fgetc(f);
        c = fgetc(f);
    }

    size_t n = 0;
    if (!isdigit(c))
        throw io_error("Invalid pgm file", std::string(file));
    for (; isdigit(c) && n < 100'000; c = fgetc(f))
        n = n * 10 + (c - '0');
    if (!isspace(c)) //  The one after the last number is part of the header
        throw io_error("Invalid pgm file", std::string(file));
    return n;
}

bool read_grayscale(grayscale &result, std::string_view file)
{
    file_handle f;
    try
    {
        f = file_handle(std::string(file), "rb");
    }
    catch (const std::runtime_error &)
    {
        return false;
    }

    if (fgetc(f.get()) != 'P' || fgetc(f.get()) != '5')
        throw io_error("Not a binary (P5) pgm file", std::string(file));
    size_t W = read_pgm_number(f.get(), file);
    size_t H = read_pgm_number(f.get(), file);
    size_t max = read_pgm_number(f.get(), file);
    if (W == 0 || H == 0 || W > 10'000 || H > 10'000 || max == 0 || max > 65535)
        throw io_error("Invalid size in pgm file", std::string(file));

    grayscale image(W, H);
    for (size_t y = 0; y != H; y++)
        for (size_t x = 0; x != W; x++)
        {
            int v = fgetc(f.get());
            if (max > 255) //  2 bytes per pixel
                v = v * 256 + fgetc(f.get());
            if (feof(f.get()))
                throw io_error("Incomplete pgm file", std::string(file));
            if (max != constants::pixel_max)
                v = v * constants::pixel_max / static_cast<int>(max);
            image.at(x, y) = correct(v) / static_cast<double>(constants::pixel_max);
        }

    result = image;

    return true;
}

//  ------------------------------------------------------------------
//  Generates a PGM image
//  ------------------------------------------------------------------
void write_grayscale(std::string_view file, const grayscale &img)
{
    file_handle f;
    try
    {
        f = file_handle(std::string(file), "wb");
    }
    catch (const std::runtime_error &)
    {
        std::cerr << std::format("Cannot open [{}]\n", file);
        return;
    }

    auto header = std::format("P5\n{} {}\n{}\n", img.W(), img.H(), constants::pixel_max);
    fwrite(header.c_str(), 1, header.size(), f.get());
    for (size_t y = 0; y != img.H(); y++)
        for (size_t x = 0; x != img.W(); x++)
            fputc(img.at(x, y) * constants::pixel_max, f.get());
}

static int dither[8][8] = {{0, 32, 8, 40, 2, 34, 10, 42},  {48, 16, 56, 24, 50, 18, 58, 26},
                           {12, 44, 4, 36, 14, 46, 6, 38}, {60, 28, 52, 20, 62, 30, 54, 22},
                           {3, 35, 11, 43, 1, 33, 9, 41},  {51, 19, 59, 27, 49, 17, 57, 25},
                           {15, 47, 7, 39, 13, 45, 5, 37}, {63, 31, 55, 23, 61, 29, 53, 21}};

void ordered_dither(grayscale &dest, const grayscale &source, [[maybe_unused]] const grayscale &previous)
{
    for (size_t y = 0; y != source.H(); y++)
        for (size_t x = 0; x != source.W(); x++)
        {
            //  The color we'd like this pixel to be
            float color = source.at(x, y);

            //  We look at our position in the dithering matrix
            int xd = x % 8;
            int yd = y % 8;

            //  We look if we are in the threshold
            bool threshold = dither[xd][yd] < color * 64;

            if (threshold)
                dest.at(x, y) = 1;
            else
                dest.at(x, y) = 0;
        }
}

// Blue noise dithering implementation
// The blue noise texture is stored in blue_noise_256x256.bin (256x256 uint8_t values 0-255)
// When C++23 #embed is widely supported, this can be replaced with:
// static const unsigned char blue_noise_256x256_bin[] = {
// #embed "blue_noise_256x256.bin"
// };
#include "blue_noise_256x256.h"

void blue_noise_dither(grayscale &dest, const grayscale &source, [[maybe_unused]] const grayscale &previous)
{
    constexpr size_t BLUE_NOISE_SIZE = 256;

    for (size_t y = 0; y != source.H(); y++)
        for (size_t x = 0; x != source.W(); x++)
        {
            //  The color we'd like this pixel to be
            float color = source.at(x, y);

            //  We look at our position in the blue noise texture (tiling)
            size_t xn = x % BLUE_NOISE_SIZE;
            size_t yn = y % BLUE_NOISE_SIZE;

            //  Get threshold from blue noise texture (center in each bin: 0.5/256, 1.5/256, ..., 255.5/256)
            float threshold = (blue_noise_256x256_bin[yn * BLUE_NOISE_SIZE + xn] + 0.5f) / 256.0f;

            if (color >= threshold)
                dest.at(x, y) = 1;
            else
                dest.at(x, y) = 0;
        }
}

struct dither_target
{
    float amount; //  The amount of error to spread
    int dx;       //  The position where we spread the error
    int dy;       //  (in x and y, with dx<0 => dy>0 and dy==0 => dx>0)
};

struct dither_algorithm
{
    std::string name;
    std::string description;
    std::vector<dither_target> targets;
};

dither_algorithm algos[] = {
    {"floyd",
     "Original Floyd-Steinberg algorithm",
     {
         {7 / 16.0, 1, 0},
         {3 / 16.0, -1, 1},
         {5 / 16.0, 0, 1},
         {1 / 16.0, 1, 1},
     }},
    {"false-floyd",
     "Simplified Floyd-Steinberg algorithm, no advantage over original",
     {
         {3 / 8.0, 1, 0},
         {3 / 8.0, 0, 1},
         {2 / 8.0, 1, 1},
     }},
    {"jarvis",
     "Jarvis, Judice, and Ninke algorithm, conceptually similar to the original Floyd-Steinberg, but diffuse the error "
     "over a larger surface, getting a nicer result",
     {{7 / 48.0, 1, 0},
      {5 / 48.0, 2, 0},
      {3 / 48.0, -2, 1},
      {5 / 48.0, -1, 1},
      {7 / 48.0, 0, 1},
      {5 / 48.0, 1, 1},
      {3 / 48.0, 2, 1},
      {1 / 48.0, -2, 2},
      {3 / 48.0, -1, 2},
      {5 / 48.0, 0, 2},
      {3 / 48.0, 1, 2},
      {1 / 48.0, 2, 2}}},
    {"stucki",
     "Stucki is in practice indiscernable from Jarvis, Judice, and Ninke",
     {{8 / 42.0, 1, 0},
      {4 / 42.0, 2, 0},
      {2 / 42.0, -2, 1},
      {4 / 42.0, -1, 1},
      {8 / 42.0, 0, 1},
      {4 / 42.0, 1, 1},
      {2 / 42.0, 2, 1},
      {1 / 42.0, -2, 2},
      {2 / 42.0, -1, 2},
      {4 / 42.0, 0, 2},
      {2 / 42.0, 1, 2},
      {1 / 42.0, 2, 2}}},
    {"burkes",
     "Burkes algorithm is a slightly faster but worse version of Stucki",
     {{8 / 32.0, 1, 0},
      {4 / 32.0, 2, 0},
      {2 / 32.0, -2, 1},
      {4 / 32.0, -1, 1},
      {8 / 32.0, 0, 1},
      {4 / 32.0, 1, 1},
      {2 / 32.0, 2, 1}}},
    {"atkinson",
     "Atkinson (original Quickdraw, MacPaint and HyperCard creator) algorithm includes a 0.75 bleed reduction that "
     "washes the grayscale out, but helps compression",
     {{1 / 8.0, 1, 0}, {1 / 8.0, 2, 0}, {1 / 8.0, -1, 1}, {1 / 8.0, 0, 1}, {1 / 8.0, 1, 1}, {1 / 8.0, 0, 2}}},
    {"sierra",
     "Similar to Jarvis, slightly faster",
     {{5 / 32.0, 1, 0},
      {3 / 32.0, 2, 0},
      {2 / 32.0, -2, 1},
      {4 / 32.0, -1, 1},
      {5 / 32.0, 0, 1},
      {4 / 32.0, 1, 1},
      {2 / 32.0, 2, 1},
      {2 / 32.0, -1, 2},
      {3 / 32.0, 0, 2},
      {2 / 32.0, 1, 2}}},
    {"twosierra",
     "A faster, slightly worse version of Sierra",
     {{4 / 16.0, 1, 0},
      {3 / 16.0, 2, 0},
      {1 / 16.0, -2, 1},
      {2 / 16.0, -1, 1},
      {3 / 16.0, 0, 1},
      {2 / 16.0, 1, 1},
      {1 / 16.0, 2, 1}}},
    {
        "sierra-lite",
        "A quicker but coarse dithering algorithm",
        {{2 / 4.0, 1, 0}, {1 / 4.0, -1, 1}, {1 / 4.0, 0, 1}},
    }};

const dither_algorithm *get_error_diffusion_by_name(std::string_view name)
{
    for (const auto &a : algos)
        if (a.name == name)
            return &a;

    return nullptr;
}

void error_diffusion_algorithms(std::function<void(std::string_view name, std::string_view description)> f)
{
    for (const auto &a : algos)
        f(a.name, a.description);
}

//  ------------------------------------------------------------------
//  Error diffusion quantization, with bleed and motion stability
//  This will create a black/white 'dest' grayscale from a grayscale 'source'
//  while trying to respect the placement of pixels
//  from the black/white 'previous' image
//  ------------------------------------------------------------------
//  Quantize one pixel and distribute error to neighbors according to the algorithm
static void quantize_and_distribute(grayscale &dest, const grayscale &previous, size_t x, size_t y, float stability,
                                    const dither_algorithm &algo, float bleed, int dir)
{
    float source_color = dest.at(x, y);

    //  Stability biases toward the previous frame's pixel value to reduce flicker
    float color = source_color <= 0.5 - (previous.at(x, y) - 0.5) * static_cast<double>(stability) ? 0 : 1;
    dest.at(x, y) = color;

    //  Distribute the quantization error to neighbors, scaled by bleed
    float error = (source_color - color) * bleed;
    for (auto &t : algo.targets)
    {
        size_t tx = x + t.dx * dir;
        size_t ty = y + t.dy;
        if (tx < dest.W() && ty < dest.H())
            dest.at(tx, ty) = dest.at(tx, ty) + error * t.amount;
    }
}

void error_diffusion(grayscale &dest, const grayscale &source, const grayscale &previous, float stability,
                     const dither_algorithm &algo, float bleed, bool two_ways)
{
    dest = source;

    int dir = 1;
    for (size_t y = 0; y != source.H(); y++)
    {
        size_t beginx = dir == 1 ? 0 : source.W() - 1;
        size_t endx = dir == 1 ? source.W() : static_cast<size_t>(-1);

        for (size_t x = beginx; x != endx; x += dir)
            quantize_and_distribute(dest, previous, x, y, stability, algo, bleed, dir);

        if (two_ways)
            dir = -dir;
    }
}

} // namespace macflim
