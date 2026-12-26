#include "adaptive_rate_controller.hpp"

#include <algorithm>

namespace macflim
{

namespace
{

/// The sound takes 376 bytes per tick. With less than this, the picture would hardly change
constexpr size_t MIN_BYTERATE = 500;

} // namespace

adaptive_rate_controller::adaptive_rate_controller(size_t max_byterate, double interval)
    : max_byterate_{max_byterate}, min_byterate_{std::min(MIN_BYTERATE, max_byterate)},
      current_byterate_{std::max(max_byterate * 3 / 4, min_byterate_)}, interval_{interval}
{
}

void adaptive_rate_controller::update(double now, bool in_danger)
{
    if (now - last_change_ < interval_)
        return;
    last_change_ = now;
    current_byterate_ = in_danger ? std::max(min_byterate_, current_byterate_ * 7 / 10)
                                  : std::min(max_byterate_, current_byterate_ * 105 / 100 + 1);
}

size_t adaptive_rate_controller::current_byterate() const
{
    return current_byterate_;
}

} // namespace macflim
