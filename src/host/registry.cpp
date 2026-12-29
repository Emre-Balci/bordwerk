#include "bord/host/registry.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "bord/host/command.hpp"
#include "takt/containers/span.hpp"
#include "takt/core/status.hpp"

namespace bord::host {

namespace {

constexpr std::uint32_t kMinPeriodMs{100U};

template <typename Spec>
[[nodiscard]] bool name_in_use(const std::vector<Spec>& specs, const std::string& name) noexcept {
    return std::any_of(specs.begin(), specs.end(), [&name](const Spec& spec) noexcept { return spec.name == name; });
}

template <typename Spec>
[[nodiscard]] const Spec* find_by_name(const std::vector<Spec>& specs, const std::string_view name) noexcept {
    for (const Spec& spec : specs) {
        if (spec.name == name) {
            return &spec;
        }
    }
    return nullptr;
}

template <typename Spec>
[[nodiscard]] takt::Span<const Spec> as_span(const std::vector<Spec>& specs) noexcept {
    return takt::Span<const Spec>{specs.data(), specs.size()};
}

/// Notes @p sentence in @p why, unless that is nullptr. @return @p status.
[[nodiscard]] takt::Status refuse(std::string* const why, std::string sentence, const takt::Status status) noexcept {
    if (why != nullptr) {
        *why = std::move(sentence);
    }
    return status;
}

[[nodiscard]] std::string quoted(const std::string& name) {
    return "\"" + name + "\"";
}

/// What is wrong with the default of @p param; empty when nothing is (a required text may default to empty: the user
/// fills it).
[[nodiscard]] std::string default_error(const ParamSpec& param) noexcept {
    if ((param.kind == ParamKind::kChoice) && param.choices.empty()) {
        return "the parameter " + quoted(param.name) + " has no choices";
    }
    CommandSpec probe{};
    probe.params.push_back(param);
    ParamSpec& tried{probe.params.front()};
    tried.required = false;
    tried.title = tried.title.empty() ? tried.name : tried.title;
    Invocation invocation{};
    std::string error{};
    const CancelToken cancel{};
    if (make_invocation(probe, {}, cancel, invocation, error) == takt::Status::kOk) {
        return {};
    }
    return "the default of " + quoted(param.name) + " is not valid: " + error;
}

/// What is wrong with @p params: a name that is missing or used twice, or a default; empty when nothing is.
[[nodiscard]] std::string params_error(const std::vector<ParamSpec>& params) noexcept {
    for (std::size_t i{0U}; i < params.size(); ++i) {
        if (params[i].name.empty()) {
            return "a parameter has no name";
        }
        for (std::size_t k{i + 1U}; k < params.size(); ++k) {
            if (params[i].name == params[k].name) {
                return "two parameters are called " + quoted(params[i].name);
            }
        }
        std::string error{default_error(params[i])};
        if (!error.empty()) {
            return error;
        }
    }
    return {};
}

}  // namespace

Registry::Registry(std::string app_name, std::string tagline) noexcept
    : app_name_{std::move(app_name)}, tagline_{std::move(tagline)} {}

takt::Status Registry::add_command(CommandSpec spec, std::string* const why) noexcept {
    if (spec.name.empty()) {
        return refuse(why, "a command needs a name", takt::Status::kInvalidArgument);
    }
    if (!spec.run) {
        return refuse(why, "the command " + quoted(spec.name) + " has nothing to run", takt::Status::kInvalidArgument);
    }
    std::string error{params_error(spec.params)};
    if (!error.empty()) {
        return refuse(why, std::move(error), takt::Status::kInvalidArgument);
    }
    if (name_in_use(commands_, spec.name)) {
        return refuse(why, "there are two commands called " + quoted(spec.name), takt::Status::kAlreadyExists);
    }
    commands_.push_back(std::move(spec));
    return takt::Status::kOk;
}

takt::Status Registry::add_metric(MetricSpec spec, std::string* const why) noexcept {
    if (spec.name.empty()) {
        return refuse(why, "a metric needs a name", takt::Status::kInvalidArgument);
    }
    if (!spec.sample) {
        return refuse(why, "the metric " + quoted(spec.name) + " has nothing to sample",
                      takt::Status::kInvalidArgument);
    }
    if ((spec.kind == MetricKind::kGauge) && !(spec.max > spec.min)) {
        return refuse(why, "the gauge " + quoted(spec.name) + " needs a max above its min",
                      takt::Status::kInvalidArgument);
    }
    if (name_in_use(metrics_, spec.name)) {
        return refuse(why, "there are two metrics called " + quoted(spec.name), takt::Status::kAlreadyExists);
    }
    spec.period_ms = std::max(spec.period_ms, kMinPeriodMs);
    metrics_.push_back(std::move(spec));
    return takt::Status::kOk;
}

takt::Status Registry::add_file_action(FileActionSpec spec, std::string* const why) noexcept {
    if (spec.name.empty()) {
        return refuse(why, "a file action needs a name", takt::Status::kInvalidArgument);
    }
    if (!spec.run) {
        return refuse(why, "the file action " + quoted(spec.name) + " has nothing to run",
                      takt::Status::kInvalidArgument);
    }
    // The action Enter runs on a file must apply to files, and there is only one (D-17).
    if (spec.opens && (spec.applies == Applies::kDirectories)) {
        return refuse(why, "the file action " + quoted(spec.name) + " opens files, but applies to directories only",
                      takt::Status::kInvalidArgument);
    }
    if (spec.opens && std::any_of(file_actions_.begin(), file_actions_.end(),
                                  [](const FileActionSpec& known) { return known.opens; })) {
        return refuse(why, "only one file action can open files", takt::Status::kAlreadyExists);
    }
    if (name_in_use(file_actions_, spec.name)) {
        return refuse(why, "there are two file actions called " + quoted(spec.name), takt::Status::kAlreadyExists);
    }
    file_actions_.push_back(std::move(spec));
    return takt::Status::kOk;
}

takt::Status Registry::add_milestone(MilestoneSpec spec, std::string* const why) noexcept {
    if (spec.name.empty()) {
        return refuse(why, "a milestone needs a name", takt::Status::kInvalidArgument);
    }
    if (spec.target.empty()) {
        return refuse(why, "the milestone " + quoted(spec.name) + " needs a target, a command or a metric",
                      takt::Status::kInvalidArgument);
    }
    if (name_in_use(milestones_, spec.name)) {
        return refuse(why, "there are two milestones called " + quoted(spec.name), takt::Status::kAlreadyExists);
    }
    milestones_.push_back(std::move(spec));
    return takt::Status::kOk;
}

takt::Span<const CommandSpec> Registry::commands() const noexcept {
    return as_span(commands_);
}

takt::Span<const MetricSpec> Registry::metrics() const noexcept {
    return as_span(metrics_);
}

takt::Span<const FileActionSpec> Registry::file_actions() const noexcept {
    return as_span(file_actions_);
}

takt::Span<const MilestoneSpec> Registry::milestones() const noexcept {
    return as_span(milestones_);
}

const CommandSpec* Registry::find_command(const std::string_view name) const noexcept {
    return find_by_name(commands_, name);
}

const MetricSpec* Registry::find_metric(const std::string_view name) const noexcept {
    return find_by_name(metrics_, name);
}

}  // namespace bord::host
