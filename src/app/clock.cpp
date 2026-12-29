#include "bord/app/clock.hpp"

#include <array>
#include <cstddef>
#include <ctime>

#include "takt/time/clock.hpp"

namespace bord::app {

namespace {

WallClockFunction g_clock{nullptr};  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables): set before start

constexpr std::int64_t kMillisPerSecond{1000};
constexpr std::int64_t kNanosPerMilli{1000000};
constexpr std::int64_t kMaxOffsetMinutes{1440};

/// The system's wall clock, or {0, 0} if it cannot be read.
timespec system_time() noexcept {
    // This file is the one place bordwerk reads the system's wall clock (AGENTS.md).
    timespec now{};
    if (clock_gettime(CLOCK_REALTIME, &now) != 0) {
        now = timespec{};
    }
    return now;
}

/// @p value / @p divisor rounded toward minus infinity. @pre divisor > 0
[[nodiscard]] constexpr std::int64_t floor_divide(const std::int64_t value, const std::int64_t divisor) noexcept {
    const std::int64_t quotient{value / divisor};
    return ((value % divisor) < 0) ? (quotient - 1) : quotient;
}

}  // namespace

std::int64_t wall_now() noexcept {
    return (g_clock != nullptr) ? g_clock() : static_cast<std::int64_t>(system_time().tv_sec);
}

std::int64_t wall_now_ms() noexcept {
    std::int64_t milliseconds{0};
    if (g_clock != nullptr) {
        milliseconds = g_clock() * kMillisPerSecond;
    } else {
        const timespec now{system_time()};
        milliseconds = (static_cast<std::int64_t>(now.tv_sec) * kMillisPerSecond) +
                       (static_cast<std::int64_t>(now.tv_nsec) / kNanosPerMilli);
    }
    return milliseconds;
}

void set_wall_clock(const WallClockFunction clock) noexcept {
    g_clock = clock;
}

std::int32_t local_utc_offset_minutes(const std::int64_t unix_ms) noexcept {
    const std::int64_t whole_seconds{floor_divide(unix_ms, kMillisPerSecond)};
    const std::time_t seconds{static_cast<std::time_t>(whole_seconds)};
    std::int32_t minutes{0};
    std::tm local{};
    if (localtime_r(&seconds, &local) != nullptr) {
        const std::int64_t offset_seconds{local.tm_gmtoff};
        const std::int64_t whole_minutes{floor_divide(offset_seconds, 60)};
        if (whole_minutes > kMaxOffsetMinutes) {
            minutes = static_cast<std::int32_t>(kMaxOffsetMinutes);
        } else if (whole_minutes < -kMaxOffsetMinutes) {
            minutes = static_cast<std::int32_t>(-kMaxOffsetMinutes);
        } else {
            minutes = static_cast<std::int32_t>(whole_minutes);
        }
    }
    return minutes;
}

log::WallClock make_log_clock() noexcept {
    const std::int64_t unix_ms{wall_now_ms()};
    return log::WallClock{unix_ms, takt::MonotonicClock::now()};
}

std::string format_local_time(const std::int64_t seconds, const bool time_only) noexcept {
    const std::time_t stamp{static_cast<std::time_t>(seconds)};
    std::tm parts{};
    std::string text{};
    if (localtime_r(&stamp, &parts) != nullptr) {
        std::array<char, 64U> buffer{};
        const std::size_t size{time_only ? std::strftime(buffer.data(), buffer.size(), "%H:%M:%S", &parts)
                                         : std::strftime(buffer.data(), buffer.size(), "%Y-%m-%d %H:%M", &parts)};
        text.assign(buffer.data(), size);
    }
    return text;
}

}  // namespace bord::app
