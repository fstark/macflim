#include "cmdline.hpp"

#include "arg_iterator.hpp"
#include "errors.hpp"
#include "flimutil.hpp"
#include "grayscale.hpp"

#include <cstring>
#include <format>
#include <functional>
#include <iostream>
#include <sstream>
#include <string_view>
#include <unordered_map>

namespace macflim
{

// Forward declarations
extern const char *version;
extern const std::string temp_file();

static constexpr std::string_view usage_help_text = R"(Usage
{} INPUT [OPTIONS ...]
  INPUT can be either a mp4 file name, a movie URL or a 'pgm' pattern.'

  Input options:
    --from TIME                 : time offset to start extracting from
    --duration TIME             : time duration of the extracted clip (default: full media)
    --poster TIME               : frame to extract the poster from (by default 1/3 of duration)
    --fps FPS                   : for 'pgm' pattern, specifies the framerate to be used
    --audio FILE                : for 'pgm', specifies the file with the audio (wav, mp3...)
      A name ending in '.raw' is for raw sound: 22200 Hz, 8 bits unsigned, mono, no header
    --srt FILE                  : burns the subtitle file into the flim

  Output options:
    --flim FILE                 : name of the flim file to create (by default 'out.flim')
    --mp4 FILE                  : outputs a 60fps mp4 file with the result
    --gif FILE                  : outputs a 20fps gif file with the result
    --pgm PATTERN               : output every generated grayscale in a pgm file
    --pgm-poster PATTERN        : output poster thumbnails (128x86) of input images
    --pgm-diff PATTERN          : output difference between encoded result and source
    --pgm-change PATTERN        : output difference between consecutive frames
    --pgm-target PATTERN        : output target source images

  Encoding options:
    --profile PROFILE           : presents the specific encoding profile, which sets a suitable default for all encoding options
      Default is 'se30'. See below for description of profiles.
    --width WIDTH               : width of the flim in pixels (default 512, rounded down to a multiple of 32)
    --height HEIGHT             : height of the flim in pixels (default 342)
    --silent BOOLEAN            : set to true for silent flims
    --byterate BYTERATE         : bytes per ticks available for video compression
    --fps-ratio BOOLEAN         : ratio of images from the source to drop.
    --group BOOLEAN             : if true, packs ticks together to present screen updates at the same rate as the input media. Only works on a se30.
    --bars BOOLEAN              : if false, grayscale is zoomed in so there are no black bars.
    --anchor-x FLOAT            : horizontal anchor point for grayscale extraction (0=left, 0.5=center, 1=right)
    --anchor-y FLOAT            : vertical anchor point for grayscale extraction (0=top, 0.5=center, 1=bottom)
    --dither DITHER             : specifies the type of dithering to be used.
      'ordered' will use a 4x4 ordered dither matrix.
      'error' will use an error diffusion algorithm.
      'blue' will use blue noise dithering.
    --error-algorithm ALGORITHM : error diffusion algorithm to be used
      Default 'floyd'. See below for the list of valid error dithering algorithms.
    --error-stability FLOAT     : amount of error to be accumulated before changing a screen pixel
    --error-bidi BOOLEAN        : if true, error diffusion is applied in different direction for even and odd scanlines.
    --error-bleed PERCENT       : how much error is moved from a pixel to the neighbours.
    --filters FILTERS           : specifies a set of filters to be applied on grayscale after resizing, but before dithering
    --codec CODEC               : adds a specific codec to the encoding. The first --codec parameter clears the profile codec list
    --initial-frame BOOLEAN     : store a starting image and encode from it (default true). Use 'false' for players before 2.1.0
    --loop BOOLEAN              : make the flim end exactly on its first image, encoding it twice (default false, implies '--initial-frame true').
      The initial frame is marked as loop point, so players can loop the flim seamlessly
    --seek SECONDS              : adds seek points at most SECONDS apart, so players can start anywhere (default 0: none)
    --tag NAME=VALUE            : says what the flim is, like --tag artist=Eurythmics. Can be used several times.
      Usual names are title, artist, album, label, year, director, actor, genre and summary, but any name works

