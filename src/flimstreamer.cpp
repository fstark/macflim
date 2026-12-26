/// flimstreamer — streaming server for .flim files over UDP.
///
/// Usage:
///   flimstreamer [--port <port>] [--byterate <n>] <file.flim>
///
/// --byterate: bytes of sound and picture per tick, instead of what the client asks for.
///
/// Loads a .flim file, waits for a client HELLO on the given UDP port (default 5004),
/// then stays half a second ahead of what the client plays. See docs/STREAMING-SOUND.md.
/// Serves one client after the other, until Ctrl-C.

#include "codec_spec.hpp"
#include "flim.hpp"
#include "streaming/flim_source.hpp"
#include "streaming/protocol.hpp"
#include "streaming/streaming_session.hpp"
#include "streaming/udp_transport.hpp"

#include <chrono>
#include <csignal>
#include <cstdlib>
#include <format>
#include <iostream>
#include <memory>
#include <random>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace macflim
{

namespace
{

volatile std::sig_atomic_t g_running = 1;

void signal_handler(int /*sig*/)
{
    g_running = 0;
}

constexpr uint16_t DEFAULT_PORT = 5004;
constexpr uint32_t MAX_DELAY = 600; // 10 seconds

struct server_config
{
    uint16_t port = DEFAULT_PORT;
    size_t max_byterate = 0; // 0 = what the client asks for
    std::string flim_path;
};

server_config parse_args(int argc, char **argv)
{
    server_config config;
    for (int i = 1; i < argc; ++i)
    {
        std::string_view arg = argv[i];
        if (arg == "--port" && i + 1 < argc)
            config.port = static_cast<uint16_t>(std::stoi(argv[++i]));
        else if (arg == "--byterate" && i + 1 < argc)
            config.max_byterate = static_cast<size_t>(std::stoi(argv[++i]));
        else if (!arg.starts_with("-"))
            config.flim_path = arg;
    }

    if (config.flim_path.empty())
        throw std::runtime_error("Usage: flimstreamer [--port <port>] [--byterate <n>] <file.flim>");

    return config;
}

/// Read flim info (dimensions, byterate) without decoding frames.
flim_info read_flim_info(std::string_view path)
{
    file_handle fh(path, "rb");
    flim fl;
    fl.read(fh);

    auto *info_data = fl.find_component_data(component_type::info);
    if (!info_data)
        throw std::runtime_error("Flim file has no info component");

    flim_info info;
    info.deserialize(info_data->data(), info_data->size());
    return info;
}

/// Build codec specs from the client's HELLO request.
std::vector<codec_spec> build_codecs(const hello_packet &hello, size_t width, size_t height)
{
    std::vector<codec_spec> codecs;
    for (size_t i = 0; i < hello.num_codecs; ++i)
    {
        uint8_t sig = hello.codecs[i];
        for (const auto &entry : codec_table)
        {
            if (entry.signature == sig)
            {
                codecs.push_back({entry.signature, entry.penalty, entry.factory(width, height)});
                break;
            }
        }
    }

    //  Fallback: if client requested nothing usable, use z32
    if (codecs.empty())
        codecs.push_back(make_codec("z32", width, height));

    return codecs;
}

/// Plays the flim to the client that just said hello
void serve_client(const server_config &config, const flim_info &info, const std::shared_ptr<udp_transport> &tp,
                  const hello_packet &hello)
{
    std::clog << std::format("Client connected from {}: {}x{}, byterate {}, {} codecs, delay {} ticks\n",
                             tp->client_address(), hello.width, hello.height, hello.byterate, hello.num_codecs,
                             hello.delay);

    auto codecs = build_codecs(hello, info.width, info.height);
    auto source = make_flim_source(config.flim_path);

    //  What the client asks for, unless we were told otherwise. More than the flim has would be useless
    const size_t wanted = config.max_byterate > 0 ? config.max_byterate : hello.byterate;
    const size_t byterate = std::min<size_t>(wanted, info.byterate);

    session_config sc;
    sc.max_byterate = byterate;
    sc.delay = std::clamp<uint32_t>(hello.delay, 1, MAX_DELAY);
    sc.session = static_cast<uint16_t>(std::random_device{}() % 65535 + 1);

    hello_ack_packet ack;
    ack.width = info.width;
    ack.height = info.height;
    ack.byterate = static_cast<uint16_t>(byterate);
    ack.num_codecs = static_cast<uint8_t>(codecs.size());
    for (size_t i = 0; i < codecs.size(); ++i)
        ack.codecs[i] = codecs[i].signature;
    ack.delay = static_cast<uint16_t>(sc.delay);
    ack.session = sc.session;
    tp->send_hello_ack(ack);
    std::clog << std::format("Session {}: {} codecs, byterate {}, delay {} ticks\n", sc.session, codecs.size(),
                             byterate, sc.delay);

    streaming_session session(std::move(source), std::move(codecs), sc, tp, info.width, info.height);

    const auto start = std::chrono::steady_clock::now();
    auto state = streaming_session::state::streaming;
    for (size_t i = 0; g_running && state == streaming_session::state::streaming && !tp->client_restarted(); ++i)
    {
        const std::chrono::duration<double> elapsed = std::chrono::steady_clock::now() - start;
        state = session.step(elapsed.count() * 60);

        if (i % 30 == 0)
        {
            auto s = session.stats();
            std::clog << std::format("\rtick {}, {} ahead, byterate {}, sent again {}, lost {}   ", s.client_tick,
                                     s.ticks_sent - s.client_tick, s.current_byterate, s.packets_resent,
                                     s.packets_lost);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(8));
    }

    auto s = session.stats();
    std::clog << std::format("\n{}: {} ticks, {} packets, {} KB, {} sent again, {} lost\n",
                             state == streaming_session::state::finished      ? "Finished"
                             : state == streaming_session::state::client_gone ? "The client is gone"
                             : tp->client_restarted()                         ? "The client starts again"
                                                                              : "Stopped",
                             s.client_tick, s.packets_sent, s.bytes_sent / 1024, s.packets_resent, s.packets_lost);
}

int run_server(const server_config &config)
{
    if (config.max_byterate > 0)
        std::clog << std::format("Max byterate override: {}\n", config.max_byterate);
    std::clog << std::format("Loading {}\n", config.flim_path);
    const auto info = read_flim_info(config.flim_path);
    std::clog << std::format("{}x{}, {} frames, byterate {}\n", info.width, info.height, info.frame_count,
                             info.byterate);

    const auto tp = std::make_shared<udp_transport>(config.port);
    while (g_running)
    {
        std::clog << std::format("Listening on UDP port {}. Ctrl-C to stop\n", config.port);
        if (const auto hello = tp->wait_for_hello([] { return g_running != 0; }))
            serve_client(config, info, tp, *hello);
    }
    return EXIT_SUCCESS;
}

} // namespace

int flimstreamer_main(int argc, char **argv)
{
    std::signal(SIGINT, signal_handler);
    std::signal(SIGTERM, signal_handler);

    try
    {
        auto config = parse_args(argc, argv);
        return run_server(config);
    }
    catch (const std::exception &e)
    {
        std::cerr << std::format("Error: {}\n", e.what());
        return EXIT_FAILURE;
    }
}

} // namespace macflim

int main(int argc, char **argv)
{
    return macflim::flimstreamer_main(argc, argv);
}
