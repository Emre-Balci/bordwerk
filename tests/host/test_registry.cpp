#include "test_framework.hpp"

// Tests of bord/host/registry.hpp.

#include <cstdint>
#include <limits>
#include <string>

#include "bord/host/command.hpp"
#include "bord/host/registry.hpp"

using namespace bord::host;

namespace {

CommandSpec command(const char* const name) {
    CommandSpec spec{};
    spec.name = name;
    spec.run = [](const Invocation&, Output&) noexcept { return takt::Status::kOk; };
    return spec;
}

MetricSpec metric(const char* const name, const MetricKind kind = MetricKind::kValue) {
    MetricSpec spec{};
    spec.name = name;
    spec.kind = kind;
    spec.sample = [](MetricSample&) noexcept { return takt::Status::kOk; };
    return spec;
}

}  // namespace

TEST_CASE(registry_keeps_names) {
    const Registry registry{"bordwerk", "tagline"};
    CHECK(registry.app_name() == "bordwerk");
    CHECK(registry.tagline() == "tagline");
    CHECK(registry.commands().empty());
}

TEST_CASE(registry_commands) {
    Registry registry{"a", "b"};
    CHECK(registry.add_command(command("scan")) == takt::Status::kOk);
    CHECK(registry.add_command(command("scan")) == takt::Status::kAlreadyExists);
    CHECK(registry.add_command(command("")) == takt::Status::kInvalidArgument);
    CommandSpec norun{};
    norun.name = "x";
    CHECK(registry.add_command(norun) == takt::Status::kInvalidArgument);
    CHECK(registry.commands().size() == 1U);
    CHECK(registry.find_command("scan") != nullptr);
    CHECK(registry.find_command("zzz") == nullptr);
}

TEST_CASE(registry_command_params_validated) {
    Registry registry{"a", "b"};
    CommandSpec dup{command("dup")};
    dup.params.push_back(ParamSpec::flag("f", "F"));
    dup.params.push_back(ParamSpec::text("f", "F2"));
    CHECK(registry.add_command(dup) == takt::Status::kInvalidArgument);

    CommandSpec bad{command("bad")};
    bad.params.push_back(ParamSpec::integer("n", "N", 100, 1, 10));
    CHECK(registry.add_command(bad) == takt::Status::kInvalidArgument);

    CommandSpec badchoice{command("badchoice")};
    badchoice.params.push_back(ParamSpec::choice("c", "C", {"a", "b"}, "z"));
    CHECK(registry.add_command(badchoice) == takt::Status::kInvalidArgument);

    CommandSpec required{command("req")};
    ParamSpec folder{ParamSpec::path("root", "Folder")};
    folder.required = true;
    required.params.push_back(folder);
    CHECK(registry.add_command(required) == takt::Status::kOk);
    CHECK(registry.commands().size() == 1U);
}

TEST_CASE(registry_metrics) {
    Registry registry{"a", "b"};
    CHECK(registry.add_metric(metric("m")) == takt::Status::kOk);
    CHECK(registry.add_metric(metric("m")) == takt::Status::kAlreadyExists);
    CHECK(registry.add_metric(metric("")) == takt::Status::kInvalidArgument);
    MetricSpec nosample{};
    nosample.name = "n";
    CHECK(registry.add_metric(nosample) == takt::Status::kInvalidArgument);
    MetricSpec gauge{metric("g", MetricKind::kGauge)};
    gauge.min = 5.0;
    gauge.max = 5.0;
    CHECK(registry.add_metric(gauge) == takt::Status::kInvalidArgument);
    gauge.max = 6.0;
    CHECK(registry.add_metric(gauge) == takt::Status::kOk);
    MetricSpec fast{metric("fast")};
    fast.period_ms = 10U;
    CHECK(registry.add_metric(fast) == takt::Status::kOk);
    REQUIRE(registry.find_metric("fast") != nullptr);
    CHECK(registry.find_metric("fast")->period_ms == 100U);
    CHECK(registry.find_metric("m")->period_ms == 2000U);
    CHECK(registry.find_metric("nope") == nullptr);
    CHECK(registry.metrics().size() == 3U);
}

