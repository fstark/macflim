#include "../doctest.h"

#include "../bitmap.hpp"
#include "../codec_spec.hpp"
#include "../streaming/client_reserve.hpp"
#include "../streaming/frame_source.hpp"
#include "../streaming/protocol.hpp"
#include "../streaming/streaming_session.hpp"
#include "../streaming/transport.hpp"

#include <deque>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

namespace macflim
{

namespace
{

constexpr size_t W = 512, H = 342;

class loopback_transport : public transport
{
  public:
    void send(std::span<const uint8_t> packet) override
    {
        sent.emplace_back(packet.begin(), packet.end());
    }

    std::optional<feedback_packet> receive_feedback() override
    {
        if (feedbacks.empty())
            return std::nullopt;
        auto fb = feedbacks.front();
        feedbacks.pop_front();
        return fb;
    }

    std::vector<std::vector<uint8_t>> sent;
    std::deque<feedback_packet> feedbacks;
};

/// A session with `count` different images of `ticks` ticks each, and direct access to what it sends
struct test_session
{
    loopback_transport *link;
    std::unique_ptr<streaming_session> session;

    test_session(size_t count, size_t ticks, session_config config = {.max_byterate = 6000, .delay = 30, .session = 9})
    {
        auto tp = std::make_unique<loopback_transport>();
        link = tp.get();
        frame_source source = [=, next = size_t{0}]() mutable -> std::optional<timed_image>
        {
            if (next == count)
                return std::nullopt;
            bitmap image(W, H);
            image.randomize(static_cast<int>(++next));
            return timed_image{image, ticks};
        };
        session = std::make_unique<streaming_session>(source, std::vector<codec_spec>{make_codec("z32", W, H)}, config,
                                                      std::move(tp), W, H);
    }

    data_view sent(size_t i) const
    {
        auto view = parse_data(link->sent[i].data(), link->sent[i].size());
        REQUIRE(view.has_value());
        return *view;
    }
    uint32_t last_tick() const
    {
        return sent(link->sent.size() - 1).header.tick;
    }

