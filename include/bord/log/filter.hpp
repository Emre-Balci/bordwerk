/// @file filter.hpp
/// @brief Which lines of a LogStore the panel shows (levels, a filter text, filter-out words), which of those a
///        search finds, and the search's current match.
///
/// Consumer side only (bordwerk's UI thread), like the store.
///
/// Matching is a plain substring search over the sanitised text's bytes; "ignore case" folds only ASCII A-Z.

#ifndef BORD_LOG_FILTER_HPP
#define BORD_LOG_FILTER_HPP

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <string>
#include <string_view>
#include <vector>

#include "bord/log/level.hpp"
#include "bord/log/store.hpp"

namespace bord::log {

/// Longest filter, search or filter-out text used, in bytes; longer texts are cut at a code point.
inline constexpr std::size_t kMaxFilterTextBytes{256U};
/// Most filter-out words used; words after these are ignored.
inline constexpr std::size_t kMaxFilterOuts{64U};

/// A word whose lines are hidden.
struct FilterOut final {
    std::string text{};
    bool match_case{false};
};

/// The levels the log panel shows until the user changes them, and after 'r': INFO and above. TRACE and DEBUG are
/// detail (the commands' output, already shown in their own pane, is logged as DEBUG), turned on with '1', '2' or
/// '0'. A LogFilter itself starts with every level on.
inline constexpr std::array<bool, kLevelCount> kPanelDefaultLevels{{false, false, true, true, true, true}};

/// A line passes when its level is on, no filter-out word occurs in it, and it contains @ref text and @ref search
/// (each when not empty). The panel shows the lines that pass with an empty search, and marks those that pass with
/// its search: the matches are always some of the lines shown.
struct LogFilter final {
    std::array<bool, kLevelCount> levels{{true, true, true, true, true, true}};  ///< by level_index()
    std::string text{};    ///< the filter: shown lines contain it
    std::string search{};  ///< the search: matching lines contain it too
    bool match_case{false};  ///< for text and search (each filter-out word has its own)
    std::vector<FilterOut> out{};
};

/// @return the first utf8_prefix_bytes(text, kMaxFilterTextBytes) bytes of @p text: what the filter uses of it.
[[nodiscard]] std::string_view used_text(std::string_view text) noexcept;

/// @return true when @p a and @p b pass the same lines: the same levels and match_case, the same used texts of text
/// and search, and the same first min(out.size(), kMaxFilterOuts) words (used text and match_case each).
[[nodiscard]] bool same_filter(const LogFilter& a, const LogFilter& b) noexcept;

/// @return true when @p out hides @p line: its used text is not empty and occurs in line.text.
[[nodiscard]] bool filter_out_matches(const FilterOut& out, const StoredLine& line) noexcept;

/// @return true when @p line passes @p filter (see LogFilter).
[[nodiscard]] bool filter_matches(const LogFilter& filter, const StoredLine& line) noexcept;

/// The first position at or after @p from where @p needle occurs in @p haystack, folding ASCII A-Z unless
/// @p match_case. @return std::string_view::npos when not found, when @p needle is empty, or when @p from is past
/// the end.
[[nodiscard]] std::size_t find_text(std::string_view haystack, std::string_view needle, bool match_case,
                                    std::size_t from = 0U) noexcept;

/// The lines of a LogStore that pass a filter, oldest first.
///
/// Lines are remembered by their **number**: the line at store index i has the number store.total() - store.size()
/// + i, so a line keeps its number while newer lines arrive and older ones leave.
class FilteredLines final {
public:
    /// Brings the list up to date with @p store and @p filter.
    /// - **Rebuild** (examine every line held, oldest first, and keep the numbers of those that pass): on the first
    ///   update, or when same_filter(filter, the previous update's filter) is false, or store.generation() differs
    ///   from the previous update's, or store.total() is less than the previous update's total, or store.total() ==
    ///   UINT64_MAX (numbers no longer grow).
    /// - Otherwise **incremental**: first the numbers below store.total() - store.size() (lines that left the store)
    ///   are removed from the front; then, with n = store.total() - the previous total, the newest min(n,
    ///   store.size()) lines are examined, oldest first, and the numbers of those that pass are appended.
    /// The filter is copied for the next update only when it changed, so an unchanged filter does not allocate.
    void update(const LogStore& store, const LogFilter& filter) noexcept;

    /// Lines that pass.
    [[nodiscard]] std::size_t size() const noexcept;

    /// @pre i < size() and @p store is the store of the last update, unchanged since.
    /// @return the store index (for store.line()) of the i-th line: its number - (store.total() - store.size()).
    [[nodiscard]] std::size_t store_index(std::size_t i, const LogStore& store) const noexcept;

    /// @pre i < size(). @return the number of the i-th line.
    [[nodiscard]] std::uint64_t number(std::size_t i) const noexcept;

    /// The position of the first line whose number is @p number or more: size() when there is none. O(log size()).
    [[nodiscard]] std::size_t lower_bound(std::uint64_t number) const noexcept;

    /// @return true when the line numbered @p number passes (it is held and was examined).
    [[nodiscard]] bool contains(std::uint64_t number) const noexcept;

    /// How many lines the last update examined with filter_matches() (for the tests: a rebuild examines every line
    /// held, an incremental update only the new ones).
    [[nodiscard]] std::size_t examined() const noexcept;

    /// Forgets everything: the next update rebuilds.
    void reset() noexcept;

private:
    std::deque<std::uint64_t> numbers_{};  // The numbers of the lines that pass, increasing.
    LogFilter filter_{};
    std::uint64_t generation_{0U};
    std::uint64_t total_{0U};
    std::size_t examined_{0U};
    bool ready_{false};
};

/// A search's current match, kept by its line number while lines arrive and leave.
class MatchCursor final {
public:
    /// Call after @p matches was updated for this frame. @p search_changed: the search's used text or its
    /// match_case differs from the previous call's.
    /// - Search changed: the newest match becomes current (none when there is none). @return true when there is one:
    ///   the view should bring it into sight.
    /// - Unchanged: no matches → no current match; matches but none current before → the newest becomes current
    ///   (without asking to scroll: the first match of a search typed before the line came); otherwise the current
    ///   one stays, and when it has left (gone from the history, the store cleared, its level turned off) the next
    ///   newer match is current, or the newest when there is none newer. @return false.
    bool update(const FilteredLines& matches, bool search_changed) noexcept;

    /// Moves to the next newer (@p newer) or older match, wrapping around (after the newest comes the oldest).
    /// @return true when there is a current match (the view should bring it into sight).
    bool move(const FilteredLines& matches, bool newer) noexcept;

    [[nodiscard]] bool has() const noexcept {
        return has_;
    }
    /// @pre has(). The current match's line number.
    [[nodiscard]] std::uint64_t number() const noexcept {
        return number_;
    }
    /// @return the current match's position in @p matches (0-based; for "k of n"), or matches.size() when none.
    [[nodiscard]] std::size_t position(const FilteredLines& matches) const noexcept;

    /// No current match.
    void reset() noexcept;

private:
    std::uint64_t number_{0U};
    bool has_{false};
};

}  // namespace bord::log

#endif  // BORD_LOG_FILTER_HPP
