#pragma once

/// Abstract transport interface for streaming protocol packets.
/// Separates the session logic from the actual network I/O, enabling
/// in-process testing with a loopback transport and future UDP/serial implementations.

#include "protocol.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace macflim
{

/// Abstract bidirectional transport for the streaming protocol.
class transport
{
  public:
    virtual ~transport() = default;

    /// Send a packet to the client, as it is.
    virtual void send(std::span<const uint8_t> packet) = 0;

    /// Non-blocking receive of a feedback packet. Returns nullopt if nothing available.
    [[nodiscard]] virtual std::optional<feedback_packet> receive_feedback() = 0;
};

} // namespace macflim
