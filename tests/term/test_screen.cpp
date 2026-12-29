#include "test_framework.hpp"

// Tests of bord/term/screen.hpp.

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

#include "takt/core/status.hpp"
#include "bord/term/cell.hpp"
#include "bord/term/cell_buffer.hpp"
#include "bord/term/screen.hpp"
#include "bord/term/utf8.hpp"

using bord::term::attr::kBold;
using bord::term::attr::kDim;
using bord::term::attr::kItalic;
using bord::term::attr::kReverse;
using bord::term::attr::kStrike;
using bord::term::attr::kUnderline;
using bord::term::Cell;
using bord::term::CellBuffer;
using bord::term::Color;
using bord::term::ColorDepth;
using bord::term::Screen;
using bord::term::Style;

namespace {

/// A tiny terminal: applies CUP, SGR, ED 2, cursor visibility and UTF-8 text to a CellBuffer.
class Vt final {
public:
    CellBuffer buf{};
    std::uint16_t cx{0U};
    std::uint16_t cy{0U};
    bool cursor_visible{true};
    bool bad{false};  ///< Set on anything unexpected: an unknown sequence, or text that would wrap or scroll.

    void apply(const std::string& bytes) {
        std::size_t i{0U};
        const std::size_t n{bytes.size()};
        while (i < n) {
            if (bytes[i] == '\x1b') {
                i = escape(bytes, i);
            } else {
                const bord::term::Utf8Step step{bord::term::decode_utf8(std::string_view{bytes}.substr(i))};
                if (step.length == 0U) {
                    bad = true;
                    return;
                }
                text(step.ch);
                i += step.length;
            }
        }
    }

private:
    Style style_{};

    void text(const char32_t ch) {
        const std::uint8_t w{bord::term::codepoint_width(ch)};
        if ((w == 0U) || (static_cast<unsigned>(cx) + w > buf.columns())) {
            bad = true;  // Would wrap, or is not drawable.
            return;
        }
        buf.put(cx, cy, ch, style_);
        cx = static_cast<std::uint16_t>(cx + w);
    }

    using Params = std::array<unsigned, 16>;

    /// Reads the numeric parameters at @p i into @p params; returns how many, and leaves @p i on the final byte.
    static std::size_t read_params(const std::string& s, std::size_t& i, Params& params) {
        std::size_t count{0U};
        bool have{false};
        while ((i < s.size()) && (((s[i] >= '0') && (s[i] <= '9')) || (s[i] == ';'))) {
            if (s[i] == ';') {
                ++count;
                have = false;
            } else {
                if (count < params.size()) {
                    params[count] = (params[count] * 10U) + static_cast<unsigned>(s[i] - '0');
                }
                have = true;
            }
            ++i;
        }
        return (have || (count > 0U)) ? count + 1U : count;
    }

    std::size_t escape(const std::string& s, const std::size_t start) {
        std::size_t i{start + 1U};
        if ((i >= s.size()) || (s[i] != '[')) {
            bad = true;
            return s.size();
        }
        ++i;
        const bool priv{(i < s.size()) && (s[i] == '?')};
        if (priv) {
            ++i;
        }
        Params params{};
        const std::size_t count{read_params(s, i, params)};
        if ((i >= s.size()) || (count > params.size())) {
            bad = true;
            return s.size();
        }
        csi(priv, s[i], params, count);
        return i + 1U;
    }

    void csi(const bool priv, const char final_byte, const Params& params, const std::size_t count) {
        if (priv && (params[0] == 25U) && ((final_byte == 'h') || (final_byte == 'l'))) {
            cursor_visible = final_byte == 'h';
        } else if ((!priv) && (final_byte == 'H') && (count == 2U)) {
            cy = static_cast<std::uint16_t>(params[0] - 1U);
            cx = static_cast<std::uint16_t>(params[1] - 1U);
            bad = bad || (cx >= buf.columns()) || (cy >= buf.rows());
        } else if ((!priv) && (final_byte == 'J') && (count == 1U) && (params[0] == 2U)) {
            buf.fill(U' ', Style{});
        } else if ((!priv) && (final_byte == 'm')) {
            sgr(params, count);
        } else {
            bad = true;
        }
    }

