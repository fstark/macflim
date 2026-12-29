#include "udp_transport.hpp"

#include "protocol.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <format>
#include <map>
#include <stdexcept>
#include <thread>
#include <utility>
#include <vector>

// --- Platform abstraction ---

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#ifdef _MSC_VER
#pragma comment(lib, "ws2_32.lib") // MinGW ignores it: the Makefile links ws2_32
#endif

namespace
{
using socket_t = SOCKET;
constexpr socket_t INVALID_SOCK = INVALID_SOCKET;

void platform_init()
{
    static bool done = false;
    if (!done)
    {
        WSADATA wsa;
        if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0)
            throw std::runtime_error("WSAStartup failed");
        done = true;
    }
}

void platform_close(socket_t s)
{
    closesocket(s);
}

void platform_set_nonblocking(socket_t s)
{
    u_long mode = 1;
    if (ioctlsocket(s, FIONBIO, &mode) != 0)
        throw std::runtime_error(std::format("ioctlsocket failed: {}", WSAGetLastError()));
}

int platform_last_error()
{
    return WSAGetLastError();
}

bool platform_would_block(int err)
{
    //  WSAECONNRESET: an earlier packet reached a computer where nobody listens any more
    return err == WSAEWOULDBLOCK || err == WSAECONNRESET;
}

} // namespace

#else
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

namespace
{
using socket_t = int;
constexpr socket_t INVALID_SOCK = -1;

void platform_init()
{
    // No-op on POSIX
}

void platform_close(socket_t s)
{
    ::close(s);
}

void platform_set_nonblocking(socket_t s)
{
    int flags = fcntl(s, F_GETFL, 0);
    if (flags < 0 || fcntl(s, F_SETFL, flags | O_NONBLOCK) < 0)
        throw std::runtime_error(std::format("fcntl failed: {}", strerror(errno)));
}

int platform_last_error()
{
    return errno;
}

bool platform_would_block(int err)
{
    return err == EAGAIN || err == EWOULDBLOCK;
}

} // namespace
#endif

// --- Implementation ---

namespace macflim
{

struct udp_transport::impl
{
    socket_t sock = INVALID_SOCK;
    sockaddr_in client_addr = {};
    bool has_client = false;
    uint16_t client_number = 0;     // Which the client chose for this HELLO
    std::vector<uint8_t> hello_ack; // To send again, until the client gets it
    std::vector<flim_entry> catalogue;
    std::map<uint32_t, std::vector<uint8_t>> posters; // By id of the flim

    //  HELLOs from the computer of the client since its last feedback. A client that plays sends
    //  several feedbacks per second, and a new one sends one HELLO per second
    int new_hellos = 0;
    std::optional<hello_packet> next_hello; // Of the client that restarted
    sockaddr_in next_addr = {};
    static constexpr int RESTARTED = 2;

    static constexpr size_t MAX_PACKET = 65536;

    impl(uint16_t local_port)
    {
        platform_init();
        sock = ::socket(AF_INET, SOCK_DGRAM, 0);
        if (sock == INVALID_SOCK)
            throw std::runtime_error("socket() failed");

        //  Allow address reuse for quick restart
        int reuse = 1;
        setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char *>(&reuse), sizeof(reuse));

        sockaddr_in local_addr = {};
        local_addr.sin_family = AF_INET;
        local_addr.sin_addr.s_addr = INADDR_ANY;
        local_addr.sin_port = htons(local_port);

        if (::bind(sock, reinterpret_cast<sockaddr *>(&local_addr), sizeof(local_addr)) < 0)
            throw std::runtime_error(std::format("bind() to port {} failed", local_port));

        platform_set_nonblocking(sock);
    }

    ~impl()
    {
        if (sock != INVALID_SOCK)
            platform_close(sock);
    }

    void set_client(std::string_view host, uint16_t port)
    {
        client_addr = {};
        client_addr.sin_family = AF_INET;
        client_addr.sin_port = htons(port);
        if (inet_pton(AF_INET, std::string(host).c_str(), &client_addr.sin_addr) != 1)
            throw std::runtime_error(std::format("Invalid client address: {}", host));
        has_client = true;
    }

    void send_to(std::span<const uint8_t> data, sockaddr_in addr)
    {
        ::sendto(sock, reinterpret_cast<const char *>(data.data()), data.size(), 0, reinterpret_cast<sockaddr *>(&addr),
                 sizeof(addr));
    }

    void send_to_client(std::span<const uint8_t> data)
    {
        if (!has_client)
            throw std::runtime_error("No client address set");
        send_to(data, client_addr);
    }

    void answer(const list_packet &request, const sockaddr_in &from)
    {
        catalogue_packet page;
        page.total = static_cast<uint16_t>(std::min<size_t>(catalogue.size(), UINT16_MAX));
        page.first = std::min(request.first, page.total);
        const auto count = std::min<size_t>(page.total - page.first, MAX_FLIMS_PER_PACKET);
        page.flims.assign(catalogue.begin() + page.first, catalogue.begin() + page.first + count);
        send_to(serialize(page), from);
    }

