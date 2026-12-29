#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>

#include "bord/log/text.hpp"
#include "test_framework.hpp"

// Tests of bord/log/text.hpp.

namespace {

struct SanitizeCase final {
    std::string_view input;
    std::string_view expected;
};

void check_sanitized(const std::string_view input, const std::string_view expected) noexcept {
    std::string out;
    bord::log::sanitize(input, out);
    CHECK(std::string_view{out} == expected);
    CHECK(bord::log::is_sanitized(out));
}

[[nodiscard]] std::string_view time_text(const bord::log::TimeOfDayText& text) noexcept {
    return std::string_view{text.data(), text.size()};
}

void check_time(const std::int64_t unix_ms, const std::int32_t utc_offset_minutes, const std::string_view expected) {
    const bord::log::TimeOfDayText text{bord::log::format_time_of_day(unix_ms, utc_offset_minutes)};
    CHECK(time_text(text) == expected);
}

[[nodiscard]] std::string_view time_text_of(const bord::log::DateTimeText& text) noexcept {
    return std::string_view{text.data(), text.size()};
}

void check_date(const std::int64_t unix_ms, const std::int32_t utc_offset_minutes, const std::string_view expected) {
    const bord::log::DateTimeText text{bord::log::format_date_time(unix_ms, utc_offset_minutes)};
    CHECK(time_text_of(text) == expected);
}

}  // namespace

TEST_CASE(log_text_sanitize_empty_input_appends_nothing) {
    std::string out{"x"};
    bord::log::sanitize(std::string_view{}, out);
    CHECK(out == std::string{"x"});
}

TEST_CASE(log_text_sanitize_removes_escapes_and_replaces_controls) {
    const std::array<SanitizeCase, 13U> cases{{
        {"a\tb\x1b[1;31mc\x1b[0m\r\n\xff", "a bc??\xEF\xBF\xBD"},
        {"\x1b]0;title\x07ok", "ok"},
        {"\x1b]0;t\x1b\\ok", "ok"},
        {"\x1b" "cx", "x"},
        {"x\x1b", "x"},
        {"\x7f", "?"},
        {"\xc2\x85", "?"},
        {"\xc3\xa9", "\xc3\xa9"},
        {"\xe6\x97\xa5", "\xe6\x97\xa5"},
        {"\xe2\x82", "\xEF\xBF\xBD\xEF\xBF\xBD"},
        {"\xed\xa0\x80", "\xEF\xBF\xBD\xEF\xBF\xBD\xEF\xBF\xBD"},
        {"\xc0\xaf", "\xEF\xBF\xBD\xEF\xBF\xBD"},
        {"\xf4\x90\x80\x80", "\xEF\xBF\xBD\xEF\xBF\xBD\xEF\xBF\xBD\xEF\xBF\xBD"},
    }};
    for (const SanitizeCase& test_case : cases) {
        check_sanitized(test_case.input, test_case.expected);
    }
}

TEST_CASE(log_text_sanitize_removes_only_the_start_of_a_long_csi) {
    const std::string digits(300U, '1');
    const std::string input{"\x1b[" + digits + "m"};
    const std::string expected{digits + "m"};
    std::string out;
    bord::log::sanitize(input, out);
    CHECK(std::string_view{out} == std::string_view{expected});
    CHECK(bord::log::is_sanitized(out));
}

TEST_CASE(log_text_sanitize_appends_to_the_existing_output) {
    std::string out{"pre"};
    bord::log::sanitize(std::string_view{"x"}, out);
    CHECK(std::string_view{out} == std::string_view{"prex"});
    CHECK(bord::log::is_sanitized(out));
}

TEST_CASE(log_text_is_sanitized_accepts_clean_text) {
    CHECK(bord::log::is_sanitized(std::string_view{}));
    CHECK(bord::log::is_sanitized(std::string_view{"abc"}));
    CHECK(bord::log::is_sanitized(std::string_view{"\xc3\xa9 \xe6\x97\xa5"}));
}

TEST_CASE(log_text_is_sanitized_rejects_text_sanitize_would_change) {
    CHECK(!bord::log::is_sanitized(std::string_view{"\t"}));
    CHECK(!bord::log::is_sanitized(std::string_view{"\x1b"}));
    CHECK(!bord::log::is_sanitized(std::string_view{"\xff"}));
    CHECK(!bord::log::is_sanitized(std::string_view{"\xc2\x85"}));
    CHECK(!bord::log::is_sanitized(std::string_view{"\n"}));
    CHECK(!bord::log::is_sanitized(std::string_view{"\x7f"}));
}

