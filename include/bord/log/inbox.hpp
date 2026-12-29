/// @file inbox.hpp
/// @brief A bounded inbox of text lines, for sources that already have text and are not real-time: command output,
///        worker threads, and the bridge from taktwerk's logger (takt_bridge.hpp).
///
/// Logger (logger.hpp) is for records
/// with a static format and arguments, from any thread including real-time ones. Text that arrives as whole lines
/// goes through LineInbox instead: push() copies the line under a mutex into storage reserved at init(), so it
/// never allocates, and drops the line (counting it) when the inbox is full. **Not for real-time threads** (it
/// locks).

#ifndef BORD_LOG_INBOX_HPP
#define BORD_LOG_INBOX_HPP

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include "bord/log/level.hpp"
#include "takt/core/status.hpp"

namespace bord::log {

/// Limits of LineInbox::init().
inline constexpr std::size_t kMaxInboxLines{65536U};
inline constexpr std::size_t kMaxInboxLineBytes{65536U};
/// Most bytes init() reserves for the lines' text: capacity × max_line_bytes.
inline constexpr std::size_t kMaxInboxTotalBytes{std::size_t{64U} * 1024U * 1024U};

/// A line popped from the inbox; @p text is valid only during the sink's call and is not sanitised yet.
struct InboxLine final {
    Level level{Level::kInfo};
    std::int64_t unix_ms{0};
    std::string_view text{};
};

/// Receives the drained lines; runs on the draining thread.
using InboxSink = void (*)(const InboxLine& line, void* context) noexcept;

/// Many producer threads (not real-time), one draining thread.
class LineInbox final {
public:
    LineInbox() noexcept = default;
    ~LineInbox() = default;
    LineInbox(const LineInbox&) = delete;
    LineInbox(LineInbox&&) = delete;
    LineInbox& operator=(const LineInbox&) = delete;
    LineInbox& operator=(LineInbox&&) = delete;

    /// Reserves room for @p capacity lines of up to @p max_line_bytes bytes each (all allocation happens here), and
    /// empties the inbox. Call it before any other thread uses the inbox.
    /// @return kOk; kInvalidArgument if capacity is 0 or above kMaxInboxLines, or max_line_bytes is 0 or above
    ///         kMaxInboxLineBytes; kResourceLimit if capacity × max_line_bytes is above kMaxInboxTotalBytes (checked
    ///         without overflow on 32-bit). On an error the inbox is unusable (push() drops everything) until a
    ///         successful init().
    [[nodiscard]] takt::Status init(std::size_t capacity, std::size_t max_line_bytes) noexcept;

    /// Any thread (not real-time). Copies the first utf8_prefix_bytes(text, max_line_bytes) bytes of @p text
    /// (text.hpp) with @p level and @p unix_ms (milliseconds since the epoch). A line ending in '\n' or "\r\n"
    /// keeps those bytes: the caller strips them.
    /// @return true if queued; false if the inbox is full or not initialised (the line is dropped and counted).
    bool push(Level level, std::int64_t unix_ms, std::string_view text) noexcept;

    /// The draining thread. Passes at most @p max_lines lines to @p sink in the order they were pushed, each removed
    /// from the inbox before the sink sees it. The mutex is **not** held while the sink runs (each line is moved to a
    /// buffer of the drain first, by swapping strings of equal capacity, so nothing allocates), so a sink may take its
    /// time without blocking push().
    /// @pre sink != nullptr
    /// @return the number of lines passed to @p sink.
    std::size_t drain(InboxSink sink, void* context, std::size_t max_lines) noexcept;

    /// Any thread. Lines dropped so far.
    [[nodiscard]] std::uint64_t dropped() const noexcept;
    /// Any thread. Lines queued now (may be stale when used).
    [[nodiscard]] std::size_t size() const noexcept;

private:
    struct Slot final {
        Level level{Level::kInfo};
        std::int64_t unix_ms{0};
        std::string text{};
    };

    mutable std::mutex mutex_{};
    std::vector<Slot> slots_{};   // A ring of capacity slots, each text reserved to max_line_bytes.
    std::string drain_buffer_{};  // The draining thread's copy of the line being passed to the sink.
    std::size_t head_{0U};        // The oldest line.
    std::size_t count_{0U};
    std::size_t max_line_bytes_{0U};
    std::uint64_t dropped_{0U};
};

}  // namespace bord::log

#endif  // BORD_LOG_INBOX_HPP
