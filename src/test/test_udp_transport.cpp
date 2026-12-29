#include "../doctest.h"

#include "../streaming/protocol.hpp"
#include "../streaming/udp_transport.hpp"

#include <array>
#include <chrono>
#include <cstring>
#include <thread>

using namespace macflim;

// Helper: pick a port unlikely to conflict (high ephemeral range)
static uint16_t test_port(int offset)
{
    return static_cast<uint16_t>(49200 + offset);
}

// ---------------------------------------------------------------------------
// Platform socket helpers for client-side operations in tests
// ---------------------------------------------------------------------------

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
using socket_t = SOCKET;
static void close_sock(socket_t s)
{
    closesocket(s);
}
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
using socket_t = int;
static void close_sock(socket_t s)
{
    ::close(s);
}
#endif

namespace
{

/// Minimal "client" — a raw UDP socket that sends HELLO and receives DATA/HELLO_ACK.
struct test_client
{
    socket_t sock;
    sockaddr_in server_addr;

    test_client(uint16_t server_port)
    {
        sock = ::socket(AF_INET, SOCK_DGRAM, 0);
        server_addr = {};
        server_addr.sin_family = AF_INET;
        server_addr.sin_port = htons(server_port);
        inet_pton(AF_INET, "127.0.0.1", &server_addr.sin_addr);
    }

    ~test_client()
    {
        close_sock(sock);
    }

    void send_bytes(const std::vector<uint8_t> &data)
    {
        ::sendto(sock, reinterpret_cast<const char *>(data.data()), data.size(), 0,
                 reinterpret_cast<sockaddr *>(&server_addr), sizeof(server_addr));
    }

    std::vector<uint8_t> recv_bytes(size_t timeout_ms = 500)
    {
        //  Set receive timeout
        struct timeval tv;
        tv.tv_sec = static_cast<long>(timeout_ms / 1000);
        tv.tv_usec = static_cast<long>((timeout_ms % 1000) * 1000);
        setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char *>(&tv), sizeof(tv));

        std::array<uint8_t, 2048> buf;
        auto n = ::recv(sock, reinterpret_cast<char *>(buf.data()), buf.size(), 0);
        if (n <= 0)
            return {};
        return {buf.begin(), buf.begin() + n};
    }
};

} // namespace

// ---------------------------------------------------------------------------
// Tests
// ---------------------------------------------------------------------------

TEST_CASE("udp_transport — construct and has_client")
{
    udp_transport tp(test_port(0));
    CHECK_FALSE(tp.has_client());
}

TEST_CASE("udp_transport — construct with client address")
{
    udp_transport tp(test_port(1), "127.0.0.1", 12345);
    CHECK(tp.has_client());
}

TEST_CASE("udp_transport — send a packet to client")
{
    uint16_t port = test_port(2);
    udp_transport tp(port, "127.0.0.1", port + 100);

    //  Create a client socket bound to port+100 to receive the packet
    socket_t client_sock = ::socket(AF_INET, SOCK_DGRAM, 0);
    sockaddr_in client_addr = {};
    client_addr.sin_family = AF_INET;
    client_addr.sin_port = htons(port + 100);
    client_addr.sin_addr.s_addr = INADDR_ANY;
    ::bind(client_sock, reinterpret_cast<sockaddr *>(&client_addr), sizeof(client_addr));

    //  Set receive timeout
    struct timeval tv;
    tv.tv_sec = 1;
    tv.tv_usec = 0;
    setsockopt(client_sock, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char *>(&tv), sizeof(tv));

    std::vector<uint8_t> video = {0x00, 0x00, 0x00, 0x01, 0xAA, 0xBB};
    tp.send(serialize({.session = 1, .seq = 42, .tick = 7}, {}, video));

    //  Receive and parse
    std::array<uint8_t, 2048> buf;
    auto n = ::recv(client_sock, reinterpret_cast<char *>(buf.data()), buf.size(), 0);
    REQUIRE(n > 0);

    auto parsed = parse_data(buf.data(), static_cast<size_t>(n));
    REQUIRE(parsed.has_value());
    CHECK(parsed->header.seq == 42);
    CHECK(parsed->header.tick == 7);
    CHECK(parsed->video.size() == 6);

    close_sock(client_sock);
}

/// Says hello, and waits until the server knows us
static void meet(udp_transport &tp, test_client &client)
{
    client.send_bytes(serialize(hello_packet{}));
    REQUIRE(tp.wait_for_hello([] { return true; }).has_value());
}