    static std::uint8_t attr_of(const unsigned code) {
        switch (code) {
            case 1U: return kBold;
            case 2U: return kDim;
            case 3U: return kItalic;
            case 4U: return kUnderline;
            case 7U: return kReverse;
            case 9U: return kStrike;
            default: return 0U;
        }
    }

    /// Handles 30-37, 90-97, 40-47 and 100-107; returns false for any other code.
    bool basic_color(const unsigned v) {
        if ((v >= 30U) && (v <= 37U)) {
            style_.fg = Color::indexed(static_cast<std::uint8_t>(v - 30U));
        } else if ((v >= 90U) && (v <= 97U)) {
            style_.fg = Color::indexed(static_cast<std::uint8_t>(v - 90U + 8U));
        } else if ((v >= 40U) && (v <= 47U)) {
            style_.bg = Color::indexed(static_cast<std::uint8_t>(v - 40U));
        } else if ((v >= 100U) && (v <= 107U)) {
            style_.bg = Color::indexed(static_cast<std::uint8_t>(v - 100U + 8U));
        } else {
            return false;
        }
        return true;
    }

    /// Handles the extended colours after a 38 or 48 at index @p k; returns the parameters consumed (0: malformed).
    std::size_t extended_color(const unsigned v, const Params& p, const std::size_t k, const std::size_t count) {
        Color& target{v == 38U ? style_.fg : style_.bg};
        if (((k + 1U) < count) && (p[k] == 5U)) {
            target = Color::indexed(static_cast<std::uint8_t>(p[k + 1U]));
            return 2U;
        }
        if (((k + 3U) < count) && (p[k] == 2U)) {
            target = Color::rgb(static_cast<std::uint8_t>(p[k + 1U]), static_cast<std::uint8_t>(p[k + 2U]),
                                static_cast<std::uint8_t>(p[k + 3U]));
            return 4U;
        }
        return 0U;
    }

    void sgr(const Params& p, const std::size_t count) {
        std::size_t k{0U};
        while (k < count) {
            const unsigned v{p[k]};
            ++k;
            if (v == 0U) {
                style_ = Style{};
            } else if (attr_of(v) != 0U) {
                style_.attrs = static_cast<std::uint8_t>(style_.attrs | attr_of(v));
            } else if (basic_color(v)) {
                // Done.
            } else if ((v == 38U) || (v == 48U)) {
                const std::size_t used{extended_color(v, p, k, count)};
                bad = bad || (used == 0U);
                k += used;
            } else {
                bad = true;
            }
        }
    }
};

struct Lcg final {
    std::uint32_t state{12345U};
    std::uint32_t next() {
        state = (state * 1664525U) + 1013904223U;
        return state >> 8U;
    }
};

Style pick_style(Lcg& rng, const bool rgb_ok) {
    Style s{};
    const std::uint32_t kind{rng.next() % 5U};
    if (kind == 1U) {
        s.fg = Color::indexed(static_cast<std::uint8_t>(rng.next() % 256U));
    } else if ((kind == 2U) && rgb_ok) {
        s.fg = Color::rgb(static_cast<std::uint8_t>(rng.next()), 7U, 200U);
        s.bg = Color::indexed(static_cast<std::uint8_t>(rng.next() % 16U));
    } else if ((kind == 3U) && rgb_ok) {
        s.bg = Color::rgb(1U, static_cast<std::uint8_t>(rng.next()), 3U);
    } else {
        // Default colours.
    }
    s.attrs = static_cast<std::uint8_t>(rng.next() % 4U == 0U ? rng.next() % 64U : 0U);
    return s;
}

char32_t pick_glyph(Lcg& rng) {
    const std::uint32_t k{rng.next() % 8U};
    if (k == 0U) {
        return U'中';
    }
    if (k == 1U) {
        return U'Ａ';
    }
    if (k == 2U) {
        return U' ';
    }
    return static_cast<char32_t>(U'a' + (rng.next() % 26U));
}

std::string cup_of(const char* s) { return std::string{s}; }

}  // namespace

