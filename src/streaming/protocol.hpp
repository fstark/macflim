#pragma once

/// Streaming protocol wire format definitions and serialization.
///
/// Designed for a 68000 Mac client: big-endian throughout (native on 68K),
/// all multi-byte fields at even offsets (68K faults on unaligned word/long),
/// fixed-size packets where possible, and minimal branching in the hot path.
///
/// Every packet from the server fits in one Ethernet packet: the network never splits it.
/// See docs/STREAMING-SOUND.md for the reasons behind this format.
///
/// Wire layout (offsets in bytes):
///
///   LIST (client → server) — 8 bytes: which flims do you have?
///     0: magic    "FLML"  (uint32)
///     4: version          (uint16)
///     6: first            (uint16, 0 for the first page, then how many we know)
///
///   CATALOGUE (server → client) — 12-byte header + 48 bytes per flim, 30 at most:
///     0: magic    "FLMC"  (uint32)
///     4: version          (uint16)
///     6: total            (uint16, how many flims the server has)
///     8: first            (uint16, as asked)
///    10: count            (uint16, in this packet)
///    12: for each flim:
///         0: id           (uint32, never 0 or 0xFFFFFFFF)
///         4: ticks        (uint32, how long it is)
///         8: width        (uint16)
///        10: height       (uint16)
///        12: title        (length + 35 characters, a string for the Toolbox)
///
///   POSTER (client → server) — 12 bytes: what does this flim look like?
///     0: magic    "FLMP"  (uint32)
///     4: version          (uint16)
///     6: 0                (uint16)
///     8: flim             (uint32, id of the flim)
///
///   IMAGE (server → client) — 12-byte header + 1376 bytes:
///     0: magic    "FLMI"  (uint32)
///     4: version          (uint16)
///     6: 0                (uint16)
///     8: flim             (uint32, as asked)
///    12: poster           (128x86, 1 is black. Nothing if the flim has no poster, or doesn't exist)
///
///   HELLO (client → server) — 30 bytes, fixed:
///     0: magic    "FLMS"  (uint32)
///     4: version          (uint16)
///     6: width            (uint16)
///     8: height           (uint16)
///    10: byterate         (uint16, video bytes per tick)
///    12: dither           (uint8)
///    13: num_codecs       (uint8, max 8)
///    14: codecs[8]        (uint8 × 8, zero-padded)
///    22: delay            (uint16, ticks that the client keeps in reserve)
///    24: session          (uint16, chosen by the client: another one each time it wants to play)
///    26: flim             (uint32, id of the flim, 0 for the first one, or 0xFFFFFFFF for television)
///
///   HELLO_ACK (server → client) — same layout, magic "FLMA", with the number of the session
///
///   DATA (server → client) — 16-byte header + sound + video, 1472 bytes at most:
///     0: magic    "FLMD"  (uint32)
///     4: session          (uint16)
///     6: sound_ticks      (uint8, 0 to 3: how many ticks of sound)
///     7: sound_lead       (uint8, the first one is for tick + sound_lead)
///     8: seq              (uint32, from 1)
///    12: tick             (uint32, from 1: when to play it)
///    16: sound            (for each tick: 6 bytes of header for the sound driver + 370 samples)
///     …: video            (codec header + data, straight to the decoder)
///     With neither sound nor video, it is the end of the flim.
///     A packet that has room takes the sound of the next ticks. So a tick may have no packet: the
///     client knows that it isn't missing when it has a later one. There is one every 3 ticks at least.
///
///   FEEDBACK (client → server) — 48 bytes, fixed:
///     0: magic    "FLMR"  (uint32)
///     4: session          (uint16)
///     6: room             (uint16, how many packets after last_seq the client can hold)
///     8: tick             (uint32, being played. 0 before the start, 0xFFFFFFFF if the user stopped)
///    12: last_seq         (uint32, highest packet received)
///    16: history[32]      (256 bits, bit 0 of byte 0 = last_seq, bit 1 = last_seq - 1...)
///
/// A packet that arrives after its tick started is ignored, and never reported as received.
/// So the server knows what is on the screen of the client.

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace macflim
{

// --- Magic values (big-endian uint32 — one CMP.L on 68K) ---

constexpr uint32_t MAGIC_HELLO = 0x464C4D53;     // "FLMS"
constexpr uint32_t MAGIC_HELLO_ACK = 0x464C4D41; // "FLMA"
constexpr uint32_t MAGIC_DATA = 0x464C4D44;      // "FLMD"
constexpr uint32_t MAGIC_FEEDBACK = 0x464C4D52;  // "FLMR"
constexpr uint32_t MAGIC_LIST = 0x464C4D4C;      // "FLML"
constexpr uint32_t MAGIC_CATALOGUE = 0x464C4D43; // "FLMC"
constexpr uint32_t MAGIC_POSTER = 0x464C4D50;    // "FLMP"
constexpr uint32_t MAGIC_IMAGE = 0x464C4D49;     // "FLMI"

constexpr uint16_t PROTOCOL_VERSION = 4;

constexpr size_t MAX_CODECS = 8;
constexpr size_t HISTORY_BYTES = 32; // 256 bits of packet history
constexpr size_t HISTORY_BITS = HISTORY_BYTES * 8;

// --- Fixed packet sizes ---

constexpr size_t HELLO_SIZE = 30;
constexpr size_t HELLO_ACK_SIZE = 30;
constexpr size_t DATA_HEADER_SIZE = 16;
constexpr size_t FEEDBACK_SIZE = 48;
constexpr size_t LIST_SIZE = 8;
constexpr size_t CATALOGUE_HEADER_SIZE = 12;
constexpr size_t FLIM_ENTRY_SIZE = 48;
constexpr size_t POSTER_REQUEST_SIZE = 12;
constexpr size_t IMAGE_HEADER_SIZE = 12;
constexpr size_t POSTER_SIZE = 128 / 8 * 86; // As in the flims

/// Largest UDP payload that Ethernet carries in one packet
constexpr size_t MAX_PACKET_SIZE = 1472;

constexpr size_t TICK_SAMPLES = 370;    // Sound for one tick
constexpr size_t SOUND_HEADER_SIZE = 6; // What the sound driver of the Mac wants before the samples
constexpr size_t SOUND_BLOCK_SIZE = SOUND_HEADER_SIZE + TICK_SAMPLES;

/// The sound of a packet is for its tick and the next ones, this many in all
constexpr size_t MAX_SOUND_TICKS = 3;

constexpr size_t MAX_VIDEO_SIZE = MAX_PACKET_SIZE - DATA_HEADER_SIZE;

constexpr size_t MAX_TITLE = 35;
constexpr size_t MAX_FLIMS_PER_PACKET = (MAX_PACKET_SIZE - CATALOGUE_HEADER_SIZE) / FLIM_ENTRY_SIZE;

/// Instead of the id of a flim, in a HELLO: all of them, one after the other
constexpr uint32_t TELEVISION = 0xFFFFFFFF;

/// Tick of the last feedback, when the user doesn't want to see the rest
constexpr uint32_t STOPPED = 0xFFFFFFFF;

// --- Packet structs (native types, serialized to big-endian on wire) ---

/// Session setup request (client → server).
struct hello_packet
{
    uint16_t version = PROTOCOL_VERSION;
    uint16_t width = 0;
    uint16_t height = 0;
    uint16_t byterate = 0;
    uint8_t dither = 0;
    uint8_t num_codecs = 0;
    std::array<uint8_t, MAX_CODECS> codecs = {};
    uint16_t delay = 0;
    uint16_t session = 0;
    uint32_t flim = 0;
};

/// Session setup response (server → client). Same layout as hello, different magic.
struct hello_ack_packet
{
    uint16_t version = PROTOCOL_VERSION;
    uint16_t width = 0;
    uint16_t height = 0;
    uint16_t byterate = 0;
    uint8_t dither = 0;
    uint8_t num_codecs = 0;
    std::array<uint8_t, MAX_CODECS> codecs = {};
    uint16_t delay = 0;
    uint16_t session = 0;
    uint32_t flim = 0;
};

/// Which flims does the server have? (client → server)
struct list_packet
{
    uint16_t version = PROTOCOL_VERSION;
    uint16_t first = 0;
};

/// What the client knows about a flim before it plays
struct flim_entry
{
    uint32_t id = 0;
    uint32_t ticks = 0;
    uint16_t width = 0;
    uint16_t height = 0;
    std::string title; // MAX_TITLE characters at most, in the encoding of the Mac
};

/// Some of the flims of the server (server → client)
struct catalogue_packet
{
    uint16_t version = PROTOCOL_VERSION;
    uint16_t total = 0;
    uint16_t first = 0;
    std::vector<flim_entry> flims; // MAX_FLIMS_PER_PACKET at most
};

/// What does a flim look like? (client → server)
struct poster_packet
{
    uint16_t version = PROTOCOL_VERSION;
    uint32_t flim = 0;
};

/// The poster of a flim (server → client)
struct image_packet
{
    uint16_t version = PROTOCOL_VERSION;
    uint32_t flim = 0;
    std::vector<uint8_t> poster; // POSTER_SIZE bytes, or none
};

/// Header of a data packet (server → client). Sound and video follow.
struct data_header
{
    uint16_t session = 0;
    uint32_t seq = 0;
    uint32_t tick = 0;
    uint8_t sound_lead = 0; // The sound starts that many ticks after `tick`
};

/// Client feedback (client → server).
struct feedback_packet
{
    uint16_t session = 0;
    uint16_t room = 0;
    uint32_t tick = 0;
    uint32_t last_seq = 0;
    std::array<uint8_t, HISTORY_BYTES> history = {};

    /// True if this feedback says that the packet was received
    [[nodiscard]] bool received(uint32_t seq) const
    {
        const uint32_t age = last_seq - seq;
        return seq <= last_seq && age < HISTORY_BITS && ((history[age / 8] >> (age % 8)) & 1);
    }
};

// --- Serialization (native structs → big-endian wire bytes) ---

[[nodiscard]] std::vector<uint8_t> serialize(const hello_packet &p);
[[nodiscard]] std::vector<uint8_t> serialize(const hello_ack_packet &p);
/// samples: TICK_SAMPLES for each tick, MAX_SOUND_TICKS ticks at most, or none
[[nodiscard]] std::vector<uint8_t> serialize(const data_header &hdr, std::span<const uint8_t> samples,
                                             std::span<const uint8_t> video);
[[nodiscard]] std::vector<uint8_t> serialize(const feedback_packet &p);
[[nodiscard]] std::vector<uint8_t> serialize(const list_packet &p);
[[nodiscard]] std::vector<uint8_t> serialize(const catalogue_packet &p);
[[nodiscard]] std::vector<uint8_t> serialize(const poster_packet &p);
[[nodiscard]] std::vector<uint8_t> serialize(const image_packet &p);

// --- Deserialization (big-endian wire bytes → native structs) ---
// All return nullopt on truncated data, wrong magic, or values that make no sense.

[[nodiscard]] std::optional<hello_packet> parse_hello(const uint8_t *data, size_t len);
[[nodiscard]] std::optional<hello_ack_packet> parse_hello_ack(const uint8_t *data, size_t len);

/// Parsed data packet: header fields + views into the original buffer (zero-copy).
struct data_view
{
    data_header header;
    std::span<const uint8_t> sound; // SOUND_BLOCK_SIZE per tick
    std::span<const uint8_t> video;

    [[nodiscard]] bool is_end() const
    {
        return sound.empty() && video.empty();
    }
    [[nodiscard]] size_t sound_ticks() const
    {
        return sound.size() / SOUND_BLOCK_SIZE;
    }
    /// The samples to play at this tick. Empty if they aren't in this packet
    [[nodiscard]] std::span<const uint8_t> samples_at(uint32_t tick) const
    {
        const uint32_t i = tick - header.tick - header.sound_lead;
        return i < sound_ticks() ? sound.subspan(i * SOUND_BLOCK_SIZE + SOUND_HEADER_SIZE, TICK_SAMPLES)
                                 : std::span<const uint8_t>{};
    }
};

[[nodiscard]] std::optional<data_view> parse_data(const uint8_t *data, size_t len);
[[nodiscard]] std::optional<feedback_packet> parse_feedback(const uint8_t *data, size_t len);
[[nodiscard]] std::optional<list_packet> parse_list(const uint8_t *data, size_t len);
[[nodiscard]] std::optional<catalogue_packet> parse_catalogue(const uint8_t *data, size_t len);
[[nodiscard]] std::optional<poster_packet> parse_poster(const uint8_t *data, size_t len);
[[nodiscard]] std::optional<image_packet> parse_image(const uint8_t *data, size_t len);

/// Identify a packet's type from its magic bytes without fully parsing it.
/// Returns the magic value, or nullopt if fewer than 4 bytes.
[[nodiscard]] std::optional<uint32_t> peek_magic(const uint8_t *data, size_t len);

} // namespace macflim
