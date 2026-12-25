#include "profile.hpp"

#include <format>

namespace macflim
{

void encoding_profile::set_dither(std::string dither)
{
    if (dither == "ordered")
        dither_ = grayscale::dithering::ordered;
    else if (dither == "error")
        dither_ = grayscale::dithering::error_diffusion;
    else if (dither == "blue")
        dither_ = grayscale::dithering::blue_noise;
    else
        throw macflim::config_error("Wrong dither option : only 'ordered', 'error', and 'blue' are supported", dither);
}

void encoding_profile::set_error_algorithm(const std::string &algo)
{
    if (!get_error_diffusion_by_name(algo))
    {
        std::string names;
        error_diffusion_algorithms([&](std::string_view name, std::string_view)
                                   { names += std::format("{}'{}'", names.empty() ? "" : ", ", name); });
        throw config_error(std::format("Unknown error diffusion algorithm (choose one of {})", names), algo);
    }
    error_algorithm_ = algo;
}

std::vector<std::string> encoding_profile::parse_codec_array(const char *const *codec_array)
{
    std::vector<std::string> specs;
    for (size_t i = 0; i < MAX_CODECS; ++i)
    {
        if (codec_array[i] != nullptr)
            specs.push_back(codec_array[i]);
    }
    return specs;
}

std::vector<std::string> encoding_profile::profile_names()
{
    std::vector<std::string> names;
    for (const auto &config : profile_table)
        names.push_back(config.name);
    return names;
}

bool encoding_profile::profile_named(const std::string name, encoding_profile &result)
{
    for (const auto &config : profile_table)
    {
        if (name == config.name)
        {
            result.set_size(config.width, config.height);
            result.set_byterate(config.byterate);
            result.set_filters(config.filters);
            result.set_fps_ratio(config.fps_ratio);
            result.set_group(config.group);
            result.set_stability(config.stability);
            result.set_bars(config.bars);
            result.set_dither(config.dither);
            result.set_error_algorithm(config.error_algorithm);
            result.set_error_bidi(config.error_bidi);
            result.set_error_bleed(config.error_bleed);
            result.set_codec_specs(parse_codec_array(config.codecs));
            result.set_silent(config.silent);
            return true;
        }
    }

    return false;
}

std::string encoding_profile::dither_string() const
{
    switch (dither_)
    {
    case grayscale::dithering::error_diffusion:
        return "error";
    case grayscale::dithering::ordered:
        return "ordered";
    case grayscale::dithering::blue_noise:
        return "blue";
    }
    return "???";
}

std::string encoding_profile::description() const
{
    std::ostringstream cmd;

    cmd << "--byterate " << byterate_;
    cmd << " --fps-ratio " << fps_ratio_;
    cmd << " --group " << (group_ ? "true" : "false");
    cmd << " --bars " << (bars_ ? "true" : "false");
    cmd << " --dither " << dither_string();
    if (dither_ == grayscale::dithering::error_diffusion)
    {
        cmd << " --error-stability " << stability_;
        cmd << " --error-algorithm " << error_algorithm_;
        cmd << " --error-bidi " << (error_bidi_ ? "true" : "false");
        cmd << " --error-bleed " << error_bleed_;
    }
    cmd << " --filters " << filters_;

    for (const auto &spec : codec_specs_)
        cmd << " --codec " << spec;

    cmd << " --silent " << (silent_ ? "true" : "false");

    cmd << " --initial-frame " << (starting_image_ ? "true" : "false");

    cmd << " --loop " << (loop_ ? "true" : "false");

    return cmd.str();
}

} // namespace macflim
