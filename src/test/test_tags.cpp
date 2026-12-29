#include "../doctest.h"

#include "../errors.hpp"
#include "../flim.hpp"
#include "../tags.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace macflim
{

static std::vector<uint8_t> bytes(std::string_view s)
{
    return {s.begin(), s.end()};
}

TEST_CASE("tags: written as lines of text, of an even size")
{
    flim_tags tags;
    CHECK(tags.serialize().empty());
    tags.set({{"a", "b"}});
    CHECK(tags.serialize() == bytes("a: b\n\n"));
    tags.set({{"title", "Alien"}, {"actor", "Sigourney Weaver"}, {"actor", "Tom Skerritt"}});
    const auto data = tags.serialize();
    CHECK(data.size() % 2 == 0);
    CHECK(flim_tags(data).all() == tags.all());
    CHECK(tags.first("actor") == "Sigourney Weaver");
    CHECK(tags.first("director").empty());
}

TEST_CASE("tags: setting a name replaces its values, an empty value removes them")
{
    flim_tags tags;
    tags.set({{"actor", "one"}, {"title", "t"}, {"actor", "two"}});
    tags.set({{"actor", "three"}});
    CHECK(tags.all() == std::vector<tag>{{"title", "t"}, {"actor", "three"}});
    tags.set({{"actor", ""}, {"title", ""}});
    CHECK(tags.all().empty());
}

TEST_CASE("tags: reading ignores what it doesn't understand")
{
    const flim_tags tags(bytes("no colon\n\n: no name\nBad Name: x\ntitle:  a: b \r\nempty:\nlast: no end of line"));
    CHECK(tags.all() == std::vector<tag>{{"title", "a: b"}, {"last", "no end of line"}});
}

TEST_CASE("tags: from the command line")
{
    CHECK(parse_tag("title=Sweet Dreams (Are Made = of This)") == tag{"title", "Sweet Dreams (Are Made = of This)"});
    CHECK(parse_tag("artist=Beyonc\xC3\xA9") == tag{"artist", "Beyonc\xC3\xA9"});
    CHECK(parse_tag("year= ") == tag{"year", ""});
    CHECK_THROWS_AS((void)parse_tag("title"), config_error);
    CHECK_THROWS_AS((void)parse_tag("=x"), config_error);
    CHECK_THROWS_AS((void)parse_tag("Title=x"), config_error);
    CHECK_THROWS_AS((void)parse_tag("title=two\nlines"), config_error);
    CHECK_THROWS_AS((void)parse_tag("title=\xE9t\xE9"), config_error); // Not UTF-8
}

TEST_CASE("tags: too large for a Mac")
{
    flim_tags tags;
    tags.set({{"summary", std::string(40000, 'x')}});
    CHECK_THROWS_AS((void)tags.serialize(), flim_error);
}

TEST_CASE("tags: the seventh component of a flim, whatever the others")
{
    flim f;
    f.add_component(component_type::info, {1, 2});
    f.set_component(component_type::tags, bytes("a: b\n\n"));
    REQUIRE(f.component_count() == 7);
    CHECK(f.component(6).type == 6);
    CHECK(f.find_component_data(component_type::seek) == nullptr);
    CHECK(flim_tags(*f.find_component_data(component_type::tags)).first("a") == "b");
}

} // namespace macflim
