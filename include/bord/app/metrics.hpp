/// @file metrics.hpp
/// @brief The latest readings and history of the host's metrics, and when each is due to be sampled.

#ifndef BORD_APP_METRICS_HPP
#define BORD_APP_METRICS_HPP

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "takt/core/status.hpp"
#include "takt/time/clock.hpp"
#include "bord/host/registry.hpp"

namespace bord::app {

enum class Level : std::uint8_t { kNormal, kWarn, kBad, kUnknown };

/// What the dashboard shows of one metric. History holds the last kHistory values, oldest first.
struct MetricState final {
    static constexpr std::size_t kHistory{120U};
    host::MetricSample last{};
    bool sampled{false};  ///< whether there has been a sample, whatever became of it
    takt::Status status{takt::Status::kNotRunning};  ///< of the last sample, which may be kNotRunning too
    std::vector<float> history{};
    double rate{0.0};             ///< kCounter: change per second between the last two samples
    Level level{Level::kUnknown};
    takt::TimePoint next_due{};
    bool in_flight{false};
};

/// The level of @p value under @p spec's thresholds (kNormal when it has none).
[[nodiscard]] Level level_of(const host::MetricSpec& spec, double value) noexcept;

/// One MetricState per metric of the registry, same order. Not thread-safe: the UI thread owns it; workers sample and
/// post the result to the UI thread, which calls record().
class MetricStore final {
public:
    explicit MetricStore(const host::Registry& registry) noexcept;

    /// Indices of metrics due at @p now and not in flight; marks them in flight.
    void take_due(takt::TimePoint now, std::vector<std::size_t>& out) noexcept;
    /// Records a finished sample of metric @p index taken at @p now: last, status, history (number kinds, only on
    /// kOk), rate, level, next_due = now + period; clears in_flight.
    void record(std::size_t index, takt::Status status, const host::MetricSample& sample,
                takt::TimePoint now) noexcept;

    [[nodiscard]] const std::vector<MetricState>& states() const noexcept { return states_; }
    [[nodiscard]] const host::Registry& registry() const noexcept { return *registry_; }

private:
    const host::Registry* registry_;
    std::vector<MetricState> states_{};
    std::vector<takt::TimePoint> last_time_{};
};

}  // namespace bord::app

#endif  // BORD_APP_METRICS_HPP
