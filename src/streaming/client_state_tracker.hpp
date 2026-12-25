#pragma once

#include "../bitmap.hpp"

#include "protocol.hpp"

#include <cstdint>
#include <deque>
#include <vector>

namespace macflim
{

/// Knows what is on the client's screen, and what will be once it has played everything we sent.
///
/// The server encodes against expected_screen(). Each packet we sent is in one of three states:
/// waiting (we don't know yet), received (it will be played for sure), or lost (its tick started
/// before it arrived: the client ignores it for ever). When one is lost, the screen is computed
/// again without it, so the next packets repair it.
class client_state_tracker
{
  public:
    explicit client_state_tracker(bitmap initial_screen);

    /// What the client's screen will be after all the packets we sent, without the lost ones.
    [[nodiscard]] const bitmap &expected_screen() const;

    /// A packet we sent, and that the client may still need
    struct sent_packet
    {
        uint32_t seq = 0;
        uint32_t tick = 0;           // When the client plays it
        std::vector<uint8_t> video;  // What it draws
        std::vector<uint8_t> packet; // To send it again
        double sent_at = 0;          // The last time we sent it
        size_t sent_count = 1;
        bool received = false;
    };

    /// Record that we just sent a packet. Packets are numbered from 1.
    void record_sent(uint32_t tick, std::vector<uint8_t> video, std::vector<uint8_t> packet = {}, double now = 0);

    /// What happened to a packet
    struct outcome
    {
        bool played = false;   // or it will be
        size_t sent_count = 1; // more than 1: the network lost it at least once
        size_t video_size = 0;
    };

    /// Process client feedback. Returns the packets for which we now know what happened, in the order they were sent.
    std::vector<outcome> process_feedback(const feedback_packet &feedback);

    /// Sequence number of the next record_sent().
    [[nodiscard]] uint32_t next_seq() const;

    /// Packets sent, for which we don't know everything yet. Those received may still be here.
    [[nodiscard]] std::deque<sent_packet> &in_flight();
    [[nodiscard]] const std::deque<sent_packet> &in_flight() const;

  private:
    bitmap confirmed_; // The screen after all the packets before in_flight_
    bitmap expected_;
    uint32_t next_seq_ = 1;
    std::deque<sent_packet> in_flight_;
};

} // namespace macflim
