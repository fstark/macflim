#include "../doctest.h"

#include "../streaming/protocol.hpp"

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

namespace macflim
{

// ---------------------------------------------------------------------------
// Round-trip: serialize → parse → compare
// ---------------------------------------------------------------------------

TEST_CASE("protocol: hello round-trip")
{
    hello_packet orig;
    orig.width = 512;
    orig.height = 342;
    orig.byterate = 6000;
    orig.dither = 2;
    orig.num_codecs = 3;
    orig.codecs = {0x02, 0x03, 0x00, 0, 0, 0, 0, 0};
    orig.delay = 30;
    orig.session = 7;
    orig.flim = 0x12345678;

    auto wire = serialize(orig);
    CHECK(wire.size() == HELLO_SIZE);

    auto parsed = parse_hello(wire.data(), wire.size());
    REQUIRE(parsed.has_value());
    CHECK(parsed->version == orig.version);
    CHECK(parsed->width == orig.width);
    CHECK(parsed->height == orig.height);
    CHECK(parsed->byterate == orig.byterate);
    CHECK(parsed->dither == orig.dither);
    CHECK(parsed->num_codecs == orig.num_codecs);
    CHECK(parsed->codecs == orig.codecs);
    CHECK(parsed->delay == orig.delay);
    CHECK(parsed->session == orig.session);
    CHECK(parsed->flim == orig.flim);
}

TEST_CASE("protocol: hello_ack round-trip")
{
    hello_ack_packet orig;
    orig.width = 512;
    orig.height = 342;
    orig.byterate = 3000;
    orig.dither = 1;
    orig.num_codecs = 2;
    orig.codecs = {0x01, 0x02, 0, 0, 0, 0, 0, 0};
    orig.delay = 45;
    orig.session = 0xBEEF;
    orig.flim = 0x9ABCDEF0;

    auto wire = serialize(orig);
    CHECK(wire.size() == HELLO_ACK_SIZE);

    auto parsed = parse_hello_ack(wire.data(), wire.size());
    REQUIRE(parsed.has_value());
    CHECK(parsed->version == orig.version);
    CHECK(parsed->width == orig.width);
    CHECK(parsed->height == orig.height);
    CHECK(parsed->byterate == orig.byterate);
    CHECK(parsed->dither == orig.dither);
    CHECK(parsed->num_codecs == orig.num_codecs);
    CHECK(parsed->codecs == orig.codecs);
    CHECK(parsed->delay == orig.delay);
    CHECK(parsed->session == orig.session);
    CHECK(parsed->flim == orig.flim);
}

TEST_CASE("protocol: data round-trip, with and without sound")
{
    const std::vector<uint8_t> video = {0x00, 0x00, 0x00, 0x02, 0xDE, 0xAD, 0xBE, 0xEF};
    std::vector<uint8_t> samples(TICK_SAMPLES);
    for (size_t i = 0; i < samples.size(); ++i)
        samples[i] = static_cast<uint8_t>(i);

    for (bool sound : {false, true})
        for (bool picture : {false, true})
        {
            auto wire = serialize({.session = 7, .seq = 42, .tick = 1000},
                                  sound ? std::span<const uint8_t>(samples) : std::span<const uint8_t>(),
                                  picture ? std::span<const uint8_t>(video) : std::span<const uint8_t>());
            CHECK(wire.size() == DATA_HEADER_SIZE + (sound ? 376 : 0) + (picture ? video.size() : 0));

            auto parsed = parse_data(wire.data(), wire.size());
            REQUIRE(parsed.has_value());
            CHECK(parsed->header.session == 7);
            CHECK(parsed->header.seq == 42);
            CHECK(parsed->header.tick == 1000);
            CHECK(parsed->sound_ticks() == (sound ? 1 : 0));
            CHECK(
                std::ranges::equal(parsed->samples_at(parsed->header.tick), sound ? samples : std::vector<uint8_t>()));
            CHECK(std::ranges::equal(parsed->video, picture ? video : std::vector<uint8_t>()));
            CHECK(parsed->is_end() == (!sound && !picture));
        }
}

TEST_CASE("protocol: data round-trip, with the sound of several ticks")
{
    std::vector<uint8_t> samples(2 * TICK_SAMPLES, 1);
    std::fill(samples.begin() + TICK_SAMPLES, samples.end(), uint8_t{2});
    const std::vector<uint8_t> video = {0xAA, 0xBB};
    const auto wire = serialize({.session = 7, .seq = 42, .tick = 1000, .sound_lead = 1}, samples, video);
    CHECK(wire.size() == DATA_HEADER_SIZE + 2 * SOUND_BLOCK_SIZE + 2);

    const auto parsed = parse_data(wire.data(), wire.size());
    REQUIRE(parsed.has_value());
    CHECK(parsed->sound_ticks() == 2);
    CHECK(parsed->samples_at(1000).empty());
    CHECK(std::ranges::equal(parsed->samples_at(1001), std::vector<uint8_t>(TICK_SAMPLES, 1)));
    CHECK(std::ranges::equal(parsed->samples_at(1002), std::vector<uint8_t>(TICK_SAMPLES, 2)));
    CHECK(parsed->samples_at(1003).empty());
    CHECK(std::ranges::equal(parsed->video, video));
}

TEST_CASE("protocol: feedback round-trip")
{
    feedback_packet orig;
    orig.session = 3;
    orig.room = 12;
    orig.tick = 70000;
    orig.last_seq = 100;
    orig.history[0] = 0xD7;
    orig.history[31] = 0xFF;

    auto wire = serialize(orig);
    CHECK(wire.size() == FEEDBACK_SIZE);

    auto parsed = parse_feedback(wire.data(), wire.size());
    REQUIRE(parsed.has_value());
    CHECK(parsed->session == orig.session);
    CHECK(parsed->room == orig.room);
    CHECK(parsed->tick == orig.tick);
    CHECK(parsed->last_seq == orig.last_seq);
    CHECK(parsed->history == orig.history);
}

TEST_CASE("protocol: feedback says which packets were received")
{
    feedback_packet fb;
    fb.last_seq = 300;
    fb.history[0] = 0b00000101; // 300 and 298
    fb.history[31] = 0x80;      // 45

    CHECK(fb.received(300));
    CHECK_FALSE(fb.received(299));
    CHECK(fb.received(298));
    CHECK(fb.received(45));
    CHECK_FALSE(fb.received(44)); // Too old
    CHECK_FALSE(fb.received(301));
}

TEST_CASE("protocol: list and catalogue round-trip")
{
    const auto request = serialize(list_packet{.first = 30});
    CHECK(request.size() == LIST_SIZE);
    const auto list = parse_list(request.data(), request.size());
    REQUIRE(list.has_value());
    CHECK(list->first == 30);

    catalogue_packet orig;
    orig.total = 100;
    orig.first = 30;
    for (uint32_t i = 0; i < MAX_FLIMS_PER_PACKET; ++i)
        orig.flims.push_back(
            {.id = 1000 + i, .ticks = 60 * i, .width = 512, .height = 342, .title = std::string(i, 'x')});
    orig.flims.back().title = std::string(50, 'y'); // Too long

    const auto wire = serialize(orig);
    CHECK(wire.size() <= MAX_PACKET_SIZE);
    CHECK(wire.size() == CATALOGUE_HEADER_SIZE + MAX_FLIMS_PER_PACKET * FLIM_ENTRY_SIZE);
    const auto parsed = parse_catalogue(wire.data(), wire.size());
    REQUIRE(parsed.has_value());
    CHECK(parsed->total == 100);
    CHECK(parsed->first == 30);
    REQUIRE(parsed->flims.size() == MAX_FLIMS_PER_PACKET);
    CHECK(parsed->flims[3].id == 1003);
    CHECK(parsed->flims[3].ticks == 180);
    CHECK(parsed->flims[3].width == 512);
    CHECK(parsed->flims[3].height == 342);
    CHECK(parsed->flims[3].title == "xxx");
    CHECK(parsed->flims.back().title == std::string(MAX_TITLE, 'y'));

    //  A string for the Toolbox: its length, then its characters
    CHECK(wire[CATALOGUE_HEADER_SIZE + 3 * FLIM_ENTRY_SIZE + 12] == 3);
    CHECK(wire[CATALOGUE_HEADER_SIZE + 3 * FLIM_ENTRY_SIZE + 13] == 'x');

    for (size_t size = 0; size < wire.size(); ++size)
        CHECK_FALSE(parse_catalogue(wire.data(), size).has_value());
    CHECK_FALSE(parse_list(request.data(), request.size() - 1).has_value());
    CHECK_FALSE(parse_list(wire.data(), wire.size()).has_value());
}

// ---------------------------------------------------------------------------
// Wire format verification: check exact byte layout for 68K compatibility
// ---------------------------------------------------------------------------

TEST_CASE("protocol: hello wire format — big-endian, 68K-aligned")
{
    hello_packet p;
    p.width = 512;
    p.height = 342;
    p.byterate = 6000;
    p.dither = 2;
    p.num_codecs = 2;
    p.codecs = {0x02, 0x04, 0, 0, 0, 0, 0, 0};
    p.delay = 30;
    p.session = 0x1234;

    auto w = serialize(p);

    //  Magic "FLMS" at offset 0
    CHECK(w[0] == 'F');
    CHECK(w[1] == 'L');
    CHECK(w[2] == 'M');
    CHECK(w[3] == 'S');

    //  Version at offset 4 (uint16 big-endian)
    CHECK(w[4] == 0x00);
    CHECK(w[5] == PROTOCOL_VERSION);

    //  Width 512 at offset 6
    CHECK(w[6] == 0x02);
    CHECK(w[7] == 0x00);

    //  Height 342 at offset 8
    CHECK(w[8] == 0x01);
    CHECK(w[9] == 0x56);

    //  Byterate 6000 at offset 10
    CHECK(w[10] == 0x17);
    CHECK(w[11] == 0x70);

    //  Dither at offset 12
    CHECK(w[12] == 0x02);

    //  Num codecs at offset 13
    CHECK(w[13] == 0x02);

    //  Codec signatures at offset 14
    CHECK(w[14] == 0x02);
    CHECK(w[15] == 0x04);
    CHECK(w[16] == 0x00); // zero-padded

    //  Delay at offset 22, session at offset 24
    CHECK(w[22] == 0x00);
    CHECK(w[23] == 0x1E);
    CHECK(w[24] == 0x12);
    CHECK(w[25] == 0x34);
}

TEST_CASE("protocol: data wire format — big-endian, 68K-aligned")
{
    const std::vector<uint8_t> samples(TICK_SAMPLES, 0x99);
    const std::vector<uint8_t> video = {0xAA, 0xBB};
    auto w = serialize({.session = 0x0102, .seq = 0x00000100, .tick = 0x00010203}, samples, video);

    const std::vector<uint8_t> start = {'F',  'L',  'M',  'D',         //
                                        0x01, 0x02,                    // session
                                        0x01, 0x00,                    // one tick of sound, for this tick
                                        0x00, 0x00, 0x01, 0x00,        // seq
                                        0x00, 0x01, 0x02, 0x03,        // tick
                                        0x00, 0x00,                    // ffMode
                                        0x00, 0x01, 0x00, 0x00, 0x99}; // rate 1.0, and the samples
    CHECK(std::vector<uint8_t>(w.begin(), w.begin() + start.size()) == start);
    CHECK(w[DATA_HEADER_SIZE + 376] == 0xAA);
    CHECK(w.back() == 0xBB);
}

TEST_CASE("protocol: feedback wire format — big-endian, 68K-aligned")
{
    feedback_packet p;
    p.session = 0x0102;
    p.room = 0x0304;
    p.tick = 0x05060708;
    p.last_seq = 0x00001234;
    p.history[0] = 0xFF;
    p.history[31] = 0x01;

    auto w = serialize(p);
    const std::vector<uint8_t> start = {'F', 'L', 'M', 'R', 1, 2, 3, 4, 5, 6, 7, 8, 0, 0, 0x12, 0x34, 0xFF, 0};
    CHECK(std::vector<uint8_t>(w.begin(), w.begin() + start.size()) == start);
    CHECK(w[47] == 0x01);
}

// ---------------------------------------------------------------------------
// Rejection: truncated data, wrong magic
// ---------------------------------------------------------------------------

TEST_CASE("protocol: parse rejects truncated data")
{
    CHECK_FALSE(parse_hello(nullptr, 0).has_value());
    CHECK_FALSE(parse_hello_ack(nullptr, 0).has_value());
    CHECK_FALSE(parse_data(nullptr, 0).has_value());
    CHECK_FALSE(parse_feedback(nullptr, 0).has_value());

    //  One byte short
    std::vector<uint8_t> short_hello(HELLO_SIZE - 1, 0);
    CHECK_FALSE(parse_hello(short_hello.data(), short_hello.size()).has_value());

    std::vector<uint8_t> short_feedback(FEEDBACK_SIZE - 1, 0);
    CHECK_FALSE(parse_feedback(short_feedback.data(), short_feedback.size()).has_value());

    std::vector<uint8_t> short_data(DATA_HEADER_SIZE - 1, 0);
    CHECK_FALSE(parse_data(short_data.data(), short_data.size()).has_value());
}

TEST_CASE("protocol: parse rejects wrong magic")
{
    //  Serialize a hello, then try to parse it as hello_ack
    hello_packet hp;
    hp.width = 512;
    hp.height = 342;
    auto wire = serialize(hp);

    CHECK(parse_hello(wire.data(), wire.size()).has_value());
    CHECK_FALSE(parse_hello_ack(wire.data(), wire.size()).has_value());
    CHECK_FALSE(parse_data(wire.data(), wire.size()).has_value());
    CHECK_FALSE(parse_feedback(wire.data(), wire.size()).has_value());
}

TEST_CASE("protocol: parse rejects values that make no sense")
{
    hello_packet hp;
    auto too_many = hp;
    too_many.num_codecs = 255;
    auto wire = serialize(too_many);
    CHECK_FALSE(parse_hello(wire.data(), wire.size()).has_value());

    auto old = hp;
    old.version = 1;
    wire = serialize(old);
    CHECK_FALSE(parse_hello(wire.data(), wire.size()).has_value());

    //  Says it has sound, but it is cut
    wire = serialize(data_header{.session = 1, .seq = 1, .tick = 1}, std::vector<uint8_t>(TICK_SAMPLES), {});
    CHECK(parse_data(wire.data(), wire.size()).has_value());
    CHECK_FALSE(parse_data(wire.data(), wire.size() - 1).has_value());
    //  For a tick that is too far
    wire[7] = MAX_SOUND_TICKS;
    CHECK_FALSE(parse_data(wire.data(), wire.size()).has_value());
    //  Too many ticks
    wire = std::vector<uint8_t>(MAX_PACKET_SIZE);
    std::ranges::copy(serialize(data_header{.session = 1, .seq = 1, .tick = 1}, {}, {}), wire.begin());
    CHECK(parse_data(wire.data(), wire.size()).has_value());
    wire[6] = MAX_SOUND_TICKS + 1;
    CHECK_FALSE(parse_data(wire.data(), wire.size()).has_value());
}

// ---------------------------------------------------------------------------
// peek_magic
// ---------------------------------------------------------------------------

TEST_CASE("protocol: peek_magic identifies packet types")
{
    hello_packet hp;
    auto hello_wire = serialize(hp);
    CHECK(peek_magic(hello_wire.data(), hello_wire.size()) == MAGIC_HELLO);

    feedback_packet fp;
    auto fb_wire = serialize(fp);
    CHECK(peek_magic(fb_wire.data(), fb_wire.size()) == MAGIC_FEEDBACK);

    CHECK_FALSE(peek_magic(nullptr, 0).has_value());
    uint8_t three_bytes[] = {0x46, 0x4C, 0x4D};
    CHECK_FALSE(peek_magic(three_bytes, 3).has_value());
}

// ---------------------------------------------------------------------------
// Extra data tolerance: parse should succeed with trailing bytes
// ---------------------------------------------------------------------------

TEST_CASE("protocol: parse tolerates trailing bytes")
{
    feedback_packet orig;
    orig.last_seq = 7;
    orig.history[0] = 0xFF;

    auto wire = serialize(orig);
    //  Append garbage
    wire.push_back(0xDE);
    wire.push_back(0xAD);

    auto parsed = parse_feedback(wire.data(), wire.size());
    REQUIRE(parsed.has_value());
    CHECK(parsed->last_seq == 7);
}

TEST_CASE("protocol: posters")
{
    const auto request = serialize(poster_packet{.flim = 0x01020304});
    REQUIRE(request.size() == POSTER_REQUEST_SIZE);
    CHECK(parse_poster(request.data(), request.size())->flim == 0x01020304);
    CHECK_FALSE(parse_poster(request.data(), request.size() - 1).has_value());
    CHECK_FALSE(parse_list(request.data(), request.size()).has_value());

    std::vector<uint8_t> poster(POSTER_SIZE);
    for (size_t i = 0; i < poster.size(); ++i)
        poster[i] = static_cast<uint8_t>(i);
    const auto image = serialize(image_packet{.flim = 7, .poster = poster});
    CHECK(image.size() <= MAX_PACKET_SIZE);
    REQUIRE(parse_image(image.data(), image.size()).has_value());
    CHECK(parse_image(image.data(), image.size())->flim == 7);
    CHECK(parse_image(image.data(), image.size())->poster == poster);
    CHECK_FALSE(parse_image(image.data(), image.size() - 1).has_value());

    const auto none = serialize(image_packet{.flim = 7, .poster = {}});
    REQUIRE(parse_image(none.data(), none.size()).has_value());
    CHECK(parse_image(none.data(), none.size())->poster.empty());
    CHECK_THROWS((void)serialize(image_packet{.flim = 7, .poster = {1, 2, 3}}));
}

} // namespace macflim