TEST_CASE(log_text_sanitize_removes_bidi_controls_and_separators) {
    const std::array<SanitizeCase, 8U> cases{{
        {"a\xd8\x9c" "b", "ab"},                          // U+061C ALM
        {"a\xe2\x80\x8e\xe2\x80\x8f" "b", "ab"},          // U+200E LRM, U+200F RLM
        {"a\xe2\x80\xa8" "b\xe2\x80\xa9" "c", "abc"},     // U+2028 LS, U+2029 PS
        // NOLINTNEXTLINE(misc-misleading-bidirectional): the test needs bidi controls in its input
        {"\xe2\x80\xaa\xe2\x80\xab\xe2\x80\xac\xe2\x80\xad\xe2\x80\xae" "x", "x"},  // U+202A–U+202E
        // NOLINTNEXTLINE(misc-misleading-bidirectional): the test needs bidi controls in its input
        {"\xe2\x81\xa6\xe2\x81\xa7\xe2\x81\xa8\xe2\x81\xa9" "x", "x"},              // U+2066–U+2069
        {"\xe2\x80\xa7\xe2\x80\xaf\xe2\x81\xa5", "\xe2\x80\xa7\xe2\x80\xaf\xe2\x81\xa5"},  // Neighbours stay.
        {"\xe2\x80\x8b", "\xe2\x80\x8b"},                 // U+200B ZWSP stays (0 cells, no reordering).
        // The "Trojan Source" sample (CVE-2021-42574): RLO and the isolates would show the comment's end
        // somewhere else than where it is.
        // NOLINTNEXTLINE(misc-misleading-bidirectional): the test needs bidi controls in its input
        {"if (access_level != \"user\xe2\x80\xae \xe2\x81\xa6// Check if admin\xe2\x81\xa9 \xe2\x81\xa6\") {",
         "if (access_level != \"user // Check if admin \") {"},
    }};
    for (const SanitizeCase& test_case : cases) {
        check_sanitized(test_case.input, test_case.expected);
    }
    // NOLINTNEXTLINE(misc-misleading-bidirectional): the test needs bidi controls in its input
    CHECK(!bord::log::is_sanitized(std::string_view{"\xe2\x80\xae"}));
    CHECK(!bord::log::is_sanitized(std::string_view{"\xe2\x81\xa9"}));
    CHECK(!bord::log::is_sanitized(std::string_view{"\xe2\x80\xa8"}));
    CHECK(!bord::log::is_sanitized(std::string_view{"\xd8\x9c"}));
}

TEST_CASE(log_text_sanitize_escape_length_limit) {
    // A CSI of exactly kMaxEscapeLength bytes (ESC, '[', 253 parameters, 'm') is removed whole.
    CHECK(bord::log::kMaxEscapeLength == 256U);
    const std::string params253(253U, '1');
    const std::string params254(254U, '1');
    check_sanitized("\x1b[" + params253 + "mz", "z");
    // One byte more: only ESC '[' are removed, the rest is text.
    check_sanitized("\x1b[" + params254 + "mz", params254 + "mz");

    // An OSC ended by BEL within 256 bytes is removed; one byte more and its BEL becomes '?'.
    const std::string title253(253U, 'a');
    const std::string title254(254U, 'a');
    check_sanitized("\x1b]" + title253 + "\x07z", "z");
    check_sanitized("\x1b]" + title254 + "\x07z", title254 + "?z");
    // Ended by ESC '\': both bytes must be within the 256.
    const std::string title252(252U, 'a');
    check_sanitized("\x1b]" + title252 + "\x1b\\z", "z");
    check_sanitized("\x1b]" + title253 + "\x1b\\z", title253 + "z");  // The ESC '\' is then rule 3.
}

TEST_CASE(log_text_sanitize_overlong_and_escape_before_a_lead_byte) {
    const std::array<SanitizeCase, 4U> cases{{
        {"\xe0\x80\x80", "\xEF\xBF\xBD\xEF\xBF\xBD\xEF\xBF\xBD"},
        {"\xf0\x80\x80\x80", "\xEF\xBF\xBD\xEF\xBF\xBD\xEF\xBF\xBD\xEF\xBF\xBD"},
        // Rule 3 removes ESC and the next byte, here a UTF-8 lead byte: its continuation is then invalid.
        {"\x1b\xc3\xa9x", "\xEF\xBF\xBDx"},
        {"\x1b\xe6\x97\xa5x", "\xEF\xBF\xBD\xEF\xBF\xBDx"},
    }};
    for (const SanitizeCase& test_case : cases) {
        check_sanitized(test_case.input, test_case.expected);
    }
}

