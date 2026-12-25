#include "seek.hpp"

#include "errors.hpp"

#include <algorithm>
#include <format>
#include <limits>

namespace macflim
{

std::pair<size_t, size_t> flim_size(const flim &fl)
{
    auto *data = fl.find_component_data(component_type::info);
    if (!data)
        throw flim_error("flim has no info component");
    flim_info fi;
    fi.deserialize(data->data(), data->size());
    if (fi.width == 0 || fi.height == 0 || fi.width % 32)
        throw flim_error(std::format("Unsupported flim size {}x{}", fi.width, fi.height));
    return {fi.width, fi.height};
}

std::vector<movie_frame> index_movie(const flim &fl)
{
    auto *toc = fl.find_component_data(component_type::toc);
    auto *movie = fl.find_component_data(component_type::movie);
    if (!toc || !movie)
        throw flim_error("flim has no toc or no movie component");

    std::vector<movie_frame> frames;
    frames.reserve(toc->size() / 2);

    const uint8_t *tp = toc->data();
    size_t offset = 0;
    size_t tick = 0;
    for (size_t i = 0; i < toc->size() / 2; i++)
    {
        movie_frame f;
        f.offset = offset;
        f.size = read2(tp);
        if (f.offset + f.size > movie->size() || f.size < 6)
            throw flim_error(std::format("Frame {} is outside the movie", i));

        const uint8_t *p = movie->data() + f.offset;
        f.ticks = read2(p);
        size_t sound_size = read2(p);
        p += sound_size - 2;
        size_t video_field = read2(p);
        f.video_offset = p - movie->data();
        f.video_size = video_field >= 2 ? video_field - 2 : 0;
        if (f.video_offset + f.video_size > f.offset + f.size)
            throw flim_error(std::format("Video of frame {} is outside the frame", i));
        f.tick = tick;

        tick += f.ticks;
        offset += f.size;
        frames.push_back(f);
    }
    return frames;
}

//  Calls write(byte_offset, value_pointer, size) for each value the video data writes, and
//  returns false if it doesn't write values (null or invert). Values are big-endian in the data,
//  as on screen
template <typename F> static void for_each_write(const uint8_t *video, size_t size, size_t W, size_t H, F write)
{
    if (size < 4)
        return;

    const size_t rowbytes = W / 8;
    const size_t screen_size = rowbytes * H;
    const uint8_t *p = video + 4;
    const uint8_t *end = video + size;

    switch (video[3])
    {
    case 0x00: //  null
    case 0x03: //  invert
        return;

    case 0x01: //  z16: skip << 8 | count, written downward from a horizontal index
    {
        size_t current_pos = 0;
        while (p + 2 <= end)
        {
            uint16_t header = read2(p);
            if (header == 0)
                break;
            current_pos += header >> 8;
            size_t count = header & 0xff;
            size_t byte_offset = current_pos * 2;
            for (size_t i = 0; i < count && p + 2 <= end; i++, p += 2)
            {
                size_t at = byte_offset + i * rowbytes;
                if (at + 2 > screen_size)
                    throw flim_error("z16 run outside the screen");
                write(at, p, 2);
            }
        }
        return;
    }

    case 0x02: //  z32: (count-1) << 16 | encoded T-offset, written downward
    {
        while (p + 4 <= end)
        {
            uint32_t header = read4(p);
            if (header == 0)
                break;
            size_t count = (header >> 16) + 1;
            uint16_t stored = header & 0xffff;
            size_t t_offset = ((stored & 0x3) << 14) | (stored >> 2);
            size_t byte_offset = (t_offset - 1) * 4;
            //  The Mac goes straight down the column: a run can't go past the bottom
            if (byte_offset / rowbytes + count > H)
                throw flim_error("z32 run goes past the bottom of the screen");
            for (size_t i = 0; i < count && p + 4 <= end; i++, p += 4)
                write(byte_offset + i * rowbytes, p, 4);
        }
        return;
    }

    case 0x04: //  lines: a copy of bytes, row by row
    {
        if (size < 8)
            return;
        size_t byte_count = read2(p);
        size_t byte_offset = read2(p);
        if (byte_offset + byte_count > screen_size || p + byte_count > end)
            throw flim_error("lines outside the screen");
        if (byte_count)
            write(byte_offset, p, byte_count);
        return;
    }

    default:
        throw flim_error(std::format("Unknown codec 0x{:02x}", video[3]));
    }
}

void video_writes(const uint8_t *video, size_t size, size_t W, size_t H, std::vector<byte_range> &out)
{
    out.clear();
    for_each_write(video, size, W, H,
                   [&out](size_t at, const uint8_t *, size_t n)
                   {
                       //  Runs of z32 go down: merge only what is contiguous in memory (lines)
                       out.push_back({at, n});
                   });
}

replay_screen::replay_screen(const bitmap &image) : W_{image.W()}, H_{image.H()}, bytes_{image.raw_data()} {}

void replay_screen::apply(const uint8_t *video, size_t size)
{
    if (size >= 4 && video[3] == 0x03)
    {
        for (auto &b : bytes_)
            b ^= 0xff;
        return;
    }
    for_each_write(video, size, W_, H_,
                   [this](size_t at, const uint8_t *v, size_t n) { std::copy(v, v + n, bytes_.begin() + at); });
}

bitmap replay_screen::as_bitmap() const
{
    return bitmap{bytes_, W_, H_, false};
}

replay_screen start_screen(const flim &fl)
{
    auto [W, H] = flim_size(fl);
    replay_screen screen{W, H};

    auto *data = fl.find_component_data(component_type::initial);
    if (!data || data->size() < 6)
        return screen;
    const uint8_t *p = data->data();
    uint16_t type = read2(p);
    size_t w = read2(p);
    size_t h = read2(p);
    //  Same rules as the player: anything it can't draw is a black screen
    if ((type & initial_format_mask) != initial_format_raw || w != W || h != H || data->size() < 6 + W * H / 8)
        return screen;
    std::copy(p, p + W * H / 8, screen.bytes().begin());
    return screen;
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
    std::vector<byte_range> writes;
    size_t i = N;
    for (size_t f = n; f-- > 0;)
    {
        auto &fr = frames[f];
        video_writes(movie + fr.video_offset, fr.video_size, W, H, writes);
        for (auto &r : writes)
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

std::vector<uint8_t> encode_longs(const replay_screen &screen, const std::vector<bool> &needed)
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
    replay_screen screen = start_screen(fl);
    replay_screen snapshot{W, H};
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

        const uint8_t *video = movie + frames[f].video_offset;
        if (open)
            for_each_write(video, frames[f].video_size, W, H, [&written](size_t at, const uint8_t *, size_t n)
                           { std::fill(written.begin() + at, written.begin() + at + n, 1); });
        screen.apply(video, frames[f].video_size);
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
             replay_screen &screen, size_t *replayed)
{
    const uint8_t *movie = fl.find_component_data(component_type::movie)->data();

    int j = seek_point_for(points, n);
    size_t from = 0;
    if (j < 0)
        screen = start_screen(fl);
    else
    {
        from = points[j].frame;
        screen.apply(points[j].video.data(), points[j].video.size());
    }

    for (size_t f = from; f < n; f++)
        screen.apply(movie + frames[f].video_offset, frames[f].video_size);
    if (replayed)
        *replayed = n - from;
}

} // namespace macflim