TEST_CASE(screen_append_sgr_attributes) {
    std::string out;
    bord::term::append_sgr(Style{}, ColorDepth::kTrueColor, out);
    CHECK(out == cup_of("\x1b[0m"));
    const std::array<std::uint8_t, 6> flags{kBold, kDim, kItalic, kUnderline, kReverse, kStrike};
    const std::array<const char*, 6> expect{"\x1b[0;1m", "\x1b[0;2m", "\x1b[0;3m",
                                            "\x1b[0;4m", "\x1b[0;7m", "\x1b[0;9m"};
    for (std::size_t i{0U}; i < 6U; ++i) {
        out.clear();
        Style s{};
        s.attrs = flags[i];
        bord::term::append_sgr(s, ColorDepth::kMono, out);
        CHECK(out == cup_of(expect[i]));
    }
    out.clear();
    Style all{};
    all.attrs = 0x3FU;
    bord::term::append_sgr(all, ColorDepth::kAnsi16, out);
    CHECK(out == cup_of("\x1b[0;1;2;3;4;7;9m"));
}

TEST_CASE(screen_append_sgr_colours) {
    std::string out;
    Style s{};
    s.fg = Color::indexed(3U);
    s.bg = Color::indexed(5U);
    bord::term::append_sgr(s, ColorDepth::kAnsi16, out);
    CHECK(out == cup_of("\x1b[0;33;45m"));
    out.clear();
    s.fg = Color::indexed(9U);
    s.bg = Color::indexed(15U);
    bord::term::append_sgr(s, ColorDepth::kAnsi16, out);
    CHECK(out == cup_of("\x1b[0;91;107m"));
    out.clear();
    s.fg = Color::indexed(200U);
    s.bg = Color::indexed(16U);
    bord::term::append_sgr(s, ColorDepth::kIndexed256, out);
    CHECK(out == cup_of("\x1b[0;38;5;200;48;5;16m"));
    out.clear();
    s.fg = Color::rgb(1U, 2U, 3U);
    s.bg = Color::rgb(255U, 128U, 0U);
    bord::term::append_sgr(s, ColorDepth::kTrueColor, out);
    CHECK(out == cup_of("\x1b[0;38;2;1;2;3;48;2;255;128;0m"));
    // Downgraded: pure red RGB at 16 colours is a 30-37 or 90-97 code, never a 38.
    out.clear();
    s.fg = Color::rgb(255U, 0U, 0U);
    s.bg = Color{};
    bord::term::append_sgr(s, ColorDepth::kAnsi16, out);
    CHECK(out.find("38") == std::string::npos);
    // Mono: attributes only.
    out.clear();
    s.attrs = kBold;
    s.bg = Color::indexed(4U);
    bord::term::append_sgr(s, ColorDepth::kMono, out);
    CHECK(out == cup_of("\x1b[0;1m"));
}

namespace {

/// A terminal that takes every glyph whose width varies for the other width: ⚡ for one cell, ⚙ for two, and gives marks
/// a cell of their own. As tmux it draws nothing where a wide glyph has no room. Keeps the glyph of each cell; 0 is the
/// second half of a wide one.
class OddTerminal final {
public:
    OddTerminal(const std::uint16_t columns, const std::uint16_t rows)
        : columns_{columns}, grid_(static_cast<std::size_t>(columns) * rows, U' ') {}