TEST_CASE(registry_file_actions) {
    Registry registry{"a", "b"};
    FileActionSpec action{};
    action.name = "clean";
    CHECK(registry.add_file_action(action) == takt::Status::kInvalidArgument);
    action.run = [](takt::Span<const std::string>, Output&) noexcept { return takt::Status::kOk; };
    CHECK(registry.add_file_action(action) == takt::Status::kOk);
    CHECK(registry.add_file_action(action) == takt::Status::kAlreadyExists);
    action.name.clear();
    CHECK(registry.add_file_action(action) == takt::Status::kInvalidArgument);
    CHECK(registry.file_actions().size() == 1U);
}

TEST_CASE(registry_has_at_most_one_action_that_opens_files) {
    Registry registry{"a", "b"};
    FileActionSpec edit{};
    edit.name = "edit";
    edit.opens = true;
    edit.applies = Applies::kDirectories;  // Enter on a directory opens it: an opener must apply to files
    edit.run = [](takt::Span<const std::string>, Output&) noexcept { return takt::Status::kOk; };
    CHECK(registry.add_file_action(edit) == takt::Status::kInvalidArgument);
    edit.applies = Applies::kFiles;
    CHECK(registry.add_file_action(edit) == takt::Status::kOk);
    FileActionSpec view{edit};
    view.name = "view";
    CHECK(registry.add_file_action(view) == takt::Status::kAlreadyExists);  // a second opener
    view.opens = false;
    CHECK(registry.add_file_action(view) == takt::Status::kOk);
    CHECK(registry.file_actions().size() == 2U);
}

// A host developer, or the author of a manifest, is told what is wrong.
TEST_CASE(registry_says_why_it_refuses) {
    Registry registry{"a", "b"};
    const auto run = [](const bord::host::Invocation&, Output&) noexcept { return takt::Status::kOk; };
    bord::host::CommandSpec command{};
    command.name = "scan";
    command.run = run;
    std::string why{"untouched"};
    CHECK(registry.add_command(command, &why) == takt::Status::kOk);
    CHECK(why == "untouched");
    CHECK(registry.add_command(command, &why) == takt::Status::kAlreadyExists);
    CHECK(why == "there are two commands called \"scan\"");
    command.name = "other";
    command.params.push_back(bord::host::ParamSpec::integer("depth", "Depth", 3, 1, 64));
    command.params.push_back(bord::host::ParamSpec::text("depth", "Again"));
    CHECK(registry.add_command(command, &why) == takt::Status::kInvalidArgument);
    CHECK(why == "two parameters are called \"depth\"");
    command.params.pop_back();
    command.params.front().default_value = "65";
    CHECK(registry.add_command(command, &why) == takt::Status::kInvalidArgument);
    CHECK(why == "the default of \"depth\" is not valid: Depth must be between 1 and 64.");
    command.params.front().default_value.clear();
    command.params.front().title.clear();
    CHECK(registry.add_command(command, &why) == takt::Status::kInvalidArgument);
    CHECK(why == "the default of \"depth\" is not valid: depth must be a whole number.");
    CHECK(registry.add_command(command) == takt::Status::kInvalidArgument);  // nobody asks why
    MetricSpec gauge{metric("g", MetricKind::kGauge)};
    gauge.max = gauge.min;
    CHECK(registry.add_metric(gauge, &why) == takt::Status::kInvalidArgument);
    CHECK(why == "the gauge \"g\" needs a max above its min");
    MilestoneSpec milestone{};
    milestone.name = "first";
    CHECK(registry.add_milestone(milestone, &why) == takt::Status::kInvalidArgument);
    CHECK(why == "the milestone \"first\" needs a target, a command or a metric");
    CHECK(registry.commands().size() == 1U);
}

TEST_CASE(registry_milestones) {
    Registry registry{"a", "b"};
    MilestoneSpec milestone{};
    milestone.name = "first";
    CHECK(registry.add_milestone(milestone) == takt::Status::kInvalidArgument);
    milestone.target = "scan";
    CHECK(registry.add_milestone(milestone) == takt::Status::kOk);
    CHECK(registry.add_milestone(milestone) == takt::Status::kAlreadyExists);
    milestone.name.clear();
    CHECK(registry.add_milestone(milestone) == takt::Status::kInvalidArgument);
    CHECK(registry.milestones().size() == 1U);
}
