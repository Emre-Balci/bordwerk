#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include "bord/log/level.hpp"
#include "bord/log/store.hpp"
#include "test_framework.hpp"

// Tests of bord/log/store.hpp.

namespace {

bord::log::StoreConfig config(const std::size_t history_lines, const std::size_t max_message_bytes) noexcept {
    return bord::log::StoreConfig{history_lines, max_message_bytes};
}

void check_all_summaries_empty(const bord::log::LogStore& store) {
    for (std::size_t index{0U}; index < bord::log::kLevelCount; ++index) {
        const bord::log::LevelSummary& summary{store.summary(bord::log::level_from_index(index))};
        CHECK(summary.count == 0U);
        CHECK(!summary.has_latest);
    }
}

}  // namespace

TEST_CASE(log_store_starts_empty) {
    const bord::log::LogStore store{};
    CHECK(store.size() == 0U);
    CHECK(store.total() == 0U);
    CHECK(store.dropped() == 0U);
    CHECK(store.version() == 0U);
    check_all_summaries_empty(store);
}

TEST_CASE(log_store_init_checks_the_limits) {
    bord::log::LogStore store{};
    CHECK(store.init(config(0U, 1024U)) == takt::Status::kInvalidArgument);
    CHECK(store.init(config(1000001U, 1024U)) == takt::Status::kInvalidArgument);
    CHECK(store.init(config(10U, 15U)) == takt::Status::kInvalidArgument);
    CHECK(store.init(config(10U, 65537U)) == takt::Status::kInvalidArgument);
    CHECK(store.init(config(1U, 16U)) == takt::Status::kOk);
    CHECK(store.init(config(1000000U, 65536U)) == takt::Status::kOk);
}

TEST_CASE(log_store_add_before_init_does_nothing) {
    bord::log::LogStore store{};
    store.add(bord::log::Level::kWarn, 1000, "ignored");
    CHECK(store.size() == 0U);
    CHECK(store.total() == 0U);
    CHECK(store.version() == 0U);
    check_all_summaries_empty(store);
}

TEST_CASE(log_store_version_starts_at_zero_and_advances) {
    bord::log::LogStore store{};
    CHECK(store.version() == 0U);
    REQUIRE(store.init(config(10U, 1024U)) == takt::Status::kOk);
    CHECK(store.version() == 1U);
    store.add(bord::log::Level::kInfo, 1, "a");
    CHECK(store.version() == 2U);
    store.add(bord::log::Level::kInfo, 2, "b");
    CHECK(store.version() == 3U);
}

TEST_CASE(log_store_add_sanitises_and_summarises) {
    bord::log::LogStore store{};
    REQUIRE(store.init(config(10U, 1024U)) == takt::Status::kOk);
    store.add(bord::log::Level::kWarn, 1000, "disk \x1b[31mfull");

    REQUIRE(store.size() == 1U);
    CHECK(store.line(0).level == bord::log::Level::kWarn);
    CHECK(store.line(0).unix_ms == 1000);
    CHECK(store.line(0).text == std::string{"disk full"});

    const bord::log::LevelSummary& warn{store.summary(bord::log::Level::kWarn)};
    CHECK(warn.count == 1U);
    CHECK(warn.has_latest);
    CHECK(warn.latest_unix_ms == 1000);
    CHECK(warn.latest_text == std::string{"disk full"});
    CHECK(store.total() == 1U);

    for (std::size_t index{0U}; index < bord::log::kLevelCount; ++index) {
        const bord::log::Level level{bord::log::level_from_index(index)};
        if (level != bord::log::Level::kWarn) {
            CHECK(store.summary(level).count == 0U);
            CHECK(!store.summary(level).has_latest);
        }
    }
}

TEST_CASE(log_store_latest_is_the_last_added) {
    bord::log::LogStore store{};
    REQUIRE(store.init(config(10U, 1024U)) == takt::Status::kOk);
    store.add(bord::log::Level::kInfo, 5000, "a");
    store.add(bord::log::Level::kInfo, 10, "b");
    const bord::log::LevelSummary& info{store.summary(bord::log::Level::kInfo)};
    CHECK(info.count == 2U);
    CHECK(info.has_latest);
    CHECK(info.latest_text == std::string{"b"});
    CHECK(info.latest_unix_ms == 10);
}