TEST_CASE("udp_transport — receive feedback from client")
{
    uint16_t port = test_port(3);
    udp_transport tp(port);
    test_client client(port);
    meet(tp, client);

    CHECK_FALSE(tp.receive_feedback().has_value());

    feedback_packet fb;
    fb.last_seq = 99;
    fb.history.fill(0xFF);
    client.send_bytes(serialize(fb));

    //  Somebody else
    test_client stranger(port);
    fb.last_seq = 1000;
    stranger.send_bytes(serialize(fb));

    std::this_thread::sleep_for(std::chrono::milliseconds(50));

    auto received = tp.receive_feedback();
    REQUIRE(received.has_value());
    CHECK(received->last_seq == 99);
    CHECK(received->history[0] == 0xFF);
    CHECK_FALSE(tp.receive_feedback().has_value());
}

TEST_CASE("udp_transport — send hello_ack")
{
    uint16_t port = test_port(4);
    test_client client(port);

    //  Bind client to a known port so the server can send back
    socket_t client_sock = ::socket(AF_INET, SOCK_DGRAM, 0);
    sockaddr_in client_addr = {};
    client_addr.sin_family = AF_INET;
    client_addr.sin_port = htons(port + 100);
    client_addr.sin_addr.s_addr = INADDR_ANY;
    ::bind(client_sock, reinterpret_cast<sockaddr *>(&client_addr), sizeof(client_addr));

    struct timeval tv;
    tv.tv_sec = 1;
    tv.tv_usec = 0;
    setsockopt(client_sock, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char *>(&tv), sizeof(tv));

    //  Create transport with known client
    udp_transport tp(port, "127.0.0.1", port + 100);

    hello_ack_packet ack;
    ack.width = 512;
    ack.height = 342;
    ack.byterate = 6000;
    ack.num_codecs = 2;
    ack.codecs[0] = 0x01;
    ack.codecs[1] = 0x02;
    tp.send_hello_ack(ack);

    //  Receive and parse
    std::array<uint8_t, 2048> buf;
    auto n = ::recv(client_sock, reinterpret_cast<char *>(buf.data()), buf.size(), 0);
    REQUIRE(n > 0);

    auto parsed = parse_hello_ack(buf.data(), static_cast<size_t>(n));
    REQUIRE(parsed.has_value());
    CHECK(parsed->width == 512);
    CHECK(parsed->height == 342);
    CHECK(parsed->byterate == 6000);
    CHECK(parsed->num_codecs == 2);

    close_sock(client_sock);
}

TEST_CASE("udp_transport — wait_for_hello")
{
    uint16_t port = test_port(5);

    //  Start a thread that will send a HELLO after a short delay
    std::thread sender(
        [port]
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            test_client client(port);
            client.send_bytes({'h', 'i'}); // Not a HELLO: ignored
            hello_packet hello;
            hello.width = 512;
            hello.height = 342;
            hello.byterate = 6000;
            hello.num_codecs = 1;
            hello.codecs[0] = 0x02;
            client.send_bytes(serialize(hello));
        });

    udp_transport tp(port);
    CHECK_FALSE(tp.has_client());

    auto answer = tp.wait_for_hello([] { return true; });
    REQUIRE(answer.has_value());
    const auto &hello = *answer;
    CHECK(tp.has_client());
    CHECK(hello.width == 512);
    CHECK(hello.height == 342);
    CHECK(hello.byterate == 6000);
    CHECK(hello.num_codecs == 1);
    CHECK(hello.codecs[0] == 0x02);

    sender.join();
}

TEST_CASE("udp_transport — stops waiting when asked")
{
    udp_transport tp(test_port(7));
    int asked = 0;
    CHECK_FALSE(tp.wait_for_hello([&] { return ++asked < 5; }).has_value());
    CHECK_FALSE(tp.has_client());
}

TEST_CASE("udp_transport — answers again to a repeated HELLO, and reads the feedback behind it")
{
    uint16_t port = test_port(6);
    udp_transport tp(port);
    test_client client(port);
    meet(tp, client);

    hello_ack_packet ack;
    ack.session = 1234;
    tp.send_hello_ack(ack);
    CHECK(client.recv_bytes() == serialize(ack));

    client.send_bytes(serialize(hello_packet{}));
    client.send_bytes({1, 2, 3});
    feedback_packet fb;
    fb.last_seq = 5;
    client.send_bytes(serialize(fb));
    std::this_thread::sleep_for(std::chrono::milliseconds(50));

    auto received = tp.receive_feedback();
    REQUIRE(received.has_value());
    CHECK(received->last_seq == 5);
    CHECK(client.recv_bytes() == serialize(ack));

    //  It got our answer: another HELLO is late, or from a client that restarted
    client.send_bytes(serialize(hello_packet{}));
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    CHECK_FALSE(tp.receive_feedback().has_value());
    CHECK(client.recv_bytes(100).empty());
    CHECK_FALSE(tp.client_restarted());
}

