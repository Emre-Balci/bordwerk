#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <mutex>
#include <thread>
#include <vector>

#include "bord/app/workers.hpp"
#include "test_framework.hpp"

// Tests of bord/app/workers.hpp.

using bord::app::Workers;

namespace {

template <typename Condition>
bool wait_until(const Condition& condition) {
    bool done{condition()};
    for (std::size_t i{0U}; (!done) && (i < 5000U); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds{1});
        done = condition();
    }
    return done;
}

}  // namespace

TEST_CASE(workers_run_jobs_on_other_threads) {
    Workers workers{2U};
    std::atomic<bool> other{false};
    std::atomic<bool> done{false};
    const std::thread::id main_id{std::this_thread::get_id()};
    CHECK(workers.submit([&]() {
              other = (std::this_thread::get_id() != main_id);
              done = true;
          }) == takt::Status::kOk);
    CHECK(wait_until([&]() { return done.load(); }));
    CHECK(other.load());
    CHECK(wait_until([&]() { return workers.busy() == 0U; }));
}

TEST_CASE(workers_post_and_drain_run_in_order) {
    Workers workers{1U};
    std::vector<int> order{};
    workers.post([&]() { order.push_back(1); });
    workers.post([&]() { order.push_back(2); });
    workers.post([&]() { order.push_back(3); });
    CHECK(order.empty());
    CHECK(workers.drain() == 3U);
    CHECK(order == (std::vector<int>{1, 2, 3}));
    CHECK(workers.drain() == 0U);
}

TEST_CASE(workers_drain_max_leaves_the_rest_in_order) {
    Workers workers{1U};
    std::vector<int> order{};
    workers.post([&]() { order.push_back(1); });
    workers.post([&]() { order.push_back(2); });
    workers.post([&]() { order.push_back(3); });
    CHECK(workers.drain(2U) == 2U);
    CHECK(order == (std::vector<int>{1, 2}));
    workers.post([&]() { order.push_back(4); });
    CHECK(workers.drain() == 2U);
    CHECK(order == (std::vector<int>{1, 2, 3, 4}));
}

TEST_CASE(workers_post_calls_wake) {
    Workers workers{1U};
    std::atomic<int> woken{0};
    workers.set_wake([&]() { ++woken; });
    workers.post([]() {});
    workers.post([]() {});
    CHECK(woken.load() == 2);
    CHECK(workers.drain() == 2U);
}

TEST_CASE(workers_posted_from_a_job_reach_the_ui_thread) {
    Workers workers{2U};
    std::atomic<int> ran{0};
    CHECK(workers.submit([&]() { workers.post([&]() { ++ran; }); }) == takt::Status::kOk);
    CHECK(wait_until([&]() {
        static_cast<void>(workers.drain());
        return ran.load() == 1;
    }));
}

TEST_CASE(workers_queue_limit) {
    Workers workers{1U};
    std::mutex mutex{};
    std::condition_variable started_cv{};
    bool started{false};
    std::atomic<bool> release{false};
    CHECK(workers.submit([&]() {
              {
                  const std::scoped_lock<std::mutex> lock{mutex};
                  started = true;
              }
              started_cv.notify_all();
              static_cast<void>(wait_until([&]() { return release.load(); }));
          }) == takt::Status::kOk);
    {
        std::unique_lock<std::mutex> lock{mutex};
        CHECK(started_cv.wait_for(lock, std::chrono::seconds{5}, [&]() { return started; }));
    }
    for (std::size_t i{0U}; i < 1024U; ++i) {
        CHECK(workers.submit([]() {}) == takt::Status::kOk);
    }
    CHECK(workers.busy() == 1025U);
    CHECK(workers.submit([]() {}) == takt::Status::kResourceLimit);
    release = true;
    CHECK(wait_until([&]() { return workers.busy() == 0U; }));
}

