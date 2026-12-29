/// @file registry.hpp
/// @brief Everything a host gives bordwerk: its name, commands, metrics, file actions and milestones.

#ifndef BORD_HOST_REGISTRY_HPP
#define BORD_HOST_REGISTRY_HPP

#include <cstdint>
#include <functional>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

#include "takt/containers/span.hpp"
#include "takt/core/status.hpp"
#include "bord/host/command.hpp"

namespace bord::host {

enum class MetricKind : std::uint8_t {
    kGauge,    ///< a value in [min, max]: a gauge, with a sparkline of its history
    kCounter,  ///< a growing count; the dashboard shows the value and its rate per second
    kValue,    ///< a number without range: value and sparkline
    kText,     ///< a short text (status, version, last error)
};

/// One reading of a metric. The sample function fills value (number kinds) or text (kText); text may also be set
/// for number kinds, to be shown in place of the formatted number (e.g. "12.3 GiB of 100").
struct MetricSample final {
    double value{0.0};
    std::string text{};
    /// Given to the sample function: cancelled when bordwerk ends, so that one that takes long can stop. May be nullptr.
    const CancelToken* cancel{nullptr};
};

using SampleFunction = std::function<takt::Status(MetricSample&)>;

struct MetricSpec final {
    std::string name{};   ///< unique (e.g. "disk.free")
    std::string title{};  ///< the tile's title
    std::string unit{};   ///< appended to the number (e.g. "GiB", "%")
    MetricKind kind{MetricKind::kValue};
    double min{0.0};      ///< kGauge
    double max{100.0};    ///< kGauge
    /// Thresholds: the tile turns warn (or bad) when the value is at or above them, or at or below them when
    /// lower_is_worse. NaN: no threshold.
    double warn_at{std::numeric_limits<double>::quiet_NaN()};
    double bad_at{std::numeric_limits<double>::quiet_NaN()};
    bool lower_is_worse{false};
    std::uint32_t period_ms{2000U};  ///< how often to sample, 100 ms at least (smaller is raised)
    SampleFunction sample{};         ///< called on a worker thread; may block, up to period_ms
};

enum class Applies : std::uint8_t { kFiles, kDirectories, kBoth };

/// Runs on the paths selected in the file manager (absolute paths). Called on a worker thread.
using FileActionFunction = std::function<takt::Status(takt::Span<const std::string>, Output&)>;

struct FileActionSpec final {
    std::string name{};   ///< unique (e.g. "clean")
    std::string title{};  ///< in the file manager's action menu (e.g. "Clean this folder")
    Applies applies{Applies::kBoth};
    bool multiple{true};  ///< offered when several paths are selected
    bool confirm{true};   ///< ask before running, naming the paths
    /// Enter on a file runs this action on it (with its confirmation, if it has one), and the key bar says so; Enter
    /// on a directory still opens it. At most one action of a registry opens files, and it must apply to files
    /// (D-17). Without one, Enter on a file does nothing, as before.
    bool opens{false};
    FileActionFunction run{};
};

/// An achievement shown as a badge in the hub (optional, DESIGN.md D-7): a host that adds none shows no badges.
struct MilestoneSpec final {
    enum class Kind : std::uint8_t {
        kCommandRuns,  ///< the command @p target has finished with kOk @p threshold times (over all sessions)
        kMetricAtLeast,
        kMetricAtMost,
    };
    std::string name{};         ///< unique, stable: progress is saved under it
    std::string title{};        ///< e.g. "Spring cleaning"
    std::string description{};  ///< e.g. "Free 10 GiB in one clean"
    char32_t badge{U'★'};
    Kind kind{Kind::kCommandRuns};
    std::string target{};       ///< a command name or a metric name
    double threshold{1.0};
};

class Registry final {
public:
    /// @p app_name: the host's name (the title screen's banner, the HUD); @p tagline: one line under it.
    Registry(std::string app_name, std::string tagline) noexcept;

    /// Adds a command. @return kOk; kAlreadyExists for a name in use; kInvalidArgument for an empty name, no run
    /// function, duplicate parameter names, or a parameter whose default fails its own validation. This and the
    /// functions below say in @p why, unless it is nullptr, what is wrong (e.g. "the default of \"depth\" is not valid:
    /// Depth must be a whole number."); it is left alone on kOk.
    [[nodiscard]] takt::Status add_command(CommandSpec spec, std::string* why = nullptr) noexcept;
    /// @return kOk; kAlreadyExists; kInvalidArgument for an empty name, no sample function, or kGauge with
    /// max <= min.
    [[nodiscard]] takt::Status add_metric(MetricSpec spec, std::string* why = nullptr) noexcept;
    /// @return kOk; kAlreadyExists for a name in use or a second action that opens files; kInvalidArgument for an empty
    /// name, no run function, or one that opens files but applies to directories only.
    [[nodiscard]] takt::Status add_file_action(FileActionSpec spec, std::string* why = nullptr) noexcept;
    /// @return kOk; kAlreadyExists; kInvalidArgument for an empty name or target.
    [[nodiscard]] takt::Status add_milestone(MilestoneSpec spec, std::string* why = nullptr) noexcept;

    [[nodiscard]] const std::string& app_name() const noexcept { return app_name_; }
    [[nodiscard]] const std::string& tagline() const noexcept { return tagline_; }
    [[nodiscard]] takt::Span<const CommandSpec> commands() const noexcept;
    [[nodiscard]] takt::Span<const MetricSpec> metrics() const noexcept;
    [[nodiscard]] takt::Span<const FileActionSpec> file_actions() const noexcept;
    [[nodiscard]] takt::Span<const MilestoneSpec> milestones() const noexcept;

    [[nodiscard]] const CommandSpec* find_command(std::string_view name) const noexcept;
    [[nodiscard]] const MetricSpec* find_metric(std::string_view name) const noexcept;

private:
    std::string app_name_;
    std::string tagline_;
    std::vector<CommandSpec> commands_{};
    std::vector<MetricSpec> metrics_{};
    std::vector<FileActionSpec> file_actions_{};
    std::vector<MilestoneSpec> milestones_{};
};

}  // namespace bord::host

#endif  // BORD_HOST_REGISTRY_HPP
