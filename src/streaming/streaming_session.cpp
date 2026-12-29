#include "streaming_session.hpp"

#include "../encode_frame.hpp"

#include <algorithm>
#include <cassert>

namespace macflim
{

namespace
{

/// We fill the reserve at most this many times faster than the flim plays...
constexpr double FILL_SPEED = 2;

/// ...and with that many bytes more per tick: a Mac that can follow a large flim can't take twice as much
constexpr double MAX_FILL = MAX_PACKET_SIZE;

/// Most packets that play at the same tick: the client has to draw them all at once
constexpr size_t MAX_PACKETS_PER_TICK = 4;

/// Bytes of the codec header, that encode_frame doesn't count
constexpr size_t CODEC_HEADER = 4;

/// Bytes that quiet images leave to the next ones: enough for two more packets
constexpr size_t MAX_SAVED = 2 * MAX_VIDEO_SIZE;

/// Smallest useful packet
constexpr size_t MIN_VIDEO = 64;

/// Each packet costs the client a lot, whatever its size. So a packet that isn't needed for the sound
/// waits until we can draw this much
constexpr size_t MIN_VIDEO_ALONE = MAX_VIDEO_SIZE / 2;

/// A packet is lost if the client has another one, sent that many ticks later. We send it again.
/// Packets can arrive in another order, but not that much
constexpr double LATER = 3;

/// If the client has nothing that we sent later, it may only be late: a Mac that is too busy to read
/// its packets must not get more of them. So we wait for that many ticks
constexpr double RESEND_AFTER = 30;

/// The byte rate is too high if a packet that is only slow to arrive plays in less than half of the
/// delay: they queue up somewhere. One that got lost at random is late too, but it is sent again: it only
/// counts in the last quarter
constexpr uint32_t SLOW_DANGER = 2;
constexpr uint32_t LOST_DANGER = 4;

/// Ticks between two changes of the byte rate, at least
constexpr double MIN_RATE_INTERVAL = 30;

/// Room that we assume on the client until it tells
constexpr uint16_t FIRST_ROOM = 8;

/// Without news, we guess that the client goes on playing for that many ticks
constexpr double MAX_GUESS = 30;

/// Without news for that many ticks, the client is gone
constexpr double CLIENT_GONE = 600;

} // namespace

streaming_session::streaming_session(frame_source source, std::vector<codec_spec> codecs, const session_config &config,
                                     std::shared_ptr<transport> tp, size_t width, size_t height)
    : source_{std::move(source)}, codecs_{std::move(codecs)}, config_{config}, transport_{std::move(tp)},
      tracker_{[&]
               {
                   bitmap initial(width, height);
                   initial.fill(0xFF); // The client starts with a black screen
                   return initial;
               }()},
      rate_ctrl_{config.max_byterate, std::max<double>(config.delay, MIN_RATE_INTERVAL)}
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

    if (client_stopped_)
        return state::stopped;
    if (end_tick_ != 0 && feedback_.tick >= end_tick_)
        return state::finished;
    if (now - feedback_at_ > CLIENT_GONE)
        return state::client_gone;

    const auto byterate = static_cast<double>(rate_ctrl_.current_byterate());
    const double rate = std::min(FILL_SPEED * byterate, byterate + MAX_FILL);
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
        if (fb->session == config_.session && fb->tick == STOPPED)
            client_stopped_ = true;
        //  From an earlier session, or impossible
        if (fb->session != config_.session || fb->tick >= next_tick_ || fb->last_seq >= tracker_.next_seq())
            continue;
        ++stats_.feedbacks_processed;

        for (const auto &outcome : tracker_.process_feedback(*fb))
        {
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
        rate_ctrl_.update(now, reserve_in_danger());
    }
}

