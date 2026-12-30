/// flimplayer — SDL2-based player for .flim files and macflim:// streaming.
///
/// Usage:
///   flimplayer <file.flim>              Local playback from a .flim file
///   flimplayer macflim://<host>[:<port>]     Stream the first flim of a macflim server
///   flimplayer macflim://<host>[:<port>]/tv  All its flims, one after the other

#include "bitmap.hpp"
#include "decoder.hpp"
#include "file_handle.hpp"
#include "flim.hpp"
#include "flim_reader.hpp"
#include "sdl_display.hpp"
#include "streaming/client_reserve.hpp"
#include "streaming/protocol.hpp"
#include "streaming/udp_client.hpp"

#include <chrono>
#include <csignal>
#include <cstdlib>
#include <format>
#include <iostream>
#include <random>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace macflim
{

// ---------------------------------------------------------------------------
// Local .flim playback
// ---------------------------------------------------------------------------

namespace
{

int play_flim(std::string_view path, bool no_sync = false)
{
    std::clog << std::format("Opening {}\n", path);

    file_handle fh(path, "rb");
    flim fl;
    fl.read(fh);

    auto info = read_info(fl);
    std::clog << std::format("{}x{}, {} frames, {} ticks, byterate {}\n", info.width, info.height, info.frame_count,
                             info.total_ticks, info.byterate);

    auto frames = index_movie(fl);
    std::clog << std::format("{} frames in TOC\n", frames.size());

    //  Set up display
    bitmap screen = start_screen(fl);
    sdl_display display(info.width, info.height, 2, std::format("flimplayer — {}", path), !no_sync);
    display.update_screen(screen);

    //  Play frames at 60 Hz tick rate
    constexpr auto tick_duration = std::chrono::microseconds(1000000 / 60);
    auto next_tick = std::chrono::steady_clock::now();

    for (auto &f : frames)
    {
        if (display.should_quit())
            break;

        draw_frame(screen, fl, f);
        display.update_screen(screen);

        //  Wait for the right number of ticks
        if (!no_sync)
        {
            size_t ticks = std::max<size_t>(f.ticks, 1);
            next_tick += tick_duration * ticks;
            std::this_thread::sleep_until(next_tick);
        }
    }

    //  Hold the last frame until the user closes the window
    while (!display.should_quit())
        std::this_thread::sleep_for(std::chrono::milliseconds(16));

    return EXIT_SUCCESS;
}

} // namespace

// ---------------------------------------------------------------------------
// Streaming playback (macflim:// protocol)
// ---------------------------------------------------------------------------

namespace
{

constexpr uint16_t DEFAULT_PORT = 5004;

/// Parse macflim://host[:port][/tv]
struct server_address
{
    std::string host;
    uint16_t port = DEFAULT_PORT;
    bool television = false;
};

server_address parse_macflim_url(std::string_view url)
{
    constexpr std::string_view prefix = "macflim://";
    auto authority = url.substr(prefix.size());

    server_address addr;
    if (authority.ends_with("/tv"))
    {
        addr.television = true;
        authority.remove_suffix(3);
    }
    auto colon = authority.rfind(':');
    if (colon != std::string_view::npos)
    {
        addr.host = std::string(authority.substr(0, colon));
        addr.port = static_cast<uint16_t>(std::stoi(std::string(authority.substr(colon + 1))));
    }
    else
    {
        addr.host = std::string(authority);
    }
    return addr;
}

/// Half a second, and what we have room for
constexpr uint16_t DELAY = 30;
constexpr size_t CAPACITY = 256;

/// Build a HELLO packet advertising our capabilities.
hello_packet build_hello(bool television)
{
    hello_packet hello;
    hello.flim = television ? TELEVISION : 0;
    hello.width = 512;
    hello.height = 342;
    hello.byterate = 6000;
    hello.num_codecs = 2;
    hello.codecs = {0x02, 0x04}; // z32, lines. Not invert: losing one would leave the whole screen inverted
    hello.delay = DELAY;
    hello.session = static_cast<uint16_t>(std::random_device{}());
    return hello;
}

/// Say hello until the server answers.
hello_ack_packet connect(udp_client &client, bool television)
{
    using namespace std::chrono_literals;
    for (int i = 0; i < 10; ++i)
    {
        client.send_hello(build_hello(television));
        const auto until = std::chrono::steady_clock::now() + 1s;
        while (std::chrono::steady_clock::now() < until)
        {
            while (auto pkt = client.receive_packet())
                if (auto ack = parse_hello_ack(pkt->data(), pkt->size()))
                    return *ack;
            std::this_thread::sleep_for(5ms);
        }
    }
    throw std::runtime_error("No answer from the server");
}

/// Plays the sound, one tick at a time. Does nothing if this computer can't
class sound_output
{
  public:
    sound_output()
    {
        SDL_AudioSpec spec{};
        spec.freq = TICKS_PER_SECOND * TICK_SAMPLES;
        spec.format = AUDIO_U8;
        spec.channels = 1;
        spec.samples = 512;
        if (SDL_InitSubSystem(SDL_INIT_AUDIO) == 0)
            device_ = SDL_OpenAudioDevice(nullptr, 0, &spec, nullptr, 0);
        if (device_ == 0)
            std::cerr << std::format("No sound: {}\n", SDL_GetError());
        else
            SDL_PauseAudioDevice(device_, 0);
    }
    ~sound_output()
    {
        if (device_ != 0)
            SDL_CloseAudioDevice(device_);
    }
    sound_output(const sound_output &) = delete;
    sound_output &operator=(const sound_output &) = delete;

    void play(const std::vector<uint8_t> &samples)
    {
        if (device_ == 0)
            return;
        const std::vector<uint8_t> silence(TICK_SAMPLES, 128);
        const size_t queued = SDL_GetQueuedAudioSize(device_) / TICK_SAMPLES;
        //  Our clock and the one of the sound card differ: keep between 1 and 8 ticks waiting
        if (queued >= 8)
            return;
        for (int i = 0; queued == 0 && i < 3; ++i)
            SDL_QueueAudio(device_, silence.data(), TICK_SAMPLES);
        SDL_QueueAudio(device_, samples.empty() ? silence.data() : samples.data(), TICK_SAMPLES);
    }

  private:
    static constexpr int TICKS_PER_SECOND = 60;
    SDL_AudioDeviceID device_ = 0;
};

int stream_flim(std::string_view url, bool no_sync)
{
    auto addr = parse_macflim_url(url);
    std::clog << std::format("Connecting to {}:{}\n", addr.host, addr.port);

    udp_client client(addr.host, addr.port);
    auto ack = connect(client, addr.television);
    std::clog << std::format("Session {}: {}x{}, byterate {}, {} codecs, delay {} ticks\n", ack.session, ack.width,
                             ack.height, ack.byterate, ack.num_codecs, ack.delay);

    //  Set up display — start with all-black (Mac convention: 0xFF = black)
    bitmap screen(ack.width, ack.height);
    screen.fill(0xFF);
    sdl_display display(ack.width, ack.height, 2, std::format("flimplayer — {}:{}", addr.host, addr.port), !no_sync);
    display.update_screen(screen);
    sound_output sound;

    client_reserve reserve(ack.session, ack.delay, CAPACITY);
    size_t received = 0, dropped = 0, late = 0;

    constexpr auto tick = std::chrono::microseconds(1000000 / 60);
    constexpr auto feedback_interval = std::chrono::milliseconds(100);
    auto next_tick = std::chrono::steady_clock::now();
    auto next_feedback = next_tick;

    std::clog << "SPACE = simulate packet loss, RETURN = log statistics\n";

    while (!display.should_quit())
    {
        const uint8_t *keys = SDL_GetKeyboardState(nullptr);
        const bool dropping = keys[SDL_SCANCODE_SPACE] != 0;

        while (auto pkt = client.receive_packet())
        {
            auto data = parse_data(pkt->data(), pkt->size());
            if (!data)
                continue;
            ++received;
            if (dropping)
                ++dropped;
            else if (reserve.receive(*data) == client_reserve::arrival::late)
                ++late;
        }

        const auto now = std::chrono::steady_clock::now();
        bool advanced = false;
        for (; next_tick <= now; next_tick += tick)
        {
            advanced |= reserve.play_tick(screen);
            sound.play(reserve.sound());
        }
        if (advanced)
            display.update_screen(screen);

        if (now >= next_feedback)
        {
            if (!dropping)
                client.send_feedback(reserve.make_feedback());
            next_feedback = now + feedback_interval;

            if (keys[SDL_SCANCODE_RETURN] != 0)
                std::clog << std::format("tick {}, {} ticks in reserve, {} pauses, {} packets received, {} dropped, "
                                         "{} too late\n",
                                         reserve.tick(), reserve.ticks_in_reserve(), reserve.pauses(), received,
                                         dropped, late);
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }

    std::clog << std::format("Done: {} ticks played, {} pauses, {} packets received, {} dropped, {} too late\n",
                             reserve.tick(), reserve.pauses(), received, dropped, late);
    return EXIT_SUCCESS;
}

} // namespace

// ---------------------------------------------------------------------------
// Main
// ---------------------------------------------------------------------------

int flimplayer_main(int argc, char **argv)
{
    if (argc < 2)
    {
        std::cerr << "Usage: flimplayer [--no-sync] <file.flim | macflim://host[:port][/tv]>\n";
        return EXIT_FAILURE;
    }

    bool no_sync = false;
    std::string_view arg;

    for (int i = 1; i < argc; ++i)
    {
        std::string_view a = argv[i];
        if (a == "--no-sync")
            no_sync = true;
        else
            arg = a;
    }

    if (arg.empty())
    {
        std::cerr << "Usage: flimplayer [--no-sync] <file.flim | macflim://host[:port][/tv]>\n";
        return EXIT_FAILURE;
    }

    try
    {
        if (arg.starts_with("macflim://"))
            return stream_flim(arg, no_sync);

        //  Local .flim file playback
        return play_flim(arg, no_sync);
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
    return macflim::flimplayer_main(argc, argv);
}
