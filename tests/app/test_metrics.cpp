#include <chrono>
#include <cmath>
#include <cstddef>
#include <limits>
#include <vector>

#include "bord/app/metrics.hpp"
#include "takt/numeric/float.hpp"
#include "test_framework.hpp"

// Tests of bord/app/metrics.hpp.

using namespace bord::app;
using bord::host::MetricKind;
using bord::host::MetricSample;
using bord::host::MetricSpec;
using bord::host::Registry;

namespace {

constexpr double kNaN{std::numeric_limits<double>::quiet_NaN()};

MetricSpec spec(const char* const name, const MetricKind kind = MetricKind::kValue,
                const std::uint32_t period_ms = 1000U) {
    MetricSpec result{};
    result.name = name;
    result.kind = kind;
    result.period_ms = period_ms;
    result.sample = [](MetricSample&) noexcept { return takt::Status::kOk; };
    return result;
}

takt::TimePoint at(const std::int64_t ms) {
    return takt::TimePoint{std::chrono::milliseconds{ms}};
}

MetricSample sample(const double value) {
    MetricSample result{};
    result.value = value;
    return result;
}

}  // namespace

TEST_CASE(metrics_level_without_thresholds_is_normal) {
    const MetricSpec s{spec("m")};
    CHECK(level_of(s, 1.0e9) == Level::kNormal);
    CHECK(level_of(s, -1.0e9) == Level::kNormal);
}

TEST_CASE(metrics_level_with_thresholds) {
    MetricSpec s{spec("m")};
    s.warn_at = 70.0;
    s.bad_at = 90.0;
    CHECK(level_of(s, 69.9) == Level::kNormal);
    CHECK(level_of(s, 70.0) == Level::kWarn);
    CHECK(level_of(s, 89.0) == Level::kWarn);
    CHECK(level_of(s, 90.0) == Level::kBad);
    s.bad_at = kNaN;
    CHECK(level_of(s, 95.0) == Level::kWarn);
    s.warn_at = kNaN;
    CHECK(level_of(s, 95.0) == Level::kNormal);
}

TEST_CASE(metrics_level_lower_is_worse) {
    MetricSpec s{spec("m")};
    s.lower_is_worse = true;
    s.warn_at = 20.0;
    s.bad_at = 5.0;
    CHECK(level_of(s, 21.0) == Level::kNormal);
    CHECK(level_of(s, 20.0) == Level::kWarn);
    CHECK(level_of(s, 6.0) == Level::kWarn);
    CHECK(level_of(s, 5.0) == Level::kBad);
    CHECK(level_of(s, 0.0) == Level::kBad);
}

TEST_CASE(metrics_due_and_in_flight) {
    Registry registry{"app", ""};
    CHECK(registry.add_metric(spec("a", MetricKind::kValue, 1000U)) == takt::Status::kOk);
    CHECK(registry.add_metric(spec("b", MetricKind::kValue, 5000U)) == takt::Status::kOk);
    MetricStore store{registry};
    CHECK(store.states().size() == 2U);
    CHECK(store.states()[0].status == takt::Status::kNotRunning);
    CHECK(store.states()[0].level == Level::kUnknown);

    std::vector<std::size_t> due{};
    store.take_due(at(1), due);
    CHECK(due == (std::vector<std::size_t>{0U, 1U}));
    CHECK(store.states()[0].in_flight);
    store.take_due(at(2), due);
    CHECK(due.empty());

    store.record(0U, takt::Status::kOk, sample(1.0), at(100));
    CHECK(!store.states()[0].in_flight);
    CHECK(store.states()[0].next_due == at(1100));
    store.take_due(at(1099), due);
    CHECK(due.empty());
    store.take_due(at(1100), due);
    CHECK(due == (std::vector<std::size_t>{0U}));
    store.record(1U, takt::Status::kOk, sample(1.0), at(200));
    CHECK(store.states()[1].next_due == at(5200));
}

