#pragma once

//  Draws the video data of a frame on a screen, as the Mac player does.
//
//  Video data starts with a 4-byte codec header (0x00 0x00 0x00 <signature>). Values are big-endian in
//  the data, as on screen. Damaged data throws a flim_error.

#include "bitmap.hpp"
#include "errors.hpp"
#include "imgcompress.hpp"

#include <cstddef>
#include <cstdint>
#include <format>
#include <vector>

namespace macflim
{

/// Calls write(byte_offset, value_pointer, size) for each value the data of a codec writes on a W x H
/// screen, row by row. null and invert write nothing: an inversion keeps the information on screen
template <typename F>
void for_each_write(uint8_t codec_signature, const uint8_t *data, size_t size, size_t W, size_t H, F write)
{
    const size_t rowbytes = W / 8;
    const size_t screen_size = rowbytes * H;
    const uint8_t *p = data;
    const uint8_t *end = data + size;

    switch (codec_signature)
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
            //  The low 14 bits of the T-offset are in bits 15:2, its high 2 bits in bits 1:0
            uint16_t stored = header & 0xffff;
            size_t t_offset = ((stored & 0x3) << 14) | (stored >> 2);
            size_t byte_offset = (t_offset - 1) * 4;
            //  The Mac goes straight down the column: a run can't go past the bottom
            if (t_offset == 0 || byte_offset / rowbytes + count > H)
                throw flim_error("z32 run outside the screen");
            for (size_t i = 0; i < count && p + 4 <= end; i++, p += 4)
                write(byte_offset + i * rowbytes, p, 4);
        }
        return;
    }

    case 0x04: //  lines: a copy of bytes, row by row
    {
        if (size < 4)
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
        throw flim_error(std::format("Unknown codec 0x{:02x}", codec_signature));
    }
}

/// Draws the data of a codec, without its header
void apply_delta(bitmap &screen, uint8_t codec_signature, const uint8_t *data, size_t size);

/// Draws video data, with its codec header. Empty data draws nothing
void apply_delta(bitmap &screen, const uint8_t *video, size_t size);
void apply_delta(bitmap &screen, const std::vector<uint8_t> &video);

} // namespace macflim