    void say(uint32_t tick, uint32_t last_seq, std::vector<uint32_t> missing = {}, uint16_t room = 200)
    {
        feedback_packet fb;
        fb.session = 9;
        fb.room = room;
        fb.tick = tick;
        fb.last_seq = last_seq;
        for (uint32_t age = 0; age < HISTORY_BITS && age < last_seq; ++age)
            if (std::ranges::find(missing, last_seq - age) == missing.end())
                fb.history[age / 8] |= static_cast<uint8_t>(1u << (age % 8));
        link->feedbacks.push_back(fb);
    }
};

} // namespace

TEST_CASE("streaming_session — sends little until the client says how much memory it has")
{
    test_session t(1000, 1);
    for (int i = 0; i < 100; ++i)
        (void)t.session->step(i);
    CHECK(t.link->sent.size() == 8);
}

TEST_CASE("streaming_session — fills the reserve, then waits for the client")
{
    test_session t(1000, 1);
    t.say(0, 0);
    double now = 0;
    for (; now < 200; ++now)
        CHECK(t.session->step(now) == streaming_session::state::streaming);
    CHECK(t.last_tick() == 30);

    for (size_t i = 0; i < t.link->sent.size(); ++i)
    {
        CHECK(t.sent(i).header.seq == i + 1);
        CHECK(t.sent(i).header.session == 9);
        CHECK(t.link->sent[i].size() <= MAX_PACKET_SIZE);
    }

    //  It plays tick 10, and has everything
    t.say(10, t.session->stats().packets_sent);
    (void)t.session->step(now);
    CHECK(t.last_tick() < 40); // Not all at once
    for (; now < 210; ++now)
        (void)t.session->step(now);
    CHECK(t.last_tick() >= 40);
    CHECK(t.last_tick() <= 50); // It went on playing since
}

TEST_CASE("streaming_session — each tick has its sound, and quiet images leave their bytes to the next ones")
{
    auto tp = std::make_unique<loopback_transport>();
    auto *link = tp.get();
    //  Black for 10 ticks, then a lot to draw
    frame_source source = [n = 0]() mutable -> std::optional<timed_image>
    {
        bitmap image(W, H);
        image.fill(0xFF);
        if (n++ >= 5)
            image.randomize(1);
        std::vector<uint8_t> sound(2 * TICK_SAMPLES, static_cast<uint8_t>(2 * n - 1));
        std::fill(sound.begin() + TICK_SAMPLES, sound.end(), static_cast<uint8_t>(2 * n));
        return timed_image{image, 2, sound};
    };
    streaming_session session(source, {make_codec("z32", W, H)}, {.max_byterate = 1456, .delay = 30, .session = 9},
                              std::move(tp), W, H);
    feedback_packet fb;
    fb.session = 9;
    fb.room = 200;
    link->feedbacks.push_back(fb);
    for (int now = 0; now < 60; ++now)
        (void)session.step(now);

    std::vector<size_t> packets(34), sounds(34);
    size_t bytes = 0;
    for (const auto &packet : link->sent)
    {
        CHECK(packet.size() <= MAX_PACKET_SIZE);
        const auto view = parse_data(packet.data(), packet.size());
        REQUIRE(view.has_value());
        const auto tick = view->header.tick;
        REQUIRE(tick <= 30);
        bytes += packet.size() - DATA_HEADER_SIZE;
        ++packets[tick];
        for (uint32_t t = tick; t < tick + MAX_SOUND_TICKS; ++t)
            if (const auto samples = view->samples_at(t); !samples.empty())
            {
                ++sounds[t];
                CHECK(samples.size() == TICK_SAMPLES);
                CHECK(samples.front() == t);
                CHECK(samples.back() == t);
            }
    }
    //  Each sound once, and never after its tick
    for (size_t t = 1; t <= 30; ++t)
        CHECK(sounds[t] == 1);
    //  Nothing to draw: one packet has the sound of three ticks
    for (size_t t = 1; t <= 10; ++t)
        CHECK(packets[t] == (t % 3 == 1 ? 1 : 0));
    CHECK(packets[11] > 1);
    CHECK(bytes <= 32 * 1456);
}

TEST_CASE("streaming_session — a small byte rate makes fewer packets, not smaller ones")
{
    auto tp = std::make_unique<loopback_transport>();
    auto *link = tp.get();
    frame_source source = [n = 0]() mutable -> std::optional<timed_image>
    {
        bitmap image(W, H);
        image.randomize(++n);
        return timed_image{image, 1, std::vector<uint8_t>(TICK_SAMPLES, 1)};
    };
    streaming_session session(source, {make_codec("z32", W, H)}, {.max_byterate = 800, .delay = 30, .session = 9},
                              std::move(tp), W, H);
    feedback_packet fb;
    fb.session = 9;
    fb.room = 200;
    link->feedbacks.push_back(fb);
    for (int now = 0; now < 60; ++now)
        (void)session.step(now);

    CHECK(session.stats().ticks_sent >= 30);
    CHECK(link->sent.size() <= 18);
    size_t ticks = 0;
    for (const auto &packet : link->sent)
        ticks += parse_data(packet.data(), packet.size())->sound_ticks();
    CHECK(ticks >= 30);
}

TEST_CASE("streaming_session — without sound and with nothing to draw, a packet every 3 ticks")
{
    auto tp = std::make_unique<loopback_transport>();
    auto *link = tp.get();
    bitmap black(W, H);
    black.fill(0xFF);
    frame_source source = [&, n = 0]() mutable -> std::optional<timed_image>
    { return n++ < 20 ? std::optional(timed_image{black, 1}) : std::nullopt; };
    streaming_session session(source, {make_codec("z32", W, H)}, {.max_byterate = 1456, .delay = 30, .session = 9},
                              std::move(tp), W, H);
    feedback_packet fb;
    fb.session = 9;
    fb.room = 200;
    link->feedbacks.push_back(fb);
    for (int now = 0; now < 60; ++now)
        (void)session.step(now);

    std::vector<uint32_t> ticks;
    for (const auto &packet : link->sent)
        ticks.push_back(parse_data(packet.data(), packet.size())->header.tick);
    CHECK(ticks == std::vector<uint32_t>{3, 6, 9, 12, 15, 18, 21});
    CHECK(parse_data(link->sent.back().data(), link->sent.back().size())->is_end());
}

TEST_CASE("streaming_session — a lost packet is sent again at once, but a slow client doesn't get more")
{
    test_session t(1000, 1);
    t.say(0, 0);
    double now = 0;
    for (; now < 25; ++now)
        (void)t.session->step(now);
    const auto sent = t.session->stats().packets_sent;
    REQUIRE(sent > 20);

    //  It has the first 10 packets, and nothing newer: it may still be reading them
    t.say(0, 10);
    (void)t.session->step(now);
    CHECK(t.session->stats().packets_resent == 0);

    //  It has the latest one, but not the 15th
    t.say(0, sent, {15});
    (void)t.session->step(now + 1);
    CHECK(t.session->stats().packets_resent == 1);

    //  No other news: the one we have just sent needs time
    t.say(0, sent, {15});
    (void)t.session->step(now + 2);
    CHECK(t.session->stats().packets_resent == 1);

    //  After half a second, it is lost too
    t.say(0, sent, {15});
    (void)t.session->step(now + 40);
    CHECK(t.session->stats().packets_resent == 2);
}

TEST_CASE("streaming_session — a packet is never too big, even when the codec exceeds its budget")
{
    //  z32 updates the black strips first, then the half black ones between them. Each of those also fills
    //  the holes on both sides, and when the budget is reached z32 removes the strip but not what it filled
    auto tp = std::make_unique<loopback_transport>();
    auto *link = tp.get();
    std::vector<uint32_t> strips(W / 32 * H, 0xFFFFFFFF);
    for (size_t column = 0; column < 2; ++column)
        for (size_t y = 0; y < H; y += 2)
            strips[column * H + y] = y % 4 == 0 ? 0 : 0xFFFF0000;
    strips[2 * H] = strips[2 * H + 1] = 0;
    frame_source source = [&]() -> std::optional<timed_image> { return timed_image{bitmap(strips, W, H), 1}; };
    streaming_session session(source, {make_codec("z32", W, H)}, {.max_byterate = 6000, .delay = 30, .session = 9},
                              std::move(tp), W, H);
    feedback_packet fb;
    fb.session = 9;
    fb.room = 200;
    link->feedbacks.push_back(fb);
    for (int now = 0; now < 40; ++now)
        (void)session.step(now);
    CHECK(link->sent.size() >= 11);
    for (const auto &packet : link->sent)
        CHECK(packet.size() <= MAX_PACKET_SIZE);
    //  And it was a full packet
    CHECK(link->sent[0].size() > MAX_PACKET_SIZE - 16);
}

TEST_CASE("streaming_session — doesn't flood the client")
{
    test_session t(1000, 1, {.max_byterate = 1456, .delay = 60, .session = 9});
    (void)t.session->step(0);
    t.say(0, 0);
    size_t before = t.session->stats().bytes_sent;
    for (int i = 1; i < 20; ++i)
    {
        (void)t.session->step(i);
        const auto bytes = t.session->stats().bytes_sent;
        CHECK(bytes - before <= 3 * MAX_PACKET_SIZE);
        before = bytes;
    }
}

TEST_CASE(
    "streaming_session — with a large byte rate, fills the reserve with one more packet per tick, not twice as fast")
{
    constexpr size_t rate = 4000;
    test_session t(100, 1, {.max_byterate = rate, .delay = 100, .session = 9});
    t.session->step(0);
    feedback_packet fb;
    fb.session = 9;
    fb.room = 200;
    t.link->feedbacks.push_back(fb);
    t.session->step(1);
    const auto before = t.session->stats().bytes_sent;
    for (int now = 2; now <= 11; ++now)
        t.session->step(now);
    const auto per_tick = (t.session->stats().bytes_sent - before) / 10;
    CHECK(per_tick <= rate + MAX_PACKET_SIZE);
    CHECK(per_tick > rate * 3 / 4); // It starts at 75% of the byte rate, plus what fills the reserve
}

TEST_CASE("streaming_session — never sends more than the client has room for")
{
    test_session t(1000, 1);
    t.say(0, 0, {}, 12);
    for (int i = 0; i < 100; ++i)
        (void)t.session->step(i);
    CHECK(t.link->sent.size() == 12);
}

TEST_CASE("streaming_session — images last as long as the source says, with bytes for all that time")
{
    test_session t(3, 10, {.max_byterate = 400, .delay = 100, .session = 9});
    t.say(0, 0);
    for (int i = 0; i < 100; ++i)
        (void)t.session->step(i);

    //  The end
    const auto last = t.sent(t.link->sent.size() - 1);
    CHECK(last.header.tick == 31);
    CHECK(last.is_end());

    //  Bytes for each image, and where they are. Never more than 2 ticks without a packet
    size_t bytes[3] = {}, first[3] = {};
    std::vector<int> packets(32);
    for (size_t i = 0; i + 1 < t.link->sent.size(); ++i)
    {
        const auto p = t.sent(i);
        ++packets[p.header.tick];
        bytes[(p.header.tick - 1) / 10] += p.video.size();
        if (p.header.tick % 10 == 1)
            first[(p.header.tick - 1) / 10] += p.video.size();
    }
    for (int tick = 1; tick <= 28; ++tick)
        CHECK(packets[tick] + packets[tick + 1] + packets[tick + 2] >= 1);
    for (int i = 0; i < 3; ++i)
    {
        CHECK(bytes[i] > 2500);             // 400 bytes for 10 ticks
        CHECK(bytes[i] < 4300);             // and a few small packets, to say how far we are
        CHECK(first[i] > bytes[i] * 3 / 4); // Shown as soon as possible
    }
}

TEST_CASE("streaming_session — sends missing packets again, the same ones, while there is time")
{
    test_session t(1000, 1);
    t.say(0, 0);
    double now = 0;
    for (; now < 40; ++now)
        (void)t.session->step(now);
    const auto packets = t.link->sent;
    REQUIRE(packets.size() > 20);

    t.say(0, static_cast<uint32_t>(packets.size()), {3, 5});
    (void)t.session->step(now);
    REQUIRE(t.link->sent.size() >= packets.size() + 2);
    CHECK(t.link->sent[packets.size()] == packets[2]);
    CHECK(t.link->sent[packets.size() + 1] == packets[4]);
    CHECK(t.session->stats().packets_resent == 2);

    //  Not again before some news
    (void)t.session->step(now + 50);
    CHECK(t.session->stats().packets_resent == 2);

    //  Too late for them
    t.say(29, static_cast<uint32_t>(packets.size()), {3, 5});
    (void)t.session->step(now + 51);
    CHECK(t.session->stats().packets_resent == 2);
    CHECK(t.session->stats().packets_lost == 2);
}

TEST_CASE("streaming_session — a reserve in danger lowers the byte rate, losses alone don't")
{
    //  One packet in 10 is late: it only arrives when it plays in `margin` ticks
    for (uint32_t margin : {2, 25})
    {
        CAPTURE(margin);
        test_session t(1000, 1);
        t.say(0, 0);
        double now = 0;
        for (; now < 60; ++now)
            (void)t.session->step(now);
        for (uint32_t tick = 1; tick < 600; tick += 6)
        {
            std::vector<uint32_t> missing;
            for (size_t i = 0; i < t.link->sent.size(); ++i)
                if (const auto header = t.sent(i).header; header.seq % 10 == 0 && header.tick > tick + margin)
                    missing.push_back(header.seq);
            t.say(tick, t.session->stats().packets_sent, missing);
            for (int i = 0; i < 6; ++i, ++now)
                (void)t.session->step(now);
        }
        if (margin == 2)
            CHECK(t.session->stats().current_byterate == 500);
        else
            CHECK(t.session->stats().current_byterate > 1000);
    }
}

TEST_CASE("streaming_session — ignores feedback from another session, or impossible")
{
    test_session t(1000, 1);
    for (int i = 0; i < 40; ++i)
        (void)t.session->step(i);
    const auto before = t.session->stats();

    feedback_packet fb;
    fb.session = 8;
    fb.tick = 20;
    t.link->feedbacks.push_back(fb);
    t.say(20, 1000000);
    t.say(1000000, 5);
    for (int i = 40; i < 60; ++i)
        (void)t.session->step(i);
    CHECK(t.session->stats().feedbacks_processed == 0);
    CHECK(t.session->stats().packets_sent == before.packets_sent);
    CHECK(t.session->stats().client_tick == 0);
}

TEST_CASE("streaming_session — ends when the client has played everything, or is gone")
{
    test_session t(5, 1);
    t.say(0, 0);
    for (int i = 0; i < 40; ++i)
        CHECK(t.session->step(i) == streaming_session::state::streaming);
    CHECK(t.last_tick() == 6);
    CHECK(t.sent(t.link->sent.size() - 1).is_end());

    SUBCASE("finished")
    {
        t.say(5, t.session->stats().packets_sent);
        CHECK(t.session->step(41) == streaming_session::state::streaming);
        t.say(6, t.session->stats().packets_sent);
        CHECK(t.session->step(42) == streaming_session::state::finished);
    }
    SUBCASE("gone")
    {
        CHECK(t.session->step(599) == streaming_session::state::streaming);
        CHECK(t.session->step(601) == streaming_session::state::client_gone);
    }
}

TEST_CASE("streaming_session — ends at once when the user stops")
{
    test_session t(100, 1);
    CHECK(t.session->step(0) == streaming_session::state::streaming);
    feedback_packet fb;
    fb.session = 8; // Another session
    fb.tick = STOPPED;
    t.link->feedbacks.push_back(fb);
    CHECK(t.session->step(1) == streaming_session::state::streaming);
    fb.session = 9;
    t.link->feedbacks.push_back(fb);
    CHECK(t.session->step(2) == streaming_session::state::stopped);
}

TEST_CASE("streaming_session — empty source")
{
    test_session t(0, 1);
    (void)t.session->step(0);
    REQUIRE(t.link->sent.size() == 1);
    CHECK(t.sent(0).is_end());
    CHECK(t.sent(0).header.tick == 1);
}

} // namespace macflim