TEST_CASE(log_text_sanitize_bounded_output) {
    const std::array<std::string_view, 5U> inputs{{
        "a\tb\x1b[1;31mc\x1b[0m\r\n\xff",
        "\xe6\x97\xa5\xe6\x9c\xac\xe8\xaa\x9e",
        // NOLINTNEXTLINE(misc-misleading-bidirectional): the test needs bidi controls in its input
        "\xc3\xa9\xe2\x80\xae\xc3\xa9\xf0\x9f\x9a\x80x",
        "\xe2\x82\xe2\x82",
        "",
    }};
    for (const std::string_view input : inputs) {
        std::string whole{};
        bord::log::sanitize(input, whole);
        for (std::size_t max{0U}; max <= (whole.size() + 1U); ++max) {
            std::string out{"pre"};
            bord::log::sanitize(input, out, max);
            CHECK(out.size() <= (3U + max));
            CHECK(std::string_view{out}.substr(3U) ==
                  std::string_view{whole}.substr(0U, bord::log::utf8_prefix_bytes(whole, max)));
        }
    }
    // A large input gives at most max bytes, cut at a whole code point.
    std::string large{};
    for (std::size_t i{0U}; i < 100000U; ++i) {
        large.append("\xe6\x97\xa5");
    }
    std::string out{};
    bord::log::sanitize(large, out, 10U);
    CHECK(out == std::string{"\xe6\x97\xa5\xe6\x97\xa5\xe6\x97\xa5"});
}

TEST_CASE(log_text_utf8_prefix_bytes) {
    CHECK(bord::log::utf8_prefix_bytes(std::string_view{"a\xc3\xa9"}, 2U) == 1U);
    CHECK(bord::log::utf8_prefix_bytes(std::string_view{"a\xc3\xa9"}, 3U) == 3U);
    CHECK(bord::log::utf8_prefix_bytes(std::string_view{"abc"}, 0U) == 0U);
    CHECK(bord::log::utf8_prefix_bytes(std::string_view{"\xe6\x97\xa5"}, 2U) == 0U);
    CHECK(bord::log::utf8_prefix_bytes(std::string_view{"\xff\xff"}, 1U) == 1U);
    CHECK(bord::log::utf8_prefix_bytes(std::string_view{"abc"}, 99U) == 3U);
    CHECK(bord::log::utf8_prefix_bytes(std::string_view{}, 5U) == 0U);
}

TEST_CASE(log_text_utf8_prefix_bytes_steps_like_sanitize) {
    // A four-byte sequence is one step; the highest code point is valid.
    CHECK(bord::log::utf8_prefix_bytes(std::string_view{"\xf0\x9f\x98\x80x"}, 3U) == 0U);
    CHECK(bord::log::utf8_prefix_bytes(std::string_view{"\xf0\x9f\x98\x80x"}, 4U) == 4U);
    CHECK(bord::log::utf8_prefix_bytes(std::string_view{"\xf4\x8f\xbf\xbf"}, 4U) == 4U);
    // A truncated sequence is a step per byte, as are an overlong form, a surrogate and a value past U+10FFFF.
    CHECK(bord::log::utf8_prefix_bytes(std::string_view{"\xe2\x82"}, 1U) == 1U);
    CHECK(bord::log::utf8_prefix_bytes(std::string_view{"\xe2\x82"}, 2U) == 2U);
    CHECK(bord::log::utf8_prefix_bytes(std::string_view{"\xc0\xaf"}, 1U) == 1U);
    CHECK(bord::log::utf8_prefix_bytes(std::string_view{"\xed\xa0\x80"}, 2U) == 2U);
    CHECK(bord::log::utf8_prefix_bytes(std::string_view{"\xf4\x90\x80\x80"}, 3U) == 3U);
}

TEST_CASE(log_text_no_time_has_the_width_of_a_time) {
    CHECK(bord::log::kNoTime.size() == bord::log::kTimeOfDayWidth);
}

