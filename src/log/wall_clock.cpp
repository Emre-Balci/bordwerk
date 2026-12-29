#include "bord/log/wall_clock.hpp"

#include "takt/numeric/integer.hpp"

namespace bord::log {
namespace {

constexpr std::int64_t kNanosPerMilli{1000000};

/// floor(value / divisor) for a positive divisor.
constexpr std::int64_t floor_divide(const std::int64_t value, const std::int64_t divisor) noexcept {
    std::int64_t quotient{value / divisor};
    if (((value % divisor) != 0) && (value < 0)) {
        --quotient;
    }
    return quotient;
}

}  // namespace

std::int64_t WallClock::to_unix_ms(const takt::TimePoint time) const noexcept {
    // The difference is taken in nanoseconds with saturation: a time far from the anchor must not overflow.
    const std::int64_t time_ns{time.time_since_epoch().count()};
    const std::int64_t anchor_ns{anchor_.time_since_epoch().count()};
    const std::int64_t delta_ns{takt::saturating_sub(time_ns, anchor_ns)};
    return takt::saturating_add(anchor_unix_ms_, floor_divide(delta_ns, kNanosPerMilli));
}

}  // namespace bord::log
