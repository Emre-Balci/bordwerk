#include <cstdio>
#include <cstdlib>
#include <string>

#include <unistd.h>

#include "bord/ui/sprite.hpp"
#include "test_framework.hpp"

// Tests of bord/ui/sprite.hpp.

namespace {

using bord::term::Cell;
using bord::term::CellBuffer;
using bord::term::Color;
using bord::term::Style;
using bord::ui::Canvas;
using bord::ui::Sprite;

CellBuffer make(const std::uint16_t w, const std::uint16_t h) {
    CellBuffer b;
    CHECK(b.resize(w, h) == takt::Status::kOk);
    return b;
}

char32_t at(const CellBuffer& b, const std::uint16_t x, const std::uint16_t y) noexcept {
    const Cell* c{b.cell(x, y)};
    return (c != nullptr) ? c->ch : U'?';
}

Style red() noexcept {
    Style s{};
    s.fg = Color::indexed(1U);
    return s;
}

}  // namespace

TEST_CASE(sprite_from_text_takes_the_widest_line) {
    Sprite s;
    CHECK(s.add_frame_from_text("ab\nabcd\nx", red()) == takt::Status::kOk);
    CHECK(s.width() == 4U);
    CHECK(s.height() == 3U);
    CHECK(s.frame_count() == 1U);
    CHECK(s.add_frame_from_text("", red()) == takt::Status::kInvalidArgument);
    CHECK(s.add_frame_from_text("ab", red()) == takt::Status::kInvalidArgument);  // size mismatch
    CHECK(s.frame_count() == 1U);
}

TEST_CASE(sprite_draw_skips_transparent_cells) {
    Sprite s;
    CHECK(s.add_frame_from_text("a b", red()) == takt::Status::kOk);
    CellBuffer b{make(6U, 2U)};
    Canvas c{b};
    c.fill(Style{}, U'.');
    s.draw(c, 1U, 1U, 0U);
    CHECK(at(b, 1U, 1U) == U'a');
    CHECK(at(b, 2U, 1U) == U'.');
    CHECK(at(b, 3U, 1U) == U'b');
    CHECK(b.cell(1U, 1U)->style == red());
    CHECK(at(b, 0U, 0U) == U'.');
}

TEST_CASE(sprite_draw_clips_and_tints) {
    Sprite s;
    CHECK(s.add_frame_from_text("abc\ndef", red()) == takt::Status::kOk);
    CellBuffer b{make(4U, 2U)};
    Canvas c{b};
    const Color tint{Color::rgb(1U, 2U, 3U)};
    s.draw(c, 2U, 1U, 0U, &tint);
    CHECK(at(b, 2U, 1U) == U'a');
    CHECK(at(b, 3U, 1U) == U'b');
    CHECK(b.cell(2U, 1U)->style.fg == tint);
    s.draw(c, 200U, 0U, 0U);  // wholly outside: no effect, no crash
}

TEST_CASE(sprite_add_frame_checks_the_size_and_frame_wraps) {
    Sprite s;
    CHECK(s.frame(0U) == nullptr);
    CellBuffer a{make(3U, 2U)};
    CellBuffer b{make(3U, 2U)};
    const CellBuffer other{make(2U, 2U)};
    static_cast<void>(a.put(0U, 0U, U'A', Style{}));
    static_cast<void>(b.put(0U, 0U, U'B', Style{}));
    CHECK(s.add_frame(a) == takt::Status::kOk);
    CHECK(s.add_frame(b) == takt::Status::kOk);
    CHECK(s.add_frame(other) == takt::Status::kInvalidArgument);
    CHECK(s.frame_count() == 2U);
    CHECK(s.frame(0U)->cell(0U, 0U)->ch == U'A');
    CHECK(s.frame(3U)->cell(0U, 0U)->ch == U'B');
    s.clear();
    CHECK(s.frame_count() == 0U);
    CHECK(s.width() == 0U);
    CHECK(s.add_frame(other) == takt::Status::kOk);
}

TEST_CASE(sprite_from_banner_sizes) {
    Sprite s;
    CHECK(bord::ui::sprite_from_banner("HI", bord::ui::BannerFont::kBlock, red(), s) == takt::Status::kOk);
    CHECK(s.height() == 7U);
    CHECK(s.width() == 11U);  // 2 letters of 5 columns and one blank column between
    bool lit{false};
    for (std::uint16_t y{0U}; y < s.height(); ++y) {
        for (std::uint16_t x{0U}; x < s.width(); ++x) {
            const Cell* c{s.frame(0U)->cell(x, y)};
            if (c->ch == U'█') {
                lit = true;
                CHECK(c->style == red());
            } else {
                CHECK(c->ch == U' ');
            }
        }
    }
    CHECK(lit);
    CHECK(bord::ui::sprite_from_banner("HI", bord::ui::BannerFont::kCompact, red(), s) == takt::Status::kOk);
    CHECK(s.height() == 4U);
    CHECK(s.frame_count() == 1U);
}

// The font has ASCII only: a name with other letters is not spelled with '?'.
TEST_CASE(sprite_from_banner_refuses_letters_it_does_not_have) {
    Sprite s;
    CHECK(bord::ui::sprite_from_banner("Görev", bord::ui::BannerFont::kBlock, red(), s) ==
          takt::Status::kNotSupported);
    CHECK(s.frame_count() == 0U);
}

TEST_CASE(sprite_from_banner_rejects_empty_text) {
    Sprite s;
    CHECK(bord::ui::sprite_from_banner("", bord::ui::BannerFont::kBlock, red(), s) ==
          takt::Status::kInvalidArgument);
    CHECK(s.frame_count() == 0U);
}

