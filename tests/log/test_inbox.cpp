#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "bord/log/level.hpp"
#include "bord/log/inbox.hpp"
#include "test_framework.hpp"

// Tests of bord/log/inbox.hpp.

namespace {

struct SeenLine final {
    bord::log::Level level{bord::log::Level::kInfo};
    std::int64_t unix_ms{0};
    std::string text{};
};

void collect(const bord::log::InboxLine& line, void* const context) noexcept {
    auto& seen{*static_cast<std::vector<SeenLine>*>(context)};
    seen.push_back(SeenLine{line.level, line.unix_ms, std::string{line.text}});
}

void push_first_line(const bord::log::InboxLine& line, void* const context) noexcept {
    auto& inbox{*static_cast<bord::log::LineInbox*>(context)};
    inbox.push(bord::log::Level::kWarn, line.unix_ms, std::string_view{"from the sink"});
}

}  // namespace

TEST_CASE(log_inbox_drops_before_init) {
    bord::log::LineInbox inbox{};
    CHECK(!inbox.push(bord::log::Level::kInfo, 0, std::string_view{"x"}));
    CHECK(inbox.dropped() == 1U);
    CHECK(inbox.size() == 0U);
}

TEST_CASE(log_inbox_init_checks_the_limits) {
    bord::log::LineInbox inbox{};
    CHECK(inbox.init(0U, 10U) == takt::Status::kInvalidArgument);
    CHECK(inbox.init(65537U, 10U) == takt::Status::kInvalidArgument);
    CHECK(inbox.init(10U, 0U) == takt::Status::kInvalidArgument);
    CHECK(inbox.init(10U, 65537U) == takt::Status::kInvalidArgument);
    CHECK(inbox.init(1U, 1U) == takt::Status::kOk);
}

TEST_CASE(log_inbox_init_checks_the_total_bytes) {
    // The largest inbox that fits the cap: 8192 lines of 8192 bytes.
    static_assert((std::size_t{8192U} * std::size_t{8192U}) == bord::log::kMaxInboxTotalBytes, "cap is 8192 x 8192");
    bord::log::LineInbox inbox{};
    // Each limit alone is fine, their product is not: refused before anything is reserved.
    CHECK(inbox.init(bord::log::kMaxInboxLines, bord::log::kMaxInboxLineBytes) == takt::Status::kResourceLimit);
    CHECK(inbox.init(8193U, 8192U) == takt::Status::kResourceLimit);
    CHECK(inbox.init(8192U, 8193U) == takt::Status::kResourceLimit);
    CHECK(inbox.init(1025U, 65536U) == takt::Status::kResourceLimit);
    CHECK(!inbox.push(bord::log::Level::kInfo, 0, "x"));  // Unusable after the refusal.
    CHECK(inbox.dropped() == 1U);
    // A bad argument is still kInvalidArgument, even when the product is too large too.
    CHECK(inbox.init(65537U, 65536U) == takt::Status::kInvalidArgument);
    CHECK(inbox.init(1U, bord::log::kMaxInboxLineBytes) == takt::Status::kOk);
    CHECK(inbox.init(bord::log::kMaxInboxLines, 1U) == takt::Status::kOk);
    CHECK(inbox.push(bord::log::Level::kInfo, 0, "x"));
}

TEST_CASE(log_inbox_failed_init_makes_it_unusable) {
    bord::log::LineInbox inbox{};
    REQUIRE(inbox.init(4U, 16U) == takt::Status::kOk);
    CHECK(inbox.push(bord::log::Level::kInfo, 1, std::string_view{"a"}));
    CHECK(inbox.init(0U, 16U) == takt::Status::kInvalidArgument);
    CHECK(inbox.size() == 0U);
    CHECK(!inbox.push(bord::log::Level::kInfo, 2, std::string_view{"b"}));
    CHECK(inbox.dropped() == 1U);
}