    void apply(const std::string& bytes) {
        std::size_t i{0U};
        while (i < bytes.size()) {
            if (bytes[i] == '\x1b') {
                const std::size_t end{bytes.find_first_of("HJmhl", i)};
                if (end == std::string::npos) {
                    return;
                }
                if (bytes[end] == 'H') {
                    y_ = std::strtoul(bytes.c_str() + i + 2U, nullptr, 10) - 1U;
                    x_ = std::strtoul(bytes.c_str() + bytes.find(';', i) + 1U, nullptr, 10) - 1U;
                } else if (bytes[end] == 'J') {
                    std::fill(grid_.begin(), grid_.end(), U' ');
                } else {
                    // Colours and modes.
                }
                i = end + 1U;
            } else {
                const bord::term::Utf8Step step{bord::term::decode_utf8(std::string_view{bytes}.substr(i))};
                put(step.ch);
                i += std::max<std::size_t>(step.length, 1U);
            }
        }
    }
    [[nodiscard]] char32_t at(const std::uint16_t x, const std::uint16_t y) const {
        return grid_[(static_cast<std::size_t>(y) * columns_) + x];
    }

private:
    void put(const char32_t ch) {
        const std::size_t agreed{bord::term::is_mark(ch) ? std::size_t{1U}
                                                         : std::size_t{bord::term::codepoint_width(ch)}};
        const std::size_t width{bord::term::width_varies(ch) ? (3U - agreed) : agreed};
        const std::size_t start{std::min(x_, columns_ - 1U)};  // no automatic line breaks
        if ((start + width) > columns_) {
            return;
        }
        for (std::size_t i{0U}; (i < width) && ((start + i) < columns_); ++i) {
            blank_partner(start + i);
        }
        for (std::size_t i{0U}; (i < width) && ((start + i) < columns_); ++i) {
            grid_[(y_ * columns_) + start + i] = (i == 0U) ? ch : U'\0';
        }
        x_ = start + width;
    }
    /// Half of a wide glyph is written over: the other half is blank then.
    void blank_partner(const std::size_t x) {
        const std::size_t cell{(y_ * columns_) + x};
        if ((grid_[cell] == U'\0') && (x > 0U)) {
            grid_[cell - 1U] = U' ';
        }
        if (((x + 1U) < columns_) && (grid_[cell + 1U] == U'\0')) {
            grid_[cell + 1U] = U' ';
        }
    }

    std::size_t columns_;
    std::vector<char32_t> grid_;
    std::size_t x_{0U};
    std::size_t y_{0U};
};

}  // namespace

// Whatever a terminal makes of symbols and pictures, the text around them stays in its place, and nothing remains.
TEST_CASE(screen_text_stays_in_place_beside_glyphs_of_uncertain_width) {
    constexpr std::uint16_t kColumns{24U};
    constexpr std::uint16_t kRows{4U};
    const std::array<char32_t, 6U> odd{U'⚡', U'⚙', U'🚀', U'★', U'✅', U'▸'};
    Lcg rng{};
    Screen screen;
    CHECK(screen.resize(kColumns, kRows) == takt::Status::kOk);
    OddTerminal terminal{kColumns, kRows};
    std::uint32_t wrong{0U};
    for (int frame{0}; frame < 300; ++frame) {
        for (std::uint32_t change{0U}; change < 12U; ++change) {
            const auto x{static_cast<std::uint16_t>(rng.next() % kColumns)};
            const auto y{static_cast<std::uint16_t>(rng.next() % kRows)};
            const char32_t ch{((rng.next() % 3U) == 0U) ? odd[rng.next() % odd.size()] : pick_glyph(rng)};
            screen.back().put(x, y, ch, Style{});
            // Not at the right edge: a mark with a cell of its own would fall on its letter there, whatever bordwerk does.
            for (std::uint32_t marks{rng.next() % 6U}; (marks > 0U) && (marks < 4U) && ((x + 2U) < kColumns); --marks) {
                screen.back().add_mark(x, y, U'\u0E34');
            }
        }
        std::string out;
        screen.render(out, ColorDepth::kTrueColor);
        terminal.apply(out);
        for (std::uint16_t y{0U}; y < kRows; ++y) {
            for (std::uint16_t x{0U}; x < kColumns; ++x) {
                const Cell& cell{*screen.back().cell(x, y)};
                if (cell.width == 0U) {
                    continue;
                }
                // A symbol that this terminal takes for a wider one gives way to the text beside it, and is not drawn
                // where it has no room: that leaves a blank, never what was there before.
                const char32_t there{terminal.at(x, y)};
                const bool gave_way{bord::term::width_varies(cell.ch) && (there == U' ')};
                wrong += ((there == cell.ch) || gave_way) ? 0U : 1U;
            }
        }
    }
    CHECK(wrong == 0U);
}

