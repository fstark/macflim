#pragma once

/// The client's side: packets wait here until the tick at which they play.
///
/// Used by flimplayer and by the tests. macstream/TeleFlim.c does the same on a Mac.

#include "protocol.hpp"

#include "../bitmap.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <vector>

namespace macflim
{

class client_reserve
{
  public:
    /// delay: ticks in reserve before we start. capacity: packets that fit in memory
    client_reserve(uint16_t session, uint32_t delay, size_t capacity);

    enum class arrival
    {
        accepted,
        duplicate,
        late,   // Its tick already started: ignored for ever
        refused // Not for this session, or no room
    };

    /// A packet arrived
    arrival receive(const data_view &packet);

    /// To call 60 times per second. Draws what has to be. Returns true if the flim advanced
    bool play_tick(bitmap &screen);

    /// The samples to play during this tick. Empty for silence
    [[nodiscard]] const std::vector<uint8_t> &sound() const
    {
        return sound_;
    }

    /// To send to the server several times per second
    [[nodiscard]] feedback_packet make_feedback() const;

    /// The tick on the screen. 0 before the start
    [[nodiscard]] uint32_t tick() const
    {
        return tick_;
    }
    /// How many ticks we could play if nothing else came
    [[nodiscard]] uint32_t ticks_in_reserve() const
    {
        return last_tick_ > tick_ ? last_tick_ - tick_ : 0;
    }
    /// Times the reserve was empty in the middle of the flim
    [[nodiscard]] size_t pauses() const
    {
        return pauses_;
    }
    [[nodiscard]] bool ended() const
    {
        return ended_;
    }

  private:
    /// A packet stays in memory until its image is drawn and its sound is played
    struct waiting_packet
    {
        std::vector<uint8_t> video;
        std::vector<uint8_t> sound;
        data_view view; // Into these two
        bool drawn = false;
    };

    [[nodiscard]] bool may_advance();

    uint16_t session_;
    uint32_t delay_;
    size_t capacity_;

    std::map<uint32_t, waiting_packet> waiting_; // By sequence number
    std::vector<uint32_t> received_;             // Sequence numbers received, by their low byte
    uint32_t next_seq_ = 1;                      // Everything before is out of memory, or lost
    uint32_t draw_seq_ = 1;                      // Everything before was drawn, or is lost
    uint32_t last_seq_ = 0;
    uint32_t last_tick_ = 0; // Latest tick for which we got something
    uint32_t tick_ = 0;
    std::vector<uint8_t> sound_;
    bool playing_ = false;
    bool ended_ = false;
    bool end_known_ = false;
    size_t quiet_ = 0; // Ticks since the last packet
    size_t pauses_ = 0;
};

} // namespace macflim
