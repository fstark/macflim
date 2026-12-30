#include "catalogue.hpp"

#include "../common.hpp"
#include "../file_handle.hpp"
#include "../tags.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <format>
#include <iostream>
#include <iterator>
#include <stdexcept>

namespace macflim
{

namespace
{

/// Letters without their accents, from U+00C0 to U+00FF
constexpr std::string_view PLAIN_LETTERS = "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYTsaaaaaaaceeeeiiiidnooooo/ouuuuyty";

/// A number for the flim that stays the same when others come and go
uint32_t id_of(std::string_view name)
{
    uint32_t hash = 2166136261u; // FNV-1a
    for (const char c : name)
        hash = (hash ^ static_cast<uint8_t>(c)) * 16777619u;
    return hash;
}

served_flim read_flim(const std::string &path)
{
    file_handle fh(path, "rb");
    flim fl;
    fl.read(fh);
    const auto *data = fl.find_component_data(component_type::info);
    if (!data)
        throw std::runtime_error("it has no info component");

    served_flim result;
    result.path = path;
    result.info.deserialize(data->data(), data->size());
    result.entry = {.id = 0,
                    .ticks = static_cast<uint32_t>(result.info.total_ticks),
                    .width = static_cast<uint16_t>(result.info.width),
                    .height = static_cast<uint16_t>(result.info.height),
                    .title = title_of(path)};
    if (const auto *tags = fl.find_component_data(component_type::tags))
        result.tags = flim_tags(*tags);
    if (const auto title = result.tags.first("title"); !title.empty())
        result.entry.title = plain_title(title);
    //  Some flims have none, or an empty one
    if (const auto *poster = fl.find_component_data(component_type::poster); poster && poster->size() >= POSTER_SIZE)
        result.poster.assign(poster->begin(), poster->begin() + POSTER_SIZE);
    return result;
}

bool has_flim_extension(const std::filesystem::path &path)
{
    auto extension = path.extension().string();
    std::ranges::transform(extension, extension.begin(), [](unsigned char c) { return std::tolower(c); });
    //  '._name.flim' has what macOS couldn't store in 'name.flim' on a foreign disk
    return extension == ".flim" && !path.filename().string().starts_with(".");
}

} // namespace

std::string plain_title(std::string_view rest)
{
    std::string title;
    while (!rest.empty())
    {
        const auto c = next_utf8_character(rest);
        if (c >= 0x300 && c < 0x370)
            continue; // An accent on the letter before: macOS writes names like this
        if (c >= ' ' && c < 0x7F)
            title += static_cast<char>(c);
        else if (c >= 0xC0 && c < 0xC0 + PLAIN_LETTERS.size())
            title += PLAIN_LETTERS[c - 0xC0];
        else
            title += '?';
    }
    if (title.size() > MAX_TITLE)
        title = title.substr(0, MAX_TITLE - 3) + "...";
    return title;
}

std::string title_of(std::string_view path)
{
    auto stem = std::filesystem::path(path).stem().string();
    std::ranges::replace(stem, '_', ' ');
    return plain_title(stem);
}

std::vector<served_flim> load_catalogue(const std::vector<std::string> &paths)
{
    std::vector<served_flim> flims;
    for (const auto &path : paths)
    {
        if (!std::filesystem::is_directory(path))
        {
            flims.push_back(read_flim(path));
            continue;
        }
        std::vector<std::filesystem::path> files;
        for (const auto &file : std::filesystem::directory_iterator(path))
            if (file.is_regular_file() && has_flim_extension(file.path()))
                files.push_back(file.path());
        std::ranges::sort(files); // Two flims with the same title always come in the same order
        const auto first = flims.size();
        for (const auto &file : files)
        {
            try
            {
                flims.push_back(read_flim(file.string()));
            }
            catch (const std::exception &e)
            {
                std::cerr << std::format("Skipping {}: {}\n", file.string(), e.what());
            }
        }
        std::ranges::stable_sort(flims.begin() + first, flims.end(), {}, [](const auto &f) { return f.entry.title; });
    }
    if (flims.empty())
        throw std::runtime_error("No flim to play");

    for (auto it = flims.begin(); it != flims.end(); ++it)
    {
        const auto same = [&](const served_flim &other) { return other.entry.id == it->entry.id; };
        it->entry.id = id_of(std::filesystem::path(it->path).filename().string());
        //  These two mean something else, and two folders can have the same name
        while (it->entry.id == 0 || it->entry.id == TELEVISION || std::any_of(flims.begin(), it, same))
            ++it->entry.id;
    }
    return flims;
}

} // namespace macflim
