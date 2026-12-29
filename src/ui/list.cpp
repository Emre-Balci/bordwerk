#include "bord/ui/list.hpp"

#include <algorithm>
#include <cstddef>
#include <string>

#include "bord/term/utf8.hpp"
#include "bord/ui/text.hpp"

namespace bord::ui {

namespace {

constexpr std::size_t kWheelRows{3U};

[[nodiscard]] std::size_t last_index(const std::size_t count) noexcept {
    return (count > 0U) ? (count - 1U) : 0U;
}

/// Draws the scroll bar in the last column of @p canvas when @p count rows do not fit in its height.
void draw_scroll_bar(Canvas& canvas, const std::size_t count, const std::size_t offset, const Theme& theme) noexcept {
    const std::size_t h{canvas.height()};
    if ((canvas.width() == 0U) || (h == 0U) || (count <= h)) {
        return;
    }
    const std::uint16_t x{static_cast<std::uint16_t>(canvas.width() - 1U)};
    const std::size_t thumb{std::max<std::size_t>(1U, (h * h) / count)};
    const std::size_t max_offset{count - h};
    const std::size_t pos{(std::min(offset, max_offset) * (h - thumb)) / max_offset};
    canvas.vline(x, 0U, canvas.height(), U'│', theme.border);
    canvas.vline(x, static_cast<std::uint16_t>(pos), static_cast<std::uint16_t>(thumb), U'█', theme.accent);
}

}  // namespace

void ListState::clamp(const std::size_t count, const std::uint16_t page) noexcept {
    const std::size_t rows{std::max<std::size_t>(1U, page)};
    selected = std::min(selected, last_index(count));
    if (selected < offset) {
        offset = selected;
    } else if (selected >= (offset + rows)) {
        offset = selected - rows + 1U;
    } else {
        // Already visible.
    }
    const std::size_t max_offset{(count > rows) ? (count - rows) : 0U};
    offset = std::min(offset, max_offset);
}

namespace {

/// Maps a key event to a navigation target; returns false when the key is not a navigation key.
[[nodiscard]] bool key_target(const term::Event& event, const std::size_t page, const std::size_t last,
                              std::size_t& target) noexcept {
    const bool plain{(event.mods & (term::mod::kCtrl | term::mod::kAlt)) == 0U};
    term::Key key{event.key};
    if (plain && (event.key == term::Key::kChar)) {
        switch (event.ch) {
            case U'k':
                key = term::Key::kUp;
                break;
            case U'j':
                key = term::Key::kDown;
                break;
            case U'g':
                key = term::Key::kHome;
                break;
            case U'G':
                key = term::Key::kEnd;
                break;
            default:
                key = term::Key::kNone;
                break;
        }
    }
    bool used{true};
    if (key == term::Key::kUp) {
        target = (target > 0U) ? (target - 1U) : 0U;
    } else if (key == term::Key::kDown) {
        target = target + 1U;
    } else if (key == term::Key::kPageUp) {
        target = (target > page) ? (target - page) : 0U;
    } else if (key == term::Key::kPageDown) {
        target = target + page;
    } else if (key == term::Key::kHome) {
        target = 0U;
    } else if (key == term::Key::kEnd) {
        target = last;
    } else {
        used = false;
    }
    return used;
}

/// Maps a mouse event (wheel or left click) to a navigation target; false when it is not ours.
[[nodiscard]] bool mouse_target(const ListState& state, const term::Event& event, const std::size_t count,
                                const Rect& view, std::size_t& target) noexcept {
    bool used{false};
    if (event.mouse_action == term::MouseAction::kWheelUp) {
        target = (target > kWheelRows) ? (target - kWheelRows) : 0U;
        used = true;
    } else if (event.mouse_action == term::MouseAction::kWheelDown) {
        target = target + kWheelRows;
        used = true;
    } else if ((event.mouse_action == term::MouseAction::kPress) && (event.mouse_button == term::MouseButton::kLeft) &&
               view.contains(event.x, event.y)) {
        const std::size_t row{state.offset + static_cast<std::size_t>(event.y - view.y)};
        if (row < count) {
            target = row;
            used = true;
        }
    } else {
        // Other mouse events are not ours.
    }
    return used;
}

}  // namespace

bool list_navigate(ListState& state, const term::Event& event, const std::size_t count, const Rect& view) noexcept {
    const std::size_t page{std::max<std::size_t>(1U, view.height)};
    const std::size_t last{last_index(count)};
    bool used{false};
    std::size_t target{state.selected};
    if (event.type == term::EventType::kKey) {
        used = key_target(event, page, last, target);
    } else if (event.type == term::EventType::kMouse) {
        used = mouse_target(state, event, count, view, target);
    } else {
        // Not a key or mouse event.
    }
    if (used) {
        state.selected = std::min(target, last);
        state.clamp(count, static_cast<std::uint16_t>(page));
    }
    return used;
}

void draw_list(Canvas& canvas, const ListState& state, const takt::Span<const ListItem> items, const Theme& theme,
               const bool focused) noexcept {
    const std::size_t height{canvas.height()};
    const std::size_t count{items.size()};
    if ((canvas.width() == 0U) || (height == 0U)) {
        return;
    }
    const bool bar{count > height};
    const std::uint16_t width{static_cast<std::uint16_t>(bar ? (canvas.width() - 1U) : canvas.width())};
    term::Style selected_style{theme.selection};
    if (!focused) {
        selected_style = theme.muted;
        selected_style.attrs = static_cast<std::uint8_t>(selected_style.attrs | term::attr::kReverse);
    }
    const std::size_t first{std::min(state.offset, (count > height) ? (count - height) : 0U)};
    for (std::size_t row{0U}; (row < height) && ((first + row) < count); ++row) {
        const ListItem& item{items[first + row]};
        const bool is_selected{(first + row) == state.selected};
        const std::uint16_t y{static_cast<std::uint16_t>(row)};
        term::Style style{item.has_style ? item.style : theme.text};
        if (is_selected) {
            style = selected_style;
            canvas.fill_rect(Rect{0U, y, width, 1U}, style);
        }
        std::string line{};
        if (item.icon != 0U) {
            term::append_utf8(item.icon, line);
            line.push_back(' ');
        }
        if (item.marked) {
            term::append_utf8(U'✓', line);
            line.push_back(' ');
        }
        line.append(item.text);
        canvas.text(0U, y, fit_text(line, width), style);
    }
    draw_scroll_bar(canvas, count, first, theme);
}

}  // namespace bord::ui