  Misc options:
    --watermark STRING          : adds the string to the upper left corner of the generated flim for identification purposes.
      use 'auto' to use the encoding parameters as watermark
    --debug BOOLEAN             : enables various debug options

{} FILE.flim [OPTIONS ...]
  Displays the content of a flim file.
    --info                      : displays the info component
    --toc                       : displays the table of contents
    --poster [FILE]             : extracts the poster as pgm (default 'out.pgm')
    --initial [FILE]            : extracts the initial frame as pgm (default 'out.pgm')
    --frame N [--raw]           : dumps frame N
    --screen N [FILE]           : writes the screen before frame N is drawn as pgm (default 'out.pgm')
    --set-loop BOOLEAN          : marks the initial frame as loop point (or not), modifying the file
    --add-seek [SECONDS]        : adds (or replaces) seek points at most SECONDS apart (default 2), modifying the file
    --tag NAME=VALUE            : sets a tag, modifying the file. An empty value removes it
    --seek-placement PLACEMENT  : 'regular' (default) or 'smallest' (fewer bytes before packing), for --add-seek
    --seek-analysis [LIST]      : measures seek points for a list of intervals in seconds (default '2,5,10,20')
    --check-seek [N]            : checks that seeking to every seek point and to N random frames (default 1000)
      gives the screen of a normal playback
)";

void print_usage_to_stream(std::ostream &out, const std::string &name)
{
    out << std::format(usage_help_text, name, name);

    out << std::format("\nList of profiles names for the --profile option (default 'se30'):\n");
    for (const auto &n : encoding_profile::profile_names())
    {
        encoding_profile p;
        encoding_profile::profile_named(n, p);
        out << std::format("        {} : {}\n", n, p.description());
    }

    out << std::format("\nList of error diffusion algorithms for the --error_diffusion option (default 'floyd'):\n");

    error_diffusion_algorithms([&out](std::string_view name, std::string_view description)
                               { out << std::format("               {:>16} : {}\n", name, description); });

    out << std::format("use '{}' --help' for displaying this help page.\n", name);
}

void usage(const std::string name)
{
    print_usage_to_stream(std::cerr, name);
}

using flag_handler = std::function<void(arg_iterator &, program_options &)>;

std::string build_comment_string(int argc, char **argv)
{
    std::string comment = "FLIM\n";
    for (int i = 0; i != argc; i++)
    {
        if (i != 0)
            comment += " ";
        comment += argv[i];
    }
    comment += "\nflimmaker-version: ";
    comment += version;
    comment += "\n";
    return comment;
}

void validate_and_finalize(program_options &opts, [[maybe_unused]] const std::string &cmd_name)
{
    // Apply profile's natural dimensions if user didn't override them
    if (opts.width == 0)
        opts.width = opts.custom_profile.width();
    if (opts.height == 0)
        opts.height = opts.custom_profile.height();

    // Update profile with final dimensions (either natural or user-overridden)
    opts.custom_profile.set_size(opts.width, opts.height);

    // If user specified custom codecs, override profile codec specs
    if (!opts.user_codec_specs.empty())
    {
        std::vector<std::string> specs = {"null"};
        specs.insert(specs.end(), opts.user_codec_specs.begin(), opts.user_codec_specs.end());
        opts.custom_profile.set_codec_specs(specs);
    }

    //  Only old players know it
    for (const auto &spec : opts.user_codec_specs)
        if (split(spec, ":")[0] == "z16")
            throw config_error("MacFlim can't play this codec, use 'z32'", spec);

    if (opts.input_file.empty())
    {
        throw config_error("No input file specified", "");
    }
}

/// The value of an option that must be a number above 0
double positive_value(arg_iterator &args, const char *option)
{
    auto text = std::string(args.next_value());
    double value = std::stod(text);
    if (!(value > 0))
        throw config_error(std::format("{} must be above 0", option), text);
    return value;
}

