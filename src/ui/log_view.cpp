#include "bord/ui/log_view.hpp"

#include <algorithm>
#include <cstddef>
#include <string_view>

#include "bord/term/utf8.hpp"
#include "bord/ui/text.hpp"

namespace bord::ui {

namespace {

constexpr std::size_t kWheelLines{3U};
constexpr std::size_t kColumnStep{16U};  ///< cells per Left or Right: two tab stops
constexpr std::string_view kMoreMarker{"↓ more"};
constexpr std::uint16_t kMoreWidth{6U};

[[nodiscard]] char lower(const char c) noexcept {
    return ((c >= 'A') && (c <= 'Z')) ? static_cast<char>(c - 'A' + 'a') : c;
}

[[nodiscard]] bool starts_with_nocase(const std::string_view text, const std::string_view word) noexcept {
    if (text.size() < word.size()) {
        return false;
    }
    for (std::size_t i{0U}; i < word.size(); ++i) {
        if (lower(text[i]) != word[i]) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] const term::Style& line_style(const std::string_view line, const Theme& theme) noexcept {
    std::string_view rest{line};
    if (!rest.empty() && (rest.front() == '[')) {
        const std::size_t close{rest.find("] ")};
        if (close != std::string_view::npos) {
            rest.remove_prefix(close + 2U);
        }
    }
    if (starts_with_nocase(rest, "error")) {
        return theme.bad;
    }
    if (starts_with_nocase(rest, "warning")) {
        return theme.warn;
    }
    return theme.text;
}

[[nodiscard]] std::size_t max_offset(const std::size_t count, const std::size_t page) noexcept {
    return (count > page) ? (count - page) : 0U;
}

/// Left and Right: along the lines, as far as the longest one in the view goes on. @return whether @p event is one.
[[nodiscard]] bool move_along(LogState& state, const term::Event& event) noexcept {
    const bool key{event.type == term::EventType::kKey};
    const bool left{key && (event.key == term::Key::kLeft)};
    const bool right{key && (event.key == term::Key::kRight)};
    const std::size_t back{left ? std::min(kColumnStep, state.column) : 0U};
    const std::size_t on{right ? std::min(kColumnStep, state.beyond) : 0U};
    state.column = (state.column - back) + on;
    state.beyond = (state.beyond - on) + back;
    return left || right;
}

}  // namespace

bool log_navigate(LogState& state, const term::Event& event, const std::size_t count,
                  const std::uint16_t page) noexcept {
    const std::size_t rows{std::max<std::size_t>(1U, page)};
    const std::size_t limit{max_offset(count, page)};
    const std::size_t current{state.follow ? limit : std::min(state.offset, limit)};
    std::size_t target{current};
    bool used{true};
    if (move_along(state, event)) {
        return true;
    }
    if (event.type == term::EventType::kKey) {
        if (event.key == term::Key::kUp) {
            target = (current > 0U) ? (current - 1U) : 0U;
        } else if (event.key == term::Key::kDown) {
            target = current + 1U;
        } else if (event.key == term::Key::kPageUp) {
            target = (current > rows) ? (current - rows) : 0U;
        } else if (event.key == term::Key::kPageDown) {
            target = current + rows;
        } else if (event.key == term::Key::kHome) {
            target = 0U;
            state.column = 0U;
        } else if (event.key == term::Key::kEnd) {
            target = limit;
            state.column = 0U;
        } else {
            used = false;
        }
    } else if ((event.type == term::EventType::kMouse) && (event.mouse_action == term::MouseAction::kWheelUp)) {
        target = (current > kWheelLines) ? (current - kWheelLines) : 0U;
    } else if ((event.type == term::EventType::kMouse) && (event.mouse_action == term::MouseAction::kWheelDown)) {
        target = current + kWheelLines;
    } else {
        used = false;
    }
    if (used) {
        state.offset = std::min(target, limit);
        state.follow = state.offset >= limit;
    }
    return used;
}

void draw_log(Canvas& canvas, LogState& state, const takt::Span<const std::string> lines, const Theme& theme) noexcept {
    state.beyond = 0U;
    const std::size_t height{canvas.height()};
    if ((canvas.width() == 0U) || (height == 0U)) {
        return;
    }
    const std::size_t count{lines.size()};
    const std::size_t limit{max_offset(count, height)};
    const std::size_t first{state.follow ? limit : std::min(state.offset, limit)};
    const std::size_t end{state.column + canvas.width()};
    for (std::size_t row{0U}; (row < height) && ((first + row) < count); ++row) {
        const std::string& line{lines[first + row]};
        canvas.text(0U, static_cast<std::uint16_t>(row), slice_text(line, state.column, canvas.width()),
                    line_style(line, theme));
        state.beyond = std::max(state.beyond, std::max(term::text_width(line), end) - end);
    }
    if (!state.follow && ((first + height) < count) && (canvas.width() >= kMoreWidth)) {
        canvas.text(static_cast<std::uint16_t>(canvas.width() - kMoreWidth), static_cast<std::uint16_t>(height - 1U),
                    kMoreMarker, theme.accent);
    }
}

}  // namespace bord::ui
