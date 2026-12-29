/// @file text.hpp
/// @brief Text for the log: terminal-safe messages, cutting UTF-8 at a code point, times of day and dates.
///
/// The `log` group includes nothing else of bordwerk, so it decodes UTF-8 itself.

#ifndef BORD_LOG_TEXT_HPP
#define BORD_LOG_TEXT_HPP

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace bord::log {

/// Most bytes of one escape sequence that sanitize() skips; see rule 2.
inline constexpr std::size_t kMaxEscapeLength{256U};

/// Appends a terminal-safe copy of @p in to @p out (which is not cleared first).
///
/// @p in is read from left to right, once, and each step applies the first rule that matches at the current
/// position:
/// 1. **CSI**: ESC (0x1B) followed by '[': the sequence is removed, up to and including its final byte (the first
///    byte in 0x40-0x7E after the '['). Colour codes disappear and their text stays.
/// 2. **OSC**: ESC followed by ']': removed up to and including the first BEL (0x07), or the first ESC '\\' (both
///    bytes). Rules 1 and 2 remove at most kMaxEscapeLength bytes counted from the ESC: when no end is found within
///    them (or before the end of @p in), only the ESC and the '[' or ']' are removed, and reading goes on after
///    them.
/// 3. **Other ESC**: ESC followed by any other byte: both are removed. A lone ESC at the end is removed.
/// 4. **Tab** (0x09): becomes one space.
/// 5. **Other C0 controls and DEL** (0x00-0x1F except tab and ESC, and 0x7F; CR and LF too): each becomes '?'.
/// 6. **UTF-8**: a valid sequence (shortest form, no surrogates, at most U+10FFFF) is copied, except that the C1
///    controls U+0080-U+009F become '?', and that the bidirectional controls and the line and paragraph separators
///    are removed: U+061C, U+200E-U+200F, U+2028-U+202E, U+2066-U+2069 ("Trojan Source").
/// 7. **Invalid UTF-8**: one byte is consumed and U+FFFD (EF BF BD) is appended.
///
/// Example: "a\tb\x1b[1;31mc\x1b[0m\r\n\xff" → "a bc??\xEF\xBF\xBD". The output is never longer than
/// 3 × in.size() bytes. The loop is bounded by in.size() (every step consumes at least one byte).
void sanitize(std::string_view in, std::string& out) noexcept;

/// sanitize() that appends at most @p max_bytes bytes: it stops before the first character (one step of the rules
/// above) that would take @p out past them, so the output ends at a whole code point and is exactly the first
/// utf8_prefix_bytes(s, max_bytes) bytes of what sanitize() would append, s. @p in is read no further than that
/// character, and @p out never grows by more than @p max_bytes, whatever the size of @p in.
void sanitize(std::string_view in, std::string& out, std::size_t max_bytes) noexcept;

/// @return true if @p text is what sanitize() leaves unchanged.
[[nodiscard]] bool is_sanitized(std::string_view text) noexcept;

/// Cuts @p text to at most @p max_bytes bytes without splitting a UTF-8 sequence: the byte length of the longest
/// start of @p text of at most @p max_bytes bytes that ends at the end of a code point, stepping as sanitize() does
/// (a valid sequence is one step; a byte of invalid UTF-8, a truncated sequence's included, is a step of its own).
[[nodiscard]] std::size_t utf8_prefix_bytes(std::string_view text, std::size_t max_bytes) noexcept;

/// Characters of a time of day, "HH:MM:SS.mmm".
inline constexpr std::size_t kTimeOfDayWidth{12U};
/// Shown for a line without a time.
inline constexpr std::string_view kNoTime{"--:--:--.---"};
using TimeOfDayText = std::array<char, kTimeOfDayWidth>;

/// "HH:MM:SS.mmm" of @p unix_ms (milliseconds since the epoch, UTC) shifted by @p utc_offset_minutes (local time).
/// Times before the epoch are formatted correctly (floored). Times are saturated: one near INT64_MIN or INT64_MAX
/// (after adding the offset) is shown as INT64_MIN or INT64_MAX.
[[nodiscard]] TimeOfDayText format_time_of_day(std::int64_t unix_ms, std::int32_t utc_offset_minutes) noexcept;

/// Characters of a date and time, "YYYY-MM-DD HH:MM:SS.mmm".
inline constexpr std::size_t kDateTimeWidth{23U};
using DateTimeText = std::array<char, kDateTimeWidth>;
/// The first and the last millisecond format_date_time() writes as such: 0001-01-01 00:00:00.000 and
/// 9999-12-31 23:59:59.999 (UTC); earlier and later times are clamped to them (after the offset is applied).
inline constexpr std::int64_t kMinDateTimeMs{-62135596800000};
inline constexpr std::int64_t kMaxDateTimeMs{253402300799999};

/// "YYYY-MM-DD HH:MM:SS.mmm" of @p unix_ms shifted by @p utc_offset_minutes (proleptic Gregorian calendar;
/// saturating, clamped to kMinDateTimeMs..kMaxDateTimeMs).
[[nodiscard]] DateTimeText format_date_time(std::int64_t unix_ms, std::int32_t utc_offset_minutes) noexcept;

}  // namespace bord::log

#endif  // BORD_LOG_TEXT_HPP
