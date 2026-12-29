#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>

#include "bord/log/inbox.hpp"
#include "bord/log/level.hpp"
#include "bord/log/logger.hpp"
#include "bord/log/source.hpp"
#include "bord/log/store.hpp"
#include "bord/log/wall_clock.hpp"
#include "takt/containers/span.hpp"
#include "takt/time/clock.hpp"
#include "test_framework.hpp"

// Tests of bord/log/source.hpp.

namespace {

takt::TimePoint at_ms(const std::int64_t milliseconds) noexcept {
    return takt::TimePoint{std::chrono::milliseconds{milliseconds}};
}

/// Unix time 1000000 ms at monotonic time 0.
bord::log::WallClock make_clock() noexcept {
    return bord::log::WallClock{1000000, at_ms(0)};
}

void init_store(bord::log::LogStore& store, const std::size_t history) {
    REQUIRE(store.init(bord::log::StoreConfig{history, 128U}) == takt::Status::kOk);
}

}  // namespace

TEST_CASE(log_source_drains_a_logger_with_mapped_times) {
    bord::log::Logger<16U> logger{};
    logger.log_at(at_ms(5), bord::log::Level::kWarn, "n {}", 1);
    logger.log_at(at_ms(9), bord::log::Level::kError, "bad {}", "x");
    const std::array<bord::log::LogSource, 1U> sources{bord::log::log_source(logger)};
    bord::log::LogStore store{};
    init_store(store, 10U);

    CHECK(bord::log::drain_sources(takt::Span<const bord::log::LogSource>{sources.data(), sources.size()}, store,
                                   make_clock(), 100U) == 2U);
    REQUIRE(store.size() == 2U);
    CHECK(store.line(0U).level == bord::log::Level::kWarn);
    CHECK(store.line(0U).unix_ms == 1000005);
    CHECK(store.line(0U).text == std::string{"n 1"});
    CHECK(store.line(1U).unix_ms == 1000009);
    CHECK(store.line(1U).text == std::string{"bad x"});
    CHECK(store.dropped() == 0U);
}

TEST_CASE(log_source_drains_a_line_inbox_with_its_own_times) {
    bord::log::LineInbox inbox{};
    REQUIRE(inbox.init(8U, 64U) == takt::Status::kOk);
    CHECK(inbox.push(bord::log::Level::kInfo, 42, "first"));
    CHECK(inbox.push(bord::log::Level::kError, 43, "second\x1b[0m"));
    const std::array<bord::log::LogSource, 1U> sources{bord::log::log_source(inbox)};
    bord::log::LogStore store{};
    init_store(store, 10U);

    CHECK(bord::log::drain_sources(takt::Span<const bord::log::LogSource>{sources.data(), sources.size()}, store,
                                   make_clock(), 100U) == 2U);
    REQUIRE(store.size() == 2U);
    CHECK(store.line(0U).unix_ms == 42);  // Not mapped through the clock.
    CHECK(store.line(0U).text == std::string{"first"});
    CHECK(store.line(1U).level == bord::log::Level::kError);
    CHECK(store.line(1U).text == std::string{"second"});  // Sanitised by the store.
    CHECK(inbox.size() == 0U);
}

TEST_CASE(log_source_max_per_source_limits_each_source) {
    bord::log::Logger<16U> logger{};
    bord::log::LineInbox inbox{};
    REQUIRE(inbox.init(8U, 32U) == takt::Status::kOk);
    for (std::int32_t i{0}; i < 5; ++i) {
        logger.log_at(at_ms(i), bord::log::Level::kInfo, "l {}", i);
        CHECK(inbox.push(bord::log::Level::kInfo, i, "i"));
    }
    const std::array<bord::log::LogSource, 2U> sources{bord::log::log_source(logger), bord::log::log_source(inbox)};
    const takt::Span<const bord::log::LogSource> span{sources.data(), sources.size()};
    bord::log::LogStore store{};
    init_store(store, 100U);
    const bord::log::WallClock clock{make_clock()};

    CHECK(bord::log::drain_sources(span, store, clock, 3U) == 6U);
    CHECK(store.size() == 6U);
    CHECK(bord::log::drain_sources(span, store, clock, 3U) == 4U);
    CHECK(store.size() == 10U);
    CHECK(bord::log::drain_sources(span, store, clock, 3U) == 0U);
}

TEST_CASE(log_source_dropped_is_the_sum_of_the_sources_and_the_extra) {
    bord::log::Logger<16U> logger{};
    for (std::int32_t i{0}; i < 20; ++i) {  // Room for fewer than 16: the rest is dropped.
        logger.log_at(at_ms(i), bord::log::Level::kInfo, "n {}", i);
    }
    const std::uint64_t logger_dropped{logger.dropped()};
    CHECK(logger_dropped > 0U);
    bord::log::LineInbox inbox{};
    REQUIRE(inbox.init(2U, 16U) == takt::Status::kOk);
    CHECK(inbox.push(bord::log::Level::kInfo, 1, "a"));
    CHECK(inbox.push(bord::log::Level::kInfo, 2, "b"));
    CHECK(!inbox.push(bord::log::Level::kInfo, 3, "c"));
    CHECK(!inbox.push(bord::log::Level::kInfo, 4, "d"));
    REQUIRE(inbox.dropped() == 2U);

    const std::array<bord::log::LogSource, 2U> sources{bord::log::log_source(logger), bord::log::log_source(inbox)};
    const takt::Span<const bord::log::LogSource> span{sources.data(), sources.size()};
    bord::log::LogStore store{};
    init_store(store, 100U);
    const std::size_t drained{bord::log::drain_sources(span, store, make_clock(), 100U, 10U)};
    CHECK(drained == store.size());
    CHECK(store.dropped() == (logger_dropped + 2U + 10U));

    // Without an extra count: just the sources'.
    static_cast<void>(bord::log::drain_sources(span, store, make_clock(), 100U));
    CHECK(store.dropped() == (logger_dropped + 2U));
}

TEST_CASE(log_source_dropped_saturates) {
    bord::log::LineInbox inbox{};
    REQUIRE(inbox.init(1U, 16U) == takt::Status::kOk);
    CHECK(inbox.push(bord::log::Level::kInfo, 1, "a"));
    CHECK(!inbox.push(bord::log::Level::kInfo, 2, "b"));
    const std::array<bord::log::LogSource, 1U> sources{bord::log::log_source(inbox)};
    bord::log::LogStore store{};
    init_store(store, 10U);
    static_cast<void>(bord::log::drain_sources(takt::Span<const bord::log::LogSource>{sources.data(), sources.size()},
                                               store, make_clock(), 10U, UINT64_MAX));
    CHECK(store.dropped() == UINT64_MAX);
}

TEST_CASE(log_source_skips_sources_without_functions_and_handles_none) {
    bord::log::LogStore store{};
    init_store(store, 10U);
    const std::array<bord::log::LogSource, 1U> sources{bord::log::LogSource{}};
    const bord::log::WallClock clock{make_clock()};
    CHECK(bord::log::drain_sources(takt::Span<const bord::log::LogSource>{sources.data(), sources.size()}, store, clock,
                                   10U) == 0U);
    CHECK(bord::log::drain_sources(takt::Span<const bord::log::LogSource>{}, store, clock, 10U, 3U) == 0U);
    CHECK(store.dropped() == 3U);
}