// The accent, the vowel signs and the vowel of a syllable reach the terminal, right after their letter.
TEST_CASE(screen_writes_marks_with_their_letters) {
    Screen screen;
    CHECK(screen.resize(10U, 1U) == takt::Status::kOk);
    std::string out;
    screen.render(out, ColorDepth::kTrueColor);
    out.clear();
    CHECK(screen.back().put_text(0U, 0U, "e\u0301x\u1100\u1161", Style{}) == 4U);
    screen.render(out, ColorDepth::kTrueColor);
    CHECK(out.find("e\u0301") != std::string::npos);
    CHECK(out.find("\u1100\u1161") != std::string::npos);
    out.clear();
    CHECK(screen.back().put_text(0U, 0U, "e\u0300", Style{}) == 1U);  // another accent is a change
    screen.render(out, ColorDepth::kTrueColor);
    CHECK(out.find("e\u0300") != std::string::npos);
}

TEST_CASE(screen_unchanged_frame_is_empty) {
    Screen screen;
    CHECK(screen.resize(10U, 3U) == takt::Status::kOk);
    std::string out;
    screen.render(out, ColorDepth::kTrueColor);
    CHECK(out == cup_of("\x1b[0m\x1b[2J"));
    out.clear();
    screen.render(out, ColorDepth::kTrueColor);
    CHECK(out.empty());
}

TEST_CASE(screen_one_changed_cell) {
    Screen screen;
    CHECK(screen.resize(10U, 3U) == takt::Status::kOk);
    std::string out;
    screen.render(out, ColorDepth::kTrueColor);
    out.clear();
    screen.back().put(2U, 1U, U'A', Style{});
    screen.render(out, ColorDepth::kTrueColor);
    CHECK(out == cup_of("\x1b[2;3H\x1b[0mA\x1b[0m"));
    out.clear();
    screen.render(out, ColorDepth::kTrueColor);
    CHECK(out.empty());
}

TEST_CASE(screen_adjacent_cells_share_one_cup) {
    Screen screen;
    CHECK(screen.resize(10U, 3U) == takt::Status::kOk);
    std::string out;
    screen.render(out, ColorDepth::kTrueColor);
    out.clear();
    screen.back().put_text(2U, 1U, "AB", Style{});
    screen.back().put(3U, 2U, U'中', Style{});
    screen.render(out, ColorDepth::kTrueColor);
    CHECK(out == cup_of("\x1b[2;3H\x1b[0mAB\x1b[3;4H中\x1b[0m"));
}

TEST_CASE(screen_cursor_sequences) {
    Screen screen;
    CHECK(screen.resize(10U, 3U) == takt::Status::kOk);
    std::string out;
    screen.render(out, ColorDepth::kTrueColor);
    out.clear();
    screen.set_cursor(true, 4U, 1U);
    screen.render(out, ColorDepth::kTrueColor);
    CHECK(out == cup_of("\x1b[2;5H\x1b[?25h"));
    out.clear();
    screen.render(out, ColorDepth::kTrueColor);
    CHECK(out.empty());
    screen.back().put(0U, 0U, U'x', Style{});
    screen.render(out, ColorDepth::kTrueColor);
    CHECK(out == cup_of("\x1b[1;1H\x1b[0mx\x1b[0m\x1b[2;5H"));
    out.clear();
    screen.set_cursor(false, 0U, 0U);
    screen.render(out, ColorDepth::kTrueColor);
    CHECK(out == cup_of("\x1b[?25l"));
    out.clear();
    screen.render(out, ColorDepth::kTrueColor);
    CHECK(out.empty());
}

