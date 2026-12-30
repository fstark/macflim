/// flimstreamer — streaming server for .flim files over UDP.
///
/// Usage:
///   flimstreamer [--port <port>] [--byterate <n>] [--no-credits] <file.flim or folder>...
///
/// --byterate: bytes of sound and picture per tick, instead of what the client asks for.
/// --no-credits: don't draw the artist and title over the flims that have these tags.
///
/// Offers these flims, and those of the folders, on the given UDP port (default 5004).
/// Waits for the client to choose one with a HELLO, then stays half a second ahead of what the client plays. See
/// docs/STREAMING-SOUND.md. Serves one client after the other, until Ctrl-C.
/// A client can also ask for television: all the flims in a random order, without an end.

#include "codec_spec.hpp"
#include "flim.hpp"
#include "streaming/catalogue.hpp"
#include "streaming/credits.hpp"
#include "streaming/flim_source.hpp"
#include "streaming/protocol.hpp"
#include "streaming/streaming_session.hpp"
#include "streaming/television.hpp"
#include "streaming/udp_transport.hpp"

#include <algorithm>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <format>
#include <iostream>
#include <map>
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
    bool credits = true;
    std::vector<std::string> paths;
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
        else if (arg == "--no-credits")
            config.credits = false;
        else if (!arg.starts_with("-"))
            config.paths.emplace_back(arg);
    }

    if (config.paths.empty())
        throw std::runtime_error(
            "Usage: flimstreamer [--port <port>] [--byterate <n>] [--no-credits] <file.flim or folder>...");

    return config;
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

/// What we play to a client
struct programme
{
    uint32_t id = 0;
    size_t width = 0;
    size_t height = 0;
    size_t byterate = 0; // More would be useless
    frame_source source;
};

/// Reads the flim, and draws its credits on a screen of that size
frame_source open_flim(const server_config &config, const served_flim &flim, size_t width, size_t height)
{
    std::clog << std::format("\nPlaying {}\n", flim.path);
    auto source = fit_screen(make_flim_source(flim.path), width, height);
    if (config.credits)
        source = add_credits(std::move(source), credits(flim.tags, width, height, flim.info.total_ticks));
    return source;
}

programme one_flim(const server_config &config, const served_flim &flim)
{
    const auto &info = flim.info;
    return {flim.entry.id, info.width, info.height, info.byterate, open_flim(config, flim, info.width, info.height)};
}

/// All the flims that are small enough
programme television(const server_config &config, const std::vector<served_flim> &flims)
{
    std::vector<served_flim> shown;
    programme result{TELEVISION, TELEVISION_WIDTH, TELEVISION_HEIGHT, 0, {}};
    for (const auto &flim : flims)
        if (flim.info.width <= TELEVISION_WIDTH && flim.info.height <= TELEVISION_HEIGHT)
        {
            shown.push_back(flim);
            result.byterate = std::max<size_t>(result.byterate, flim.info.byterate);
        }
    std::clog << std::format("Television, with {} flims\n", shown.size());
    const auto count = shown.size();
    const auto open = [&config, shown = std::move(shown)](size_t i)
    { return open_flim(config, shown[i], TELEVISION_WIDTH, TELEVISION_HEIGHT); };
    result.source = make_television(count, open, std::random_device{}());
    return result;
}

/// Plays this to the client that just said hello
void serve_client(const server_config &config, programme what, const std::shared_ptr<udp_transport> &tp,
                  const hello_packet &hello)
{
    std::clog << std::format("Client connected from {}: {}x{}, byterate {}, {} codecs, delay {} ticks\n",
                             tp->client_address(), hello.width, hello.height, hello.byterate, hello.num_codecs,
                             hello.delay);

    auto codecs = build_codecs(hello, what.width, what.height);

    //  What the client asks for, unless we were told otherwise. More than the flim has would be useless
    const size_t wanted = config.max_byterate > 0 ? config.max_byterate : hello.byterate;
    const size_t byterate = std::min<size_t>(wanted, what.byterate);

    session_config sc;
    sc.max_byterate = byterate;
    sc.delay = std::clamp<uint32_t>(hello.delay, 1, MAX_DELAY);
    sc.session = static_cast<uint16_t>(std::random_device{}() % 65535 + 1);

    hello_ack_packet ack;
    ack.width = static_cast<uint16_t>(what.width);
    ack.height = static_cast<uint16_t>(what.height);
    ack.byterate = static_cast<uint16_t>(byterate);
    ack.num_codecs = static_cast<uint8_t>(codecs.size());
    for (size_t i = 0; i < codecs.size(); ++i)
        ack.codecs[i] = codecs[i].signature;
    ack.delay = static_cast<uint16_t>(sc.delay);
    ack.session = sc.session;
    ack.flim = what.id;
    tp->send_hello_ack(ack);
    std::clog << std::format("Session {}: {} codecs, byterate {}, delay {} ticks\n", sc.session, codecs.size(),
                             byterate, sc.delay);

    streaming_session session(std::move(what.source), std::move(codecs), sc, tp, what.width, what.height);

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
                             : state == streaming_session::state::stopped     ? "Stopped by the client"
                             : state == streaming_session::state::client_gone ? "The client is gone"
                             : tp->client_restarted()                         ? "The client starts again"
                                                                              : "Stopped",
                             s.client_tick, s.packets_sent, s.bytes_sent / 1024, s.packets_resent, s.packets_lost);
}

int run_server(const server_config &config)
{
    if (config.max_byterate > 0)
        std::clog << std::format("Max byterate override: {}\n", config.max_byterate);
    const auto flims = load_catalogue(config.paths);
    std::vector<flim_entry> entries;
    std::map<uint32_t, std::vector<uint8_t>> posters;
    for (const auto &f : flims)
    {
        const auto seconds = f.entry.ticks / 60;
        std::clog << std::format("{:<{}}  {}:{:02}  {}x{}, byterate {}\n", f.entry.title, MAX_TITLE, seconds / 60,
                                 seconds % 60, f.info.width, f.info.height, f.info.byterate);
        entries.push_back(f.entry);
        if (!f.poster.empty())
            posters[f.entry.id] = f.poster;
    }

    const auto tp = std::make_shared<udp_transport>(config.port);
    tp->set_catalogue(std::move(entries), std::move(posters));
    std::clog << std::format("Listening on UDP port {}. Ctrl-C to stop\n", config.port);
    while (g_running)
    {
        const auto hello = tp->wait_for_hello([] { return g_running != 0; });
        if (!hello)
            break;
        if (hello->flim == TELEVISION)
        {
            serve_client(config, television(config, flims), tp, *hello);
            std::clog << "Waiting for the next client\n";
            continue;
        }
        const auto chosen = hello->flim == 0
                                ? flims.begin()
                                : std::ranges::find(flims, hello->flim, [](const auto &f) { return f.entry.id; });
        if (chosen == flims.end())
            std::clog << std::format("{} wants a flim that we don't have\n", tp->client_address());
        else
        {
            serve_client(config, one_flim(config, *chosen), tp, *hello);
            std::clog << "Waiting for the next client\n";
        }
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