TEST_CASE(log_store_message_is_cut_after_sanitising) {
    bord::log::LogStore store{};
    REQUIRE(store.init(config(10U, 16U)) == takt::Status::kOk);
    store.add(bord::log::Level::kInfo, 0, "abcdefghijklmnopqrstuvwxyz");
    store.add(bord::log::Level::kInfo, 0, std::string(15U, 'a') + "\xC3\xA9");
    store.add(bord::log::Level::kInfo, 0, "a\tb");
    store.add(bord::log::Level::kInfo, 0, std::string(14U, 'a') + "\xC3\xA9");

    REQUIRE(store.size() == 4U);
    CHECK(store.line(0).text == std::string{"abcdefghijklmnop"});
    CHECK(store.line(1).text == std::string(15U, 'a'));
    CHECK(store.line(2).text == std::string{"a b"});
    // A cut never splits the two-byte code point when both of its bytes fit.
    CHECK(store.line(3).text == std::string(14U, 'a') + "\xC3\xA9");
}

TEST_CASE(log_store_history_is_a_ring) {
    bord::log::LogStore store{};
    REQUIRE(store.init(config(3U, 1024U)) == takt::Status::kOk);
    const std::array<std::string_view, 5U> messages{"1", "2", "3", "4", "5"};
    for (const std::string_view message : messages) {
        store.add(bord::log::Level::kFatal, 0, message);
    }
    REQUIRE(store.size() == 3U);
    CHECK(store.line(0).text == std::string{"3"});
    CHECK(store.line(1).text == std::string{"4"});
    CHECK(store.line(2).text == std::string{"5"});
    CHECK(store.total() == 5U);
    CHECK(store.summary(bord::log::Level::kFatal).count == 5U);
    CHECK(store.summary(bord::log::Level::kFatal).latest_text == std::string{"5"});
}

TEST_CASE(log_store_set_dropped_advances_only_on_a_change) {
    bord::log::LogStore store{};
    store.set_dropped(0U);
    CHECK(store.version() == 0U);
    store.set_dropped(7U);
    CHECK(store.version() == 1U);
    store.set_dropped(7U);
    CHECK(store.version() == 1U);
    CHECK(store.dropped() == 7U);
}

TEST_CASE(log_store_clear_keeps_config_and_dropped) {
    bord::log::LogStore store{};
    REQUIRE(store.init(config(10U, 1024U)) == takt::Status::kOk);
    const bord::log::StoreConfig before{store.config()};
    store.add(bord::log::Level::kError, 1, "first");
    store.add(bord::log::Level::kError, 2, "second");
    store.set_dropped(7U);
    const std::uint64_t version{store.version()};

    store.clear();
    CHECK(store.size() == 0U);
    CHECK(store.total() == 0U);
    CHECK(store.dropped() == 7U);
    CHECK(store.config().history_lines == before.history_lines);
    CHECK(store.config().max_message_bytes == before.max_message_bytes);
    CHECK(store.version() == version + 1U);
    check_all_summaries_empty(store);

    store.add(bord::log::Level::kInfo, 0, "x");
    REQUIRE(store.size() == 1U);
    CHECK(store.line(0).text == std::string{"x"});
}

TEST_CASE(log_store_init_again_empties_everything) {
    bord::log::LogStore store{};
    REQUIRE(store.init(config(10U, 1024U)) == takt::Status::kOk);
    store.add(bord::log::Level::kWarn, 1, "a");
    store.set_dropped(3U);
    const std::uint64_t version{store.version()};

    REQUIRE(store.init(config(5U, 32U)) == takt::Status::kOk);
    CHECK(store.version() == version + 1U);
    CHECK(store.size() == 0U);
    CHECK(store.total() == 0U);
    CHECK(store.dropped() == 0U);
    CHECK(store.config().history_lines == 5U);
    CHECK(store.config().max_message_bytes == 32U);
    check_all_summaries_empty(store);
}