TEST_CASE(screen_resize_forces_full_redraw) {
    Screen screen;
    CHECK(screen.resize(6U, 2U) == takt::Status::kOk);
    std::string out;
    screen.render(out, ColorDepth::kTrueColor);
    out.clear();
    CHECK(screen.resize(8U, 3U) == takt::Status::kOk);
    screen.back().put(1U, 1U, U'z', Style{});
    screen.render(out, ColorDepth::kTrueColor);
    CHECK(out == cup_of("\x1b[0m\x1b[2J\x1b[2;2H\x1b[0mz\x1b[0m"));
    out.clear();
    screen.invalidate();
    screen.render(out, ColorDepth::kTrueColor);
    CHECK(out.find("\x1b[2J") != std::string::npos);
    CHECK(screen.resize(2000U, 3U) == takt::Status::kResourceLimit);
}

TEST_CASE(screen_bottom_right_cell_does_not_wrap) {
    Screen screen;
    CHECK(screen.resize(4U, 2U) == takt::Status::kOk);
    screen.back().put(3U, 1U, U'Z', Style{});
    screen.back().put(3U, 0U, U'Y', Style{});
    std::string out;
    screen.render(out, ColorDepth::kTrueColor);
    Vt vt;
    CHECK(vt.buf.resize(4U, 2U) == takt::Status::kOk);
    vt.apply(out);
    CHECK(!vt.bad);
    CHECK(vt.buf == screen.back());
    CHECK(out.find('\n') == std::string::npos);
}

TEST_CASE(screen_random_frames_match_interpreter) {
    const std::array<ColorDepth, 2> depths{ColorDepth::kTrueColor, ColorDepth::kIndexed256};
    for (std::size_t d{0U}; d < 2U; ++d) {
        Lcg rng;
        rng.state = 777U + static_cast<std::uint32_t>(d);
        Screen screen;
        Vt vt;
        std::uint16_t columns{0U};
        std::uint16_t rows{0U};
        for (std::uint32_t frame{0U}; frame < 60U; ++frame) {
            if ((frame % 20U) == 0U) {
                columns = static_cast<std::uint16_t>(5U + (rng.next() % 30U));
                rows = static_cast<std::uint16_t>(2U + (rng.next() % 8U));
                CHECK(screen.resize(columns, rows) == takt::Status::kOk);
                CHECK(vt.buf.resize(columns, rows) == takt::Status::kOk);
                vt.buf.fill(U'#', Style{});  // Garbage the full redraw must clear.
                vt.cursor_visible = false;
            }
            const std::uint32_t edits{(rng.next() % 4U == 0U) ? 400U : (rng.next() % 12U)};
            for (std::uint32_t e{0U}; e < edits; ++e) {
                const auto x{static_cast<std::uint16_t>(rng.next() % columns)};
                const auto y{static_cast<std::uint16_t>(rng.next() % rows)};
                screen.back().put(x, y, pick_glyph(rng), pick_style(rng, d == 0U));
            }
            const bool show{(rng.next() % 3U) != 0U};
            screen.set_cursor(show, static_cast<std::uint16_t>(rng.next() % columns),
                              static_cast<std::uint16_t>(rng.next() % rows));
            std::string out;
            screen.render(out, depths[d]);
            vt.apply(out);
            CHECK(!vt.bad);
            CHECK(vt.buf == screen.back());
            CHECK(vt.cursor_visible == show);
            std::string again;
            screen.render(again, depths[d]);
            CHECK(again.empty());
        }
    }
}
