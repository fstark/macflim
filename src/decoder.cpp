#include "decoder.hpp"

#include <algorithm>

namespace macflim
{

void apply_delta(bitmap &screen, uint8_t codec_signature, const uint8_t *data, size_t size)
{
    if (codec_signature == 0x03)
    {
        screen.invert();
        return;
    }
    auto bytes = screen.bytes().begin();
    for_each_write(codec_signature, data, size, screen.W(), screen.H(),
                   [bytes](size_t at, const uint8_t *v, size_t n) { std::copy(v, v + n, bytes + at); });
}

void apply_delta(bitmap &screen, const uint8_t *video, size_t size)
{
    if (size == 0)
        return;
    if (size < 4)
        throw flim_error("Video data too short for its codec header");
    apply_delta(screen, video[3], video + 4, size - 4);
}

void apply_delta(bitmap &screen, const std::vector<uint8_t> &video)
{
    apply_delta(screen, video.data(), video.size());
}

} // namespace macflim
