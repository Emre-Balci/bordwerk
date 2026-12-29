#include "bord/ui/text.hpp"

#include <algorithm>
#include <cstddef>

#include "bord/term/utf8.hpp"

namespace bord::ui {

namespace {

/// One code point of a text.
struct CodePoint final {
    std::size_t bytes{1U};
    std::size_t width{0U};  ///< in cells
};

/// The code point at @p pos. @pre pos < text.size(). A sequence that the end of the text cuts short is all that is
/// left, and takes no cells (as term::text_width() counts).
[[nodiscard]] CodePoint code_point_at(const std::string_view text, const std::size_t pos) noexcept {
    const term::Utf8Step step{term::decode_utf8(text.substr(pos))};
    if (step.length == 0U) {
        return CodePoint{text.size() - pos, 0U};
    }
    return CodePoint{std::size_t{step.length}, std::size_t{term::codepoint_width(step.ch)}};
}

/// Greedy wrapper for one paragraph (no '\n' inside).
class Wrapper final {
public:
    Wrapper(const std::uint16_t width, std::vector<std::string>& lines, const std::size_t max_lines) noexcept
        : width_{width}, lines_{&lines}, left_{max_lines} {}

    [[nodiscard]] bool full() const noexcept {
        return left_ == 0U;
    }

    /// Wraps @p para and emits its last line (blank for an empty paragraph).
    void paragraph(const std::string_view para) noexcept {
        line_.clear();
        line_w_ = 0U;
        std::size_t pos{0U};
        std::size_t spaces{0U};
        // Each pass consumes at least one byte.
        while ((pos < para.size()) && !full()) {
            if (para[pos] == ' ') {
                ++spaces;
                ++pos;
            } else {
                std::size_t end{pos};
                while ((end < para.size()) && (para[end] != ' ')) {
                    ++end;
                }
                word(para.substr(pos, end - pos), spaces);
                spaces = 0U;
                pos = end;
            }
        }
        if (!full()) {
            emit();
        }
    }

private:
    void emit() noexcept {
        if (left_ > 0U) {
            lines_->push_back(line_);
            --left_;
        }
        line_.clear();
        line_w_ = 0U;
    }

    void word(const std::string_view w, const std::size_t spaces) noexcept {
        const std::size_t ww{term::text_width(w)};
        if ((line_w_ + spaces + ww) <= width_) {
            line_.append(spaces, ' ');
            line_.append(w);
            line_w_ += spaces + ww;
            return;
        }
        if ((line_w_ > 0U) || !line_.empty()) {
            emit();
        }
        if (full()) {
            return;
        }
        if (ww <= width_) {
            line_.assign(w);
            line_w_ = ww;
            return;
        }
        // A word wider than the line: cut at code point boundaries (bounded by the word's bytes).
        std::size_t pos{0U};
        while ((pos < w.size()) && !full()) {
            const CodePoint next{code_point_at(w, pos)};
            if (((line_w_ + next.width) > width_) && !line_.empty()) {
                emit();
                if (full()) {
                    break;
                }
            }
            line_.append(w.substr(pos, next.bytes));
            line_w_ += next.width;
            pos += next.bytes;
        }
    }

    std::uint16_t width_;
    std::vector<std::string>* lines_;
    std::size_t left_;
    std::string line_{};
    std::size_t line_w_{0U};
};

}  // namespace

void wrap_text(const std::string_view text, const std::uint16_t width, std::vector<std::string>& lines,
               const std::size_t max_lines) noexcept {
    if (width == 0U) {
        return;
    }
    Wrapper wrapper{width, lines, max_lines};
    std::size_t pos{0U};
    // Each pass consumes at least one byte (a segment and its '\n').
    while ((pos < text.size()) && !wrapper.full()) {
        std::size_t end{text.find('\n', pos)};
        const bool last{end == std::string_view::npos};
        if (last) {
            end = text.size();
        }
        std::string_view segment{text.substr(pos, end - pos)};
        if ((!segment.empty()) && (segment.back() == '\r')) {
            segment.remove_suffix(1U);
        }
        wrapper.paragraph(segment);
        pos = end + 1U;
    }
}

std::string fit_text(const std::string_view text, const std::uint16_t width) noexcept {
    std::size_t pos{0U};
    std::size_t used{0U};
    std::size_t cut{0U};  // the bytes that leave a cell for the '…'
    while (pos < text.size()) {  // each round takes at least one byte; a long text is read no further than it is shown
        const CodePoint next{code_point_at(text, pos)};
        if ((used + next.width) > width) {
            std::string result{text.substr(0U, cut)};
            if (width > 0U) {
                term::append_utf8(U'…', result);
            }
            return result;
        }
        used += next.width;
        pos += next.bytes;
        if (used < width) {
            cut = pos;
        }
    }
    return std::string{text};
}

std::string fit_text_end(const std::string_view text, const std::uint16_t width) noexcept {
    const std::size_t cells{term::text_width(text)};
    if (cells <= width) {
        return std::string{text};
    }
    std::string result{};
    if (width == 0U) {
        return result;
    }
    // What goes: everything before the cells that are left beside the '…', and combining marks of what went.
    const std::size_t gone{cells - (static_cast<std::size_t>(width) - 1U)};
    std::size_t pos{0U};
    std::size_t used{0U};
    while (pos < text.size()) {  // each round takes at least one byte
        const CodePoint next{code_point_at(text, pos)};
        if ((used >= gone) && (next.width > 0U)) {
            break;
        }
        used += next.width;
        pos += next.bytes;
    }
    term::append_utf8(U'…', result);
    result.append(text.substr(pos));
    return result;
}

std::string slice_text(const std::string_view text, const std::size_t column, const std::uint16_t width) noexcept {
    if ((column == 0U) || (width == 0U)) {
        return fit_text(text, width);
    }
    std::string result{};
    std::size_t pos{0U};
    std::size_t used{0U};
    // The '…' takes the view's first cell, so what it shows of the text starts one cell later.
    while (pos < text.size()) {  // each round takes at least one byte
        const CodePoint next{code_point_at(text, pos)};
        if ((used > column) && (next.width > 0U)) {
            break;
        }
        used += next.width;
        pos += next.bytes;
    }
    if (used == 0U) {
        return result;  // an empty line has nothing before the view either
    }
    term::append_utf8(U'…', result);
    const std::size_t shown{std::max(used, column + 1U) - column};  // 1, or 2 when a wide letter ends in the view
    const std::size_t blanks{std::min<std::size_t>(shown, width) - 1U};
    result.append(blanks, ' ');
    if ((width - blanks) > 1U) {
        result += fit_text(text.substr(pos), static_cast<std::uint16_t>(width - blanks - 1U));
    }
    return result;
}

std::size_t draw_paragraph(Canvas& canvas, const std::string_view text, const term::Style& style, const Align align,
                           const std::size_t first_line) noexcept {
    std::vector<std::string> lines{};
    wrap_text(text, canvas.width(), lines);
    for (std::size_t row{0U}; row < canvas.height(); ++row) {
        const std::size_t index{first_line + row};
        if (index >= lines.size()) {
            break;
        }
        canvas.text_aligned(static_cast<std::uint16_t>(row), lines[index], style, align);
    }
    return lines.size();
}

}  // namespace bord::ui
