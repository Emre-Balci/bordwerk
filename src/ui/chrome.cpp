#include "bord/ui/chrome.hpp"

#include <algorithm>
#include <cstddef>
#include <string>
#include <vector>

#include "bord/term/utf8.hpp"
#include "bord/ui/text.hpp"

namespace bord::ui {

namespace {

constexpr std::size_t kMaxDialogText{60U};

std::uint16_t clamp16(const std::size_t v) noexcept {
    return static_cast<std::uint16_t>(std::min<std::size_t>(v, 0xFFFFU));
}

std::string button_text(const std::string_view label) {
    std::string text{"[ "};
    text.append(label);
    text.append(" ]");
    return text;
}

}  // namespace

Canvas draw_panel(Canvas& canvas, const Rect& r, const std::string_view title, const Theme& theme,
                  const bool focused) noexcept {
    canvas.fill_rect(r, theme.panel);
    canvas.box(r, theme.box, focused ? theme.border_focus : theme.border, title);
    return canvas.sub(r.inset(1U));
}

void draw_tabs(Canvas& canvas, const takt::Span<const std::string_view> titles, const std::size_t active,
               const Theme& theme, const takt::Span<std::uint16_t> starts) noexcept {
    std::uint32_t x{0U};
    for (std::size_t i{0U}; (i < titles.size()) && (x < canvas.width()); ++i) {
        if (i > 0U) {
            // Ignored: what is outside is cut off.
            static_cast<void>(canvas.put(static_cast<std::uint16_t>(x), 0U, U'│', theme.border));
            ++x;
            if (x >= canvas.width()) {
                break;
            }
        }
        if (i < starts.size()) {
            starts[i] = static_cast<std::uint16_t>(x);
        }
        std::string text{" "};
        text.append(titles[i]);
        text.append(" ");
        x += canvas.text(static_cast<std::uint16_t>(x), 0U, text, (i == active) ? theme.selection : theme.text);
    }
}

void ScrollState::fit(const std::size_t lines, const std::size_t room) noexcept {
    end = (lines > room) ? (lines - room) : 0U;
    page = std::max<std::size_t>(room, 1U);
    first = std::min(first, end);
}

bool scroll_navigate(ScrollState& state, const term::Event& event) noexcept {
    if (state.end == 0U) {
        return false;
    }
    const bool key{event.type == term::EventType::kKey};
    const bool mouse{event.type == term::EventType::kMouse};
    std::size_t up{0U};
    std::size_t down{0U};
    if (key && (event.key == term::Key::kUp)) {
        up = 1U;
    } else if (key && (event.key == term::Key::kDown)) {
        down = 1U;
    } else if (key && (event.key == term::Key::kPageUp)) {
        up = state.page;
    } else if (key && (event.key == term::Key::kPageDown)) {
        down = state.page;
    } else if (key && (event.key == term::Key::kHome)) {
        up = state.end;
    } else if (key && (event.key == term::Key::kEnd)) {
        down = state.end;
    } else if (mouse && (event.mouse_action == term::MouseAction::kWheelUp)) {
        up = 3U;
    } else if (mouse && (event.mouse_action == term::MouseAction::kWheelDown)) {
        down = 3U;
    } else {
        return false;
    }
    state.first = std::min((state.first - std::min(state.first, up)) + down, state.end);
    return true;
}

void draw_scroll_marks(Canvas& canvas, const std::uint16_t top, const ScrollState& state,
                       const Theme& theme) noexcept {
    if ((state.end == 0U) || (canvas.width() == 0U)) {
        return;
    }
    const auto x{static_cast<std::uint16_t>(canvas.width() - 1U)};
    if (state.first > 0U) {
        static_cast<void>(canvas.put(x, top, U'▲', theme.accent));  // what is outside is cut off
    }
    if (state.first < state.end) {
        // Ignored: what is outside is cut off.
        static_cast<void>(canvas.put(x, clamp16(top + state.page - 1U), U'▼', theme.accent));
    }
}

int dialog_navigate(DialogState& state, const term::Event& event, const std::size_t button_count) noexcept {
    int result{-1};
    if (scroll_navigate(state.text, event) || (event.type != term::EventType::kKey) || (button_count == 0U)) {
        return result;
    }
    if (state.selected >= button_count) {
        state.selected = button_count - 1U;
    }
    const bool shift{(event.mods & term::mod::kShift) != 0U};
    if (event.key == term::Key::kLeft) {
        if (state.selected > 0U) {
            --state.selected;
        }
    } else if (event.key == term::Key::kRight) {
        if ((state.selected + 1U) < button_count) {
            ++state.selected;
        }
    } else if (event.key == term::Key::kTab) {
        if (shift) {
            state.selected = (state.selected == 0U) ? (button_count - 1U) : (state.selected - 1U);
        } else {
            state.selected = ((state.selected + 1U) < button_count) ? (state.selected + 1U) : 0U;
        }
    } else if (event.key == term::Key::kEnter) {
        result = state.shown ? static_cast<int>(state.selected) : -1;
    } else if (event.key == term::Key::kEscape) {
        result = static_cast<int>(button_count);
    } else {
        // Other keys do nothing.
    }
    return result;
}

namespace {

/// The buttons of a dialog on the row @p y, those that fit into @p canvas: all, or only the selected one. @return whether
/// the selected one could be shown.
bool draw_buttons(Canvas& canvas, const std::uint16_t y, const std::vector<std::string>& texts,
                  const std::size_t selected, const std::size_t all_width, const Theme& theme) noexcept {
    const std::size_t width{canvas.width()};
    if (all_width <= width) {
        std::size_t x{(width - all_width) / 2U};
        for (std::size_t i{0U}; i < texts.size(); ++i) {
            x += canvas.text(clamp16(x), y, texts[i], (i == selected) ? theme.selection : theme.text);
            x += 2U;
        }
        return true;
    }
    const std::string text{(selected < texts.size()) ? ("‹ " + texts[selected] + " ›") : std::string{}};
    const std::size_t text_width{term::text_width(text)};
    if (text_width > width) {
        return false;
    }
    // Ignored: what is outside is cut off.
    static_cast<void>(canvas.text(clamp16((width - text_width) / 2U), y, text, theme.selection));
    return true;
}

constexpr std::string_view kTooSmall{"Window too small for the question"};

}  // namespace

Rect draw_dialog(Canvas& canvas, const std::string_view title, const std::string_view message,
                 const takt::Span<const std::string_view> buttons, DialogState& state, const Theme& theme) noexcept {
    const std::uint16_t cw{canvas.width()};
    const std::uint16_t ch{canvas.height()};
    term::Style dim{theme.muted};
    dim.attrs = static_cast<std::uint8_t>(dim.attrs | term::attr::kDim);
    canvas.restyle(canvas.bounds(), dim);
    state.shown = false;
    const std::uint16_t least{static_cast<std::uint16_t>(message.empty() ? 3U : 4U)};
    if ((cw < 5U) || (ch < least)) {  // no room for the border, a line of the text and the buttons
        static_cast<void>(canvas.text(0U, 0U, fit_text(kTooSmall, cw), theme.warn));  // what is outside is cut off
        return Rect{};
    }
    std::vector<std::string> lines;
    wrap_text(message, clamp16(std::min<std::size_t>(kMaxDialogText, static_cast<std::size_t>(cw) - 4U)), lines);
    std::size_t content{term::text_width(title) + 2U};
    for (const std::string& line : lines) {
        content = std::max(content, term::text_width(line));
    }
    std::size_t buttons_width{0U};
    std::vector<std::string> button_texts;
    for (std::size_t i{0U}; i < buttons.size(); ++i) {
        button_texts.push_back(button_text(buttons[i]));
        buttons_width += term::text_width(button_texts.back()) + ((i > 0U) ? 2U : 0U);
    }
    content = std::max(content, buttons_width);
    const std::uint16_t bw{clamp16(std::min<std::size_t>(content + 4U, cw))};
    const std::size_t want_h{lines.size() + 3U + ((lines.empty()) ? 0U : 1U)};
    const std::uint16_t bh{clamp16(std::min<std::size_t>(want_h, ch))};
    const Rect box{static_cast<std::uint16_t>((cw - bw) / 2U), static_cast<std::uint16_t>((ch - bh) / 2U), bw, bh};
    canvas.fill_rect(box, theme.panel);
    canvas.box(box, theme.box, theme.border, title);
    Canvas inner{canvas.sub(box.inset(1U))};
    const std::size_t room{(inner.height() > 0U) ? (inner.height() - std::size_t{1U}) : 0U};  // the buttons take a row
    state.text.fit(lines.size(), room);
    for (std::size_t i{0U}; (i < room) && ((state.text.first + i) < lines.size()); ++i) {
        // Ignored: what is outside is cut off.
        static_cast<void>(inner.text(1U, clamp16(i), lines[state.text.first + i], theme.text));
    }
    if (room > 0U) {
        draw_scroll_marks(inner, 0U, state.text, theme);
    }
    const auto last{static_cast<std::uint16_t>(inner.height() - 1U)};
    state.shown = draw_buttons(inner, last, button_texts, state.selected, buttons_width, theme);
    if (!state.shown) {
        // Ignored: what is outside is cut off.
        static_cast<void>(inner.text(0U, last, fit_text(kTooSmall, inner.width()), theme.warn));
    }
    return box;
}

void draw_card(Canvas& canvas, const Rect& r, const CardInfo& card, const float highlight,
               const Theme& theme) noexcept {
    const bool strong{highlight >= 0.5F};
    BoxStyle box_style{theme.box};
    if (highlight >= 0.99F) {
        box_style = BoxStyle::kHeavy;
    }
    canvas.fill_rect(r, theme.panel);
    canvas.box(r, box_style, strong ? theme.accent : theme.border);
    Canvas inner{canvas.sub(r.inset(1U))};
    if (card.icon != 0U) {
        const std::uint16_t w{term::codepoint_width(card.icon)};
        const std::uint16_t x{static_cast<std::uint16_t>((inner.width() > w) ? ((inner.width() - w) / 2U) : 0U)};
        static_cast<void>(inner.put(x, 0U, card.icon, theme.accent));  // what is outside is cut off
    }
    term::Style bold{theme.text};
    bold.attrs = static_cast<std::uint8_t>(bold.attrs | term::attr::kBold);
    inner.text_aligned(1U, card.title, bold, Align::kCenter);
    inner.text_aligned(2U, card.subtitle, theme.muted, Align::kCenter);
    if ((card.badge != 0U) && (r.width >= 3U) && (r.height >= 1U)) {
        // Ignored: what is outside is cut off.
        static_cast<void>(canvas.put(static_cast<std::uint16_t>(r.x + r.width - 2U), r.y, card.badge, theme.accent));
    }
}

void draw_bar(Canvas& canvas, const std::uint16_t y, const std::string_view left, const std::string_view center,
              const std::string_view right, const Theme& theme) noexcept {
    const std::size_t width{canvas.width()};
    if ((width == 0U) || (y >= canvas.height())) {
        return;
    }
    canvas.fill_rect(Rect{0U, y, canvas.width(), 1U}, theme.hud);
    const std::size_t lw{term::text_width(left)};
    const std::size_t cw{term::text_width(center)};
    const std::size_t rw{term::text_width(right)};
    const std::size_t left_end{(lw > 0U) ? (lw + 1U) : 0U};
    const bool show_right{(rw > 0U) && ((left_end + rw) <= width)};
    const std::size_t right_start{show_right ? (width - rw) : width};
    const std::size_t center_start{(width > cw) ? ((width - cw) / 2U) : 0U};
    const std::size_t center_limit{show_right ? (right_start - 1U) : width};
    const bool show_center{(cw > 0U) && (center_start >= left_end) && ((center_start + cw) <= center_limit)};
    static_cast<void>(canvas.text(0U, y, fit_text(left, clamp16(width)), theme.hud));  // what is outside is cut off
    if (show_center) {
        static_cast<void>(canvas.text(clamp16(center_start), y, center, theme.hud));  // what is outside is cut off
    }
    if (show_right) {
        static_cast<void>(canvas.text(clamp16(right_start), y, right, theme.hud));  // what is outside is cut off
    }
}

}  // namespace bord::ui