TEST_CASE(sprite_from_image_loads_a_ppm) {
    const char* const base{std::getenv("TMPDIR")};  // NOLINT(concurrency-mt-unsafe): single-threaded test
    std::string tmpl{((base != nullptr) && (base[0] != '\0')) ? base : "/tmp"};
    tmpl += "/bord_sprite_XXXXXX";
    CHECK(mkdtemp(tmpl.data()) != nullptr);
    const std::string path{tmpl + "/pic.ppm"};
    std::string data{"P6\n4 4\n255\n"};
    for (int i{0}; i < 16; ++i) {
        const bool top{i < 8};
        data.push_back(top ? static_cast<char>(255) : static_cast<char>(0));
        data.push_back(static_cast<char>(0));
        data.push_back(top ? static_cast<char>(0) : static_cast<char>(255));
    }
    std::FILE* const f{std::fopen(path.c_str(), "wb")};
    CHECK(f != nullptr);
    if (f != nullptr) {
        CHECK(std::fwrite(data.data(), 1U, data.size(), f) == data.size());
        static_cast<void>(std::fclose(f));
    }
    Sprite s;
    CHECK(bord::ui::sprite_from_image(path.c_str(), 4U, s) == takt::Status::kOk);
    CHECK(s.width() == 4U);
    CHECK(s.height() == 2U);
    CHECK(s.frame_count() == 1U);
    bool red_seen{false};
    bool blue_seen{false};
    for (std::uint16_t y{0U}; y < s.height(); ++y) {
        for (std::uint16_t x{0U}; x < s.width(); ++x) {
            const Cell* c{s.frame(0U)->cell(x, y)};
            const Color red_rgb{Color::rgb(255U, 0U, 0U)};
            const Color blue_rgb{Color::rgb(0U, 0U, 255U)};
            red_seen = red_seen || (c->style.fg == red_rgb) || (c->style.bg == red_rgb);
            blue_seen = blue_seen || (c->style.fg == blue_rgb) || (c->style.bg == blue_rgb);
        }
    }
    CHECK(red_seen);
    CHECK(blue_seen);
    static_cast<void>(std::remove(path.c_str()));
    static_cast<void>(rmdir(tmpl.c_str()));
}

namespace {

/// Writes @p data to a file of its own, loads it with @p fit, and removes the file.
takt::Status load_bytes(const std::string& data, const bord::ui::ImageFit& fit, Sprite& out) {
    const char* const base{std::getenv("TMPDIR")};  // NOLINT(concurrency-mt-unsafe): single-threaded test
    std::string path{((base != nullptr) && (base[0] != '\0')) ? base : "/tmp"};
    path += "/bord_sprite_XXXXXX";
    const int fd{mkstemp(path.data())};
    CHECK(fd >= 0);
    CHECK(write(fd, data.data(), data.size()) == static_cast<ssize_t>(data.size()));
    CHECK(close(fd) == 0);
    const takt::Status status{bord::ui::sprite_from_image(path.c_str(), fit, out)};
    CHECK(std::remove(path.c_str()) == 0);
    return status;
}

}  // namespace

// A picture gets the room there is: a high one is narrower, a wide one lower.
TEST_CASE(sprite_from_image_fits_rows_and_columns) {
    const auto picture = [](const int width, const int height) {
        std::string data{"P5\n" + std::to_string(width) + " " + std::to_string(height) + "\n255\n"};
        data.append(static_cast<std::size_t>(width) * static_cast<std::size_t>(height), static_cast<char>(200));
        return data;
    };
    bord::ui::ImageFit fit{};
    fit.columns = 60U;
    fit.rows = 20U;
    Sprite s;
    CHECK(load_bytes(picture(100, 400), fit, s) == takt::Status::kOk);
    CHECK(s.width() == 10U);
    CHECK(s.height() == 20U);
    CHECK(load_bytes(picture(400, 100), fit, s) == takt::Status::kOk);
    CHECK(s.width() == 60U);
    CHECK(s.height() == 8U);
    CHECK(load_bytes(picture(1, 2000), fit, s) == takt::Status::kOk);  // so thin that one column is too much
    CHECK(s.width() == 1U);
    CHECK(s.height() == 20U);
    fit.rows = 0U;
    CHECK(load_bytes(picture(100, 400), fit, s) == takt::Status::kOk);
    CHECK(s.width() == 60U);
    CHECK(s.height() == 120U);
}

TEST_CASE(sprite_from_image_can_load_the_first_frame_only) {
    using namespace std::string_literals;
    std::string gif{"GIF89a\x01\x00\x01\x00\x80\x00\x00\x00\x00\x00\xFF\xFF\xFF"s};
    for (int i{0}; i < 5000; ++i) {
        gif += "\x2C\x00\x00\x00\x00\x01\x00\x01\x00\x00\x02\x02\x44\x01\x00"s;  // a frame of one pixel
    }
    gif += '\x3B';
    bord::ui::ImageFit fit{};
    fit.columns = 4U;
    Sprite s;
    CHECK(load_bytes(gif, fit, s) == takt::Status::kResourceLimit);  // too long an animation
    fit.first_frame_only = true;
    CHECK(load_bytes(gif, fit, s) == takt::Status::kOk);
    CHECK(s.frame_count() == 1U);
}

TEST_CASE(sprite_from_image_reports_missing_files) {
    Sprite s;
    CHECK(bord::ui::sprite_from_image("/nonexistent/bord/none.png", 10U, s) == takt::Status::kNotFound);
    CHECK(bord::ui::sprite_from_image(nullptr, 10U, s) == takt::Status::kInvalidArgument);
    CHECK(s.frame_count() == 0U);
}