    //  Anyone can ask about the flims, at any time. False if this packet is something else
    bool answer_question(const uint8_t *data, size_t size, const sockaddr_in &from)
    {
        if (const auto list = parse_list(data, size))
            answer(*list, from);
        else if (const auto request = parse_poster(data, size))
        {
            const auto it = posters.find(request->flim);
            send_to(serialize(image_packet{.flim = request->flim,
                                           .poster = it == posters.end() ? std::vector<uint8_t>{} : it->second}),
                    from);
        }
        else
            return false;
        return true;
    }

    //  Non-blocking receive. Returns the number of bytes read, or 0 if nothing available.
    //  Stores the sender address in from_addr.
    ssize_t recv_from(uint8_t *buf, size_t buf_size, sockaddr_in &from_addr)
    {
        socklen_t addr_len = sizeof(from_addr);
        auto n = ::recvfrom(sock, reinterpret_cast<char *>(buf), buf_size, 0, reinterpret_cast<sockaddr *>(&from_addr),
                            &addr_len);
        if (n < 0)
        {
            if (platform_would_block(platform_last_error()))
                return 0;
            throw std::runtime_error("recvfrom() failed");
        }
        return n;
    }
};

// --- Constructors ---

udp_transport::udp_transport(uint16_t local_port) : impl_{std::make_unique<impl>(local_port)} {}

udp_transport::udp_transport(uint16_t local_port, std::string_view client_host, uint16_t client_port)
    : impl_{std::make_unique<impl>(local_port)}
{
    impl_->set_client(client_host, client_port);
}

udp_transport::~udp_transport() = default;

// --- transport interface ---

void udp_transport::send(std::span<const uint8_t> packet)
{
    impl_->send_to_client(packet);
}

std::optional<feedback_packet> udp_transport::receive_feedback()
{
    std::array<uint8_t, impl::MAX_PACKET> buf;
    sockaddr_in from;
    while (auto n = impl_->recv_from(buf.data(), buf.size(), from))
    {
        if (impl_->answer_question(buf.data(), static_cast<size_t>(n), from))
            continue;
        const auto &client = impl_->client_addr;
        if (from.sin_addr.s_addr != client.sin_addr.s_addr)
            continue;
        const bool same_port = from.sin_port == client.sin_port;
        if (auto fb = parse_feedback(buf.data(), static_cast<size_t>(n)); fb && same_port)
        {
            impl_->hello_ack.clear();
            impl_->new_hellos = 0;
            impl_->next_hello.reset();
            return fb;
        }
        if (auto hello = parse_hello(buf.data(), static_cast<size_t>(n)))
        {
            const bool same_hello = same_port && hello->session == impl_->client_number;
            if (same_hello && !impl_->hello_ack.empty())
                impl_->send_to_client(impl_->hello_ack);
            else if ((same_port && !same_hello) || ++impl_->new_hellos >= impl::RESTARTED)
            {
                impl_->next_hello = hello;
                impl_->next_addr = from;
            }
        }
    }
    return std::nullopt;
}

// --- Server-side handshake ---

std::optional<hello_packet> udp_transport::wait_for_hello(const std::function<bool()> &keep_waiting)
{
    const auto meet = [&](const hello_packet &hello, const sockaddr_in &addr)
    {
        impl_->client_addr = addr;
        impl_->client_number = hello.session;
        impl_->has_client = true;
        impl_->hello_ack.clear();
        impl_->new_hellos = 0;
        impl_->next_hello.reset();
    };

    if (const auto hello = impl_->next_hello)
    {
        meet(*hello, impl_->next_addr);
        return hello;
    }

    std::array<uint8_t, impl::MAX_PACKET> buf;
    sockaddr_in from;
    while (keep_waiting())
    {
        auto n = impl_->recv_from(buf.data(), buf.size(), from);
        if (n == 0)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            continue;
        }
        if (auto hello = parse_hello(buf.data(), static_cast<size_t>(n)))
        {
            meet(*hello, from);
            return hello;
        }
        impl_->answer_question(buf.data(), static_cast<size_t>(n), from);
    }
    return std::nullopt;
}

void udp_transport::set_catalogue(std::vector<flim_entry> flims, std::map<uint32_t, std::vector<uint8_t>> posters)
{
    impl_->posters = std::move(posters);
    impl_->catalogue = std::move(flims);
}

void udp_transport::send_hello_ack(const hello_ack_packet &ack)
{
    impl_->hello_ack = serialize(ack);
    impl_->send_to_client(impl_->hello_ack);
}

bool udp_transport::has_client() const
{
    return impl_->has_client;
}

std::string udp_transport::client_address() const
{
    std::array<char, INET_ADDRSTRLEN> text = {};
    inet_ntop(AF_INET, &impl_->client_addr.sin_addr, text.data(), text.size());
    return text.data();
}

bool udp_transport::client_restarted() const
{
    return impl_->next_hello.has_value();
}

} // namespace macflim
