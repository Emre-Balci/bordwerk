#include <string>
#include <string_view>

#include "bord/app/about.hpp"
#include "bord/version.hpp"
#include "takt/core/status.hpp"
#include "test_framework.hpp"

TEST_CASE(about_version_matches_the_generated_header) {
    CHECK(bord::app::version() == std::string_view{BORD_VERSION_STRING});
    CHECK(bord::app::version().size() >= 5U);
}

TEST_CASE(about_banner_renders_multi_line_text) {
    std::string out;
    CHECK(bord::app::banner("HI", out) == takt::Status::kOk);
    CHECK(!out.empty());
    CHECK(out.back() == '\n');
    std::size_t lines{0U};
    for (const char c : out) {
        if (c == '\n') {
            ++lines;
        }
    }
    CHECK(lines == 7U);
}

TEST_CASE(about_banner_rejects_empty_text) {
    std::string out{"stale"};
    CHECK(bord::app::banner("", out) == takt::Status::kInvalidArgument);
    CHECK(out.empty());
}
