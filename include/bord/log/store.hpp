/// @file store.hpp
/// @brief What the log panel shows: for each level its count and latest record, and the recent lines.
///
/// One thread
/// owns a LogStore (bordwerk's UI thread): it adds the drained entries and lines, and the panel is drawn from it. No
/// locks; no other thread may touch it.

#ifndef BORD_LOG_STORE_HPP
#define BORD_LOG_STORE_HPP

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "bord/log/level.hpp"
#include "takt/core/status.hpp"

namespace bord::log {

/// Limits of StoreConfig.
inline constexpr std::size_t kMaxHistoryLines{1000000U};
inline constexpr std::size_t kMinMessageBytes{16U};
inline constexpr std::size_t kMaxMessageBytes{65536U};

struct StoreConfig final {
    /// How many recent lines are kept (the oldest is dropped first). 1 … kMaxHistoryLines.
    std::size_t history_lines{10000U};
    /// Longest stored message in bytes, after sanitising. kMinMessageBytes … kMaxMessageBytes.
    std::size_t max_message_bytes{1024U};
};

/// One stored line: sanitised text (text.hpp), cut to max_message_bytes.
struct StoredLine final {
    Level level{Level::kInfo};
    std::int64_t unix_ms{0};
    std::string text{};
};

/// Per level: how many records arrived, and the latest one.
struct LevelSummary final {
    std::uint64_t count{0U};
    bool has_latest{false};
    std::int64_t latest_unix_ms{0};
    std::string latest_text{};  ///< Sanitised and cut like StoredLine::text.
};

class LogStore final {
public:
    LogStore() noexcept = default;

    /// Validates @p config and empties the store (lines, summaries, total, dropped); version() and generation()
    /// advance. @return kOk; kInvalidArgument if a field is outside its limits (the store is then left as it was).
    [[nodiscard]] takt::Status init(const StoreConfig& config) noexcept;

    /// Adds one record. Before a successful init() it does nothing.
    ///
    /// The text is sanitize(message) (text.hpp), cut to its first utf8_prefix_bytes(sanitised, max_message_bytes)
    /// bytes, made by the bounded sanitize() so that a long message is never copied whole. Then:
    /// - the level's count increases by one (saturating at UINT64_MAX), and its latest becomes this record (whatever
    ///   unix_ms is, the latest is the last one added, not the one with the greatest time);
    /// - the line is appended to the history; when history_lines are already held, the oldest is removed first
    ///   (its storage is reused);
    /// - total() increases by one (saturating), and version() advances.
    /// A level past kFatal is stored as kFatal.
    void add(Level level, std::int64_t unix_ms, std::string_view message) noexcept;

    /// Sets the count of records lost before reaching the store (the sum of the sources' dropped counts); version()
    /// advances only when the value changes.
    void set_dropped(std::uint64_t dropped) noexcept;

    /// Empties the lines and the summaries and sets total() to 0, keeping the configuration and dropped(); version()
    /// and generation() advance.
    void clear() noexcept;

    [[nodiscard]] const LevelSummary& summary(Level level) const noexcept;
    /// Number of lines held: min(lines added since init() or clear(), history_lines).
    [[nodiscard]] std::size_t size() const noexcept;
    /// @pre index < size(). Index 0 is the oldest line held, size() - 1 the newest.
    [[nodiscard]] const StoredLine& line(std::size_t index) const noexcept;
    /// Records added since init() or clear() (saturating). The line at index i has the number
    /// total() - size() + i, which stays with it while it is held (FilteredLines, filter.hpp).
    [[nodiscard]] std::uint64_t total() const noexcept;
    [[nodiscard]] std::uint64_t dropped() const noexcept;
    /// 0 after construction; advances by one on every change (init(), add(), clear(), a changed set_dropped()).
    [[nodiscard]] std::uint64_t version() const noexcept;
    /// 0 after construction; advances by one on every successful init() and every clear(): the changes after which
    /// line numbers start again (total() back to 0). Readers that remember lines by their number start over.
    [[nodiscard]] std::uint64_t generation() const noexcept;
    [[nodiscard]] const StoreConfig& config() const noexcept;

private:
    StoreConfig config_{};
    bool ready_{false};
    std::vector<StoredLine> ring_{};  // Grows to history_lines, then is reused as a ring.
    std::size_t head_{0U};            // Index in ring_ of the oldest line once the ring is full.
    std::array<LevelSummary, kLevelCount> summaries_{};
    std::uint64_t total_{0U};
    std::uint64_t dropped_{0U};
    std::uint64_t version_{0U};
    std::uint64_t generation_{0U};
};

}  // namespace bord::log

#endif  // BORD_LOG_STORE_HPP