TEST_CASE(log_store_failed_init_keeps_the_store) {
    bord::log::LogStore store{};
    REQUIRE(store.init(config(10U, 1024U)) == takt::Status::kOk);
    store.add(bord::log::Level::kWarn, 1, "a");
    store.add(bord::log::Level::kError, 2, "b");
    store.set_dropped(4U);
    const std::uint64_t version{store.version()};

    CHECK(store.init(config(10U, 15U)) == takt::Status::kInvalidArgument);
    CHECK(store.version() == version);
    CHECK(store.size() == 2U);
    CHECK(store.total() == 2U);
    CHECK(store.dropped() == 4U);
    CHECK(store.config().history_lines == 10U);
    CHECK(store.config().max_message_bytes == 1024U);
    CHECK(store.line(0).text == std::string{"a"});
    CHECK(store.line(1).text == std::string{"b"});
    CHECK(store.summary(bord::log::Level::kWarn).count == 1U);
    CHECK(store.summary(bord::log::Level::kError).count == 1U);
    CHECK(store.summary(bord::log::Level::kError).latest_text == std::string{"b"});
}

TEST_CASE(log_store_many_lines_keeps_the_newest) {
    bord::log::LogStore store{};
    REQUIRE(store.init(config(1000U, 1024U)) == takt::Status::kOk);
    for (std::int32_t i{0}; i < 2500; ++i) {
        std::string message{"n"};
        message += std::to_string(i);
        store.add(bord::log::Level::kInfo, static_cast<std::int64_t>(i), message);
    }
    REQUIRE(store.size() == 1000U);
    CHECK(store.line(0).text == std::string{"n1500"});
    CHECK(store.line(999).text == std::string{"n2499"});
    CHECK(store.total() == 2500U);
    CHECK(store.summary(bord::log::Level::kInfo).count == 2500U);
    CHECK(store.summary(bord::log::Level::kInfo).latest_text == std::string{"n2499"});
}

TEST_CASE(log_store_generation_advances_on_init_and_clear_only) {
    bord::log::LogStore store{};
    CHECK(store.generation() == 0U);
    REQUIRE(store.init(config(4U, 64U)) == takt::Status::kOk);
    CHECK(store.generation() == 1U);
    store.add(bord::log::Level::kInfo, 1, std::string_view{"a"});
    store.set_dropped(3U);
    CHECK(store.generation() == 1U);
    store.clear();
    CHECK(store.generation() == 2U);
    CHECK(store.init(config(0U, 64U)) == takt::Status::kInvalidArgument);  // A failed init changes nothing.
    CHECK(store.generation() == 2U);
}

TEST_CASE(log_store_long_message_is_bounded_and_still_fills_the_limit) {
    bord::log::LogStore store{};
    REQUIRE(store.init(config(10U, 16U)) == takt::Status::kOk);
    // Escape sequences removed by sanitize() do not count: the text after them still fills the 16 bytes.
    std::string escapes{};
    for (std::size_t i{0U}; i < 1000U; ++i) {
        escapes.append("\x1b[0m");
    }
    store.add(bord::log::Level::kInfo, 0, escapes + std::string(1000U, 'a'));
    // A large message of wide characters: cut at a whole code point (5 x 3 bytes).
    std::string wide{};
    for (std::size_t i{0U}; i < 100000U; ++i) {
        wide.append("\xe6\x97\xa5");
    }
    store.add(bord::log::Level::kInfo, 0, wide);
    // Expanding characters (C1 controls, 2 bytes each, become one '?').
    std::string c1{};
    for (std::size_t i{0U}; i < 100U; ++i) {
        c1.append("\xc2\x85");
    }
    store.add(bord::log::Level::kInfo, 0, c1);
    REQUIRE(store.size() == 3U);
    CHECK(store.line(0U).text == std::string(16U, 'a'));
    CHECK(store.line(1U).text.size() == 15U);
    CHECK(store.line(1U).text.capacity() < 1024U);
    CHECK(store.line(2U).text == std::string(16U, '?'));
    CHECK(store.summary(bord::log::Level::kInfo).latest_text == std::string(16U, '?'));
}

TEST_CASE(log_store_stores_a_level_past_fatal_as_fatal) {
    bord::log::LogStore store{};
    REQUIRE(store.init(config(10U, 100U)) == takt::Status::kOk);
    store.add(static_cast<bord::log::Level>(7U), 5, "odd");
    store.add(static_cast<bord::log::Level>(255U), 6, "odder");
    REQUIRE(store.size() == 2U);
    CHECK(store.line(0U).level == bord::log::Level::kFatal);
    CHECK(store.line(1U).level == bord::log::Level::kFatal);
    CHECK(store.summary(bord::log::Level::kFatal).count == 2U);
}