TEST_CASE(log_inbox_drain_keeps_order) {
    bord::log::LineInbox inbox{};
    REQUIRE(inbox.init(4U, 16U) == takt::Status::kOk);
    CHECK(inbox.push(bord::log::Level::kInfo, 1, std::string_view{"a"}));
    CHECK(inbox.push(bord::log::Level::kWarn, 2, std::string_view{"b"}));
    CHECK(inbox.push(bord::log::Level::kError, 3, std::string_view{"c"}));

    std::vector<SeenLine> seen{};
    CHECK(inbox.drain(&collect, &seen, 10U) == 3U);
    REQUIRE(seen.size() == 3U);
    CHECK(seen[0].level == bord::log::Level::kInfo);
    CHECK(seen[0].unix_ms == 1);
    CHECK(seen[0].text == std::string{"a"});
    CHECK(seen[1].level == bord::log::Level::kWarn);
    CHECK(seen[1].unix_ms == 2);
    CHECK(seen[1].text == std::string{"b"});
    CHECK(seen[2].level == bord::log::Level::kError);
    CHECK(seen[2].unix_ms == 3);
    CHECK(seen[2].text == std::string{"c"});
    CHECK(inbox.size() == 0U);
}

TEST_CASE(log_inbox_full_drops_and_reuses_the_ring) {
    bord::log::LineInbox inbox{};
    REQUIRE(inbox.init(2U, 16U) == takt::Status::kOk);
    CHECK(inbox.push(bord::log::Level::kInfo, 1, std::string_view{"a"}));
    CHECK(inbox.push(bord::log::Level::kInfo, 2, std::string_view{"b"}));
    CHECK(!inbox.push(bord::log::Level::kInfo, 3, std::string_view{"c"}));
    CHECK(inbox.dropped() == 1U);
    CHECK(inbox.size() == 2U);

    std::vector<SeenLine> seen{};
    CHECK(inbox.drain(&collect, &seen, 1U) == 1U);
    REQUIRE(seen.size() == 1U);
    CHECK(seen[0].text == std::string{"a"});

    CHECK(inbox.push(bord::log::Level::kInfo, 4, std::string_view{"d"}));
    seen.clear();
    CHECK(inbox.drain(&collect, &seen, 10U) == 2U);
    REQUIRE(seen.size() == 2U);
    CHECK(seen[0].text == std::string{"b"});
    CHECK(seen[1].text == std::string{"d"});
}

TEST_CASE(log_inbox_push_cuts_at_a_code_point_boundary) {
    bord::log::LineInbox inbox{};
    REQUIRE(inbox.init(4U, 4U) == takt::Status::kOk);
    CHECK(inbox.push(bord::log::Level::kInfo, 1, std::string_view{"abcdef"}));
    CHECK(inbox.push(bord::log::Level::kInfo, 2, std::string_view{"ab\xc3\xa9"}));
    CHECK(inbox.push(bord::log::Level::kInfo, 3, std::string_view{"abc\xc3\xa9"}));

    std::vector<SeenLine> seen{};
    CHECK(inbox.drain(&collect, &seen, 10U) == 3U);
    REQUIRE(seen.size() == 3U);
    CHECK(seen[0].text == std::string{"abcd"});
    CHECK(seen[1].text == std::string{"ab\xc3\xa9"});
    CHECK(seen[2].text == std::string{"abc"});
}

TEST_CASE(log_inbox_keeps_a_trailing_newline) {
    bord::log::LineInbox inbox{};
    REQUIRE(inbox.init(4U, 4U) == takt::Status::kOk);
    CHECK(inbox.push(bord::log::Level::kInfo, 1, std::string_view{"x\n"}));

    std::vector<SeenLine> seen{};
    CHECK(inbox.drain(&collect, &seen, 10U) == 1U);
    REQUIRE(seen.size() == 1U);
    CHECK(seen[0].text == std::string{"x\n"});
}

TEST_CASE(log_inbox_drain_with_zero_lines_removes_nothing) {
    bord::log::LineInbox inbox{};
    REQUIRE(inbox.init(4U, 16U) == takt::Status::kOk);
    CHECK(inbox.push(bord::log::Level::kInfo, 1, std::string_view{"a"}));

    std::vector<SeenLine> seen{};
    CHECK(inbox.drain(&collect, &seen, 0U) == 0U);
    CHECK(seen.empty());
    CHECK(inbox.size() == 1U);
    CHECK(inbox.drain(&collect, &seen, 10U) == 1U);
    CHECK(seen.size() == 1U);
}

