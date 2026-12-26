#pragma once

#include <cstddef>

namespace macflim
{

/// Adjusts the byte rate to what the network and the client can take.
///
/// Losses alone say little: when packets get lost at random, sending less doesn't help, and they are
/// sent again in time. What matters is the reserve of the client. When it shrinks, packets come later
/// than they are played: the network, or the client, is too slow for this byte rate.
/// So: quickly down when the reserve is in danger, slowly up the rest of the time.
class adaptive_rate_controller
{
  public:
    /// interval: ticks between two changes. The effect of a change shows after about the delay of the client
    adaptive_rate_controller(size_t max_byterate, double interval);

    /// To call with each news from the client. in_danger: its reserve is nearly empty
    void update(double now, bool in_danger);

    /// Bytes per tick
    [[nodiscard]] size_t current_byterate() const;

  private:
    size_t max_byterate_;
    size_t min_byterate_;
    size_t current_byterate_;
    double interval_;
    double last_change_ = 0;
};

} // namespace macflim
