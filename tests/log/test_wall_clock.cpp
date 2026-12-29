#include <chrono>
#include <cstdint>
#include <limits>

#include "bord/log/wall_clock.hpp"
#include "test_framework.hpp"

// Tests of bord/log/wall_clock.hpp.

namespace {

takt::TimePoint at_ns(const std::int64_t nanoseconds) noexcept {
    return takt::TimePoint{std::chrono::nanoseconds{nanoseconds}};
}

}  // namespace

TEST_CASE(log_wall_clock_maps_through_its_anchor) {
    const bord::log::WallClock clock{1000, at_ns(1000000000)};
    CHECK(clock.anchor_unix_ms() == 1000);
    CHECK(clock.anchor() == at_ns(1000000000));
    CHECK(clock.to_unix_ms(at_ns(1000000000)) == 1000);
    CHECK(clock.to_unix_ms(at_ns(1001000000)) == 1001);
    CHECK(clock.to_unix_ms(at_ns(1001999999)) == 1001);  // Rounded down.
    CHECK(clock.to_unix_ms(at_ns(999999999)) == 999);    // 1 ns before the anchor: floor, not toward zero.
    CHECK(clock.to_unix_ms(at_ns(999000000)) == 999);
    CHECK(clock.to_unix_ms(at_ns(998999999)) == 998);
    CHECK(clock.to_unix_ms(at_ns(61000000000)) == 61000);
}

TEST_CASE(log_wall_clock_default_is_the_epoch_at_time_zero) {
    const bord::log::WallClock clock{};
    CHECK(clock.anchor_unix_ms() == 0);
    CHECK(clock.anchor() == takt::TimePoint{});
    CHECK(clock.to_unix_ms(at_ns(2500000)) == 2);
    CHECK(clock.to_unix_ms(at_ns(-1)) == -1);
}

TEST_CASE(log_wall_clock_saturates) {
    constexpr std::int64_t kMax{std::numeric_limits<std::int64_t>::max()};
    constexpr std::int64_t kMin{std::numeric_limits<std::int64_t>::min()};
    const bord::log::WallClock far_anchor{kMax - 5, at_ns(0)};
    CHECK(far_anchor.to_unix_ms(at_ns(1000000000)) == kMax);  // anchor + 1000 ms overflows.
    const bord::log::WallClock low_anchor{kMin + 5, at_ns(0)};
    CHECK(low_anchor.to_unix_ms(at_ns(-1000000000)) == kMin);
    // The nanosecond difference itself overflows: no undefined behaviour, the result saturates.
    const bord::log::WallClock negative_anchor{0, at_ns(kMin + 10)};
    CHECK(negative_anchor.to_unix_ms(at_ns(kMax - 10)) > 0);
    const bord::log::WallClock positive_anchor{0, at_ns(kMax - 10)};
    CHECK(positive_anchor.to_unix_ms(at_ns(kMin + 10)) < 0);
}
