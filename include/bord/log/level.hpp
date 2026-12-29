/// @file level.hpp
/// @brief The six log levels, their names, and how a level is read from an option or guessed from a line of text.
///
/// bordwerk has exactly the six built-in levels.

#ifndef BORD_LOG_LEVEL_HPP
#define BORD_LOG_LEVEL_HPP

#include <cstddef>
#include <cstdint>
#include <string_view>

#include "takt/core/status.hpp"
#include "takt/diagnostics/logger.hpp"

namespace bord::log {

/// Most to least verbose. The values are the levels' indices (level_index()).
enum class Level : std::uint8_t { kTrace, kDebug, kInfo, kWarn, kError, kFatal };

inline constexpr std::size_t kLevelCount{6U};
/// Cells of the longest level name ("TRACE", "DEBUG", "ERROR", "FATAL"); names are padded to it in columns.
inline constexpr std::size_t kLevelNameWidth{5U};

[[nodiscard]] constexpr std::size_t level_index(const Level level) noexcept {
    return static_cast<std::size_t>(level);
}

/// @return the level of @p index; an index past the last gives kFatal.
[[nodiscard]] constexpr Level level_from_index(const std::size_t index) noexcept {
    Level level{Level::kFatal};
    switch (index) {
        case 0U:
            level = Level::kTrace;
            break;
        case 1U:
            level = Level::kDebug;
            break;
        case 2U:
            level = Level::kInfo;
            break;
        case 3U:
            level = Level::kWarn;
            break;
        case 4U:
            level = Level::kError;
            break;
        default:
            break;
    }
    return level;
}

/// "TRACE", "DEBUG", "INFO", "WARN", "ERROR", "FATAL".
[[nodiscard]] constexpr std::string_view to_string(const Level level) noexcept {
    std::string_view name{"FATAL"};
    switch (level) {
        case Level::kTrace:
            name = "TRACE";
            break;
        case Level::kDebug:
            name = "DEBUG";
            break;
        case Level::kInfo:
            name = "INFO";
            break;
        case Level::kWarn:
            name = "WARN";
            break;
        case Level::kError:
            name = "ERROR";
            break;
        case Level::kFatal:
            break;
    }
    return name;
}

/// taktwerk's levels: kDebug → kDebug, kInfo → kInfo, kWarning → kWarn, kError → kError; anything else → kError.
[[nodiscard]] Level from_common(takt::LogLevel level) noexcept;

/// Reads a level name, ignoring ASCII case: trace/trc, debug/dbg, info/information/inf, warn/warning/wrn,
/// error/err, fatal/critical/crit/ftl. @return kOk and sets @p level, or kInvalidArgument and leaves it.
[[nodiscard]] takt::Status parse_level(std::string_view text, Level& level) noexcept;

/// Bytes of a line detect_level() looks at, without its escape sequences.
inline constexpr std::size_t kDetectWindow{96U};

/// Guesses the level of a line written by another program or a command (e.g. "[ERROR] disk full",
/// "warning: unused", "2026-01-02 10:00:00 INFO started"): the first word of the line's first kDetectWindow bytes
/// that names a level decides. Words are runs of ASCII letters; a word of three letters or more decides when
/// parse_level() accepts it; a single letter T, D, I, W, E or F decides only when written as "[X]"; a word cut by
/// the window's end decides nothing. Escape sequences are left out first, as sanitize() (text.hpp) does: the 'm' that
/// ends a colour code is no part of the word after it. @return the level found, or @p fallback.
[[nodiscard]] Level detect_level(std::string_view line, Level fallback) noexcept;

}  // namespace bord::log

#endif  // BORD_LOG_LEVEL_HPP
