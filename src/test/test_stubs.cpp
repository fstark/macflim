// Test stubs for symbols normally defined in flimmaker.cpp (main)

#include <filesystem>
#include <string>

namespace macflim
{

bool sDebug = false;
const char *version = "test-version";

const std::string temp_file()
{
    return (std::filesystem::temp_directory_path() / "test_temp_file.tmp").string();
}

} // namespace macflim
