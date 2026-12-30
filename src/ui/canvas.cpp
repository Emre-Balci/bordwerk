#include "bord/ui/canvas.hpp"

#include <algorithm>
#include <cstddef>
#include <string>

#include "bord/term/utf8.hpp"
#include "bord/ui/text.hpp"

namespace bord::ui {

namespace {

struct BoxGlyphs final {
    char32_t top_left;
    char32_t top_right;
    char32_t bottom_left;
    char32_t bottom_right;
    char32_t horizontal;
    char32_t vertical;
};

BoxGlyphs glyphs_of(const BoxStyle style) noexcept {
    BoxGlyphs g{U'+', U'+', U'+', U'+', U'-', U'|'};
    switch (style) {
        case BoxStyle::kSingle:
            g = BoxGlyphs{U'┌', U'┐', U'└', U'┘', U'─', U'│'};
            break;
        case BoxStyle::kDouble:
            g = BoxGlyphs{U'╔', U'╗', U'╚', U'╝', U'═', U'║'};
            break;
        case BoxStyle::kRounded:
            g = BoxGlyphs{U'╭', U'╮', U'╰', U'╯', U'─', U'│'};
            break;
        case BoxStyle::kHeavy:
            g = BoxGlyphs{U'┏', U'┓', U'┗', U'┛', U'━', U'┃'};
            break;
        case BoxStyle::kAscii:
        default:
            break;
    }
    return g;
}

std::uint16_t clamp16(const std::uint32_t v) noexcept {
    return static_cast<std::uint16_t>(std::min<std::uint32_t>(v, 0xFFFFU));
}

}  // namespace

Rect Rect::inset(const std::uint16_t n) const noexcept {
    const std::uint32_t twice{static_cast<std::uint32_t>(n) * 2U};
    Rect result{};
    if ((twice < width) && (twice < height)) {
        result = Rect{clamp16(static_cast<std::uint32_t>(x) + n), clamp16(static_cast<std::uint32_t>(y) + n),
                      static_cast<std::uint16_t>(width - twice), static_cast<std::uint16_t>(height - twice)};
    }
    return result;
}

Rect Rect::intersect(const Rect& other) const noexcept {
    const std::uint32_t x0{std::max<std::uint32_t>(x, other.x)};
    const std::uint32_t y0{std::max<std::uint32_t>(y, other.y)};
    const std::uint32_t x1{std::min<std::uint32_t>(static_cast<std::uint32_t>(x) + width,
                                                   static_cast<std::uint32_t>(other.x) + other.width)};
    const std::uint32_t y1{std::min<std::uint32_t>(static_cast<std::uint32_t>(y) + height,
                                                   static_cast<std::uint32_t>(other.y) + other.height)};
    Rect result{};
    if ((x1 > x0) && (y1 > y0)) {
        result = Rect{static_cast<std::uint16_t>(x0), static_cast<std::uint16_t>(y0),
                      static_cast<std::uint16_t>(x1 - x0), static_cast<std::uint16_t>(y1 - y0)};
    }
    return result;
}

Canvas::Canvas(term::CellBuffer& buffer) noexcept : buffer_{&buffer}, area_{0U, 0U, buffer.columns(), buffer.rows()} {}

Canvas::Canvas(term::CellBuffer& buffer, const Rect& area) noexcept
    : buffer_{&buffer}, area_{area.intersect(Rect{0U, 0U, buffer.columns(), buffer.rows()})} {}

Canvas Canvas::sub(const Rect& relative) const noexcept {
    const Rect r{relative.intersect(bounds())};
    Canvas result{*buffer_, Rect{}};
    if (!r.empty()) {
        result = Canvas{*buffer_, Rect{static_cast<std::uint16_t>(area_.x + r.x),
                                       static_cast<std::uint16_t>(area_.y + r.y), r.width, r.height}};
    }
    return result;
}

std::uint8_t Canvas::put(const std::uint16_t x, const std::uint16_t y, const char32_t ch,
                         const term::Style& style) noexcept {
    std::uint8_t taken{0U};
    if ((x < area_.width) && (y < area_.height)) {
        const std::uint16_t bx{static_cast<std::uint16_t>(area_.x + x)};
        const std::uint16_t by{static_cast<std::uint16_t>(area_.y + y)};
        if ((term::codepoint_width(ch) == 2U) && ((static_cast<std::uint32_t>(x) + 2U) > area_.width)) {
            // A wide glyph would spill out of the canvas: a blank takes its place.
            taken = buffer_->put(bx, by, U' ', style);
        } else {
            taken = buffer_->put(bx, by, ch, style);
        }
    }
    return taken;
}

std::uint8_t Canvas::put(const std::uint16_t x, const std::uint16_t y, const term::Cell& cell) noexcept {
    const term::Cell shown{cell};  // @p cell may be the one that is written
    const std::uint8_t taken{put(x, y, shown.ch, shown.style)};
    if (taken == shown.width) {  // else a blank stands for it
        for (const char32_t mark : shown.marks) {
            add_mark(x, y, mark);
        }
    }
    return taken;
}

void Canvas::add_mark(const std::uint16_t x, const std::uint16_t y, const char32_t mark) noexcept {
    if ((mark != 0U) && (x < area_.width) && (y < area_.height)) {
        buffer_->add_mark(static_cast<std::uint16_t>(area_.x + x), static_cast<std::uint16_t>(area_.y + y), mark);
    }
}

std::uint16_t Canvas::text(const std::uint16_t x, const std::uint16_t y, const std::string_view text,
                           const term::Style& style) noexcept {
    std::uint32_t col{x};
    std::uint16_t last{x};  // the character that a mark belongs to, once there is one
    std::size_t pos{0U};
    std::uint16_t taken{0U};
    // Each pass consumes at least one byte, so text.size() bounds the loop.
    while ((pos < text.size()) && (y < area_.height)) {
        const term::Utf8Step step{term::decode_utf8(text.substr(pos))};
        const std::uint32_t w{term::codepoint_width(step.ch)};
        if ((step.length == 0U) || ((w > 0U) && ((col + w) > area_.width))) {
            break;
        }
        pos += step.length;
        if (w > 0U) {
            last = static_cast<std::uint16_t>(col);
            static_cast<void>(put(last, y, step.ch, style));  // what is outside is cut off
            col += w;
            taken = static_cast<std::uint16_t>(taken + w);
        } else if ((taken > 0U) && term::is_mark(step.ch)) {
            add_mark(last, y, step.ch);
        } else {
            // Nothing to draw.
        }
    }
    return taken;
}

void Canvas::text_aligned(const std::uint16_t y, const std::string_view text, const term::Style& style,
                          const Align align) noexcept {
    const std::string fitted{fit_text(text, area_.width)};
    const std::size_t w{term::text_width(fitted)};
    const std::size_t spare{(w < area_.width) ? (area_.width - w) : 0U};
    std::size_t offset{0U};
    if (align == Align::kCenter) {
        offset = spare / 2U;
    } else if (align == Align::kRight) {
        offset = spare;
    } else {
        offset = 0U;
    }
    static_cast<void>(this->text(static_cast<std::uint16_t>(offset), y, fitted, style));  // what is outside is cut off
}

void Canvas::fill(const term::Style& style, const char32_t ch) noexcept {
    fill_rect(bounds(), style, ch);
}

void Canvas::fill_rect(const Rect& r, const term::Style& style, const char32_t ch) noexcept {
    const Rect c{r.intersect(bounds())};
    for (std::uint16_t row{0U}; row < c.height; ++row) {
        for (std::uint16_t col{0U}; col < c.width; ++col) {
            // Ignored: what is outside is cut off.
            static_cast<void>(
                put(static_cast<std::uint16_t>(c.x + col), static_cast<std::uint16_t>(c.y + row), ch, style));
        }
    }
}

void Canvas::restyle(const Rect& r, const term::Style& style) noexcept {
    // A wide glyph is restyled whole when its first cell is inside @p r; continuation cells are skipped.
    const Rect c{r.intersect(bounds())};
    for (std::uint16_t row{0U}; row < c.height; ++row) {
        for (std::uint16_t col{0U}; col < c.width; ++col) {
            const std::uint16_t bx{static_cast<std::uint16_t>(area_.x + c.x + col)};
            const std::uint16_t by{static_cast<std::uint16_t>(area_.y + c.y + row)};
            const term::Cell* const cell{buffer_->cell(bx, by)};
            if ((cell != nullptr) && (cell->width > 0U)) {
                term::Cell restyled{*cell};
                restyled.style = style;
                static_cast<void>(buffer_->put(bx, by, restyled));  // what is outside is cut off
            }
        }
    }
}

void Canvas::hline(const std::uint16_t x, const std::uint16_t y, const std::uint16_t length, const char32_t ch,
                   const term::Style& style) noexcept {
    const std::uint32_t end{std::min<std::uint32_t>(static_cast<std::uint32_t>(x) + length, area_.width)};
    for (std::uint32_t col{x}; col < end; ++col) {
        static_cast<void>(put(static_cast<std::uint16_t>(col), y, ch, style));  // what is outside is cut off
    }
}

void Canvas::vline(const std::uint16_t x, const std::uint16_t y, const std::uint16_t length, const char32_t ch,
                   const term::Style& style) noexcept {
    const std::uint32_t end{std::min<std::uint32_t>(static_cast<std::uint32_t>(y) + length, area_.height)};
    for (std::uint32_t row{y}; row < end; ++row) {
        static_cast<void>(put(x, static_cast<std::uint16_t>(row), ch, style));  // what is outside is cut off
    }
}

void Canvas::box(const Rect& r, const BoxStyle box, const term::Style& style, const std::string_view title) noexcept {
    if ((r.width < 2U) || (r.height < 2U)) {
        return;
    }
    const BoxGlyphs g{glyphs_of(box)};
    const std::uint16_t right{static_cast<std::uint16_t>(r.x + r.width - 1U)};
    const std::uint16_t bottom{static_cast<std::uint16_t>(r.y + r.height - 1U)};
    const std::uint16_t inner_w{static_cast<std::uint16_t>(r.width - 2U)};
    const std::uint16_t inner_h{static_cast<std::uint16_t>(r.height - 2U)};
    hline(static_cast<std::uint16_t>(r.x + 1U), r.y, inner_w, g.horizontal, style);
    hline(static_cast<std::uint16_t>(r.x + 1U), bottom, inner_w, g.horizontal, style);
    vline(r.x, static_cast<std::uint16_t>(r.y + 1U), inner_h, g.vertical, style);
    vline(right, static_cast<std::uint16_t>(r.y + 1U), inner_h, g.vertical, style);
    static_cast<void>(put(r.x, r.y, g.top_left, style));           // what is outside is cut off
    static_cast<void>(put(right, r.y, g.top_right, style));        // what is outside is cut off
    static_cast<void>(put(r.x, bottom, g.bottom_left, style));     // what is outside is cut off
    static_cast<void>(put(right, bottom, g.bottom_right, style));  // what is outside is cut off
    // The title sits from x + 2 to the cell before the right corner: width - 3 cells.
    if ((!title.empty()) && (r.width >= 6U)) {
        std::string padded{" "};
        padded.append(title);
        padded.push_back(' ');
        const std::string fitted{fit_text(padded, static_cast<std::uint16_t>(r.width - 3U))};
        // Ignored: what is outside is cut off.
        static_cast<void>(this->text(static_cast<std::uint16_t>(r.x + 2U), r.y, fitted, style));
    }
}

}  // namespace bord::ui
