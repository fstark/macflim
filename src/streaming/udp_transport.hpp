#pragma once

/// UDP transport implementation for the streaming protocol.
/// Wraps POSIX/Winsock2 sockets behind the transport interface, sending DATA and
/// HELLO_ACK packets to the client and receiving FEEDBACK packets non-blockingly.
///
/// The server creates this after receiving a HELLO from a client. The client address
/// is stored at construction time (from the source of the HELLO packet).

#include "transport.hpp"

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace macflim
{

/// Server-side UDP transport: sends packets to a known client, receives feedback.
class udp_transport final : public transport
{
  public:
    /// Construct a server transport bound to a local port.
    /// The client address is set when the first HELLO is received via wait_for_hello().
    explicit udp_transport(uint16_t local_port);

    /// Construct a server transport with a known client address (e.g. from a prior HELLO).
    udp_transport(uint16_t local_port, std::string_view client_host, uint16_t client_port);

    ~udp_transport() override;

    udp_transport(const udp_transport &) = delete;
    udp_transport &operator=(const udp_transport &) = delete;

    // --- transport interface ---

    void send(std::span<const uint8_t> packet) override;
    /// Answers again to a client that repeats its HELLO: it didn't get our answer.
    /// Ignores the other clients: they have to repeat their HELLO until their turn.
    [[nodiscard]] std::optional<feedback_packet> receive_feedback() override;

    // --- Server-side handshake ---

    /// The flims to offer. Whoever asks gets the list, even while another client plays.
    void set_catalogue(std::vector<flim_entry> flims, std::map<uint32_t, std::vector<uint8_t>> posters = {});

    /// Wait for a HELLO, and store the client address. Anything else is ignored.
    /// Can be called again after a session, for the next client.
    /// keep_waiting is asked several times per second. Returns nullopt when it says no.
    [[nodiscard]] std::optional<hello_packet> wait_for_hello(const std::function<bool()> &keep_waiting);

    /// Send a HELLO_ACK packet to the client, and remember it.
    void send_hello_ack(const hello_ack_packet &ack);

    /// True if a client address has been set (either via constructor or wait_for_hello).
    [[nodiscard]] bool has_client() const;

    /// The IP address of the client
    [[nodiscard]] std::string client_address() const;

    /// Our client says a new HELLO, or its computer says HELLO without other news: the session is over.
    /// wait_for_hello() will return that HELLO at once.
    [[nodiscard]] bool client_restarted() const;

  private:
    struct impl;
    std::unique_ptr<impl> impl_;
};

} // namespace macflim
