#include "../doctest.h"

#include "../bitmap.hpp"
#include "../codec_spec.hpp"
#include "../decoder.hpp"
#include "../encode_frame.hpp"
#include "../streaming/client_state_tracker.hpp"

#include <cstdint>
#include <vector>

namespace macflim
{

namespace
{

constexpr size_t W = 64, H = 32;

/// Sends different images, one per tick, and remembers what was in each packet
struct sender
{
    std::vector<codec_spec> codecs{make_codec("z32", W, H)};
    client_state_tracker tracker{bitmap(W, H)};
    std::vector<std::vector<uint8_t>> videos;

    void send(int count)
    {
        for (int i = 0; i < count; ++i)
        {
            bitmap target(W, H);
            target.randomize(static_cast<int>(videos.size()) + 1);
            bitmap screen = tracker.expected_screen();
            videos.push_back(encode_frame(screen, target, codecs, 100).get_video_encoded_data());
            tracker.record_sent(static_cast<uint32_t>(videos.size()), videos.back());
        }
    }

    /// The screen of a client that played only these packets
    bitmap screen(const std::vector<uint32_t> &played) const
    {
        bitmap b(W, H);
        for (auto seq : played)
            apply_delta(b, videos[seq - 1]);
        return b;
    }
};

feedback_packet feedback(uint32_t tick, const std::vector<uint32_t> &received)
{
    feedback_packet fb;
    fb.tick = tick;
    fb.last_seq = received.empty() ? 0 : received.back();
    for (auto seq : received)
        fb.history[(fb.last_seq - seq) / 8] |= static_cast<uint8_t>(1u << ((fb.last_seq - seq) % 8));
    return fb;
}

} // namespace

TEST_CASE("client_state_tracker: starts with the initial screen")
{
    client_state_tracker tracker(bitmap(W, H));
    CHECK(tracker.expected_screen() == bitmap(W, H));
    CHECK(tracker.next_seq() == 1);
    CHECK(tracker.in_flight().empty());
}

TEST_CASE("client_state_tracker: expects that everything sent will be played")
{
    sender s;
    s.send(3);
    CHECK(s.tracker.expected_screen() == s.screen({1, 2, 3}));
    CHECK(s.tracker.next_seq() == 4);
    CHECK(s.tracker.in_flight().size() == 3);
}

TEST_CASE("client_state_tracker: packets received are played for sure, even before their tick")
{
    sender s;
    s.send(3);
    auto outcomes = s.tracker.process_feedback(feedback(0, {1, 2, 3}));
    CHECK(outcomes.size() == 3);
    CHECK(outcomes[2].played);
    CHECK(s.tracker.in_flight().empty());
    CHECK(s.tracker.expected_screen() == s.screen({1, 2, 3}));
}

TEST_CASE("client_state_tracker: a missing packet can still arrive until its tick starts")
{
    sender s;
    s.send(5);

    //  3 is missing, and plays at tick 3
    CHECK(s.tracker.process_feedback(feedback(2, {1, 2, 4, 5})).size() == 4);
    CHECK(s.tracker.expected_screen() == s.screen({1, 2, 3, 4, 5}));
    REQUIRE(s.tracker.in_flight().size() == 3);
    CHECK_FALSE(s.tracker.in_flight()[0].received);
    CHECK(s.tracker.in_flight()[1].received);

    SUBCASE("it arrives")
    {
        auto outcomes = s.tracker.process_feedback(feedback(2, {1, 2, 3, 4, 5}));
        REQUIRE(outcomes.size() == 1);
        CHECK(outcomes[0].played);
        CHECK(s.tracker.expected_screen() == s.screen({1, 2, 3, 4, 5}));
        CHECK(s.tracker.in_flight().empty());
    }
    SUBCASE("too late")
    {
        auto outcomes = s.tracker.process_feedback(feedback(3, {1, 2, 4, 5}));
        REQUIRE(outcomes.size() == 1);
        CHECK_FALSE(outcomes[0].played);
        CHECK(s.tracker.expected_screen() == s.screen({1, 2, 4, 5}));
        CHECK(s.tracker.in_flight().empty());

        //  What follows is encoded for the real screen
        s.send(1);
        CHECK(s.tracker.expected_screen() == s.screen({1, 2, 4, 5, 6}));
    }
}

TEST_CASE("client_state_tracker: the last packets can be lost too")
{
    sender s;
    s.send(4);
    auto outcomes = s.tracker.process_feedback(feedback(3, {1, 2}));
    CHECK(outcomes.size() == 3);
    CHECK(s.tracker.expected_screen() == s.screen({1, 2, 4}));
    CHECK(s.tracker.in_flight().size() == 1);
}

TEST_CASE("client_state_tracker: old, repeated or impossible feedback does no harm")
{
    sender s;
    s.send(5);
    (void)s.tracker.process_feedback(feedback(3, {1, 2, 4}));
    const auto expected = s.screen({1, 2, 4, 5});
    CHECK(s.tracker.expected_screen() == expected);

    CHECK(s.tracker.process_feedback(feedback(3, {1, 2, 4})).empty());
    CHECK(s.tracker.process_feedback(feedback(1, {1})).empty());
    CHECK(s.tracker.process_feedback(feedback(1000, {1000})).empty()); // We never sent it
    CHECK(s.tracker.expected_screen() == expected);
    CHECK(s.tracker.next_seq() == 6);
}

} // namespace macflim
