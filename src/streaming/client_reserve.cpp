#include "client_reserve.hpp"

#include "../decoder.hpp"

#include <algorithm>
#include <limits>

namespace macflim
{

namespace
{

/// If nothing comes for that many ticks, don't wait for the reserve to be full
constexpr size_t QUIET_TICKS = 60;

} // namespace

client_reserve::client_reserve(uint16_t session, uint32_t delay, size_t capacity)
    : session_{session}, delay_{delay}, capacity_{capacity}, received_(HISTORY_BITS)
{
}

client_reserve::arrival client_reserve::receive(const data_view &packet)
{
    const auto seq = packet.header.seq;
    if (packet.header.session != session_ || seq == 0)
        return arrival::refused;
    if (received_[seq % HISTORY_BITS] == seq)
        return arrival::duplicate;
    if (packet.header.tick <= tick_ || seq < draw_seq_)
        return arrival::late;
    if (seq - next_seq_ >= capacity_)
        return arrival::refused;

    auto &kept = waiting_[seq];
    kept.video.assign(packet.video.begin(), packet.video.end());
    kept.sound.assign(packet.sound.begin(), packet.sound.end());
    kept.view = {packet.header, kept.sound, kept.video};

    received_[seq % HISTORY_BITS] = seq;
    last_seq_ = std::max(last_seq_, seq);
    last_tick_ = std::max(last_tick_, packet.header.tick);
    end_known_ |= packet.is_end();
    quiet_ = 0;
    return arrival::accepted;
}

bool client_reserve::may_advance()
{
    ++quiet_;
    if (last_tick_ <= tick_)
    {
        //  Pause, until the reserve is full again
        pauses_ += playing_;
        playing_ = false;
    }
    else if (!playing_)
    {
        //  The last ticks before the delay may have no packet of their own
        const bool full = last_tick_ + MAX_SOUND_TICKS - 1 >= tick_ + delay_ || last_seq_ + 1 - next_seq_ >= capacity_;
        //  After a cut, new packets may come before the lost ones are sent again
        const auto undrawn = std::ranges::count_if(waiting_, [](const auto &w) { return !w.second.drawn; });
        const bool holes = static_cast<uint32_t>(undrawn) != last_seq_ + 1 - draw_seq_;
        playing_ = ((full || end_known_) && !holes) || quiet_ > QUIET_TICKS;
    }
    return playing_;
}

bool client_reserve::play_tick(bitmap &screen)
{
    sound_.clear();
    if (ended_ || !may_advance())
        return false;

    ++tick_;
    for (auto it = waiting_.begin(); it != waiting_.end() && it->second.view.header.tick <= tick_;)
    {
        auto &[seq, packet] = *it;
        const auto &view = packet.view;
        if (!packet.drawn)
        {
            apply_delta(screen, packet.video);
            ended_ |= view.is_end();
            packet.drawn = true;
            draw_seq_ = seq + 1;
        }
        if (const auto samples = view.samples_at(tick_); !samples.empty())
            sound_.assign(samples.begin(), samples.end());
        //  As on the Mac, the sound that plays stays in memory
        const bool done = view.sound.empty() || view.header.tick + view.header.sound_lead + view.sound_ticks() <= tick_;
        it = done ? waiting_.erase(it) : std::next(it);
    }
    next_seq_ = waiting_.empty() ? draw_seq_ : std::min(draw_seq_, waiting_.begin()->first);
    return true;
}

feedback_packet client_reserve::make_feedback() const
{
    feedback_packet fb;
    fb.session = session_;
    fb.tick = tick_;
    fb.last_seq = last_seq_;
    const size_t used = last_seq_ + 1 - next_seq_;
    fb.room = static_cast<uint16_t>(
        std::min<size_t>(capacity_ > used ? capacity_ - used : 0, std::numeric_limits<uint16_t>::max()));
    for (uint32_t age = 0; age < HISTORY_BITS && age < last_seq_; ++age)
        if (received_[(last_seq_ - age) % HISTORY_BITS] == last_seq_ - age)
            fb.history[age / 8] |= static_cast<uint8_t>(1u << (age % 8));
    return fb;
}

} // namespace macflim
