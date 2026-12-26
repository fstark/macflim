#include "protocol.hpp"

#include "../imgcompress.hpp"

#include <algorithm>
#include <cassert>

namespace macflim
{

// --- Big-endian write helpers (append to vector) ---

namespace
{

void push_u32(std::vector<uint8_t> &buf, uint32_t v)
{
    buf.push_back(static_cast<uint8_t>(v >> 24));
    buf.push_back(static_cast<uint8_t>(v >> 16));
    buf.push_back(static_cast<uint8_t>(v >> 8));
    buf.push_back(static_cast<uint8_t>(v));
}

void push_u16(std::vector<uint8_t> &buf, uint16_t v)
{
    buf.push_back(static_cast<uint8_t>(v >> 8));
    buf.push_back(static_cast<uint8_t>(v));
}

/// Serialize the common hello/hello_ack body (everything after magic).
template <typename T> void push_hello_body(std::vector<uint8_t> &buf, const T &p)
{
    push_u16(buf, p.version);
    push_u16(buf, p.width);
    push_u16(buf, p.height);
    push_u16(buf, p.byterate);
    buf.push_back(p.dither);
    buf.push_back(p.num_codecs);
    buf.insert(buf.end(), p.codecs.begin(), p.codecs.end());
    push_u16(buf, p.delay);
    push_u16(buf, p.session);
}

/// Parse the common hello/hello_ack body from wire data at offset 4 (after magic).
/// Returns false for another version of the protocol, or too many codecs.
template <typename T> bool parse_hello_body(T &out, const uint8_t *data)
{
    const uint8_t *p = data + 4; // skip magic
    out.version = read2(p);
    out.width = read2(p);
    out.height = read2(p);
    out.byterate = read2(p);
    out.dither = *p++;
    out.num_codecs = *p++;
    std::copy_n(p, MAX_CODECS, out.codecs.begin());
    p += MAX_CODECS;
    out.delay = read2(p);
    out.session = read2(p);
    return out.version == PROTOCOL_VERSION && out.num_codecs <= MAX_CODECS;
}

} // namespace

// --- Serialization ---

std::vector<uint8_t> serialize(const hello_packet &p)
{
    std::vector<uint8_t> buf;
    buf.reserve(HELLO_SIZE);
    push_u32(buf, MAGIC_HELLO);
    push_hello_body(buf, p);
    return buf;
}

std::vector<uint8_t> serialize(const hello_ack_packet &p)
{
    std::vector<uint8_t> buf;
    buf.reserve(HELLO_ACK_SIZE);
    push_u32(buf, MAGIC_HELLO_ACK);
    push_hello_body(buf, p);
    return buf;
}

std::vector<uint8_t> serialize(const data_header &hdr, std::span<const uint8_t> samples, std::span<const uint8_t> video)
{
    const size_t sound_ticks = samples.size() / TICK_SAMPLES;
    assert(samples.size() % TICK_SAMPLES == 0 && sound_ticks + hdr.sound_lead <= MAX_SOUND_TICKS);
    std::vector<uint8_t> buf;
    buf.reserve(DATA_HEADER_SIZE + sound_ticks * SOUND_BLOCK_SIZE + video.size());
    push_u32(buf, MAGIC_DATA);
    push_u16(buf, hdr.session);
    buf.push_back(static_cast<uint8_t>(sound_ticks));
    buf.push_back(hdr.sound_lead);
    push_u32(buf, hdr.seq);
    push_u32(buf, hdr.tick);
    for (size_t i = 0; i < sound_ticks; ++i)
    {
        const auto tick = samples.subspan(i * TICK_SAMPLES, TICK_SAMPLES);
        push_u16(buf, 0);       // ffMode
        push_u32(buf, 0x10000); // rate: 1.0
        buf.insert(buf.end(), tick.begin(), tick.end());
    }
    buf.insert(buf.end(), video.begin(), video.end());
    return buf;
}

std::vector<uint8_t> serialize(const feedback_packet &p)
{
    std::vector<uint8_t> buf;
    buf.reserve(FEEDBACK_SIZE);
    push_u32(buf, MAGIC_FEEDBACK);
    push_u16(buf, p.session);
    push_u16(buf, p.room);
    push_u32(buf, p.tick);
    push_u32(buf, p.last_seq);
    buf.insert(buf.end(), p.history.begin(), p.history.end());
    return buf;
}

// --- Deserialization ---

std::optional<uint32_t> peek_magic(const uint8_t *data, size_t len)
{
    if (len < 4)
        return std::nullopt;
    const uint8_t *p = data;
    return read4(p);
}

std::optional<hello_packet> parse_hello(const uint8_t *data, size_t len)
{
    if (len < HELLO_SIZE)
        return std::nullopt;

    const uint8_t *p = data;
    if (read4(p) != MAGIC_HELLO)
        return std::nullopt;

    hello_packet pkt;
    if (!parse_hello_body(pkt, data))
        return std::nullopt;
    return pkt;
}

std::optional<hello_ack_packet> parse_hello_ack(const uint8_t *data, size_t len)
{
    if (len < HELLO_ACK_SIZE)
        return std::nullopt;

    const uint8_t *p = data;
    if (read4(p) != MAGIC_HELLO_ACK)
        return std::nullopt;

    hello_ack_packet pkt;
    if (!parse_hello_body(pkt, data))
        return std::nullopt;
    return pkt;
}

std::optional<data_view> parse_data(const uint8_t *data, size_t len)
{
    if (len < DATA_HEADER_SIZE)
        return std::nullopt;

    const uint8_t *p = data;
    if (read4(p) != MAGIC_DATA)
        return std::nullopt;

    data_view view;
    view.header.session = read2(p);
    const size_t sound_ticks = *p++;
    view.header.sound_lead = *p++;
    view.header.seq = read4(p);
    view.header.tick = read4(p);

    std::span<const uint8_t> rest(data + DATA_HEADER_SIZE, len - DATA_HEADER_SIZE);
    const size_t sound_size = sound_ticks * SOUND_BLOCK_SIZE;
    if (sound_ticks + view.header.sound_lead > MAX_SOUND_TICKS || rest.size() < sound_size)
        return std::nullopt;
    view.sound = rest.first(sound_size);
    view.video = rest.subspan(sound_size);
    return view;
}

std::optional<feedback_packet> parse_feedback(const uint8_t *data, size_t len)
{
    if (len < FEEDBACK_SIZE)
        return std::nullopt;

    const uint8_t *p = data;
    if (read4(p) != MAGIC_FEEDBACK)
        return std::nullopt;

    feedback_packet pkt;
    pkt.session = read2(p);
    pkt.room = read2(p);
    pkt.tick = read4(p);
    pkt.last_seq = read4(p);
    std::copy_n(p, HISTORY_BYTES, pkt.history.begin());
    return pkt;
}

} // namespace macflim
