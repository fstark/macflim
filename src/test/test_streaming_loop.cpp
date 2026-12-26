#include "../doctest.h"

#include "../bitmap.hpp"
#include "../codec_spec.hpp"
#include "../streaming/client_reserve.hpp"
#include "../streaming/streaming_session.hpp"

#include <map>
#include <memory>
#include <random>
#include <vector>

/// The server and a client, with a simulated network between them.

namespace macflim
{

namespace
{

constexpr size_t W = 64, H = 64;

struct network_config
{
    double loss = 0;      // Part of the packets, in both directions
    double duplicate = 0; // Part of the packets that arrive twice
    double delay = 1;     // Ticks
    double jitter = 0;    // More ticks, at random: packets arrive in any order
    double down_from = -1, down_to = -1;
    double bytes_per_tick = 0; // The speed of the link. 0: no limit
};

/// Packets on their way, by arrival time
template <typename T> class wire
{
  public:
    wire(const network_config &config, unsigned seed) : config_{config}, random_{seed} {}

    void send(const T &packet, double now, size_t size = 0)
    {
        if (config_.bytes_per_tick > 0 && size > 0)
        {
            //  A slow link has a queue. When it is full, packets are lost
            free_at_ = std::max(free_at_, now);
            if ((free_at_ - now) * config_.bytes_per_tick > 16000)
                return;
            free_at_ += static_cast<double>(size) / config_.bytes_per_tick;
            now = free_at_;
        }
        if (chance() < config_.loss || (now >= config_.down_from && now < config_.down_to))
            return;
        for (int copies = chance() < config_.duplicate ? 2 : 1; copies > 0; --copies)
            packets_.emplace(now + config_.delay + chance() * config_.jitter, packet);
    }

    std::optional<T> receive(double now)
    {
        if (packets_.empty() || packets_.begin()->first > now)
            return std::nullopt;
        T packet = packets_.begin()->second;
        packets_.erase(packets_.begin());
        return packet;
    }

  private:
    double chance()
    {
        return std::uniform_real_distribution<double>(0, 1)(random_);
    }

    network_config config_;
    std::mt19937 random_;
    std::multimap<double, T> packets_;
    double free_at_ = 0;
};

struct world
{
    double now = 0;
    wire<std::vector<uint8_t>> to_client;
    wire<feedback_packet> to_server;

    explicit world(const network_config &config, unsigned seed) : to_client{config, seed}, to_server{config, seed + 1}
    {
    }
};

class simulated_transport : public transport
{
  public:
    explicit simulated_transport(world &w) : world_{w} {}
    void send(std::span<const uint8_t> packet) override
    {
        world_.to_client.send({packet.begin(), packet.end()}, world_.now, packet.size());
    }
    std::optional<feedback_packet> receive_feedback() override
    {
        return world_.to_server.receive(world_.now);
    }

