#include "streaming_session.hpp"

#include "../encode_frame.hpp"

#include <algorithm>
#include <cassert>

namespace macflim
{

namespace
{

/// We fill the reserve at most this many times faster than the flim plays
constexpr double FILL_SPEED = 2;

/// Most packets that play at the same tick: the client has to draw them all at once
constexpr size_t MAX_PACKETS_PER_TICK = 4;

/// Bytes of the codec header, that encode_frame doesn't count
constexpr size_t CODEC_HEADER = 4;

/// Bytes that quiet images leave to the next ones: enough for two more packets
constexpr size_t MAX_SAVED = 2 * MAX_VIDEO_SIZE;

/// Smallest useful packet
constexpr size_t MIN_VIDEO = 64;

/// A packet is lost if the client has another one, sent that many ticks later. We send it again.
/// Packets can arrive in another order, but not that much
constexpr double LATER = 3;

/// If the client has nothing that we sent later, it may only be late: a Mac that is too busy to read
/// its packets must not get more of them. So we wait for that many ticks
constexpr double RESEND_AFTER = 30;

/// Room that we assume on the client until it tells
constexpr uint16_t FIRST_ROOM = 8;

/// Without news, we guess that the client goes on playing for that many ticks
constexpr double MAX_GUESS = 30;

/// Without news for that many ticks, the client is gone
constexpr double CLIENT_GONE = 600;

} // namespace

streaming_session::streaming_session(frame_source source, std::vector<codec_spec> codecs, const session_config &config,
                                     std::unique_ptr<transport> tp, size_t width, size_t height)
    : source_{std::move(source)}, codecs_{std::move(codecs)}, config_{config}, transport_{std::move(tp)},
      tracker_{[&]
               {
                   bitmap initial(width, height);
                   initial.fill(0xFF); // The client starts with a black screen
                   return initial;
               }()},
      rate_ctrl_{config.max_byterate}
{
    assert(!codecs_.empty());
    feedback_.room = FIRST_ROOM;
}

streaming_session::state streaming_session::step(double now)
{
    if (!started_)
    {
        started_ = true;
        last_step_ = now - 1;
        feedback_at_ = now;
    }

    process_pending_feedback(now);

    if (end_tick_ != 0 && feedback_.tick >= end_tick_)
        return state::finished;
    if (now - feedback_at_ > CLIENT_GONE)
        return state::client_gone;

    //  At least a full packet per tick, so that a small byte rate isn't blocked
    const double rate = FILL_SPEED * static_cast<double>(std::max(config_.max_byterate, MAX_PACKET_SIZE));
    send_now_ = std::min(send_now_ + (now - last_step_) * rate, 3 * rate);
    last_step_ = now;

    send_again(now);
    while (end_tick_ == 0 && send_now_ > 0 && has_room() && next_tick_ <= client_tick(now) + config_.delay)
        send_tick(now);

    return state::streaming;
}

double streaming_session::client_tick(double now) const
{
    if (!client_moves_)
        return feedback_.tick;
    return feedback_.tick + std::min(now - feedback_at_, MAX_GUESS);
}

bool streaming_session::has_room() const
{
    //  Not more in flight than what a feedback can describe
    if (tracker_.in_flight().size() >= HISTORY_BITS - MAX_PACKETS_PER_TICK)
        return false;
    return tracker_.next_seq() - 1 - feedback_.last_seq < feedback_.room;
}

void streaming_session::process_pending_feedback(double now)
{
    while (auto fb = transport_->receive_feedback())
    {
        //  From an earlier session, or impossible
        if (fb->session != config_.session || fb->tick >= next_tick_ || fb->last_seq >= tracker_.next_seq())
            continue;
        ++stats_.feedbacks_processed;

        for (const auto &outcome : tracker_.process_feedback(*fb))
        {
            rate_ctrl_.record_outcome(outcome.played && outcome.sent_count == 1);
            if (!outcome.played)
            {
                ++stats_.packets_lost;
                image_bytes_ += outcome.video_size; // To repair it
            }
        }

        //  Not those sent several times: we don't know which one arrived
        for (const auto &p : tracker_.in_flight())
            if (p.received && p.sent_count == 1)
                newest_received_ = std::max(newest_received_, p.sent_at);

        //  Older than the one we have: its news of the packets are still true, but not the rest
        if (fb->tick < feedback_.tick || fb->last_seq < feedback_.last_seq)
            continue;
        client_moves_ = fb->tick > feedback_.tick;
        feedback_ = *fb;
        feedback_at_ = now;
    }
}

void streaming_session::send_again(double now)
{
    for (auto &p : tracker_.in_flight())
    {
        if (send_now_ <= 0)
            break;
        const bool lost = p.sent_at + LATER <= newest_received_ || feedback_at_ - p.sent_at >= RESEND_AFTER;
        if (p.received || p.tick <= client_tick(now) || !lost)
            continue;
        transport_->send(p.packet);
        p.sent_at = now;
        ++p.sent_count;
        send_now_ -= static_cast<double>(p.packet.size());
        stats_.bytes_sent += p.packet.size();
        ++stats_.packets_resent;
    }
}

std::span<const uint8_t> streaming_session::tick_sound() const
{
    const size_t offset = (next_tick_ - image_start_) * TICK_SAMPLES;
    if (image_->sound.size() < offset + TICK_SAMPLES)
        return {};
    return std::span(image_->sound).subspan(offset, TICK_SAMPLES);
}

void streaming_session::send(uint32_t tick, std::span<const uint8_t> samples, std::vector<uint8_t> video, double now)
{
    auto packet = serialize({.session = config_.session, .seq = tracker_.next_seq(), .tick = tick}, samples, video);
    assert(packet.size() <= MAX_PACKET_SIZE);
    transport_->send(packet);
    send_now_ -= static_cast<double>(packet.size());
    stats_.bytes_sent += packet.size();
    tracker_.record_sent(tick, std::move(video), std::move(packet), now);
}

void streaming_session::send_tick(double now)
{
    if (next_tick_ == image_end_)
    {
        image_ = source_();
        if (!image_)
        {
            end_tick_ = next_tick_;
            send(end_tick_, {}, {}, now);
            ++next_tick_;
            return;
        }
        const auto ticks = std::max<size_t>(image_->ticks, 1);
        image_start_ = image_end_;
        image_end_ += static_cast<uint32_t>(ticks);
        //  The longer the image stays, the more bytes the client has time to receive. The sound comes first
        const size_t bytes = rate_ctrl_.budget_for_next_frame() * ticks;
        const size_t sound = image_->sound.empty() ? 0 : (SOUND_HEADER_SIZE + TICK_SAMPLES) * ticks;
        image_bytes_ = std::min(image_bytes_, MAX_SAVED) + (bytes > sound ? bytes - sound : 0);
    }

    //  Each tick has a packet, so that the client knows how far we are
    for (size_t i = 0; i < MAX_PACKETS_PER_TICK; ++i)
    {
        if (i > 0 && (image_bytes_ < MIN_VIDEO || !has_room() || tracker_.expected_screen() == image_->image))
            break;
        const auto samples = i == 0 ? tick_sound() : std::span<const uint8_t>{};
        const size_t max_video = MAX_VIDEO_SIZE - (samples.empty() ? 0 : SOUND_HEADER_SIZE + TICK_SAMPLES);
        const auto encode = [&](size_t budget)
        {
            bitmap screen = tracker_.expected_screen(); // encode_frame updates it
            return encode_frame(screen, image_->image, codecs_, budget).get_video_encoded_data();
        };
        size_t budget = std::clamp(image_bytes_, MIN_VIDEO, max_video) - CODEC_HEADER;
        auto video = encode(budget);
        //  Codecs can exceed their budget by a few bytes, but the packet can't
        while (video.size() > max_video)
        {
            budget -= video.size() - max_video;
            video = encode(budget);
        }
        image_bytes_ -= std::min(image_bytes_, video.size());
        send(next_tick_, samples, std::move(video), now);
    }
    ++next_tick_;
}

session_stats streaming_session::stats() const
{
    auto s = stats_;
    s.packets_sent = tracker_.next_seq() - 1;
    s.ticks_sent = next_tick_ - 1;
    s.client_tick = feedback_.tick;
    s.current_byterate = rate_ctrl_.current_byterate();
    s.in_flight = tracker_.in_flight().size();
    return s;
}

const bitmap &streaming_session::expected_screen() const
{
    return tracker_.expected_screen();
}

} // namespace macflim