// Commands that run for hours, however many, leave a worker for what the user waits for, and one for the metrics.
TEST_CASE(workers_long_jobs_leave_room_for_others) {
    for (const std::size_t threads : {std::size_t{2U}, std::size_t{3U}, std::size_t{5U}}) {
        Workers workers{threads};
        std::atomic<bool> release{false};
        std::atomic<std::size_t> runs{0U};
        std::atomic<bool> metric{false};
        std::atomic<bool> quick{false};
        for (int i{0}; i < 8; ++i) {
            CHECK(workers.submit([&]() {
                      ++runs;
                      static_cast<void>(wait_until([&]() { return release.load(); }));
                  }, bord::app::Lane::kRun) == takt::Status::kOk);
        }
        const std::size_t limit{(threads >= 4U) ? (threads - 2U) : (threads - 1U)};
        CHECK(wait_until([&]() { return runs.load() == limit; }));
        CHECK(workers.submit([&]() { metric = true; }, bord::app::Lane::kMetric) == takt::Status::kOk);
        CHECK(workers.submit([&]() { quick = true; }) == takt::Status::kOk);
        CHECK(wait_until([&]() { return quick.load(); }));
        if (threads >= 4U) {
            CHECK(wait_until([&]() { return metric.load(); }));
        }
        CHECK(runs.load() == limit);
        release = true;
        CHECK(wait_until([&]() { return workers.busy() == 0U; }));
        CHECK(runs.load() == 8U);
        CHECK(metric.load());
    }
}

// Two metrics that take long do not keep the others from being read.
TEST_CASE(workers_slow_metrics_leave_room_for_one_more) {
    std::atomic<bool> release{false};
    std::atomic<int> slow_ended{0};
    std::atomic<int> ended_before{-1};
    Workers workers{5U};  // goes first, for its threads use the others
    for (int i{0}; i < 2; ++i) {
        CHECK(workers.submit([&]() {
                  static_cast<void>(wait_until([&]() { return release.load(); }));
                  ++slow_ended;
              }, bord::app::Lane::kMetric) == takt::Status::kOk);
    }
    CHECK(workers.submit([&]() { ended_before = slow_ended.load(); }, bord::app::Lane::kMetric) == takt::Status::kOk);
    CHECK(wait_until([&]() { return ended_before.load() >= 0; }));
    CHECK(ended_before.load() == 0);
    release = true;
}

// At the end, what waits does not begin any more, while the running jobs go on.
TEST_CASE(workers_close_drops_what_waits) {
    std::atomic<bool> release{false};
    std::atomic<bool> running{false};
    std::atomic<bool> ended{false};
    std::atomic<bool> begun{false};
    Workers workers{1U};
    CHECK(workers.submit([&]() {
              running = true;
              static_cast<void>(wait_until([&]() { return release.load(); }));
              ended = true;
          }) == takt::Status::kOk);
    CHECK(wait_until([&]() { return running.load(); }));
    CHECK(workers.submit([&]() { begun = true; }) == takt::Status::kOk);
    CHECK(workers.busy() == 2U);
    workers.close();
    CHECK(workers.busy() == 1U);
    CHECK(workers.submit([]() {}) == takt::Status::kNotRunning);
    release = true;
    CHECK(wait_until([&]() { return ended.load(); }));
    workers.shutdown();
    CHECK(!begun.load());
}

TEST_CASE(workers_a_single_thread_takes_all_jobs_in_turn) {
    Workers workers{1U};
    std::mutex mutex{};
    std::vector<int> order{};
    for (int i{0}; i < 6; ++i) {
        const auto lane{static_cast<bord::app::Lane>(i % 3)};
        CHECK(workers.submit([&mutex, &order, i]() {
                  const std::scoped_lock<std::mutex> lock{mutex};
                  order.push_back(i);
              }, lane) == takt::Status::kOk);
    }
    CHECK(wait_until([&]() { return workers.busy() == 0U; }));
    CHECK(order == (std::vector<int>{0, 1, 2, 3, 4, 5}));
}

TEST_CASE(workers_submit_after_shutdown) {
    Workers workers{2U};
    workers.shutdown();
    CHECK(workers.submit([]() {}) == takt::Status::kNotRunning);
    workers.shutdown();
}

TEST_CASE(workers_destructor_waits_for_a_polling_job_without_hanging) {
    std::atomic<bool> stop{false};
    std::atomic<bool> running{false};
    std::atomic<bool> finished{false};
    {
        Workers workers{1U};
        CHECK(workers.submit([&]() {
                  running = true;
                  static_cast<void>(wait_until([&]() { return stop.load(); }));
                  finished = true;
              }) == takt::Status::kOk);
        CHECK(workers.submit([&]() { running = false; }) == takt::Status::kOk);  // queued: dropped
        CHECK(wait_until([&]() { return running.load(); }));
        std::thread canceller{[&]() {
            std::this_thread::sleep_for(std::chrono::milliseconds{20});
            stop = true;
        }};
        workers.shutdown();
        canceller.join();
    }
    CHECK(finished.load());
}
