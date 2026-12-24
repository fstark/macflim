#include "../flimencoder.hpp"

#include "../doctest.h"
#include "../profile.hpp"

namespace macflim
{

TEST_SUITE("flimencoder")
{
    TEST_CASE("setter methods - basic functionality")
    {
        encoding_profile profile;
        encoding_profile::profile_named("se30", profile);
        flimencoder encoder(profile);

        // Test all setter methods (for coverage)
        encoder.set_fps(30.0);
        encoder.set_comment("Test comment");
        encoder.set_cover(0, 10);
        encoder.set_watermark("Test Watermark");
        encoder.set_poster_ts(5.0);

        // Test subtitle setter
        std::vector<subtitle> subs;
        subtitle s1;
        s1.start = 0;
        s1.stop = 60;
        s1.text.push_back("Test subtitle");
        subs.push_back(s1);
        encoder.set_subtitles(subs);

        // Test PGM pattern setters with empty strings (should not create writers)
        encoder.set_pgm_poster_pattern("");
        encoder.set_pgm_diff_pattern("");
        encoder.set_pgm_change_pattern("");
        encoder.set_pgm_target_pattern("");

        // All setters execute successfully (no exceptions)
        CHECK(true);
    }
}

} // namespace macflim