int positive_int_value(arg_iterator &args, const char *option)
{
    auto text = std::string(args.next_value());
    int value = std::stoi(text);
    if (value <= 0)
        throw config_error(std::format("{} must be at least 1", option), text);
    return value;
}

/// Build the dispatch table mapping --flag to handler.
/// Each handler consumes its value from the iterator.
const std::unordered_map<std::string_view, flag_handler> &flag_dispatch_table()
{
    static const std::unordered_map<std::string_view, flag_handler> table = {
        // --- Simple string assignments ---
        {"--cache",
         [](arg_iterator &args, program_options &opts)
         {
             opts.cache_file = std::string(args.next_value());
             opts.generated_cache = false;
         }},
        {"--mp4", [](arg_iterator &args, program_options &opts) { opts.mp4_file = std::string(args.next_value()); }},
        {"--srt", [](arg_iterator &args, program_options &opts) { opts.srt_file = std::string(args.next_value()); }},
        {"--gif", [](arg_iterator &args, program_options &opts) { opts.gif_file = std::string(args.next_value()); }},
        {"--audio",
         [](arg_iterator &args, program_options &opts) { opts.audio_file = std::string(args.next_value()); }},
        {"--flim",
         [](arg_iterator &args, program_options &opts) { opts.flim_file = std::string(args.next_value()); }},
        {"--pgm",
         [](arg_iterator &args, program_options &opts) { opts.pgm_pattern = std::string(args.next_value()); }},
        {"--pgm-poster",
         [](arg_iterator &args, program_options &opts)
         { opts.pgm_poster_pattern = std::string(args.next_value()); }},
        {"--pgm-diff",
         [](arg_iterator &args, program_options &opts) { opts.diff_pattern = std::string(args.next_value()); }},
        {"--pgm-change",
         [](arg_iterator &args, program_options &opts) { opts.change_pattern = std::string(args.next_value()); }},
        {"--pgm-target",
         [](arg_iterator &args, program_options &opts) { opts.target_pattern = std::string(args.next_value()); }},
        {"--comment",
         [](arg_iterator &args, program_options &opts)
         {
             opts.comment += "comment: ";
             opts.comment += args.next_value();
             opts.comment += "\n";
         }},

        // --- Profile field setters ---
        {"--byterate",
         [](arg_iterator &args, program_options &opts)
         { opts.custom_profile.set_byterate(positive_int_value(args, "--byterate")); }},
        {"--fps",
         [](arg_iterator &args, program_options &opts) { opts.fps = positive_value(args, "--fps"); }},
        {"--fps-ratio",
         [](arg_iterator &args, program_options &opts)
         { opts.custom_profile.set_fps_ratio(positive_int_value(args, "--fps-ratio")); }},
        {"--group",
         [](arg_iterator &args, program_options &opts)
         { opts.custom_profile.set_group(bool_from(args.next_value())); }},
        {"--bars",
         [](arg_iterator &args, program_options &opts)
         { opts.custom_profile.set_bars(bool_from(args.next_value())); }},
        {"--anchor-x",
         [](arg_iterator &args, program_options &opts)
         { opts.custom_profile.set_anchor_x(atof(std::string(args.next_value()).c_str())); }},
        {"--anchor-y",
         [](arg_iterator &args, program_options &opts)
         { opts.custom_profile.set_anchor_y(atof(std::string(args.next_value()).c_str())); }},
        {"--filters",
         [](arg_iterator &args, program_options &opts)
         { opts.custom_profile.set_filters(std::string(args.next_value())); }},
        {"--dither",
         [](arg_iterator &args, program_options &opts)
         { opts.custom_profile.set_dither(std::string(args.next_value())); }},
        {"--error-stability",
         [](arg_iterator &args, program_options &opts)
         { opts.custom_profile.set_stability(atof(std::string(args.next_value()).c_str())); }},
        {"--error-algorithm",
         [](arg_iterator &args, program_options &opts)
         { opts.custom_profile.set_error_algorithm(std::string(args.next_value())); }},
        {"--error-bleed",
         [](arg_iterator &args, program_options &opts)
         { opts.custom_profile.set_error_bleed(atof(std::string(args.next_value()).c_str())); }},
        {"--error-bidi",
         [](arg_iterator &args, program_options &opts)
         { opts.custom_profile.set_error_bidi(bool_from(args.next_value())); }},
        {"--silent",
         [](arg_iterator &args, program_options &opts)
         { opts.custom_profile.set_silent(bool_from(args.next_value())); }},
        {"--codec",
         [](arg_iterator &args, program_options &opts)
         { opts.user_codec_specs.push_back(std::string(args.next_value())); }},

        // --- Special-case handlers ---
        {"--debug",
         [](arg_iterator &args, program_options &) { sDebug = bool_from(args.next_value()); }},
        //  Already applied by apply_profile()
        {"--profile", [](arg_iterator &args, program_options &) { args.next_value(); }},
        {"--width",
         [](arg_iterator &args, program_options &opts)
         {
             opts.width = std::stoi(std::string(args.next_value()));
             if ((opts.width % 32) != 0)
             {
                 opts.width = (opts.width / 32) * 32;
                 std::cerr << std::format("Width must be multiple of 32, rounding it down to '{}'\n", opts.width);
             }
         }},
        {"--height",
         [](arg_iterator &args, program_options &opts)
         { opts.height = std::stoi(std::string(args.next_value())); }},
        {"--from",
         [](arg_iterator &args, program_options &opts) { opts.from_index = seconds_from_string(args.next_value()); }},
        {"--to",
         [](arg_iterator &args, program_options &)
         {
             throw config_error("'--to' was removed: use '--from' and '--duration', in seconds",
                                std::string(args.next_value()));
         }},
        {"--duration",
         [](arg_iterator &args, program_options &opts) { opts.duration = seconds_from_string(args.next_value()); }},
        {"--cover-from",
         [](arg_iterator &args, program_options &opts)
         { opts.cover_from = atoi(std::string(args.next_value()).c_str()); }},
        {"--cover-to",
         [](arg_iterator &args, program_options &opts)
         { opts.cover_to = atoi(std::string(args.next_value()).c_str()); }},
        {"--cover",
         [](arg_iterator &args, program_options &opts)
         {
             opts.cover_from = atoi(std::string(args.next_value()).c_str());
             opts.cover_to = opts.cover_from + 23;
         }},
        {"--poster",
         [](arg_iterator &args, program_options &opts) { opts.poster_ts = seconds_from_string(args.next_value()); }},
        {"--watermark",
         [](arg_iterator &args, program_options &opts)
         {
             auto val = args.next_value();
             if (val == "auto")
                 opts.auto_watermark = true;
             else
                 opts.watermark = std::string(val);
         }},
        {"--initial-frame",
         [](arg_iterator &args, program_options &opts)
         {
             auto val = std::string(args.next_value());
             //  'optional' stored a starting image but encoded from black, so MacFlim 2.1.0, which
             //  draws the starting image, played the flim against the wrong screen (#82)
             if (val == "optional")
                 throw config_error("'--initial-frame optional' was removed: use 'true', or 'false' for players "
                                    "before 2.1.0",
                                    val);
             opts.custom_profile.set_starting_image(bool_from(val));
         }},
        {"--loop",
         [](arg_iterator &args, program_options &opts)
         { opts.custom_profile.set_loop(bool_from(args.next_value())); }},
        {"--seek",
         [](arg_iterator &args, program_options &opts)
         {
             auto val = args.next_value();
             opts.seek_interval = std::stod(std::string(val));
             if (opts.seek_interval < 0)
                 throw config_error("Seek interval must be positive, or 0 for no seek points", std::string(val));
         }},
        {"--tag",
         [](arg_iterator &args, program_options &opts) { opts.tags.push_back(parse_tag(args.next_value())); }},
        {"--version",
         []([[maybe_unused]] arg_iterator &args, [[maybe_unused]] program_options &opts)
         {
             throw early_exit(EXIT_SUCCESS, std::format("flimmaker version {}\n", version));
         }},
    };
    return table;
}