TEST_CASE(log_inbox_sink_may_push_without_the_lock) {
    bord::log::LineInbox inbox{};
    REQUIRE(inbox.init(4U, 16U) == takt::Status::kOk);
    CHECK(inbox.push(bord::log::Level::kInfo, 1, std::string_view{"a"}));

    CHECK(inbox.drain(&push_first_line, &inbox, 1U) == 1U);
    CHECK(inbox.size() == 1U);

    std::vector<SeenLine> seen{};
    CHECK(inbox.drain(&collect, &seen, 10U) == 1U);
    REQUIRE(seen.size() == 1U);
    CHECK(seen[0].level == bord::log::Level::kWarn);
    CHECK(seen[0].text == std::string{"from the sink"});
}

TEST_CASE(log_inbox_init_again_empties_it) {
    bord::log::LineInbox inbox{};
    REQUIRE(inbox.init(4U, 16U) == takt::Status::kOk);
    CHECK(inbox.push(bord::log::Level::kInfo, 1, std::string_view{"a"}));
    CHECK(inbox.push(bord::log::Level::kInfo, 2, std::string_view{"b"}));
    CHECK(inbox.size() == 2U);

    REQUIRE(inbox.init(2U, 8U) == takt::Status::kOk);
    CHECK(inbox.size() == 0U);
    std::vector<SeenLine> seen{};
    CHECK(inbox.drain(&collect, &seen, 10U) == 0U);
    CHECK(inbox.push(bord::log::Level::kError, 3, std::string_view{"c"}));
    CHECK(inbox.drain(&collect, &seen, 10U) == 1U);
    REQUIRE(seen.size() == 1U);
    CHECK(seen[0].text == std::string{"c"});
}

// Several producers and a consumer at once (run under tsan). Each producer has its own level and stamps its
// lines with increasing times, so the consumer can check that each producer's lines keep their order.
TEST_CASE(log_inbox_several_producers) {
    constexpr std::size_t kProducers{4U};
    constexpr std::int64_t kPerProducer{1000};
    constexpr std::uint64_t kTotal{static_cast<std::uint64_t>(kProducers) *
                                   static_cast<std::uint64_t>(kPerProducer)};
    bord::log::LineInbox inbox{};
    REQUIRE(inbox.init(8192U, 32U) == takt::Status::kOk);

    std::atomic<std::size_t> finished{0U};
    std::vector<std::thread> producers{};
    for (std::size_t p{0U}; p < kProducers; ++p) {
        producers.emplace_back([p, &inbox, &finished]() noexcept {
            for (std::int64_t n{1}; n <= kPerProducer; ++n) {
                static_cast<void>(inbox.push(bord::log::level_from_index(p), n, std::string_view{"line"}));
            }
            finished.fetch_add(1U);
        });
    }

    std::array<std::int64_t, kProducers> last{};
    std::uint64_t received{0U};
    bool ordered{true};
    constexpr std::size_t kMaxRounds{100000000U};  // A bound only: the loop ends when the producers are done.
    bool done{false};
    for (std::size_t round{0U}; (round < kMaxRounds) && !done; ++round) {
        const bool all_finished{finished.load() == kProducers};
        std::vector<SeenLine> seen{};
        static_cast<void>(inbox.drain(&collect, &seen, 256U));
        for (const SeenLine& entry : seen) {
            const std::size_t p{bord::log::level_index(entry.level)};
            ordered = ordered && (p < kProducers) && (entry.unix_ms > last[p]);
            if (p < kProducers) {
                last[p] = entry.unix_ms;
            }
        }
        received += seen.size();
        if (seen.empty()) {
            std::this_thread::yield();
        }
        done = all_finished && seen.empty();
    }
    REQUIRE(done);
    for (std::thread& producer : producers) {
        producer.join();
    }
    CHECK(ordered);
    CHECK(received + inbox.dropped() == kTotal);
    CHECK(received > 0U);
}

