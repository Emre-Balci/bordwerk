#include "bord/app/metrics.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace bord::app {

namespace {

bool is_number_kind(const host::MetricKind kind) noexcept {
    return kind != host::MetricKind::kText;
}

bool reached(const double value, const double threshold, const bool lower_is_worse) noexcept {
    bool result{false};
    if (!std::isnan(threshold)) {
        result = lower_is_worse ? (value <= threshold) : (value >= threshold);
    }
    return result;
}

constexpr std::uint32_t kMinPeriodMs{100U};

}  // namespace

Level level_of(const host::MetricSpec& spec, const double value) noexcept {
    Level level{Level::kNormal};
    if (std::isnan(value)) {
        level = Level::kUnknown;
    } else if (reached(value, spec.bad_at, spec.lower_is_worse)) {
        level = Level::kBad;
    } else if (reached(value, spec.warn_at, spec.lower_is_worse)) {
        level = Level::kWarn;
    } else {
        // Normal.
    }
    return level;
}

MetricStore::MetricStore(const host::Registry& registry) noexcept : registry_{&registry} {
    const std::size_t count{registry.metrics().size()};
    states_.resize(count);
    last_time_.resize(count);
}

void MetricStore::take_due(const takt::TimePoint now, std::vector<std::size_t>& out) noexcept {
    out.clear();
    for (std::size_t i{0U}; i < states_.size(); ++i) {
        MetricState& state{states_[i]};
        if ((!state.in_flight) && (state.next_due <= now)) {
            state.in_flight = true;
            out.push_back(i);
        }
    }
}

void MetricStore::record(const std::size_t index, const takt::Status status, const host::MetricSample& sample,
                         const takt::TimePoint now) noexcept {
    if (index >= states_.size()) {
        return;
    }
    const host::MetricSpec& spec{*(registry_->metrics().data() + index)};
    MetricState& state{states_[index]};
    const bool ok{status == takt::Status::kOk};
    const bool number{is_number_kind(spec.kind)};
    const bool had_sample{!state.history.empty()};
    const double previous{state.last.value};
    const takt::TimePoint previous_time{last_time_[index]};

    state.sampled = true;
    state.status = status;
    if (ok) {
        state.last = sample;
        if (number) {
            state.history.push_back(static_cast<float>(sample.value));
            if (state.history.size() > MetricState::kHistory) {
                state.history.erase(state.history.begin(),
                                    state.history.begin()
                                        + static_cast<std::ptrdiff_t>(state.history.size() - MetricState::kHistory));
            }
            if (spec.kind == host::MetricKind::kCounter) {
                const double seconds{std::chrono::duration<double>{now - previous_time}.count()};
                state.rate = (had_sample && (seconds > 0.0)) ? ((sample.value - previous) / seconds) : 0.0;
            }
        }
        last_time_[index] = now;
    }
    Level level{Level::kUnknown};
    if (ok) {
        level = number ? level_of(spec, sample.value) : Level::kNormal;
    }
    state.level = level;
    state.next_due = now + std::chrono::milliseconds{std::max(spec.period_ms, kMinPeriodMs)};
    state.in_flight = false;
}

}  // namespace bord::app