TEST_CASE(log_text_time_of_day_midnight_and_offsets) {
    check_time(0, 0, std::string_view{"00:00:00.000"});
    check_time(0, 180, std::string_view{"03:00:00.000"});
    check_time(0, -60, std::string_view{"23:00:00.000"});
    check_time(0, 1440, std::string_view{"00:00:00.000"});
}

TEST_CASE(log_text_time_of_day_milliseconds) {
    check_time(1732442401234, 0, std::string_view{"10:00:01.234"});
    check_time(90061001, 0, std::string_view{"01:01:01.001"});
}

TEST_CASE(log_text_time_of_day_wraps_to_the_previous_day) {
    check_time(-1, 0, std::string_view{"23:59:59.999"});
    check_time(86399999, 0, std::string_view{"23:59:59.999"});
}

TEST_CASE(log_text_date_time_epoch) {
    check_date(0, 0, "1970-01-01 00:00:00.000");
}

TEST_CASE(log_text_date_time_offsets) {
    check_date(1732442401234, 0, "2024-11-24 10:00:01.234");
    check_date(1732442401234, 180, "2024-11-24 13:00:01.234");
    check_date(1732442401234, -600, "2024-11-24 00:00:01.234");
    check_date(1732442401234, -601, "2024-11-23 23:59:01.234");
}

TEST_CASE(log_text_date_time_just_before_the_epoch) {
    check_date(-1, 0, "1969-12-31 23:59:59.999");
}

TEST_CASE(log_text_date_time_leap_day_2000) {
    check_date(951782400000, 0, "2000-02-29 00:00:00.000");
    check_date(951868800000, 0, "2000-03-01 00:00:00.000");
}

TEST_CASE(log_text_date_time_2100_is_not_a_leap_year) {
    check_date(4107456000000, 0, "2100-02-28 00:00:00.000");
    check_date(4107542400000, 0, "2100-03-01 00:00:00.000");
}

TEST_CASE(log_text_date_time_clamps_to_the_supported_range) {
    check_date(253402300799999, 0, "9999-12-31 23:59:59.999");
    check_date(253402300800000, 0, "9999-12-31 23:59:59.999");
    check_date(-62135596800000, 0, "0001-01-01 00:00:00.000");
    check_date(-62135596800001, 0, "0001-01-01 00:00:00.000");
}

TEST_CASE(log_text_date_time_saturates_at_the_int64_limits) {
    constexpr std::int64_t kMax{std::numeric_limits<std::int64_t>::max()};
    constexpr std::int64_t kMin{std::numeric_limits<std::int64_t>::min()};
    check_date(kMax, 0, "9999-12-31 23:59:59.999");
    check_date(kMax, 1440, "9999-12-31 23:59:59.999");
    check_date(kMax, -1440, "9999-12-31 23:59:59.999");
    check_date(kMin, 0, "0001-01-01 00:00:00.000");
    check_date(kMin, -1440, "0001-01-01 00:00:00.000");
    check_date(kMin, 1440, "0001-01-01 00:00:00.000");
    check_date(kMax - 1, 1, "9999-12-31 23:59:59.999");
    // Offsets far outside a real one do not overflow either. (INT32_MAX minutes from 1970 is only about the year
    // 6055, so it takes a time near the last date to reach the clamp.)
    check_date(bord::log::kMaxDateTimeMs, std::numeric_limits<std::int32_t>::max(), "9999-12-31 23:59:59.999");
    check_date(0, std::numeric_limits<std::int32_t>::min(), "0001-01-01 00:00:00.000");
    check_date(kMax, std::numeric_limits<std::int32_t>::max(), "9999-12-31 23:59:59.999");
    check_date(kMin, std::numeric_limits<std::int32_t>::min(), "0001-01-01 00:00:00.000");
}

TEST_CASE(log_text_time_of_day_saturates_extreme_times) {
    constexpr std::int64_t kMax{std::numeric_limits<std::int64_t>::max()};
    constexpr std::int64_t kMin{std::numeric_limits<std::int64_t>::min()};
    check_time(kMax, 180, std::string_view{"07:12:55.807"});  // Saturated at INT64_MAX.
    check_time(kMax, -300, std::string_view{"02:12:55.807"});
    check_time(kMin, 180, std::string_view{"19:47:04.192"});
    check_time(kMin, -300, std::string_view{"16:47:04.192"});  // Saturated at INT64_MIN.
}