bool streaming_session::reserve_in_danger() const
{
    if (feedback_.tick == 0)
        return false; // Not started yet
    if (!client_moves_)
        return true; // The reserve is empty: a pause
    return std::ranges::any_of(tracker_.in_flight(),
                               [&](const auto &p)
                               {
                                   if (p.received)
                                       return false;
                                   const bool slow = p.sent_count == 1 && p.sent_at + LATER > newest_received_;
                                   return p.tick <= feedback_.tick + config_.delay / (slow ? SLOW_DANGER : LOST_DANGER);
                               });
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

bool streaming_session::read_until(uint32_t tick)
{
    while (!source_ended_ && read_until_ <= tick)
    {
        auto image = source_();
        if (!image)
        {
            source_ended_ = true;
            break;
        }
        const auto end = read_until_ + static_cast<uint32_t>(std::max<size_t>(image->ticks, 1));
        images_.push_back({std::move(*image), read_until_, end});
        read_until_ = end;
    }
    return tick < read_until_;
}

std::span<const uint8_t> streaming_session::sound_at(uint32_t tick)
{
    if (!read_until(tick))
        return {};
    const auto image = std::ranges::find_if(images_, [&](const auto &i) { return tick < i.end; });
    const std::span<const uint8_t> sound = image->content.sound;
    const size_t offset = (tick - image->start) * TICK_SAMPLES;
    return sound.size() < offset + TICK_SAMPLES ? std::span<const uint8_t>{} : sound.subspan(offset, TICK_SAMPLES);
}

void streaming_session::send(uint32_t tick, std::vector<uint8_t> video, double now)
{
    //  The room that the video leaves is for the sound of this tick, and of the next ones
    data_header header{.session = config_.session, .seq = tracker_.next_seq(), .tick = tick};
    std::vector<uint8_t> samples;
    size_t size = DATA_HEADER_SIZE + video.size();
    next_sound_ = std::max(next_sound_, tick);
    while (next_sound_ < tick + MAX_SOUND_TICKS && size + SOUND_BLOCK_SIZE <= MAX_PACKET_SIZE)
    {
        const auto sound = sound_at(next_sound_);
        if (sound.empty() && !samples.empty())
            break;
        if (samples.empty())
            header.sound_lead = static_cast<uint8_t>(sound.empty() ? 0 : next_sound_ - tick);
        samples.insert(samples.end(), sound.begin(), sound.end());
        size += sound.empty() ? 0 : SOUND_BLOCK_SIZE;
        ++next_sound_;
    }

    auto packet = serialize(header, samples, video);
    assert(packet.size() <= MAX_PACKET_SIZE);
    transport_->send(packet);
    send_now_ -= static_cast<double>(packet.size());
    stats_.bytes_sent += packet.size();
    tracker_.record_sent(tick, std::move(video), std::move(packet), now);
    last_packet_ = tick;
}

void streaming_session::send_tick(double now)
{
    if (!read_until(next_tick_))
    {
        end_tick_ = next_tick_++;
        next_sound_ = end_tick_ + MAX_SOUND_TICKS; // The end has no sound
        send(end_tick_, {}, now);
        return;
    }
    while (images_.front().end <= next_tick_)
        images_.pop_front();
    const auto &[content, start, end] = images_.front();
    if (start == next_tick_)
    {
        //  The longer the image stays, the more bytes the client has time to receive. The sound comes first
        const size_t ticks = end - start;
        const size_t bytes = rate_ctrl_.current_byterate() * ticks;
        const size_t sound = content.sound.empty() ? 0 : SOUND_BLOCK_SIZE * ticks;
        image_bytes_ = std::min(image_bytes_, MAX_SAVED) + (bytes > sound ? bytes - sound : 0);
    }

    for (size_t i = 0; i < MAX_PACKETS_PER_TICK; ++i)
    {
        const bool needs_sound = next_sound_ <= next_tick_ && !sound_at(next_tick_).empty();
        const bool needs_video =
            image_bytes_ >= (needs_sound ? MIN_VIDEO : MIN_VIDEO_ALONE) && tracker_.expected_screen() != content.image;
        //  The client has to know how far we are
        const bool overdue = next_tick_ - last_packet_ >= MAX_SOUND_TICKS;
        if ((!needs_sound && !needs_video && !overdue) || (i > 0 && !has_room()))
            break;

        const size_t max_video = MAX_VIDEO_SIZE - (needs_sound ? SOUND_BLOCK_SIZE : 0);
        const auto encode = [&](size_t budget)
        {
            bitmap screen = tracker_.expected_screen(); // encode_frame updates it
            return encode_frame(screen, content.image, codecs_, budget).get_video_encoded_data();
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
        send(next_tick_, std::move(video), now);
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