TEST_CASE("udp_transport — a client that restarts, and one that waits for its turn")
{
    uint16_t port = test_port(8);
    udp_transport tp(port);
    test_client client(port);
    meet(tp, client);
    tp.send_hello_ack({});
    CHECK(tp.client_address() == "127.0.0.1");

    const auto receive_all = [&]
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        while (tp.receive_feedback())
            ;
    };

    //  Another one on the same computer, while the first one plays
    test_client other(port);
    hello_packet hello;
    hello.width = 640;
    for (int i = 0; i < 5; ++i)
    {
        other.send_bytes(serialize(hello));
        client.send_bytes(serialize(feedback_packet{}));
    }
    receive_all();
    CHECK_FALSE(tp.client_restarted());

    //  The first one is silent now
    other.send_bytes(serialize(hello));
    receive_all();
    CHECK_FALSE(tp.client_restarted());
    other.send_bytes(serialize(hello));
    receive_all();
    CHECK(tp.client_restarted());

    //  Its HELLO isn't lost, and we now talk to it
    const auto next = tp.wait_for_hello([] { return false; });
    REQUIRE(next.has_value());
    CHECK(next->width == 640);
    CHECK_FALSE(tp.client_restarted());
    hello_ack_packet ack;
    ack.session = 77;
    tp.send_hello_ack(ack);
    CHECK(other.recv_bytes() == serialize(ack));
}

TEST_CASE("udp_transport — the same client chooses another flim, and anybody can read the list")
{
    uint16_t port = test_port(9);
    udp_transport tp(port);
    std::vector<flim_entry> flims;
    for (uint32_t i = 0; i < 40; ++i)
        flims.push_back({.id = i + 1, .title = "flim"});
    const std::vector<uint8_t> poster(POSTER_SIZE, 0x55);
    tp.set_catalogue(flims, {{3, poster}});

    test_client client(port);
    test_client other(port);
    client.send_bytes(serialize(list_packet{}));
    client.send_bytes(serialize(hello_packet{.session = 5, .flim = 3}));
    const auto hello = tp.wait_for_hello([] { return true; });
    REQUIRE(hello.has_value());
    CHECK(hello->flim == 3);
    auto answer = client.recv_bytes();
    auto page = parse_catalogue(answer.data(), answer.size());
    REQUIRE(page.has_value());
    CHECK(page->total == 40);
    CHECK(page->flims.size() == MAX_FLIMS_PER_PACKET);

    //  Posters, even while a flim plays
    other.send_bytes(serialize(poster_packet{.flim = 3}));
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    CHECK_FALSE(tp.receive_feedback().has_value());
    answer = other.recv_bytes();
    auto image = parse_image(answer.data(), answer.size());
    REQUIRE(image.has_value());
    CHECK(image->flim == 3);
    CHECK(image->poster == poster);
    other.send_bytes(serialize(poster_packet{.flim = 4}));
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    CHECK_FALSE(tp.receive_feedback().has_value());
    answer = other.recv_bytes();
    image = parse_image(answer.data(), answer.size());
    REQUIRE(image.has_value());
    CHECK(image->flim == 4);
    CHECK(image->poster.empty());

    tp.send_hello_ack({.session = 100});
    client.send_bytes(serialize(feedback_packet{.session = 100}));
    other.send_bytes(serialize(list_packet{.first = 30}));
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    CHECK(tp.receive_feedback().has_value());
    CHECK_FALSE(tp.receive_feedback().has_value());
    answer = other.recv_bytes();
    page = parse_catalogue(answer.data(), answer.size());
    REQUIRE(page.has_value());
    CHECK(page->first == 30);
    CHECK(page->flims.size() == 10);
    CHECK(page->flims[0].id == 31);

    //  The same HELLO again is only late, but another one is a new choice: no need to wait
    client.send_bytes(serialize(hello_packet{.session = 5, .flim = 3}));
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    CHECK_FALSE(tp.receive_feedback().has_value());
    CHECK_FALSE(tp.client_restarted());
    client.send_bytes(serialize(hello_packet{.session = 6, .flim = 8}));
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    CHECK_FALSE(tp.receive_feedback().has_value());
    REQUIRE(tp.client_restarted());
    CHECK(tp.wait_for_hello([] { return false; })->flim == 8);
}
