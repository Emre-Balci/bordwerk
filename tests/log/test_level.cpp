#include <array>
#include <cstddef>
#include <string>
#include <string_view>

#include "takt/core/status.hpp"
#include "takt/diagnostics/logger.hpp"
#include "bord/log/level.hpp"
#include "test_framework.hpp"

// Tests of bord/log/level.hpp.

namespace {

struct ParseCase final {
    std::string_view text;
    bord::log::Level level;
};

struct DetectCase final {
    std::string_view line;
    bord::log::Level level;
};

void check_parse(const std::string_view text, const bord::log::Level expected) noexcept {
    bord::log::Level level{bord::log::Level::kInfo};
    CHECK(bord::log::parse_level(text, level) == takt::Status::kOk);
    CHECK(level == expected);
}

void check_parse_error(const std::string_view text) noexcept {
    bord::log::Level level{bord::log::Level::kDebug};
    CHECK(bord::log::parse_level(text, level) == takt::Status::kInvalidArgument);
    CHECK(level == bord::log::Level::kDebug);
}

}  // namespace

// The constexpr part of level.hpp.
TEST_CASE(log_level_names_and_indices) {
    CHECK(bord::log::to_string(bord::log::Level::kTrace) == std::string_view{"TRACE"});
    CHECK(bord::log::to_string(bord::log::Level::kDebug) == std::string_view{"DEBUG"});
    CHECK(bord::log::to_string(bord::log::Level::kInfo) == std::string_view{"INFO"});
    CHECK(bord::log::to_string(bord::log::Level::kWarn) == std::string_view{"WARN"});
    CHECK(bord::log::to_string(bord::log::Level::kError) == std::string_view{"ERROR"});
    CHECK(bord::log::to_string(bord::log::Level::kFatal) == std::string_view{"FATAL"});
    for (std::size_t i{0U}; i < bord::log::kLevelCount; ++i) {
        const bord::log::Level level{bord::log::level_from_index(i)};
        CHECK(bord::log::level_index(level) == i);
        CHECK(bord::log::to_string(level).size() <= bord::log::kLevelNameWidth);
    }
    CHECK(bord::log::level_from_index(99U) == bord::log::Level::kFatal);
}

TEST_CASE(log_level_from_common) {
    CHECK(bord::log::from_common(takt::LogLevel::kDebug) == bord::log::Level::kDebug);
    CHECK(bord::log::from_common(takt::LogLevel::kInfo) == bord::log::Level::kInfo);
    CHECK(bord::log::from_common(takt::LogLevel::kWarning) == bord::log::Level::kWarn);
    CHECK(bord::log::from_common(takt::LogLevel::kError) == bord::log::Level::kError);
}

TEST_CASE(log_level_parse_accepts_the_table_words_in_any_ascii_case) {
    const std::array<ParseCase, 18U> cases{{
        {"trace", bord::log::Level::kTrace},
        {"trc", bord::log::Level::kTrace},
        {"debug", bord::log::Level::kDebug},
        {"dbg", bord::log::Level::kDebug},
        {"info", bord::log::Level::kInfo},
        {"information", bord::log::Level::kInfo},
        {"inf", bord::log::Level::kInfo},
        {"warn", bord::log::Level::kWarn},
        {"WARNING", bord::log::Level::kWarn},
        {"wrn", bord::log::Level::kWarn},
        {"error", bord::log::Level::kError},
        {"err", bord::log::Level::kError},
        {"fatal", bord::log::Level::kFatal},
        {"FATAL", bord::log::Level::kFatal},
        {"Crit", bord::log::Level::kFatal},
        {"critical", bord::log::Level::kFatal},
        {"ftl", bord::log::Level::kFatal},
        {"Debug", bord::log::Level::kDebug},
    }};
    for (const ParseCase& test_case : cases) {
        check_parse(test_case.text, test_case.level);
    }
}

TEST_CASE(log_level_parse_rejects_anything_else_and_keeps_the_level) {
    check_parse_error(std::string_view{});
    check_parse_error(std::string_view{"warnx"});
    check_parse_error(std::string_view{" warn"});
    check_parse_error(std::string_view{"w"});
    check_parse_error(std::string_view{"errors"});
    check_parse_error(std::string_view{"warn "});
}

