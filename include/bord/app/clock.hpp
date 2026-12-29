/// @file clock.hpp
/// @brief The only place bordwerk reads wall-clock time (file dates, log stamps), so tests can fix it.

#ifndef BORD_APP_CLOCK_HPP
#define BORD_APP_CLOCK_HPP

#include <cstdint>
#include <string>

#include "bord/log/wall_clock.hpp"

namespace bord::app {

using WallClockFunction = std::int64_t (*)() noexcept;

/// Seconds since the Unix epoch (UTC), from the function set by set_wall_clock(), else the system's clock.
[[nodiscard]] std::int64_t wall_now() noexcept;

/// Milliseconds since the Unix epoch (UTC): the system's clock, or wall_now() * 1000 when set_wall_clock() set a
/// function (tests then see whole seconds). Any thread.
[[nodiscard]] std::int64_t wall_now_ms() noexcept;

/// Replaces the clock (tests); nullptr restores the system's. Not thread-safe: set it before starting bordwerk.
void set_wall_clock(WallClockFunction clock) noexcept;

/// The local time zone's offset from UTC at @p unix_ms, in minutes (e.g. +180 for UTC+3, -300 for UTC-5), from the
/// C library (TZ and daylight saving time respected). @return the offset, clamped to -1440 … 1440; 0 if the C library
/// cannot convert @p unix_ms.
[[nodiscard]] std::int32_t local_utc_offset_minutes(std::int64_t unix_ms) noexcept;

/// An anchor for log times read now: wall_now_ms() and takt::MonotonicClock::now(), one directly after the other.
[[nodiscard]] log::WallClock make_log_clock() noexcept;

/// Formats @p seconds (since the epoch) in local time as "YYYY-MM-DD HH:MM" (or "HH:MM:SS" when @p time_only).
[[nodiscard]] std::string format_local_time(std::int64_t seconds, bool time_only = false) noexcept;

}  // namespace bord::app

#endif  // BORD_APP_CLOCK_HPP
