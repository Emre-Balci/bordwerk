#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "bord/log/takt_bridge.hpp"
#include "takt/diagnostics/logger.hpp"
#include "test_framework.hpp"

// Tests of bord/log/takt_bridge.hpp.

namespace {

takt::TimePoint at(const std::int64_t seconds, const std::int64_t nanoseconds) noexcept {
    return takt::TimePoint{} + std::chrono::seconds{seconds} + std::chrono::nanoseconds{nanoseconds};
}

struct SeenLine final {
    bord::log::Level level{bord::log::Level::kInfo};
    std::int64_t unix_ms{0};
    std::string text{};
};

void collect(const bord::log::InboxLine& line, void* const context) noexcept {
    auto& seen{*static_cast<std::vector<SeenLine>*>(context)};
    seen.push_back(SeenLine{line.level, line.unix_ms, std::string{line.text}});
}

[[nodiscard]] std::vector<SeenLine> drain_lines(bord::log::LineInbox& inbox) {
    std::vector<SeenLine> seen{};
    static_cast<void>(inbox.drain(&collect, &seen, bord::log::kMaxInboxLines));
    return seen;
}

void check_parsed(const std::string_view text, const takt::TimePoint time, const bord::log::Level level,
                  const std::string_view message) {
    bord::log::CommonLine line{};
    REQUIRE(bord::log::parse_common_line(text, line) == takt::Status::kOk);
    CHECK(line.time == time);
    CHECK(line.level == level);
    CHECK(line.message == message);
}

}  // namespace

TEST_CASE(log_parse_common_line_reads_the_three_fields) {
    check_parsed(std::string_view{"12.345678901 INFO hello\n"}, at(12, 345678901), bord::log::Level::kInfo,
                 std::string_view{"hello"});
}

TEST_CASE(log_parse_common_line_strips_the_line_ending) {
    check_parsed(std::string_view{"0.000000000 WARNING disk {} low\r\n"}, at(0, 0), bord::log::Level::kWarn,
                 std::string_view{"disk {} low"});
    check_parsed(std::string_view{"1.000000000 ERROR \n"}, at(1, 0), bord::log::Level::kError, std::string_view{});
}

TEST_CASE(log_parse_common_line_accepts_a_line_without_a_newline) {
    check_parsed(std::string_view{"1.000000000 DEBUG x"}, at(1, 0), bord::log::Level::kDebug, std::string_view{"x"});
}

TEST_CASE(log_parse_common_line_accepts_leading_zeros_and_parse_level_words) {
    check_parsed(std::string_view{"0000000001.000000000 INFO x"}, at(1, 0), bord::log::Level::kInfo,
                 std::string_view{"x"});
    check_parsed(std::string_view{"1.000000000 warning x"}, at(1, 0), bord::log::Level::kWarn, std::string_view{"x"});
}

TEST_CASE(log_parse_common_line_limits_the_seconds) {
    bord::log::CommonLine line{};
    CHECK(bord::log::parse_common_line(std::string_view{"0009223372035.999999999 INFO x"}, line) ==
          takt::Status::kInvalidArgument);
    check_parsed(std::string_view{"9223372035.999999999 INFO x"}, at(9223372035, 999999999), bord::log::Level::kInfo,
                 std::string_view{"x"});
    CHECK(bord::log::parse_common_line(std::string_view{"9223372036.000000000 INFO x"}, line) ==
          takt::Status::kInvalidArgument);
}

TEST_CASE(log_parse_common_line_rejects_malformed_lines_and_leaves_the_line_untouched) {
    constexpr std::array<std::string_view, 12U> kMalformed{{
        std::string_view{},
        std::string_view{"\n"},
        std::string_view{"1.00000000 INFO x"},
        std::string_view{"1.0000000000 INFO x"},
        std::string_view{"a.000000000 INFO x"},
        std::string_view{".000000000 INFO x"},
        std::string_view{"1 INFO x"},
        std::string_view{"1.000000000  INFO x"},
        std::string_view{"1.000000000 LOUD x"},
        std::string_view{"1.000000000 INFO"},
        std::string_view{"1.000000000INFO x"},
        std::string_view{" 1.000000000 INFO x"},
    }};
    for (const std::string_view text : kMalformed) {
        bord::log::CommonLine line{at(7, 7), bord::log::Level::kFatal, std::string_view{"sentinel"}};
        const std::string_view sentinel{line.message};
        CHECK(bord::log::parse_common_line(text, line) == takt::Status::kInvalidArgument);
        CHECK(line.time == at(7, 7));
        CHECK(line.level == bord::log::Level::kFatal);
        CHECK(line.message.data() == sentinel.data());
        CHECK(line.message.size() == sentinel.size());
    }
}

