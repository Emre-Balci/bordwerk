#include "bord/log/filter.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <string_view>

#include "takt/numeric/integer.hpp"
#include "bord/log/level.hpp"
#include "bord/log/store.hpp"
#include "bord/log/text.hpp"

namespace bord::log {

std::size_t find_text(const std::string_view haystack, const std::string_view needle, const bool match_case,
                      const std::size_t from) noexcept {
    if (needle.empty() || (from > haystack.size()) || (needle.size() > (haystack.size() - from))) {
        return std::string_view::npos;
    }
    // Lower case of an ASCII letter, every other byte unchanged (only ASCII letters fold).
    const auto lower{[](const char c) noexcept {
        return ((c >= 'A') && (c <= 'Z')) ? static_cast<char>(c + ('a' - 'A')) : c;
    }};
    const std::size_t last{haystack.size() - needle.size()};
    for (std::size_t start{from}; start <= last; ++start) {
        bool equal{true};
        for (std::size_t offset{0U}; offset < needle.size(); ++offset) {
            const char line_byte{haystack[start + offset]};
            const char text_byte{needle[offset]};
            const bool same{match_case ? (line_byte == text_byte) : (lower(line_byte) == lower(text_byte))};
            if (!same) {
                equal = false;
                break;
            }
        }
        if (equal) {
            return start;
        }
    }
    return std::string_view::npos;
}

namespace {

/// Whether @p needle occurs in @p haystack (an empty needle always does), as find_text().
[[nodiscard]] bool contains(const std::string_view haystack, const std::string_view needle,
                            const bool match_case) noexcept {
    return needle.empty() || (find_text(haystack, needle, match_case, 0U) != std::string_view::npos);
}

/// The number of the line at store index @p index.
[[nodiscard]] std::uint64_t line_number(const LogStore& store, const std::size_t index) noexcept {
    const std::uint64_t held{store.size()};
    const std::uint64_t position{index};
    return (store.total() - held) + position;
}

/// Appends to @p numbers the numbers of the store indices from @p first to store.size() - 1 that pass
/// @p filter, and returns how many lines were examined.
std::size_t examine(const LogStore& store, const LogFilter& filter, const std::size_t first,
                    std::deque<std::uint64_t>& numbers) noexcept {
    std::size_t examined{0U};
    for (std::size_t index{first}; index < store.size(); ++index) {
        ++examined;
        if (filter_matches(filter, store.line(index))) {
            numbers.push_back(line_number(store, index));
        }
    }
    return examined;
}

}  // namespace

std::string_view used_text(const std::string_view text) noexcept {
    return text.substr(0U, utf8_prefix_bytes(text, kMaxFilterTextBytes));
}

bool same_filter(const LogFilter& a, const LogFilter& b) noexcept {
    const std::size_t a_outs{(a.out.size() < kMaxFilterOuts) ? a.out.size() : kMaxFilterOuts};
    const std::size_t b_outs{(b.out.size() < kMaxFilterOuts) ? b.out.size() : kMaxFilterOuts};
    bool same{(a.levels == b.levels) && (a.match_case == b.match_case) && (used_text(a.text) == used_text(b.text)) &&
              (used_text(a.search) == used_text(b.search)) && (a_outs == b_outs)};
    for (std::size_t i{0U}; same && (i < a_outs); ++i) {
        const FilterOut& x{a.out[i]};
        const FilterOut& y{b.out[i]};
        same = (used_text(x.text) == used_text(y.text)) && (x.match_case == y.match_case);
    }
    return same;
}

bool filter_out_matches(const FilterOut& out, const StoredLine& line) noexcept {
    const std::string_view text{used_text(out.text)};
    return !text.empty() && contains(std::string_view{line.text}, text, out.match_case);
}

bool filter_matches(const LogFilter& filter, const StoredLine& line) noexcept {
    if (!filter.levels[level_index(level_from_index(level_index(line.level)))]) {
        return false;
    }
    const std::size_t outs{(filter.out.size() < kMaxFilterOuts) ? filter.out.size() : kMaxFilterOuts};
    for (std::size_t i{0U}; i < outs; ++i) {
        if (filter_out_matches(filter.out[i], line)) {
            return false;
        }
    }
    const std::string_view haystack{line.text};
    return contains(haystack, used_text(filter.text), filter.match_case) &&
           contains(haystack, used_text(filter.search), filter.match_case);
}

void FilteredLines::update(const LogStore& store, const LogFilter& filter) noexcept {
    const std::uint64_t total{store.total()};
    const std::uint64_t generation{store.generation()};
    const std::uint64_t held{store.size()};
    const std::uint64_t oldest{total - held};
    const bool same{same_filter(filter, filter_)};
    const bool rebuild{!ready_ || !same || (generation != generation_) || (total < total_) || (total == UINT64_MAX)};
    if (rebuild) {
        numbers_.clear();
        examined_ = examine(store, filter, 0U, numbers_);
    } else {
        while (!numbers_.empty() && (numbers_.front() < oldest)) {
            numbers_.pop_front();
        }
        const std::uint64_t added{total - total_};
        const std::uint64_t count{(added < held) ? added : held};
        const std::size_t first{store.size() - takt::saturating_narrow<std::size_t>(count)};
        examined_ = examine(store, filter, first, numbers_);
    }
    if (!same) {
        filter_ = filter;  // Copied only when it changed: an unchanged filter does not allocate.
    }
    generation_ = generation;
    total_ = total;
    ready_ = true;
}

std::size_t FilteredLines::size() const noexcept {
    return numbers_.size();
}

std::size_t FilteredLines::store_index(const std::size_t i, const LogStore& store) const noexcept {
    const std::uint64_t held{store.size()};
    const std::uint64_t oldest{store.total() - held};
    // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access): @pre i < size()
    return takt::saturating_narrow<std::size_t>(numbers_[i] - oldest);
}

std::uint64_t FilteredLines::number(const std::size_t i) const noexcept {
    return numbers_[i];  // NOLINT(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access): @pre i < size()
}

std::size_t FilteredLines::lower_bound(const std::uint64_t number) const noexcept {
    const auto found{std::lower_bound(numbers_.begin(), numbers_.end(), number)};
    return static_cast<std::size_t>(found - numbers_.begin());
}

bool FilteredLines::contains(const std::uint64_t number) const noexcept {
    return std::binary_search(numbers_.begin(), numbers_.end(), number);
}

std::size_t FilteredLines::examined() const noexcept {
    return examined_;
}

void FilteredLines::reset() noexcept {
    numbers_.clear();
    filter_ = LogFilter{};
    generation_ = 0U;
    total_ = 0U;
    examined_ = 0U;
    ready_ = false;
}

bool MatchCursor::update(const FilteredLines& matches, const bool search_changed) noexcept {
    const std::size_t count{matches.size()};
    if (search_changed) {
        // A new search starts at the newest match, and shows it.
        has_ = count > 0U;
        if (has_) {
            number_ = matches.number(count - 1U);
        }
        return has_;
    }
    if (count == 0U) {
        has_ = false;
    } else if (!has_) {
        number_ = matches.number(count - 1U);  // The first match has come: it is current, not shown.
        has_ = true;
    } else {
        // The current match stays; when it has left (the history, Clear, a level turned off), the next one is.
        const std::size_t at{matches.lower_bound(number_)};
        number_ = matches.number((at < count) ? at : (count - 1U));
    }
    return false;
}

bool MatchCursor::move(const FilteredLines& matches, const bool newer) noexcept {
    const std::size_t count{matches.size()};
    if (!has_ || (count == 0U)) {
        return false;
    }
    std::size_t at{matches.lower_bound(number_)};
    if (newer) {
        // A current match that is still there moves on; one that left already stands at the next newer match.
        const bool present{(at < count) && (matches.number(at) == number_)};
        at = present ? (at + 1U) : at;
        at = (at < count) ? at : 0U;  // After the newest: the oldest.
    } else {
        at = (at > 0U) ? (at - 1U) : (count - 1U);  // Before the oldest: the newest.
    }
    number_ = matches.number(at);
    return true;
}

std::size_t MatchCursor::position(const FilteredLines& matches) const noexcept {
    const std::size_t at{matches.lower_bound(number_)};
    return (has_ && (at < matches.size()) && (matches.number(at) == number_)) ? at : matches.size();
}

void MatchCursor::reset() noexcept {
    number_ = 0U;
    has_ = false;
}

}  // namespace bord::log
