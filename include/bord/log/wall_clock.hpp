/// @file wall_clock.hpp
/// @brief Turning MonotonicClock times into the wall-clock times shown to people, on the consumer side.
///
/// Producers stamp records with
/// takt::MonotonicClock (never the wall clock on the real-time path). The log shows a time of day, so the
/// draining thread maps monotonic times to Unix milliseconds with one anchor: a (wall, monotonic) pair read once.
/// Later changes of the system clock do not move times already mapped, and records keep their order.
///
/// bordwerk reads the wall clock only through `bord::app` (AGENTS.md): `bord::app::make_log_clock()` makes the anchor.

#ifndef BORD_LOG_WALL_CLOCK_HPP
#define BORD_LOG_WALL_CLOCK_HPP

#include <cstdint>

#include "takt/time/clock.hpp"

namespace bord::log {

/// Maps MonotonicClock times to Unix milliseconds through one anchor.
class WallClock final {
public:
    /// The epoch at monotonic time zero: a placeholder until a real anchor is set.
    /// Not `= default`: chrono types are not noexcept in the C++ library of GCC 9, which would then delete it.
    constexpr WallClock() noexcept {}  // NOLINT(modernize-use-equals-default,hicpp-use-equals-default): above
    /// The anchor: Unix time @p anchor_unix_ms corresponds to monotonic time @p anchor.
    constexpr WallClock(const std::int64_t anchor_unix_ms, const takt::TimePoint anchor) noexcept
        : anchor_unix_ms_{anchor_unix_ms}, anchor_{anchor} {}

    /// @return anchor_unix_ms + floor((time - anchor) / 1 ms), saturating. The floor rounds toward minus infinity,
    /// so a time 1 ns before the anchor maps to anchor_unix_ms - 1.
    [[nodiscard]] std::int64_t to_unix_ms(takt::TimePoint time) const noexcept;

    [[nodiscard]] constexpr std::int64_t anchor_unix_ms() const noexcept {
        return anchor_unix_ms_;
    }
    [[nodiscard]] constexpr takt::TimePoint anchor() const noexcept {
        return anchor_;
    }

private:
    std::int64_t anchor_unix_ms_{0};
    takt::TimePoint anchor_{};
};

}  // namespace bord::log

#endif  // BORD_LOG_WALL_CLOCK_HPP