TEST_CASE(metrics_history_is_capped_and_drops_the_oldest) {
    Registry registry{"app", ""};
    CHECK(registry.add_metric(spec("a")) == takt::Status::kOk);
    MetricStore store{registry};
    for (std::size_t i{0U}; i < MetricState::kHistory + 5U; ++i) {
        store.record(0U, takt::Status::kOk, sample(static_cast<double>(i)), at(static_cast<std::int64_t>(i) * 1000));
    }
    const std::vector<float>& history{store.states()[0].history};
    CHECK(history.size() == MetricState::kHistory);
    CHECK(takt::approx_equal(history.front(), 5.0F, 1e-6F, 1e-6F));
    CHECK(takt::approx_equal(history.back(), static_cast<float>(MetricState::kHistory + 4U), 1e-6F, 1e-6F));
}

TEST_CASE(metrics_counter_rate) {
    Registry registry{"app", ""};
    CHECK(registry.add_metric(spec("c", MetricKind::kCounter)) == takt::Status::kOk);
    MetricStore store{registry};
    store.record(0U, takt::Status::kOk, sample(100.0), at(1000));
    CHECK(takt::approx_equal(store.states()[0].rate, 0.0, 1e-9, 1e-9));
    store.record(0U, takt::Status::kOk, sample(160.0), at(3000));
    CHECK(takt::approx_equal(store.states()[0].rate, 30.0, 1e-9, 1e-9));
    store.record(0U, takt::Status::kOk, sample(160.0), at(4000));
    CHECK(takt::approx_equal(store.states()[0].rate, 0.0, 1e-9, 1e-9));
}

TEST_CASE(metrics_levels_are_recorded) {
    Registry registry{"app", ""};
    MetricSpec gauge{spec("g", MetricKind::kGauge)};
    gauge.warn_at = 50.0;
    gauge.bad_at = 80.0;
    CHECK(registry.add_metric(gauge) == takt::Status::kOk);
    CHECK(registry.add_metric(spec("t", MetricKind::kText)) == takt::Status::kOk);
    MetricStore store{registry};
    store.record(0U, takt::Status::kOk, sample(60.0), at(0));
    CHECK(store.states()[0].level == Level::kWarn);
    store.record(0U, takt::Status::kOk, sample(90.0), at(1000));
    CHECK(store.states()[0].level == Level::kBad);
    MetricSample text{};
    text.text = "v1";
    store.record(1U, takt::Status::kOk, text, at(0));
    CHECK(store.states()[1].last.text == "v1");
    CHECK(store.states()[1].history.empty());
    CHECK(store.states()[1].level == Level::kNormal);
}

// A service that is down is reported as kNotRunning, which a metric without a sample has too.
TEST_CASE(metrics_tell_a_sample_that_says_not_running_from_none) {
    Registry registry{"app", ""};
    CHECK(registry.add_metric(spec("a")) == takt::Status::kOk);
    MetricStore store{registry};
    CHECK(!store.states()[0].sampled);
    CHECK(store.states()[0].status == takt::Status::kNotRunning);
    store.record(0U, takt::Status::kNotRunning, sample(0.0), at(0));
    CHECK(store.states()[0].sampled);
    CHECK(store.states()[0].status == takt::Status::kNotRunning);
}

TEST_CASE(metrics_error_gives_unknown_and_keeps_history) {
    Registry registry{"app", ""};
    CHECK(registry.add_metric(spec("a")) == takt::Status::kOk);
    MetricStore store{registry};
    store.record(0U, takt::Status::kOk, sample(1.0), at(0));
    store.record(0U, takt::Status::kTimeout, sample(9.0), at(1000));
    const MetricState& state{store.states()[0]};
    CHECK(state.status == takt::Status::kTimeout);
    CHECK(state.level == Level::kUnknown);
    CHECK(state.history.size() == 1U);
    CHECK(takt::approx_equal(state.last.value, 1.0, 1e-9, 1e-9));
    CHECK(state.next_due == at(2000));
    CHECK(!state.in_flight);
}