TEST_CASE(log_parse_common_line_message_is_a_view_into_the_text) {
    std::string text{"12.345678901 INFO hello\n"};
    bord::log::CommonLine line{};
    REQUIRE(bord::log::parse_common_line(std::string_view{text}, line) == takt::Status::kOk);
    CHECK(line.message.data() == (text.data() + text.find("hello")));
    text[text.find("hello")] = 'H';
    CHECK(line.message == std::string_view{"Hello"});
}

TEST_CASE(log_takt_sink_maps_a_common_line_through_the_clock) {
    bord::log::LineInbox inbox{};
    REQUIRE(inbox.init(8U, 128U) == takt::Status::kOk);
    const bord::log::WallClock clock{1000000, at(10, 0)};
    bord::log::TaktBridge bridge{&inbox, &clock};

    const std::string_view text{"12.500000000 WARNING low\n"};
    bord::log::takt_sink(text.data(), text.size(), &bridge);

    const std::vector<SeenLine> seen{drain_lines(inbox)};
    REQUIRE(seen.size() == 1U);
    CHECK(seen[0].level == bord::log::Level::kWarn);
    CHECK(seen[0].unix_ms == 1002500);
    CHECK(seen[0].text == std::string{"low"});
}

TEST_CASE(log_takt_sink_keeps_an_unparsed_line_with_its_detected_level) {
    bord::log::LineInbox inbox{};
    REQUIRE(inbox.init(8U, 128U) == takt::Status::kOk);
    const bord::log::WallClock clock{1000000, at(10, 0)};
    bord::log::TaktBridge bridge{&inbox, &clock};

    const std::string_view text{"garbage ERROR line\r\n"};
    const std::int64_t before{clock.to_unix_ms(takt::MonotonicClock::now())};
    bord::log::takt_sink(text.data(), text.size(), &bridge);
    const std::int64_t after{clock.to_unix_ms(takt::MonotonicClock::now())};

    const std::vector<SeenLine> seen{drain_lines(inbox)};
    REQUIRE(seen.size() == 1U);
    CHECK(seen[0].level == bord::log::Level::kError);
    CHECK(seen[0].text == std::string{"garbage ERROR line"});
    CHECK(seen[0].unix_ms >= before);
    CHECK(seen[0].unix_ms <= after);
}

TEST_CASE(log_takt_sink_accepts_an_empty_line) {
    bord::log::LineInbox inbox{};
    REQUIRE(inbox.init(8U, 128U) == takt::Status::kOk);
    const bord::log::WallClock clock{1000000, at(10, 0)};
    bord::log::TaktBridge bridge{&inbox, &clock};

    bord::log::takt_sink(nullptr, 0U, &bridge);

    const std::vector<SeenLine> seen{drain_lines(inbox)};
    REQUIRE(seen.size() == 1U);
    CHECK(seen[0].level == bord::log::Level::kInfo);
    CHECK(seen[0].text.empty());
}

TEST_CASE(log_takt_sink_takes_the_lines_of_common_logger) {
    bord::log::LineInbox inbox{};
    REQUIRE(inbox.init(8U, 128U) == takt::Status::kOk);
    const bord::log::WallClock clock{1000000, at(10, 0)};
    bord::log::TaktBridge bridge{&inbox, &clock};

    takt::Logger<16U> log{};
    log.warning("disk {} low", 42);
    CHECK(log.drain(&bord::log::takt_sink, &bridge, 10U) == 1U);

    const std::vector<SeenLine> seen{drain_lines(inbox)};
    REQUIRE(seen.size() == 1U);
    CHECK(seen[0].level == bord::log::Level::kWarn);
    CHECK(seen[0].text == std::string{"disk 42 low"});
}

TEST_CASE(log_takt_sink_counts_a_line_the_inbox_drops) {
    bord::log::LineInbox inbox{};
    REQUIRE(inbox.init(1U, 16U) == takt::Status::kOk);
    const bord::log::WallClock clock{1000000, at(10, 0)};
    bord::log::TaktBridge bridge{&inbox, &clock};

    const std::string_view first{"1.000000000 INFO one\n"};
    const std::string_view second{"2.000000000 INFO two\n"};
    bord::log::takt_sink(first.data(), first.size(), &bridge);
    bord::log::takt_sink(second.data(), second.size(), &bridge);

    CHECK(inbox.dropped() == 1U);
    CHECK(inbox.size() == 1U);
    const std::vector<SeenLine> seen{drain_lines(inbox)};
    REQUIRE(seen.size() == 1U);
    CHECK(seen[0].level == bord::log::Level::kInfo);
    CHECK(seen[0].text == std::string{"one"});
}
