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
    if (packet.header.tick <= tick_ || seq < next_seq_)
        return arrival::late;
    if (seq - next_seq_ >= capacity_)
        return arrival::refused;

    waiting_[seq] = {packet.header.tick,
                     {packet.video.begin(), packet.video.end()},
                     {packet.samples.begin(), packet.samples.end()},
                     packet.is_end()};
    received_[seq % HISTORY_BITS] = seq;
    last_seq_ = std::max(last_seq_, seq);
    last_tick_ = std::max(last_tick_, packet.header.tick);
    end_known_ |= packet.is_end();
    quiet_ = 0;
    return arrival::accepted;
}

bool client_reserve::play_tick(bitmap &screen)
{
    sound_.clear();
    if (ended_)
        return false;

    ++quiet_;
    if (!playing_)
    {
        const bool full = ticks_in_reserve() >= delay_ || last_seq_ + 1 - next_seq_ >= capacity_;
        //  After a cut, new packets may come before the lost ones are sent again
        const bool holes = waiting_.size() != last_seq_ + 1 - next_seq_;
        if (waiting_.empty() || !(((full || end_known_) && !holes) || quiet_ > QUIET_TICKS))
            return false;
        playing_ = true;
    }
    if (waiting_.empty())
    {
        //  Pause, until the reserve is full again
        playing_ = false;
        ++pauses_;
        return false;
    }

    ++tick_;
    while (!waiting_.empty() && waiting_.begin()->second.tick <= tick_)
    {
        auto &[seq, packet] = *waiting_.begin();
        if (packet.tick == tick_ && !packet.sound.empty())
            sound_ = std::move(packet.sound);
        apply_delta(screen, packet.video);
        ended_ |= packet.end;
        next_seq_ = seq + 1;
        waiting_.erase(waiting_.begin());
    }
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
