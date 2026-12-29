#include "bord/term/cell.hpp"
#include "test_framework.hpp"

// Tests of bord/term/cell.hpp.

TEST_CASE(color_equality_ignores_unused_fields) {
    using bord::term::Color;
    CHECK(Color::default_color() == Color{});
    CHECK(Color::indexed(3U) == Color::indexed(3U));
    CHECK(Color::indexed(3U) != Color::indexed(4U));
    CHECK(Color::rgb(1U, 2U, 3U) != Color::indexed(1U));
    Color odd{Color::default_color()};
    odd.r = 9U;
    CHECK(odd == Color::default_color());
}

TEST_CASE(color_depth_detection_rules) {
    using bord::term::ColorDepth;
    using bord::term::detect_color_depth;
    CHECK(detect_color_depth("xterm-256color", "truecolor", "1") == ColorDepth::kMono);
    CHECK(detect_color_depth("xterm-256color", "truecolor", "") == ColorDepth::kTrueColor);
    CHECK(detect_color_depth(nullptr, "truecolor", nullptr) == ColorDepth::kMono);
    CHECK(detect_color_depth("", nullptr, nullptr) == ColorDepth::kMono);
    CHECK(detect_color_depth("dumb", "truecolor", nullptr) == ColorDepth::kMono);
    CHECK(detect_color_depth("xterm", "24bit", nullptr) == ColorDepth::kTrueColor);
    CHECK(detect_color_depth("xterm", "truecolor", nullptr) == ColorDepth::kTrueColor);
    CHECK(detect_color_depth("screen-256color", nullptr, nullptr) == ColorDepth::kIndexed256);
    CHECK(detect_color_depth("xterm-direct", nullptr, nullptr) == ColorDepth::kTrueColor);
    CHECK(detect_color_depth("foo-truecolor", nullptr, nullptr) == ColorDepth::kTrueColor);
    CHECK(detect_color_depth("xterm", nullptr, nullptr) == ColorDepth::kAnsi16);
    CHECK(detect_color_depth("xterm", "other", nullptr) == ColorDepth::kAnsi16);
}

TEST_CASE(color_downgrade) {
    using bord::term::Color;
    using bord::term::ColorDepth;
    using bord::term::downgrade;
    const Color red{Color::rgb(255U, 0U, 0U)};
    CHECK(downgrade(red, ColorDepth::kTrueColor) == red);
    CHECK(downgrade(red, ColorDepth::kIndexed256) == Color::indexed(196U));
    CHECK(downgrade(red, ColorDepth::kAnsi16) == Color::indexed(9U));
    CHECK(downgrade(Color::rgb(128U, 128U, 128U), ColorDepth::kIndexed256) == Color::indexed(244U));
    CHECK(downgrade(Color::rgb(0U, 0U, 0U), ColorDepth::kIndexed256) == Color::indexed(16U));
    CHECK(downgrade(Color::indexed(196U), ColorDepth::kAnsi16) == Color::indexed(9U));
    CHECK(downgrade(Color::indexed(244U), ColorDepth::kAnsi16) == Color::indexed(8U));
    CHECK(downgrade(Color::indexed(5U), ColorDepth::kAnsi16) == Color::indexed(5U));
    CHECK(downgrade(Color::indexed(200U), ColorDepth::kIndexed256) == Color::indexed(200U));
    CHECK(downgrade(Color::default_color(), ColorDepth::kAnsi16) == Color::default_color());
    CHECK(downgrade(red, ColorDepth::kMono) == Color::default_color());
    CHECK(downgrade(Color::indexed(3U), ColorDepth::kMono) == Color::default_color());
}
