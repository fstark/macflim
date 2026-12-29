#pragma once

//  What a flim is about: its artist, title, director... See docs/FORMAT.md

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace macflim
{

/// A name and its value, such as {"artist", "Eurythmics"}
using tag = std::pair<std::string, std::string>;

/// The tags of a flim, in order. The same name can come several times: a movie has several actors.
class flim_tags
{
    std::vector<tag> tags_;

  public:
    flim_tags() = default;

    /// Reads the tags component. Ignores the lines it doesn't understand
    explicit flim_tags(const std::vector<uint8_t> &data);

    [[nodiscard]] const std::vector<tag> &all() const
    {
        return tags_;
    }

    /// The first value of that name, or an empty string
    [[nodiscard]] std::string first(std::string_view name) const;

    /// Sets tags: the values given for a name replace all those it had, and an empty value removes them
    void set(const std::vector<tag> &changes);

    /// The tags component, of an even size as flims need. Empty without tags. Throws if it is too large
    [[nodiscard]] std::vector<uint8_t> serialize() const;
};

/// Reads 'name=value', as given on the command line. Throws if the format can't hold it
[[nodiscard]] tag parse_tag(std::string_view text);

} // namespace macflim
