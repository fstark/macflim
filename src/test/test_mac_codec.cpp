#include "../doctest.h"

#include "../decoder.hpp"
#include "../encode_frame.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

//  The decoders of the Mac player (macsrc/Codec.c), compiled for this computer, must draw what the encoder expects.
//
//  The Makefile rewrites the types of Codec.c to those of THINK C (int is 16 bits, long is 32), and removes the 68000
//  assembly: the z32 decoders tested here are the C ones, not the ones used on a Mac. Expressions are still computed in
//  32 bits, so an overflow in the middle of one isn't seen: only those of variables are.

extern "C"
{
#include "Util.h"

#include "Codec.h"

    //  The offset table has room for 32 bits pointers
    void *MyNewPtr(int size)
    {
        return std::malloc(size * (sizeof(void *) / 4));
    }

    void MyDisposPtr(void *p)
    {
        std::free(p);
    }

    void BlockMove(const void *source, void *dest, int count)
    {
        if (count > 0)
            std::memmove(dest, source, count);
    }
}

using namespace macflim;

namespace
{

//  A Mac screen, with room around it to see what is written outside
class mac_screen
{
    static constexpr size_t MARGIN = 65536;
    static constexpr uint8_t UNTOUCHED = 0xA5;

    size_t rowbytes_;
    size_t top_left_; //  Of the flim, in memory_
    size_t flim_rowbytes_;
    size_t flim_H_;
    bool same_;
    std::vector<uint32_t> memory_; //  longs, for the alignment
    CodecControlBlock ccb_{};

    uint8_t *bytes()
    {
        return reinterpret_cast<uint8_t *>(memory_.data());
    }

  public:
    mac_screen(size_t W, size_t H, const bitmap &initial)
        : rowbytes_{W / 8}, flim_rowbytes_{initial.W() / 8}, flim_H_{initial.H()}, same_{W == initial.W()},
          memory_((2 * MARGIN + rowbytes_ * H) / 4)
    {
        std::memset(bytes(), UNTOUCHED, memory_.size() * 4);

        //  Centered, on a long
        top_left_ = MARGIN + (H - flim_H_) / 2 * rowbytes_ + (rowbytes_ - flim_rowbytes_) / 8 * 4;

        auto raw = initial.raw_data();
        for (size_t y = 0; y != flim_H_; y++)
            std::memcpy(bytes() + top_left_ + y * rowbytes_, raw.data() + y * flim_rowbytes_, flim_rowbytes_);

        ccb_.source_width = initial.W();
        ccb_.source_width8 = initial.W() / 8;
        ccb_.source_width32 = initial.W() / 32;
        ccb_.source_height = flim_H_;
        ccb_.output_width8 = rowbytes_;
        ccb_.output_width32 = rowbytes_ / 4;
        ccb_.baseAddr = bytes() + top_left_;
        REQUIRE(CreateOffsetTable(&ccb_.offsets32, ccb_.baseAddr, initial.W(), flim_H_, W));
        CodecInit();
    }

    mac_screen(const mac_screen &) = delete;
    mac_screen &operator=(const mac_screen &) = delete;

    ~mac_screen()
    {
        MyDisposPtr(ccb_.offsets32);
    }

    void draw(uint8_t codec, const std::vector<uint8_t> &payload)
    {
        std::vector<uint32_t> source((payload.size() + 3) / 4 + 1);
        std::copy(payload.begin(), payload.end(), reinterpret_cast<uint8_t *>(source.data()));
        headers_to_host(codec, source);
        CodecGetProc(static_cast<eCodec>(codec), same_, TRUE)(reinterpret_cast<char *>(source.data()), &ccb_);
    }

    //  The numbers in a flim are big endian. The pixels are only copied, so they stay as they are.
    static void headers_to_host(uint8_t codec, std::vector<uint32_t> &source)
    {
        auto number = [&](size_t byte, size_t size)
        {
            const uint8_t *p = reinterpret_cast<uint8_t *>(source.data()) + byte;
            uint32_t v = 0;
            for (size_t i = 0; i != size; i++)
                v = v << 8 | p[i];
            return v;
        };

        if (codec == kZ32)
            for (size_t i = 0; i < source.size();)
            {
                source[i] = number(i * 4, 4);
                if (!source[i])
                    break;
                i += (source[i] >> 16) + 2;
            }
        if (codec == kCopy)
        {
            uint16_t header[2] = {static_cast<uint16_t>(number(0, 2)), static_cast<uint16_t>(number(2, 2))};
            std::memcpy(source.data(), header, 4);
        }
    }