TEST_CASE(log_level_detect_finds_the_first_deciding_word) {
    const std::array<DetectCase, 12U> cases{{
        {"12:00:01 WARN disk 91%", bord::log::Level::kWarn},
        {"[error] x", bord::log::Level::kError},
        {"Information: ready", bord::log::Level::kInfo},
        {"2026-11-24T10:00:00Z E [F] boom", bord::log::Level::kFatal},
        {"errors: 0", bord::log::Level::kInfo},
        {"", bord::log::Level::kInfo},
        {"[w] x", bord::log::Level::kWarn},
        {"a[E]b", bord::log::Level::kError},
        {"W disk", bord::log::Level::kInfo},
        {"a [we] b", bord::log::Level::kInfo},
        {"debug: x", bord::log::Level::kDebug},
        {"CRIT!", bord::log::Level::kFatal},
    }};
    for (const DetectCase& test_case : cases) {
        CHECK(bord::log::detect_level(test_case.line, bord::log::Level::kInfo) == test_case.level);
    }
    CHECK(bord::log::detect_level(std::string_view{"trace"}, bord::log::Level::kError) == bord::log::Level::kTrace);
    CHECK(bord::log::detect_level(std::string_view{}, bord::log::Level::kError) == bord::log::Level::kError);
}

TEST_CASE(log_level_detect_examines_only_the_first_window) {
    CHECK(bord::log::detect_level(std::string(100U, 'x') + " ERROR", bord::log::Level::kInfo) == bord::log::Level::kInfo);
    CHECK(bord::log::detect_level(std::string(90U, ' ') + "ERROR", bord::log::Level::kInfo) == bord::log::Level::kError);
    CHECK(bord::log::detect_level(std::string(94U, ' ') + "ERROR", bord::log::Level::kInfo) == bord::log::Level::kInfo);
    CHECK(bord::log::detect_level(std::string(94U, ' ') + "[E]", bord::log::Level::kInfo) == bord::log::Level::kInfo);
}

TEST_CASE(log_level_detect_ignores_a_word_cut_by_the_window) {
    using bord::log::Level;
    // "ERROR" cut to "ERR" (a word of its own) by the window's end: the line does not hold "ERR".
    CHECK(bord::log::detect_level(std::string(93U, ' ') + "ERROR", Level::kInfo) == Level::kInfo);
    CHECK(bord::log::detect_level(std::string(93U, ' ') + "errata", Level::kDebug) == Level::kDebug);
    CHECK(bord::log::detect_level(std::string(92U, ' ') + "WARNING", Level::kInfo) == Level::kInfo);  // "WARN"
    // A word ending exactly at the window's end decides: at the line's end, or before a non-letter.
    CHECK(bord::log::detect_level(std::string(91U, ' ') + "ERROR", Level::kInfo) == Level::kError);
    CHECK(bord::log::detect_level(std::string(91U, ' ') + "ERROR: x", Level::kInfo) == Level::kError);
    CHECK(bord::log::detect_level(std::string(93U, ' ') + "ERR", Level::kInfo) == Level::kError);
    CHECK(bord::log::detect_level(std::string(93U, ' ') + "ERR1", Level::kInfo) == Level::kError);
    // An earlier word still decides.
    CHECK(bord::log::detect_level("WARN" + std::string(89U, ' ') + "errata", Level::kInfo) == Level::kWarn);
}

TEST_CASE(log_level_detect_sees_through_colours) {
    using bord::log::Level;
    // The 'm' that ends a colour code is no letter of the word after it.
    CHECK(bord::log::detect_level("\x1b[31merror:\x1b[0m boom", Level::kDebug) == Level::kError);
    CHECK(bord::log::detect_level("main.c:3:1: \x1b[01;35m\x1b[Kwarning: \x1b[m\x1b[Kunused", Level::kDebug) ==
          Level::kWarn);
    CHECK(bord::log::detect_level("[\x1b[31mE\x1b[0m] boom", Level::kInfo) == Level::kError);
    CHECK(bord::log::detect_level("\x1b]0;title\x07" "fatal: no", Level::kInfo) == Level::kFatal);
    CHECK(bord::log::detect_level("\x1b[32mall is well\x1b[0m", Level::kDebug) == Level::kDebug);
    // The window counts what is left of the line, so long colour codes do not use it up.
    std::string codes{};
    for (std::size_t i{0U}; i < 8U; ++i) {
        codes += "\x1b[38;2;255;100;100m";
    }
    CHECK(bord::log::detect_level(codes + "ERROR", Level::kInfo) == Level::kError);
    CHECK(bord::log::detect_level("\x1b[31m" + std::string(91U, ' ') + "ERROR", Level::kInfo) == Level::kError);
    // "ERROR" cut to "ERR" is not the word the line holds, with a colour code before it either.
    CHECK(bord::log::detect_level("\x1b[31m" + std::string(93U, ' ') + "ERROR", Level::kInfo) == Level::kInfo);
    CHECK(bord::log::detect_level("\x1b[31m" + std::string(96U, ' ') + "ERROR", Level::kInfo) == Level::kInfo);
}

TEST_CASE(log_level_detect_keeps_the_fallback_for_an_empty_line) {
    CHECK(bord::log::detect_level(std::string_view{}, bord::log::Level::kInfo) == bord::log::Level::kInfo);
}
