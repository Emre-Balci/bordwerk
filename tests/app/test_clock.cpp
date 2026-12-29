#include <cstdint>
#include <cstdlib>
#include <ctime>
#include <string>

#include "bord/app/clock.hpp"
#include "test_framework.hpp"

// Tests of bord/app/clock.hpp.

// The tests change the environment while no other thread runs.
// NOLINTBEGIN(concurrency-mt-unsafe)
namespace {

std::int64_t fixed_clock() noexcept {
    return 86400 + 3600 + 61;  // 1970-01-02 01:01:01 UTC
}

}  // namespace

TEST_CASE(clock_system_time_is_plausible) {
    bord::app::set_wall_clock(nullptr);
    CHECK(bord::app::wall_now() > 1'600'000'000);
}

TEST_CASE(clock_set_wall_clock_fixes_wall_now) {
    bord::app::set_wall_clock(&fixed_clock);
    CHECK(bord::app::wall_now() == 90061);
    bord::app::set_wall_clock(nullptr);
    CHECK(bord::app::wall_now() != 90061);
}

TEST_CASE(clock_format_local_time_in_utc) {
    const char* const old{std::getenv("TZ")};
    const bool had{old != nullptr};
    const std::string saved{had ? old : ""};
    CHECK(setenv("TZ", "UTC", 1) == 0);
    tzset();
    CHECK(bord::app::format_local_time(90061) == "1970-01-02 01:01");
    CHECK(bord::app::format_local_time(90061, true) == "01:01:01");
    CHECK(bord::app::format_local_time(1'700'000'000) == "2023-11-14 22:13");
    if (had) {
        setenv("TZ", saved.c_str(), 1);
    } else {
        unsetenv("TZ");
    }
    tzset();
}

// NOLINTEND(concurrency-mt-unsafe)