    size_t wrong_bytes(const bitmap &expected)
    {
        auto raw = expected.raw_data();
        size_t wrong = 0;
        for (size_t i = 0; i != raw.size(); i++)
            wrong += bytes()[top_left_ + i / flim_rowbytes_ * rowbytes_ + i % flim_rowbytes_] != raw[i];
        return wrong;
    }

    size_t bytes_written_outside()
    {
        size_t count = 0;
        for (size_t i = 0; i != memory_.size() * 4; i++)
        {
            bool inside =
                i >= top_left_ && (i - top_left_) / rowbytes_ < flim_H_ && (i - top_left_) % rowbytes_ < flim_rowbytes_;
            count += !inside && bytes()[i] != UNTOUCHED;
        }
        return count;
    }
};

struct geometry
{
    size_t flim_W, flim_H, screen_W, screen_H;
};

//  Full width ("same" decoders), then narrower than the screen ("all" decoders)
const std::vector<geometry> geometries = {{512, 342, 512, 342}, {640, 480, 640, 480}, {640, 870, 640, 870},
                                          {512, 342, 640, 480}, {512, 342, 640, 870}, {640, 480, 1152, 870}};

bitmap random_bitmap(size_t W, size_t H, int seed)
{
    bitmap b(W, H);
    b.randomize(seed);
    return b;
}

void check_same_picture(const geometry &g, uint8_t codec, const bitmap &initial, const std::vector<uint8_t> &payload)
{
    auto expected = initial;
    apply_delta(expected, codec, payload.data(), payload.size());

    mac_screen mac{g.screen_W, g.screen_H, initial};
    mac.draw(codec, payload);

    CAPTURE(g.flim_W);
    CAPTURE(g.flim_H);
    CAPTURE(g.screen_W);
    CAPTURE(int(codec));
    CHECK(mac.wrong_bytes(expected) == 0);
    CHECK(mac.bytes_written_outside() == 0);
}

std::vector<uint8_t> lines_payload(size_t count, size_t offset)
{
    std::vector<uint8_t> res = {uint8_t(count >> 8), uint8_t(count), uint8_t(offset >> 8), uint8_t(offset)};
    for (size_t i = 0; i != count; i++)
        res.push_back(uint8_t(i * 31 + i / 256));
    return res;
}

} // namespace

TEST_CASE("mac decoder: invert")
{
    for (const auto &g : geometries)
        check_same_picture(g, kInvert, random_bitmap(g.flim_W, g.flim_H, 1), {});
}

TEST_CASE("mac decoder: z32")
{
    for (const auto &g : geometries)
        for (size_t budget : {200, 6000, 60000})
        {
            auto initial = random_bitmap(g.flim_W, g.flim_H, 1);
            auto screen = initial;
            //  The result refers to the codecs: they must outlive it
            const std::vector<codec_spec> codecs = {make_codec("z32", g.flim_W, g.flim_H)};
            auto result = encode_frame(screen, random_bitmap(g.flim_W, g.flim_H, 2), codecs, budget);
            auto data = result.get_video_encoded_data();
            check_same_picture(g, kZ32, initial, {data.begin() + 4, data.end()});
        }
}

TEST_CASE("mac decoder: lines, everywhere on the screen")
{
    for (const auto &g : geometries)
    {
        size_t rowbytes = g.flim_W / 8;
        size_t last = std::min(g.flim_H - 10, 65535 / rowbytes); //  The offset has 16 bits
        for (size_t y : {size_t{0}, size_t{1}, last / 2, last - 1, last})
            check_same_picture(g, kCopy, random_bitmap(g.flim_W, g.flim_H, 1),
                               lines_payload(10 * rowbytes, y * rowbytes));
    }
}

TEST_CASE("mac decoder: lines, whole screen")
{
    for (const auto &g : geometries)
    {
        size_t rowbytes = g.flim_W / 8;
        size_t lines = std::min(g.flim_H, 65535 / rowbytes);
        check_same_picture(g, kCopy, random_bitmap(g.flim_W, g.flim_H, 1), lines_payload(lines * rowbytes, 0));
    }
}
