#pragma once

/// Server-side streaming session: reads images from a frame_source, encodes what is missing on the
/// client's screen, and sends it some time before it has to play.
///
/// The client is the clock: it tells which tick it plays, and we stay `delay` ticks ahead of it.
/// If it pauses, we wait. Packets that got lost are sent again while there is time.
///
/// The session is driven by step() calls, with the time as a parameter: it has no thread or timer.

#include "adaptive_rate_controller.hpp"
#include "client_state_tracker.hpp"
#include "frame_source.hpp"
#include "protocol.hpp"
#include "transport.hpp"

#include "../codec_spec.hpp"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <vector>

namespace macflim
{

/// Statistics exposed for monitoring and testing.
struct session_stats
{
    uint32_t packets_sent = 0; // Without counting those sent again
    size_t packets_resent = 0;
    size_t packets_lost = 0; // Never played by the client
    size_t bytes_sent = 0;
    uint32_t ticks_sent = 0;  // The last tick we sent
    uint32_t client_tick = 0; // The last tick that the client said it played
    size_t feedbacks_processed = 0;
    size_t current_byterate = 0;
    size_t in_flight = 0;
};

struct session_config
{
    size_t max_byterate = 0; // Bytes of sound and video per tick, on average
    uint32_t delay = 30;     // Ticks that the client has in reserve
    uint16_t session = 0;
};

/// Server-side streaming session orchestrator.
class streaming_session
{
  public:
    streaming_session(frame_source source, std::vector<codec_spec> codecs, const session_config &config,
                      std::shared_ptr<transport> transport, size_t width, size_t height);

    enum class state
    {
        streaming,
        finished,   // The client played everything
        stopped,    // The user doesn't want to see the rest
        client_gone // No news for a long time
    };

    /// Process feedback, and send what has to be. To call about once per tick.
    /// now: the time, in ticks (1/60 s).
    state step(double now);

    /// Current session statistics.
    [[nodiscard]] session_stats stats() const;

    /// What the client's screen should be once it has played all that we sent.
    [[nodiscard]] const bitmap &expected_screen() const;

  private:
    void process_pending_feedback(double now);
    void send_again(double now);
    /// Will the client soon play a tick for which it misses a packet?
    [[nodiscard]] bool reserve_in_danger() const;
    void send_tick(double now);
    void send(uint32_t tick, std::vector<uint8_t> video, double now);
    /// Reads the images up to the one of this tick. False if the flim ends before
    bool read_until(uint32_t tick);
    /// The samples of a tick. Empty if there are none
    [[nodiscard]] std::span<const uint8_t> sound_at(uint32_t tick);

    /// The tick that the client is playing now, as far as we know
    [[nodiscard]] double client_tick(double now) const;
    /// Is there room on the client for one more packet?
    [[nodiscard]] bool has_room() const;

    frame_source source_;
    std::vector<codec_spec> codecs_;
    session_config config_;
    std::shared_ptr<transport> transport_; // The next session will use it too

    client_state_tracker tracker_;
    adaptive_rate_controller rate_ctrl_;

    /// An image of the flim, and when it shows
    struct placed_image
    {
        timed_image content;
        uint32_t start;
        uint32_t end; // Excluded
    };

    //  The image of next_tick_, then those that we read to send their sound early
    std::deque<placed_image> images_;
    bool source_ended_ = false;
    uint32_t read_until_ = 1; // First tick that we haven't read
    uint32_t next_tick_ = 1;
    uint32_t next_sound_ = 1;  // First tick whose sound wasn't sent
    uint32_t last_packet_ = 0; // Tick of the last packet
    size_t image_bytes_ = 0;   // of video that we can still send for it
    uint32_t end_tick_ = 0;    // 0 until we sent the end

    //  What the client said last
    feedback_packet feedback_;
    double feedback_at_ = 0;
    double newest_received_ = -1000; // When we sent the latest packet that the client has
    bool client_moves_ = false;
    bool client_stopped_ = false;

    double last_step_ = 0;
    bool started_ = false;
    double send_now_ = 0; // Bytes we can send without flooding the client

    session_stats stats_;
};

} // namespace macflim