  private:
    world &world_;
};

struct result
{
    streaming_session::state state = streaming_session::state::streaming;
    session_stats stats;
    size_t pauses = 0;
    bool same_screen = false; // The server knows what is on the client's screen
    size_t wrong_ticks = 0;   // Ticks when the client didn't show the right image
    size_t silent_ticks = 0;  // Ticks without their sound
    uint32_t ticks_played = 0;
    double time = 0;
    size_t capacity_used = 0;
};

/// Different samples for each tick of the flim, counted from 0
std::vector<uint8_t> sound_of(size_t tick, size_t ticks = 1)
{
    std::vector<uint8_t> samples(ticks * TICK_SAMPLES);
    for (size_t i = 0; i < samples.size(); ++i)
        samples[i] = static_cast<uint8_t>((tick + i / TICK_SAMPLES) * 7 + i % TICK_SAMPLES);
    return samples;
}

/// Plays images that change every `ticks` ticks. client_speed: ticks of the client for one of the server
result play(size_t count, size_t ticks, const network_config &network, double client_speed = 1, uint32_t delay = 30,
            size_t capacity = 64, unsigned seed = 1)
{
    world w(network, seed);
    std::vector<bitmap> images;
    for (size_t i = 0; i < count; ++i)
    {
        //  A quarter of the screen changes: the byte rate below is enough for it
        bitmap image = i ? images.back() : bitmap(W, H);
        bitmap noise(W, H);
        noise.randomize(static_cast<int>(i) + 1);
        image.copy_lines_from(noise, 16 * (i % 4), 16);
        images.push_back(image);
    }
    frame_source source = [&, next = size_t{0}]() mutable -> std::optional<timed_image>
    {
        if (next == images.size())
            return std::nullopt;
        const auto image = next++;
        return timed_image{images[image], ticks, sound_of(image * ticks, ticks)};
    };

    streaming_session session(source, {make_codec("z32", W, H)}, {.max_byterate = 1400, .delay = delay, .session = 5},
                              std::make_unique<simulated_transport>(w), W, H);
    client_reserve client(5, delay, capacity);
    bitmap screen(W, H);
    screen.fill(0xFF);

    result r;
    double client_time = 0, next_feedback = 0;
    while (r.state == streaming_session::state::streaming && w.now < static_cast<double>(count * ticks) * 3 + 2000)
    {
        while (auto packet = w.to_client.receive(w.now))
        {
            auto view = parse_data(packet->data(), packet->size());
            REQUIRE(view.has_value());
            CHECK(client.receive(*view) != client_reserve::arrival::refused);
        }
        for (; client_time < w.now * client_speed; ++client_time)
            if (client.play_tick(screen) && !client.ended())
            {
                r.wrong_ticks += !(screen == images[(client.tick() - 1) / ticks]);
                if (client.sound().empty())
                    ++r.silent_ticks;
                else
                    CHECK(client.sound() == sound_of(client.tick() - 1));
            }
            else
                CHECK(client.sound().empty());
        if (w.now >= next_feedback)
        {
            w.to_server.send(client.make_feedback(), w.now);
            next_feedback += 6;
        }
        r.state = session.step(w.now);
        w.now += 0.5;
    }
    r.stats = session.stats();
    r.pauses = client.pauses();
    r.same_screen = session.expected_screen() == screen;
    r.ticks_played = client.tick();
    r.time = w.now;
    return r;
}

} // namespace

TEST_CASE("streaming loop: a good network")
{
    for (size_t ticks : {1, 3, 12})
    {
        auto r = play(600 / ticks, ticks, {});
        CHECK(r.state == streaming_session::state::finished);
        CHECK(r.ticks_played == 601);
        CHECK(r.wrong_ticks == 0);
        CHECK(r.silent_ticks == 0);
        CHECK(r.pauses == 0);
        CHECK(r.stats.packets_resent == 0);
        CHECK(r.same_screen);
        CHECK(r.time < 660);
    }
}

TEST_CASE("streaming loop: the client is the clock")
{
    //  A Mac plays 60.15 ticks per second. Following the server's clock, 30 ticks would be gone in 3'24"
    auto r = play(1200, 30, {}, 60.147 / 60);
    CHECK(r.state == streaming_session::state::finished);
    CHECK(r.pauses == 0);
    CHECK(r.wrong_ticks == 0);
    CHECK(r.time < 36000);

    CHECK(play(200, 6, {}, 0.8).pauses == 0);
    CHECK(play(200, 6, {}, 1.2).pauses == 0);
}

TEST_CASE("streaming loop: packets lost on the way are sent again before anybody sees it")
{
    auto r = play(600, 1, {.loss = 0.05, .delay = 1});
    CHECK(r.state == streaming_session::state::finished);
    CHECK(r.stats.packets_resent > 20);
    CHECK(r.stats.packets_lost <= 2);
    CHECK(r.wrong_ticks < 60);
    CHECK(r.pauses == 0);
    CHECK(r.same_screen);

    //  With more delay, nothing is lost for good
    r = play(600, 1, {.loss = 0.05, .delay = 1}, 1, 60, 128);
    CHECK(r.stats.packets_lost == 0);
    CHECK(r.wrong_ticks == 0);
    CHECK(r.silent_ticks == 0);
}

TEST_CASE("streaming loop: the server always knows the client's screen")
{
    for (unsigned seed = 1; seed <= 30; ++seed)
    {
        CAPTURE(seed);
        network_config network;
        network.loss = 0.02 * (seed % 10);
        network.duplicate = seed % 3 ? 0.1 : 0;
        network.delay = 1 + seed % 4;
        network.jitter = seed % 5 * 3;
        auto r = play(300 / (1 + seed % 3), 1 + seed % 3, network, 1, 20 + seed, 64, seed);
        CHECK(r.state == streaming_session::state::finished);
        CHECK(r.same_screen);
    }
}

TEST_CASE("streaming loop: when the network stops, the flim pauses, then goes on without skipping")
{
    for (double length : {20, 60, 120, 300})
    {
        CAPTURE(length);
        auto r = play(600, 1, {.down_from = 200, .down_to = 200 + length});
        CHECK(r.state == streaming_session::state::finished);
        CHECK(r.ticks_played == 601);
        CHECK(r.pauses == (length > 30 ? 1 : 0));
        CHECK(r.stats.packets_lost == 0);
        CHECK(r.wrong_ticks == 0);
        CHECK(r.same_screen);
        CHECK(r.time < 600 + 70 + length);
    }
}

TEST_CASE("streaming loop: random losses don't lower the byte rate, a slow link does")
{
    const auto good = play(1800, 1, {});
    const auto lossy = play(1800, 1, {.loss = 0.1, .jitter = 0.5});
    CHECK(lossy.stats.current_byterate > good.stats.current_byterate * 3 / 4);

    const auto slow = play(1800, 1, {.bytes_per_tick = 480});
    CHECK(slow.state == streaming_session::state::finished);
    CHECK(slow.stats.current_byterate < 1000);
    CHECK(slow.silent_ticks < 1800 / 20);
    CHECK(slow.same_screen);
}

TEST_CASE("client_reserve: after a pause, waits for the packets that are missing")
{
    client_reserve client(5, 3, 64);
    bitmap screen(W, H);
    const std::vector<uint8_t> sound(SOUND_BLOCK_SIZE, 128);
    auto receive = [&](uint32_t n)
    {
        data_view packet;
        packet.header.session = 5;
        packet.header.seq = n;
        packet.header.tick = n;
        packet.sound = sound;
        CHECK(client.receive(packet) == client_reserve::arrival::accepted);
    };

    for (uint32_t n = 1; n <= 3; ++n)
        receive(n);
    for (int i = 0; i < 3; ++i)
        CHECK(client.play_tick(screen));
    CHECK(!client.play_tick(screen)); // Nothing left

    //  The network is back: 6 to 9 come before 4 and 5, sent again
    for (uint32_t n = 6; n <= 9; ++n)
        receive(n);
    CHECK(!client.play_tick(screen));
    receive(5);
    CHECK(!client.play_tick(screen));
    receive(4);
    for (int i = 0; i < 6; ++i)
    {
        CHECK(client.play_tick(screen));
        CHECK(!client.sound().empty());
    }
    CHECK(client.pauses() == 1);
}

TEST_CASE("streaming loop: a small memory is enough, and is never overflowed")
{
    //  play() checks that the client refuses no packet
    auto r = play(200, 3, {.loss = 0.05}, 1, 30, 20);
    CHECK(r.state == streaming_session::state::finished);
    CHECK(r.same_screen);
}

} // namespace macflim
