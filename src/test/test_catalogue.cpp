#include "../doctest.h"

#include "../file_handle.hpp"
#include "../flim.hpp"
#include "../streaming/catalogue.hpp"

#include <filesystem>
#include <fstream>
#include <set>
#include <string>
#include <vector>

namespace macflim
{

namespace
{

/// A folder that goes away with the test
struct test_folder
{
    std::filesystem::path path = std::filesystem::temp_directory_path() / "macflim_test_catalogue";
    test_folder()
    {
        std::filesystem::remove_all(path);
        std::filesystem::create_directories(path);
    }
    ~test_folder()
    {
        std::filesystem::remove_all(path);
    }
    void add_flim(const std::string &name, size_t ticks) const
    {
        std::vector<uint8_t> info;
        flim_info{512, 342, false, ticks, ticks, 1500}.serialize(info);
        flim f;
        f.add_component(component_type::info, info);
        std::filesystem::create_directories((path / name).parent_path());
        file_handle fh((path / name).string(), "wb");
        f.write(fh);
    }
};

} // namespace

TEST_CASE("catalogue: titles that an old Mac can show")
{
    CHECK(title_of("Sweet_Dreams.flim") == "Sweet Dreams");
    CHECK(title_of("some/folder/a.b.flim") == "a.b");
    CHECK(title_of("\xC3\x89t\xC3\xA9.flim") == "Ete");   // As most systems write it
    CHECK(title_of("E\xCC\x81te\xCC\x81.flim") == "Ete"); // As macOS does
    CHECK(title_of("a\xE2\x82\xAC.flim") == "a?");        // Euro
    CHECK(title_of("a\xF0\x9F\x8E\xAC"
                   "b.flim") == "a?b");                // Emoji
    CHECK(title_of("a\xC3.flim").size() <= MAX_TITLE); // Not UTF-8: anything, but no crash
    CHECK(title_of(std::string(40, 'x') + ".flim") == std::string(32, 'x') + "...");
    CHECK(title_of(std::string(35, 'x') + ".flim") == std::string(35, 'x'));
}

TEST_CASE("catalogue: the posters of the flims")
{
    test_folder folder;
    std::vector<uint8_t> info;
    flim_info{512, 342, false, 60, 60, 1500}.serialize(info);
    const auto add = [&](const std::string &name, const std::vector<uint8_t> &poster)
    {
        flim f;
        f.add_component(component_type::info, info);
        f.add_component(component_type::poster, poster);
        file_handle fh((folder.path / name).string(), "wb");
        f.write(fh);
    };
    add("a.flim", std::vector<uint8_t>(POSTER_SIZE, 0x55));
    add("b.flim", {});
    folder.add_flim("c.flim", 60);
    const auto flims = load_catalogue({folder.path.string()});
    REQUIRE(flims.size() == 3);
    CHECK(flims[0].poster == std::vector<uint8_t>(POSTER_SIZE, 0x55));
    CHECK(flims[1].poster.empty());
    CHECK(flims[2].poster.empty());
}

TEST_CASE("catalogue: the title in the tags comes before the name of the file")
{
    test_folder folder;
    folder.add_flim("a.flim", 60);
    const auto path = (folder.path / "b.flim").string();
    flim_tags tags;
    tags.set({{"artist", "Beyonc\xC3\xA9"}, {"title", "A_D\xC3\xA9j\xC3\xA0 vu"}});
    std::vector<uint8_t> info;
    flim_info{512, 342, false, 60, 60, 1500}.serialize(info);
    flim f;
    f.add_component(component_type::info, info);
    f.set_component(component_type::tags, tags.serialize());
    {
        file_handle fh(path, "wb");
        f.write(fh);
    }
    const auto flims = load_catalogue({folder.path.string()});
    REQUIRE(flims.size() == 2);
    CHECK(flims[0].entry.title == "A_Deja vu"); // Sorted by title, and '_' stays: someone typed it
    CHECK(flims[0].tags.first("artist") == "Beyonc\xC3\xA9");
    CHECK(flims[1].entry.title == "a");
}

TEST_CASE("catalogue: a folder is sorted by title")
{
    test_folder folder;
    folder.add_flim("a, short.flim", 60);
    folder.add_flim("a.flim", 60);
    const auto flims = load_catalogue({folder.path.string()});
    REQUIRE(flims.size() == 2);
    CHECK(flims[0].entry.title == "a");
    CHECK(flims[1].entry.title == "a, short");
}

TEST_CASE("catalogue: the flims of a folder")
{
    test_folder folder;
    folder.add_flim("b.flim", 600);
    folder.add_flim("a.FLIM", 1200);
    folder.add_flim("other/b.flim", 60);
    std::ofstream(folder.path / "broken.flim") << "not a flim";
    std::ofstream(folder.path / "._b.flim") << "not a flim";
    std::ofstream(folder.path / "notes.txt") << "hello";

    const auto flims = load_catalogue({folder.path.string()});
    REQUIRE(flims.size() == 2);
    CHECK(flims[0].entry.title == "a");
    CHECK(flims[0].entry.ticks == 1200);
    CHECK(flims[1].entry.title == "b");
    CHECK(flims[1].entry.width == 512);
    CHECK(flims[1].entry.height == 342);
    CHECK(flims[1].info.byterate == 1500);

    //  The id doesn't depend on the other flims, and two flims never have the same
    const auto more = load_catalogue({(folder.path / "b.flim").string(), (folder.path / "other").string()});
    REQUIRE(more.size() == 2);
    CHECK(more[0].entry.id == flims[1].entry.id);
    CHECK(std::set<uint32_t>{0, flims[0].entry.id, flims[1].entry.id, more[1].entry.id}.size() == 4);
}

TEST_CASE("catalogue: errors")
{
    test_folder folder;
    CHECK_THROWS((void)load_catalogue({folder.path.string()})); // Nothing in it
    std::ofstream(folder.path / "broken.flim") << "not a flim";
    CHECK_THROWS((void)load_catalogue({(folder.path / "broken.flim").string()}));
    CHECK_THROWS((void)load_catalogue({(folder.path / "absent.flim").string()}));
}

} // namespace macflim
