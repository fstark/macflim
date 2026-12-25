#include "client_state_tracker.hpp"

#include "../decoder.hpp"

namespace macflim
{

client_state_tracker::client_state_tracker(bitmap initial_screen)
    : confirmed_{std::move(initial_screen)}, expected_{confirmed_}
{
}

const bitmap &client_state_tracker::expected_screen() const
{
    return expected_;
}

void client_state_tracker::record_sent(uint32_t tick, std::vector<uint8_t> video, std::vector<uint8_t> packet,
                                       double now)
{
    apply_delta(expected_, video);
    in_flight_.push_back({.seq = next_seq_++,
                          .tick = tick,
                          .video = std::move(video),
                          .packet = std::move(packet),
                          .sent_at = now,
                          .sent_count = 1,
                          .received = false});
}

std::vector<client_state_tracker::outcome> client_state_tracker::process_feedback(const feedback_packet &feedback)
{
    std::vector<outcome> outcomes;

    //  The client can't have received what we didn't send
    if (feedback.last_seq >= next_seq_)
        return outcomes;

    for (auto it = in_flight_.begin(); it != in_flight_.end();)
    {
        if (!it->received && feedback.received(it->seq))
        {
            it->received = true;
            outcomes.push_back({.played = true, .sent_count = it->sent_count, .video_size = it->video.size()});
        }
        //  Its tick started without it: too late
        if (!it->received && it->tick <= feedback.tick)
        {
            outcomes.push_back({.played = false, .sent_count = it->sent_count, .video_size = it->video.size()});
            it = in_flight_.erase(it);
        }
        else
            ++it;
    }

    //  The first ones can't change any more
    while (!in_flight_.empty() && in_flight_.front().received)
    {
        apply_delta(confirmed_, in_flight_.front().video);
        in_flight_.pop_front();
    }

    bool lost = false;
    for (const auto &o : outcomes)
        lost |= !o.played;
    if (lost)
    {
        expected_ = confirmed_;
        for (const auto &p : in_flight_)
            apply_delta(expected_, p.video);
    }

    return outcomes;
}

uint32_t client_state_tracker::next_seq() const
{
    return next_seq_;
}

std::deque<client_state_tracker::sent_packet> &client_state_tracker::in_flight()
{
    return in_flight_;
}

const std::deque<client_state_tracker::sent_packet> &client_state_tracker::in_flight() const
{
    return in_flight_;
}

} // namespace macflim
