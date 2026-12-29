#include "catalogue.hpp"

#include "../file_handle.hpp"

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

/// The next character of an UTF-8 string, that loses it. 0xFFFD if it isn't UTF-8
char32_t next_character(std::string_view &s)
{
    const auto first = static_cast<uint8_t>(s.front());
    s.remove_prefix(1);
    if (first < 0x80)
        return first;
    const int more = first >= 0xF0 ? 3 : first >= 0xE0 ? 2 : first >= 0xC0 ? 1 : 0;
    char32_t c = first & (0x3F >> more);
    for (int i = 0; i < more; ++i)
    {
        if (s.empty() || (s.front() & 0xC0) != 0x80)
            return 0xFFFD;
        c = c << 6 | (s.front() & 0x3F);
        s.remove_prefix(1);
    }
    return more == 0 ? 0xFFFD : c;
}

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

std::string title_of(std::string_view path)
{
    const auto stem = std::filesystem::path(path).stem().string();
    std::string_view rest = stem;
    std::string title;
    while (!rest.empty())
    {
        const auto c = next_character(rest);
        if (c >= 0x300 && c < 0x370)
            continue; // An accent on the letter before: macOS writes names like this
        if (c == '_')
            title += ' ';
        else if (c >= ' ' && c < 0x7F)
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
        // Without the extension: "a" comes before "a, short"
        std::ranges::sort(files, {}, [](const auto &file) { return file.stem().string(); });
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
    }
    if (flims.empty())
        throw std::runtime_error("No flim to play");

    for (auto it = flims.begin(); it != flims.end(); ++it)
    {
        const auto same = [&](const served_flim &other) { return other.entry.id == it->entry.id; };
        it->entry.id = id_of(std::filesystem::path(it->path).filename().string());
        //  0 means any flim, and two folders can have the same name
        while (it->entry.id == 0 || std::any_of(flims.begin(), it, same))
            ++it->entry.id;
    }
    return flims;
}

} // namespace macflim
