#include "seek.hpp"

#include "decoder.hpp"
#include "errors.hpp"

#include <algorithm>
#include <format>
#include <limits>

namespace macflim
{

//  A range of bytes of the screen (row by row, W/8 bytes per row)
struct byte_range
{
    size_t offset;
    size_t size;
};

//  The bytes of the screen a frame's video data writes
static std::vector<byte_range> video_writes(const uint8_t *video, size_t size, size_t W, size_t H)
{
    std::vector<byte_range> writes;
    if (size >= 4)
        for_each_write(video[3], video + 4, size - 4, W, H,
                       [&writes](size_t at, const uint8_t *, size_t n) { writes.push_back({at, n}); });
    return writes;
}

//  --- Placement ---

static std::vector<size_t> regular_seek_frames(const std::vector<movie_frame> &frames, size_t interval_ticks)
{
    std::vector<size_t> result;
    size_t next_tick = interval_ticks;
    for (size_t f = 1; f < frames.size(); f++)
        if (frames[f].tick >= next_tick)
        {
            result.push_back(f);
            while (next_tick <= frames[f].tick)
                next_tick += interval_ticks;
        }
    return result;
}

//  Places the seek points to minimize their total size, at most interval_ticks apart.
//
//  Candidates are the first frames of a fine grid of ticks. A backward pass over the frames
//  keeps, for every screen byte, the next frame that writes it: at a candidate a, a long is
//  needed in the seek point at a if one of its bytes isn't written before the next seek point.
//  That gives the size of a seek point for every pair of candidates close enough, and a
//  shortest path picks the seek points
static std::vector<size_t> smallest_seek_frames(const flim &fl, const std::vector<movie_frame> &frames,
                                                size_t interval_ticks)
{
    auto [W, H] = flim_size(fl);
    const size_t n = frames.size();
    const size_t longs = W * H / 32;
    const size_t w32 = W / 32;
    const size_t rowbytes = W / 8;
    const uint8_t *movie = fl.find_component_data(component_type::movie)->data();

    if (n == 0)
        return {};

    //  Candidates: first frame of each grid cell, then the end of the flim as a sentinel
    const size_t grid = std::max<size_t>(1, interval_ticks / 16);
    std::vector<size_t> cand{0};
    for (size_t f = 1; f < n; f++)
        if (frames[f].tick / grid != frames[f - 1].tick / grid)
            cand.push_back(f);
    const size_t N = cand.size(); //  cand[N] would be n, the end
    cand.push_back(n);

    auto tick_of = [&](size_t i) { return i < N ? frames[cand[i]].tick : frames.back().tick + frames.back().ticks; };

    //  Furthest candidate a seek point can be followed by
    size_t window = 1;
    for (size_t i = 0, j = 0; i < N; i++)
    {
        j = std::max(j, i + 1);
        while (j + 1 <= N && tick_of(j + 1) - tick_of(i) <= interval_ticks)
            j++;
        window = std::max(window, j - i);
    }

    //  Number of candidates (sentinel included) at or before each frame
    std::vector<uint32_t> cand_le(n + 1);
    for (size_t f = 0, c = 0; f <= n; f++)
    {
        while (c < cand.size() && cand[c] <= f)
            c++;
        cand_le[f] = static_cast<uint32_t>(c);
    }

    //  needed[i * (window + 1) + d]: number of longs needed at candidate i if the next seek
    //  point is candidate i + d (d >= 1)
    std::vector<uint32_t> needed(N * (window + 1), 0);

    std::vector<uint32_t> next_write(rowbytes * H, static_cast<uint32_t>(n));
    std::vector<uint32_t> histogram(window + 2);
    size_t i = N;
    for (size_t f = n; f-- > 0;)
    {
        auto &fr = frames[f];
        for (auto &r : video_writes(movie + fr.video_offset, fr.video_size, W, H))
            std::fill(next_write.begin() + r.offset, next_write.begin() + r.offset + r.size, static_cast<uint32_t>(f));

        if (cand[i - 1] != f)
            continue;
        i--;

        std::fill(histogram.begin(), histogram.end(), 0);
        for (size_t l = 0; l < longs; l++)
        {
            size_t at = (l / w32) * rowbytes + (l % w32) * 4;
            uint32_t nw = std::max(std::max(next_write[at], next_write[at + 1]),
                                   std::max(next_write[at + 2], next_write[at + 3]));
            //  The long is needed if the next seek point is at or before nw: count them
            size_t k = cand_le[nw] - (i + 1);
            histogram[std::min(k, window + 1)]++;
        }
        uint32_t sum = 0;
        for (size_t d = window + 1; d >= 1; d--)
        {
            sum += histogram[d];
            if (d <= window)
                needed[i * (window + 1) + d] = sum;
        }
    }

    //  Shortest path from candidate 0 (the start, free) to the end
    constexpr size_t overhead = 20; //  Table entry, codec header, end of runs
    constexpr uint64_t infinity = std::numeric_limits<uint64_t>::max();
    std::vector<uint64_t> best(N + 1, infinity);
    std::vector<size_t> next(N + 1, N);
    best[N] = 0;
    for (size_t a = N; a-- > 0;)
        for (size_t d = 1; d <= window && a + d <= N; d++)
        {
            //  Too far: only allowed if there is no other choice
            if (d > 1 && tick_of(a + d) - tick_of(a) > interval_ticks)
                break;
            uint64_t cost = a == 0 ? 0 : needed[a * (window + 1) + d] * 4 + overhead;
            if (best[a + d] != infinity && best[a + d] + cost < best[a])
            {
                best[a] = best[a + d] + cost;
                next[a] = a + d;
            }
        }

    std::vector<size_t> result;
    for (size_t a = next[0]; a < N; a = next[a])
        result.push_back(cand[a]);
    return result;
}

std::vector<size_t> choose_seek_frames(const flim &fl, const std::vector<movie_frame> &frames, size_t interval_ticks,
                                       seek_placement placement)
{
    if (interval_ticks == 0)
        throw config_error("Seek interval must not be zero", "seek interval");
    if (placement == seek_placement::regular)
        return regular_seek_frames(frames, interval_ticks);
    return smallest_seek_frames(fl, frames, interval_ticks);
}

//  --- Seek points ---

std::vector<uint8_t> encode_longs(const bitmap &screen, const std::vector<bool> &needed)
{
    const size_t W = screen.W();
    const size_t H = screen.H();
    const size_t w32 = W / 32;
    const size_t rowbytes = W / 8;
    const auto &bytes = screen.bytes();

    std::vector<uint8_t> out{0x00, 0x00, 0x00, 0x02};
    auto o = std::back_inserter(out);

    //  Runs go down a column, and stop at its bottom
    for (size_t x = 0; x < w32; x++)
        for (size_t y = 0; y < H;)
        {
            if (!needed[y * w32 + x])
            {
                y++;
                continue;
            }
            size_t start = y;
            while (y < H && needed[y * w32 + x] && y - start < 65536)
                y++;
            size_t count = y - start;
            size_t t_offset = start * w32 + x + 1;
            if (t_offset > 0xffff)
                throw flim_error("Screen too large for z32 seek points");
            uint16_t stored = ((t_offset & 0x3fff) << 2) | ((t_offset >> 14) & 0x3);
            write4(o, ((count - 1) << 16) | stored);
            for (size_t r = start; r < y; r++)
            {
                const uint8_t *v = bytes.data() + r * rowbytes + x * 4;
                out.insert(out.end(), v, v + 4);
            }
        }

    write4(o, 0);
    return out;
}

std::vector<seek_point> make_seek_points(const flim &fl, const std::vector<movie_frame> &frames,
                                         const std::vector<size_t> &seek_frames)
{
    auto [W, H] = flim_size(fl);
    const size_t w32 = W / 32;
    const size_t rowbytes = W / 8;
    const uint8_t *movie = fl.find_component_data(component_type::movie)->data();

    for (size_t i = 0; i < seek_frames.size(); i++)
        if (seek_frames[i] == 0 || seek_frames[i] >= frames.size() || (i && seek_frames[i] <= seek_frames[i - 1]))
            throw flim_error("Seek points must be sorted, after frame 0 and before the end");

    std::vector<seek_point> points;
    bitmap screen = start_screen(fl);
    bitmap snapshot = screen;
    std::vector<uint8_t> written(rowbytes * H, 0);
    std::vector<bool> needed(W * H / 32);
    bool open = false;
    size_t next = 0;

    auto close = [&]()
    {
        for (size_t l = 0; l < needed.size(); l++)
        {
            size_t at = (l / w32) * rowbytes + (l % w32) * 4;
            needed[l] = !(written[at] && written[at + 1] && written[at + 2] && written[at + 3]);
        }
        points.back().video = encode_longs(snapshot, needed);
    };

    for (size_t f = 0; f < frames.size(); f++)
    {
        if (next < seek_frames.size() && seek_frames[next] == f)
        {
            if (open)
                close();
            points.push_back({f, frames[f].tick, {}});
            snapshot = screen;
            std::fill(written.begin(), written.end(), 0);
            open = true;
            next++;
        }

        if (open)
            for (auto &r : video_writes(movie + frames[f].video_offset, frames[f].video_size, W, H))
                std::fill(written.begin() + r.offset, written.begin() + r.offset + r.size, 1);
        draw_frame(screen, fl, frames[f]);
    }
    if (open)
        close();

    return points;
}

std::vector<uint8_t> pack_bits(const std::vector<uint8_t> &data)
{
    std::vector<uint8_t> out;
    size_t i = 0;
    const size_t n = data.size();
    while (i < n)
    {
        //  A run of at least 3 identical bytes is worth a repeat
        size_t run = 1;
        while (i + run < n && run < 128 && data[i + run] == data[i])
            run++;
        if (run >= 3)
        {
            out.push_back(static_cast<uint8_t>(1 - static_cast<int>(run)));
            out.push_back(data[i]);
            i += run;
            continue;
        }
        //  Literals, up to the next run of 3
        size_t start = i;
        while (i < n && i - start < 128)
        {
            if (i + 2 < n && data[i] == data[i + 1] && data[i] == data[i + 2])
                break;
            i++;
        }
        out.push_back(static_cast<uint8_t>(i - start - 1));
        out.insert(out.end(), data.begin() + start, data.begin() + i);
    }
    return out;
}

std::vector<uint8_t> unpack_bits(const uint8_t *data, size_t size, size_t unpacked_size)
{
    std::vector<uint8_t> out;
    out.reserve(unpacked_size);
    const uint8_t *p = data;
    const uint8_t *end = data + size;
    while (p < end && out.size() < unpacked_size)
    {
        int8_t header = static_cast<int8_t>(*p++);
        if (header >= 0)
        {
            size_t count = header + 1;
            if (p + count > end)
                throw flim_error("PackBits literal past the end");
            out.insert(out.end(), p, p + count);
            p += count;
        }
        else if (header != -128)
        {
            if (p >= end)
                throw flim_error("PackBits repeat past the end");
            out.insert(out.end(), 1 - header, *p++);
        }
    }
    if (out.size() != unpacked_size)
        throw flim_error("PackBits data has the wrong size");
    return out;
}

std::vector<uint8_t> serialize_seek_points(const std::vector<seek_point> &points)
{
    std::vector<std::vector<uint8_t>> packed;
    for (auto &p : points)
    {
        packed.push_back(pack_bits(p.video));
        if (packed.back().size() & 1)
            packed.back().push_back(0x80); //  A no-op, so the next seek point is at an even offset
    }

    std::vector<uint8_t> out;
    auto o = std::back_inserter(out);
    write2(o, 0); //  format: packed z32
    write2(o, 0); //  reserved
    write4(o, points.size());
    for (size_t i = 0; i < points.size(); i++)
    {
        write4(o, points[i].frame);
        write4(o, points[i].tick);
        write4(o, packed[i].size());
        write4(o, points[i].video.size());
    }
    for (auto &p : packed)
        out.insert(out.end(), p.begin(), p.end());
    return out;
}

std::vector<seek_point> deserialize_seek_points(const std::vector<uint8_t> &data)
{
    if (data.size() < 8)
        throw flim_error("Seek component too small");
    const uint8_t *p = data.data();
    uint16_t format = read2(p);
    read2(p);
    size_t count = read4(p);
    if (format != 0)
        throw flim_error(std::format("Unknown seek point format {}", format));
    if (8 + count * 16 > data.size())
        throw flim_error("Seek component too small for its table");

    std::vector<seek_point> points(count);
    size_t offset = 8 + count * 16;
    for (auto &point : points)
    {
        point.frame = read4(p);
        point.tick = read4(p);
        size_t size = read4(p);
        size_t unpacked_size = read4(p);
        if (offset + size > data.size())
            throw flim_error("Seek point outside the seek component");
        point.video = unpack_bits(data.data() + offset, size, unpacked_size);
        offset += size;
    }
    return points;
}

int seek_point_for(const std::vector<seek_point> &points, size_t n)
{
    int result = -1;
    for (size_t j = 0; j + 1 < points.size() && points[j + 1].frame <= n; j++)
        result = static_cast<int>(j);
    return result;
}

void seek_to(const flim &fl, const std::vector<movie_frame> &frames, const std::vector<seek_point> &points, size_t n,
             bitmap &screen, size_t *replayed)
{
    int j = seek_point_for(points, n);
    size_t from = 0;
    if (j < 0)
        screen = start_screen(fl);
    else
    {
        from = points[j].frame;
        apply_delta(screen, points[j].video);
    }

    for (size_t f = from; f < n; f++)
        draw_frame(screen, fl, frames[f]);
    if (replayed)
        *replayed = n - from;
}

} // namespace macflim