/// The profile sets all the encoding options: it must come before the ones that change it, wherever
/// it is on the command line
void apply_profile(arg_iterator args, program_options &opts)
{
    while (args.has_next())
    {
        auto arg = args.next();
        if (arg == "--profile")
        {
            opts.profile_name = std::string(args.next_value());
            if (!encoding_profile::profile_named(opts.profile_name, opts.custom_profile))
                throw config_error("Cannot find encoding profile", opts.profile_name);
        }
        else if (arg.substr(0, 2) == "--" && arg != "--help" && arg != "--version" && args.has_next())
            args.next_value(); //  Every other option has a value
    }
}

program_options parse_arguments(int argc, char **argv)
{
    program_options opts;
    opts.cache_file = temp_file();
    const std::string cmd_name{argv[0]};
    opts.comment = build_comment_string(argc, argv);

    if (!encoding_profile::profile_named(opts.profile_name, opts.custom_profile))
    {
        throw config_error(std::format("Cannot find default profile '{}'", opts.profile_name), opts.profile_name);
    }

    argc--;
    argv++;

    // If the first argument is a .flim file, switch to flim utility mode
    if (argc > 0 && ends_with(std::string(*argv), ".flim"))
        throw early_exit(flimutil_main(argc, argv));

    const auto &dispatch = flag_dispatch_table();
    arg_iterator args(argc, argv);
    apply_profile(args, opts);

    while (args.has_next())
    {
        auto arg = args.next();

        if (arg == "--help")
        {
            std::ostringstream oss;
            print_usage_to_stream(oss, cmd_name);
            throw early_exit(EXIT_SUCCESS, oss.str());
        }

        // Positional argument (no -- prefix) = input file
        if (arg.substr(0, 2) != "--")
        {
            if (!opts.input_file.empty())
            {
                throw config_error(std::format("Input file specified twice: '{}' and '{}'", opts.input_file, arg),
                                   std::string(arg));
            }
            opts.input_file = std::string(arg);
            continue;
        }

        auto it = dispatch.find(arg);
        if (it == dispatch.end())
        {
            throw config_error(std::format("Unknown argument {}", arg), std::string(arg));
        }

        it->second(args, opts);
    }

    validate_and_finalize(opts, cmd_name);
    return opts;
}

void check_outputs(const program_options &opts)
{
    //  Names can be patterns, like image-%06d.pgm: compare the names of two images, as %d and
    //  %03d are the same from 100
    auto name = [](const std::string &path, int image)
    {
        try
        {
            return simplesprintf(path, image);
        }
        catch (const std::runtime_error &)
        {
            return path; //  Just a name with a % in it
        }
    };

    const std::pair<const char *, const std::string &> outputs[] = {
        {"--flim", opts.flim_file},
        {"--mp4", opts.mp4_file},
        {"--gif", opts.gif_file},
        {"--pgm", opts.pgm_pattern},
        {"--pgm-poster", opts.pgm_poster_pattern},
        {"--pgm-diff", opts.diff_pattern},
        {"--pgm-change", opts.change_pattern},
        {"--pgm-target", opts.target_pattern},
    };

    //  When the input is a URL, the cache is what we read
    for (const auto &input : {opts.input_file, opts.cache_file, opts.srt_file, opts.audio_file})
        for (const auto &[option, output] : outputs)
            for (int image : {1, 1'000'000})
                if (!input.empty() && !output.empty() && same_file(name(input, image), name(output, image)))
                    throw config_error(std::format("{} would overwrite an input file", option), output);
}

} // namespace macflim
