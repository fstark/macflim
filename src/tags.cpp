#include "tags.hpp"

#include "common.hpp"
#include "errors.hpp"

#include <algorithm>
#include <format>

namespace macflim
{

namespace
{

/// A Mac reads the tags in one block: keep them small
constexpr size_t MAX_TAGS_SIZE = 32000;

std::string_view trim(std::string_view s)
{
    constexpr std::string_view blanks = " \t\r";
    const auto begin = s.find_first_not_of(blanks);
    if (begin == std::string_view::npos)
        return {};
    return s.substr(begin, s.find_last_not_of(blanks) - begin + 1);
}

bool is_name(std::string_view s)
{
    return !s.empty() && s.front() >= 'a' && s.front() <= 'z' &&
           std::ranges::all_of(s, [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-'; });
}

/// Is this a line of UTF-8 text?
bool is_text(std::string_view s)
{
    while (!s.empty())
        if (const auto c = next_utf8_character(s); c < ' ' || c == 0x7F || c == 0xFFFD)
            return false;
    return true;
}

} // namespace

flim_tags::flim_tags(const std::vector<uint8_t> &data)
{
    std::string_view rest(reinterpret_cast<const char *>(data.data()), data.size());
    while (!rest.empty())
    {
        const auto line = rest.substr(0, rest.find('\n'));
        rest.remove_prefix(std::min(rest.size(), line.size() + 1));
        const auto colon = line.find(':');
        if (colon == std::string_view::npos)
            continue;
        const auto name = trim(line.substr(0, colon));
        const auto value = trim(line.substr(colon + 1));
        if (is_name(name) && !value.empty())
            tags_.emplace_back(name, value);
    }
}

std::string flim_tags::first(std::string_view name) const
{
    const auto it = std::ranges::find(tags_, name, &tag::first);
    return it == tags_.end() ? std::string{} : it->second;
}

void flim_tags::set(const std::vector<tag> &changes)
{
    std::erase_if(tags_,
                  [&](const tag &t) { return std::ranges::find(changes, t.first, &tag::first) != changes.end(); });
    std::ranges::copy_if(changes, std::back_inserter(tags_), [](const tag &t) { return !t.second.empty(); });
}

std::vector<uint8_t> flim_tags::serialize() const
{
    std::string text;
    for (const auto &[name, value] : tags_)
        text += std::format("{}: {}\n", name, value);
    if (text.size() % 2)
        text += '\n'; //  An empty line is ignored
    if (text.size() > MAX_TAGS_SIZE)
        throw flim_error(std::format("The tags take {} bytes, the maximum is {}", text.size(), MAX_TAGS_SIZE));
    return {text.begin(), text.end()};
}

tag parse_tag(std::string_view text)
{
    const auto equal = text.find('=');
    if (equal == std::string_view::npos)
        throw config_error("Write tags as name=value, like artist=Eurythmics", std::string(text));
    const auto name = text.substr(0, equal);
    const auto value = trim(text.substr(equal + 1));
    if (!is_name(name))
        throw config_error("The name of a tag has lowercase letters, digits and '-', and starts with a letter",
                           std::string(name));
    if (!is_text(value))
        throw config_error(std::format("The value of the tag '{}' must be a single line of UTF-8 text", name),
                           std::string(value));
    return {std::string(name), std::string(value)};
}

} // namespace macflim
