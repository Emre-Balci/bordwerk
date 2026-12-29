/// @file takt_bridge.hpp
/// @brief Shows the lines of taktwerk's logger (takt::Logger) in bordwerk's log: a takt::LogSink that puts each line
///        into a LineInbox, which bordwerk drains (log_source(LineInbox&), source.hpp).
///
/// A host that already logs with taktwerk keeps its
/// loggers and only changes the sink of its draining thread:
/// @code
///   bord::log::LineInbox inbox{};                               // init()ed before use
///   const bord::log::WallClock clock{bord::app::make_log_clock()};
///   bord::log::TaktBridge bridge{&inbox, &clock};
///   g_control_log.drain(&bord::log::takt_sink, &bridge, 64U); // instead of takt::write_log_line_to_fd
///   options.log_sources.push_back(bord::log::log_source(inbox));
/// @endcode
/// Consumer side: it runs on taktwerk's draining thread, never on a real-time one (LineInbox locks).

#ifndef BORD_LOG_TAKT_BRIDGE_HPP
#define BORD_LOG_TAKT_BRIDGE_HPP

#include <cstddef>
#include <cstdint>
#include <string_view>

#include "bord/log/inbox.hpp"
#include "bord/log/level.hpp"
#include "bord/log/wall_clock.hpp"
#include "takt/core/status.hpp"
#include "takt/time/clock.hpp"

namespace bord::log {

/// Largest <seconds> parse_common_line() accepts (about 292 years of uptime; INT64_MAX ns is 9223372036.85 s).
inline constexpr std::int64_t kMaxCommonSeconds{9223372035};

/// A line of taktwerk's logger, split into its parts.
struct CommonLine final {
    takt::TimePoint time{};  ///< MonotonicClock time of the record.
    Level level{Level::kInfo};
    std::string_view message{};  ///< A part of the text given to parse_common_line().
};

/// Splits one line written by takt::format_log_record(): "<seconds>.<nanoseconds> <LEVEL> <message>\n".
/// - The '\n' at the end, if any, and then a '\r' at the end, if any, are not part of the line.
/// - <seconds> is 1 to 10 ASCII digits (leading zeros allowed) with a value of at most kMaxCommonSeconds;
///   <nanoseconds> is exactly 9 ASCII digits. time is TimePoint{} + seconds + nanoseconds.
/// - Exactly one space follows each of the first two fields. <LEVEL> is a word that parse_level() accepts (taktwerk
///   writes DEBUG, INFO, WARNING and ERROR); level is its level.
/// - message is the rest of the line (it may be empty: "1.000000000 INFO \n" gives "").
/// @return kOk and @p line set; kInvalidArgument if @p text does not have this form (@p line is then untouched).
[[nodiscard]] takt::Status parse_common_line(std::string_view text, CommonLine& line) noexcept;

/// The context of takt_sink().
struct TaktBridge final {
    LineInbox* inbox{nullptr};
    const WallClock* clock{nullptr};  ///< Maps the lines' MonotonicClock times to Unix times.
};

/// A takt::LogSink. @p context points to a TaktBridge. For each line: if parse_common_line() accepts it, pushes
/// (level, clock->to_unix_ms(time), message) into the inbox; otherwise pushes the whole line (without its '\n' and
/// '\r', as above) with the level detect_level(line, Level::kInfo) and the time
/// clock->to_unix_ms(takt::MonotonicClock::now()). A line the inbox drops is counted by the inbox.
/// @pre context != nullptr, its inbox and clock are not null, and text != nullptr unless length == 0.
void takt_sink(const char* text, std::size_t length, void* context) noexcept;

}  // namespace bord::log

#endif  // BORD_LOG_TAKT_BRIDGE_HPP
