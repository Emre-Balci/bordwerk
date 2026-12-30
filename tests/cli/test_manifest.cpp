#include "test_framework.hpp"

// Tests of bord/cli/manifest.hpp.

#include <chrono>
#include <cmath>
#include <memory>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "bord/cli/manifest.hpp"
#include "bord/host/command.hpp"
#include "bord/host/registry.hpp"

using namespace bord::cli;
using namespace bord::host;
using takt::Status;

namespace {

constexpr const char* kExample{R"json({
  "name": "Sweeper", "tagline": "Free disk space", "program": "sweeper", "_comment": "ignored",
  "commands": [
    {"name": "scan", "title": "Scan", "summary": "Find what fills the disks", "group": "Clean", "icon": "⌕",
     "confirm": false, "args": ["scan"],
     "params": [{"name": "root", "title": "Folder", "kind": "path", "default": "/", "required": true,
                 "help": "Where to start"},
                {"name": "depth", "title": "Depth", "kind": "integer", "default": "3", "min": 1, "max": 64},
                {"name": "mode", "kind": "choice", "choices": ["fast", "full"]},
                {"name": "dry-run", "kind": "flag", "default": "true"}]}
  ],
  "metrics": [
    {"name": "disk.free", "title": "Free space", "unit": "GiB", "kind": "gauge", "min": 0, "max": 500,
     "warn_at": 20, "bad_at": 5, "lower_is_worse": true, "period_ms": 5000,
     "args": ["df", "--json"], "parse": "json:free_gib"}
  ],
  "file_actions": [
    {"name": "clean", "title": "Clean this folder", "applies": "directories", "multiple": false, "confirm": true,
     "args": ["clean", "--path"]}
  ],
  "milestones": [
    {"name": "first-scan", "title": "First look", "description": "Run a scan", "badge": "★",
     "kind": "command_runs", "target": "scan", "threshold": 1}
  ]
})json"};

class Collect final : public Output {
public:
    Collect() noexcept = default;
    void line(const std::string_view text) noexcept override { lines.emplace_back(text); }
    void progress(const float ratio, const std::string_view /*label*/) noexcept override { last_progress = ratio; }
    [[nodiscard]] const bord::host::CancelToken* cancel() const noexcept override { return token; }
    std::vector<std::string> lines{};
    float last_progress{0.0F};
    const bord::host::CancelToken* token{nullptr};
};

/// Cancels a token 200 ms after it was made.
class CancelSoon final {
public:
    CancelSoon() : thread_{[this]() {
        std::this_thread::sleep_for(std::chrono::milliseconds{200});
        token.cancel();
    }} {}
    ~CancelSoon() { thread_.join(); }
    CancelSoon(const CancelSoon&) = delete;
    CancelSoon& operator=(const CancelSoon&) = delete;
    CancelSoon(CancelSoon&&) = delete;
    CancelSoon& operator=(CancelSoon&&) = delete;

    bord::host::CancelToken token{};

private:
    std::thread thread_;
};

bool near(const double a, const double b) {
    return std::fabs(a - b) < 1e-9;
}

std::unique_ptr<Registry> parse_ok(const std::string& json) {
    std::unique_ptr<Registry> registry{};
    std::string error{};
    CHECK(parse_manifest(json, registry, error) == Status::kOk);
    CHECK(error.empty());
    return registry;
}

std::string error_of(const std::string& json) {
    std::unique_ptr<Registry> registry{};
    std::string error{};
    CHECK(parse_manifest(json, registry, error) == Status::kInvalidArgument);
    CHECK(registry == nullptr);
    return error;
}

std::string command_manifest(const std::string& params) {
    return R"({"name":"T","program":"/bin/echo","commands":[{"name":"c","params":[)" + params + "]}]}";
}

/// What make_invocation() says to @p value for the only parameter of @p registry's only command; empty when it is good.
std::string verdict(const Registry& registry, const std::string& value) {
    const takt::Span<const CommandSpec> commands{registry.commands()};  // named: GCC 13 takes a temporary for the owner
    const CommandSpec& command{commands[0U]};
    const std::vector<std::pair<std::string, std::string>> values{{command.params.front().name, value}};
    const CancelToken cancel{};
    Invocation invocation{};
    std::string error{};
    const takt::Span<const std::pair<std::string, std::string>> given{values.data(), values.size()};
    const Status status{make_invocation(command, given, cancel, invocation, error)};
    CHECK((status == Status::kOk) == error.empty());
    return error;
}

std::string metric_manifest(const std::string& body) {
    return R"({"name":"T","program":"/bin/sh","metrics":[{"name":"m",)" + body + "}]}";
}

bool sample_of(const std::string& body, MetricSample& sample) {
    const std::unique_ptr<Registry> registry{parse_ok(metric_manifest(body))};
    bool ok{false};
    if (registry != nullptr) {
        const MetricSpec* const metric{registry->find_metric("m")};
        CHECK(metric != nullptr);
        ok = (metric != nullptr) && (metric->sample(sample) == Status::kOk);
    }
    return ok;
}

}  // namespace

TEST_CASE(manifest_example_parses) {
    const std::unique_ptr<Registry> registry{parse_ok(kExample)};
    CHECK(registry != nullptr);
    if (registry == nullptr) {
        return;
    }
    CHECK(registry->app_name() == "Sweeper");
    CHECK(registry->tagline() == "Free disk space");
    CHECK(registry->commands().size() == 1U);
    const CommandSpec* const scan{registry->find_command("scan")};
    CHECK(scan != nullptr);
    if (scan != nullptr) {
        CHECK(scan->title == "Scan");
        CHECK(scan->summary == "Find what fills the disks");
        CHECK(scan->group == "Clean");
        CHECK(scan->icon == U'⌕');
        CHECK(!scan->confirm);
        CHECK(scan->params.size() == 4U);
        if (scan->params.size() == 4U) {
            CHECK(scan->params[0].kind == ParamKind::kPath);
            CHECK(scan->params[0].default_value == "/");
            CHECK(scan->params[0].required);
            CHECK(scan->params[0].help == "Where to start");
            CHECK(scan->params[1].kind == ParamKind::kInteger);
            CHECK(scan->params[1].default_value == "3");
            CHECK(scan->params[1].min == 1);
            CHECK(scan->params[1].max == 64);
            CHECK(scan->params[2].kind == ParamKind::kChoice);
            CHECK(scan->params[2].default_value == "fast");
            CHECK(scan->params[2].choices.size() == 2U);
            CHECK(scan->params[2].choices.size() == 2U && scan->params[2].choices[1] == "full");
            CHECK(scan->params[3].kind == ParamKind::kFlag);
            CHECK(scan->params[3].default_value == "true");
        }
    }
    const MetricSpec* const free_space{registry->find_metric("disk.free")};
    CHECK(free_space != nullptr);
    if (free_space != nullptr) {
        CHECK(free_space->kind == MetricKind::kGauge);
        CHECK(free_space->unit == "GiB");
        CHECK(near(free_space->min, 0.0));
        CHECK(near(free_space->max, 500.0));
        CHECK(near(free_space->warn_at, 20.0));
        CHECK(near(free_space->bad_at, 5.0));
        CHECK(free_space->lower_is_worse);
        CHECK(free_space->period_ms == 5000U);
    }
    CHECK(registry->file_actions().size() == 1U);
    if (registry->file_actions().size() == 1U) {
        const takt::Span<const FileActionSpec> actions{registry->file_actions()};
        const FileActionSpec& action{actions[0]};
        CHECK(action.name == "clean");
        CHECK(action.applies == Applies::kDirectories);
        CHECK(!action.multiple);
        CHECK(action.confirm);
        CHECK(!action.opens);  // not said: Enter on a file does not run it
    }
    CHECK(registry->milestones().size() == 1U);
    if (registry->milestones().size() == 1U) {
        const takt::Span<const MilestoneSpec> milestones{registry->milestones()};
        const MilestoneSpec& milestone{milestones[0]};
        CHECK(milestone.name == "first-scan");
        CHECK(milestone.badge == U'★');
        CHECK(milestone.kind == MilestoneSpec::Kind::kCommandRuns);
        CHECK(milestone.target == "scan");
        CHECK(near(milestone.threshold, 1.0));
    }
}

TEST_CASE(manifest_errors_say_what_and_where) {
    CHECK(error_of(R"({"program":"p"})") == "missing \"name\"");
    CHECK(error_of(R"({"name":"n"})") == "missing \"program\"");
    CHECK(error_of(R"({"name":"n","program":"p","commands":[{"title":"x"}]})") == "commands[0]: missing \"name\"");
    CHECK(error_of(R"({"name":"n","program":"p","commands":[{"name":"a"},{"name":"b","params":[{"name":"x"},)"
                   R"({"name":"y","kind":"bool"}]}]})") == "commands[1].params[1]: unknown kind \"bool\"");
    CHECK(error_of(R"({"name":"n","program":"p","metrics":[{"name":"m","kind":"dial"}]})") ==
          "metrics[0]: unknown kind \"dial\"");
    CHECK(error_of(R"({"name":"n","program":"p","metrics":[{"name":"m","parse":"xml"}]})") ==
          "metrics[0]: unknown parse \"xml\"");
    CHECK(error_of(R"({"name":"n","program":"p","file_actions":[{"name":"a","applies":"links"}]})") ==
          "file_actions[0]: unknown applies \"links\"");
    CHECK(error_of(R"({"name":"n","program":"p","milestones":[{"name":"a","kind":"x"}]})") ==
          "milestones[0]: unknown kind \"x\"");
}

TEST_CASE(manifest_errors_explain_what_the_registry_refuses) {
    CHECK(error_of(command_manifest(R"({"name":"depth","title":"Depth","kind":"integer"})")) ==
          "commands[0]: the default of \"depth\" is not valid: Depth must be a whole number.");
    CHECK(error_of(command_manifest(R"({"name":"depth","kind":"integer","default":70,"min":1,"max":64})")) ==
          "commands[0]: the default of \"depth\" is not valid: depth must be between 1 and 64.");
    CHECK(error_of(command_manifest(R"({"name":"mode","kind":"choice"})")) ==
          "commands[0]: the parameter \"mode\" has no choices");
    CHECK(error_of(command_manifest(R"({"name":"a"},{"name":"a"})")) == "commands[0]: two parameters are called \"a\"");
    CHECK(error_of(command_manifest(R"({"name":"d","kind":"integer","default":1,"min":5,"max":2})")) ==
          "commands[0].params[0]: \"min\" must be below \"max\"");
    CHECK(error_of(command_manifest(R"({"name":"d","kind":"integer","default":1,"min":0.5})")) ==
          "commands[0].params[0]: \"min\" and \"max\" of kind \"integer\" must be whole numbers");
    CHECK(error_of(R"({"name":"n","program":"p","metrics":[{"name":"g","kind":"gauge","min":5,"max":5}]})") ==
          "metrics[0]: the gauge \"g\" needs a max above its min");
    CHECK(error_of(R"({"name":"n","program":"p","milestones":[{"name":"m"}]})") ==
          "milestones[0]: the milestone \"m\" needs a target, a command or a metric");
}

TEST_CASE(manifest_flag_without_default_is_off) {
    const std::unique_ptr<Registry> registry{parse_ok(command_manifest(R"({"name":"verbose","kind":"flag"})"))};
    REQUIRE(registry != nullptr);
    const CancelToken never{};
    Invocation invocation{};
    std::string error{};
    CHECK(make_invocation(registry->commands()[0U], {}, never, invocation, error) == Status::kOk);
    CHECK(invocation.text("verbose") == "false");
}

// A range may have one side only, and for a number it may be a fraction.
TEST_CASE(manifest_ranges) {
    const std::unique_ptr<Registry> low{
        parse_ok(command_manifest(R"({"name":"depth","title":"Depth","kind":"integer","default":3,"min":-5})"))};
    REQUIRE(low != nullptr);
    CHECK(verdict(*low, "-6") == "Depth must be at least -5.");
    CHECK(verdict(*low, "-5").empty());
    CHECK(verdict(*low, "9000000000").empty());
    const std::unique_ptr<Registry> high{
        parse_ok(command_manifest(R"({"name":"depth","kind":"integer","default":-3,"max":0})"))};
    REQUIRE(high != nullptr);
    CHECK(verdict(*high, "1") == "depth must be at most 0.");
    CHECK(verdict(*high, "-9000000000").empty());
    const std::unique_ptr<Registry> part{
        parse_ok(command_manifest(R"({"name":"ratio","kind":"number","default":0.5,"min":0.1,"max":0.9})"))};
    REQUIRE(part != nullptr);
    CHECK(verdict(*part, "0.05") == "ratio must be between 0.1 and 0.9.");
    CHECK(verdict(*part, "0.95") == "ratio must be between 0.1 and 0.9.");
    CHECK(verdict(*part, "0.9").empty());
    const std::unique_ptr<Registry> open{
        parse_ok(command_manifest(R"({"name":"ratio","kind":"number","default":2,"min":0.5})"))};
    REQUIRE(open != nullptr);
    CHECK(verdict(*open, "0.4") == "ratio must be at least 0.5.");
    CHECK(verdict(*open, "1000000").empty());
    // Equal ones are no range, as in a ParamSpec.
    const std::unique_ptr<Registry> none{
        parse_ok(command_manifest(R"({"name":"depth","kind":"integer","default":7,"min":0,"max":0})"))};
    REQUIRE(none != nullptr);
    CHECK(verdict(*none, "-5").empty());
}

TEST_CASE(manifest_bad_json_and_registry_refusals) {
    CHECK(error_of("{\"name\": ").rfind("invalid JSON near offset ", 0U) == 0U);
    CHECK(error_of("").rfind("invalid JSON", 0U) == 0U);
    CHECK(error_of("[1,2]").rfind("invalid JSON", 0U) == 0U);
    CHECK(error_of(R"({"name":"n","program":"p"} x)").rfind("invalid JSON", 0U) == 0U);
    std::unique_ptr<Registry> registry{};
    std::string error{};
    CHECK(parse_manifest(R"({"name":"n","program":"p","commands":[{"name":"a"},{"name":"a"}]})", registry, error) ==
          Status::kAlreadyExists);
    CHECK(error.rfind("commands[1]:", 0U) == 0U);
    CHECK(registry == nullptr);
}

TEST_CASE(manifest_load_reads_a_file) {
    std::unique_ptr<Registry> registry{};
    std::string error{};
    CHECK(load_manifest("/no/such/bord.json", registry, error) == Status::kNotFound);
    CHECK(!error.empty());
    CHECK(load_manifest("/etc/hostname", registry, error) != Status::kOk);
}

TEST_CASE(manifest_first_number) {
    double value{0.0};
    CHECK(first_number("Free: 12.5 GiB", value));
    CHECK(std::fabs(value - 12.5) < 1e-9);
    CHECK(first_number("a -3 b 4", value));
    CHECK(std::fabs(value + 3.0) < 1e-9);
    CHECK(first_number("n=42", value));
    CHECK(std::fabs(value - 42.0) < 1e-9);
    CHECK(first_number("x - 7.", value));
    CHECK(std::fabs(value - 7.0) < 1e-9);
    CHECK(first_number("+8", value));
    CHECK(std::fabs(value - 8.0) < 1e-9);
    CHECK(first_number("v1.2.3", value));
    CHECK(std::fabs(value - 1.2) < 1e-9);
    CHECK(!first_number("no digits - here .", value));
    CHECK(!first_number("", value));
}

TEST_CASE(manifest_command_runs_the_program) {
    const std::unique_ptr<Registry> registry{parse_ok(
        R"({"name":"T","program":"/bin/sh","commands":[{"name":"hi","args":["-c","echo hi; echo there"]},)"
        R"({"name":"fail","args":["-c","echo bad; exit 4"]},{"name":"sig","args":["-c","kill -9 $$"]},)"
        R"({"name":"slow","args":["-c","sleep 5"]}]})")};
    CHECK(registry != nullptr);
    if (registry == nullptr) {
        return;
    }
    const CancelToken never{};
    const CommandSpec* const hi{registry->find_command("hi")};
    CHECK(hi != nullptr);
    if (hi != nullptr) {
        Invocation invocation{};
        std::string error{};
        CHECK(make_invocation(*hi, {}, never, invocation, error) == Status::kOk);
        Collect out{};
        CHECK(hi->run(invocation, out) == Status::kOk);
        CHECK(out.lines.size() == 2U);
        CHECK(out.lines.size() == 2U && out.lines[0] == "hi");
        CHECK(out.lines.size() == 2U && out.lines[1] == "there");
        CHECK(out.last_progress < 0.0F);
    }
    const CommandSpec* const fail{registry->find_command("fail")};
    CHECK(fail != nullptr);
    if (fail != nullptr) {
        Invocation invocation{};
        std::string error{};
        CHECK(make_invocation(*fail, {}, never, invocation, error) == Status::kOk);
        Collect out{};
        CHECK(fail->run(invocation, out) == Status::kSystemError);
        CHECK(out.lines.size() == 2U);
        CHECK(out.lines.size() == 2U && out.lines[1] == "exit status 4");
    }
    const CommandSpec* const sig{registry->find_command("sig")};
    CHECK(sig != nullptr);
    if (sig != nullptr) {
        Invocation invocation{};
        std::string error{};
        CHECK(make_invocation(*sig, {}, never, invocation, error) == Status::kOk);
        Collect out{};
        CHECK(sig->run(invocation, out) == Status::kSystemError);
        CHECK(out.lines.size() == 1U);
        CHECK(out.lines.size() == 1U && out.lines[0] == "stopped by signal 9");
    }
    const CommandSpec* const slow{registry->find_command("slow")};
    CHECK(slow != nullptr);
    if (slow != nullptr) {
        CancelToken token{};
        Invocation invocation{};
        std::string error{};
        CHECK(make_invocation(*slow, {}, token, invocation, error) == Status::kOk);
        token.cancel();
        Collect out{};
        CHECK(slow->run(invocation, out) == Status::kInterrupted);
    }
}

TEST_CASE(manifest_command_passes_parameters_and_reports_missing_program) {
    const std::unique_ptr<Registry> registry{parse_ok(
        R"({"name":"T","program":"/bin/sh","commands":[{"name":"echo","args":["-c","echo \"$@\"","sh"],)"
        R"("params":[{"name":"depth","kind":"integer","default":"3"},{"name":"v","kind":"flag","default":"true"}]}]})")};
    CHECK(registry != nullptr);
    if (registry == nullptr) {
        return;
    }
    const CommandSpec* const spec{registry->find_command("echo")};
    CHECK(spec != nullptr);
    if (spec != nullptr) {
        const CancelToken never{};
        Invocation invocation{};
        std::string error{};
        CHECK(make_invocation(*spec, {}, never, invocation, error) == Status::kOk);
        Collect out{};
        CHECK(spec->run(invocation, out) == Status::kOk);
        CHECK(out.lines.size() == 1U);
        CHECK(out.lines.size() == 1U && out.lines[0] == "--depth=3 --v");
    }
    const std::unique_ptr<Registry> missing{
        parse_ok(R"({"name":"T","program":"/no/such/prog","commands":[{"name":"x"}]})")};
    CHECK(missing != nullptr);
    if (missing != nullptr) {
        const CancelToken never{};
        Invocation invocation{};
        std::string error{};
        const takt::Span<const CommandSpec> commands{missing->commands()};
        const CommandSpec& command{commands[0]};
        CHECK(make_invocation(command, {}, never, invocation, error) == Status::kOk);
        Collect out{};
        CHECK(command.run(invocation, out) == Status::kNotFound);
        CHECK(out.lines.size() == 1U);
    }
}

TEST_CASE(manifest_metric_parsing) {
    MetricSample sample{};
    CHECK(sample_of(R"("args":["-c","echo 'free: 12.5'"],"parse":"number")", sample));
    CHECK(std::fabs(sample.value - 12.5) < 1e-9);
    sample = MetricSample{};
    CHECK(sample_of(R"("args":["-c","echo 'free: 7 GiB'"])", sample));
    CHECK(std::fabs(sample.value - 7.0) < 1e-9);
    sample = MetricSample{};
    CHECK(sample_of(R"("args":["-c","echo '{\"a\":{\"b\":3.25,\"s\":\"hi\"},\"c\":1}'"],"parse":"json:a.b")", sample));
    CHECK(std::fabs(sample.value - 3.25) < 1e-9);
    sample = MetricSample{};
    CHECK(sample_of(R"("kind":"text","args":["-c","echo '{\"a\":{\"s\":\"ok\"}}'"],"parse":"json:a.s")", sample));
    CHECK(sample.text == "ok");
    sample = MetricSample{};
    CHECK(sample_of(R"("kind":"text","args":["-c","echo '  v1 ready  '; echo second"],"parse":"text")", sample));
    CHECK(sample.text == "v1 ready");
    sample = MetricSample{};
    CHECK(!sample_of(R"("args":["-c","echo none"])", sample));
    CHECK(!sample_of(R"("args":["-c","echo '{\"a\":1}'"],"parse":"json:a.b")", sample));
    // What goes to stderr is not the value, and a long line is one line.
    sample = MetricSample{};
    CHECK(sample_of(R"("args":["-c","echo 'warning: 7 stale entries' 1>&2; echo 42"])", sample));
    CHECK(std::fabs(sample.value - 42.0) < 1e-9);
    sample = MetricSample{};
    CHECK(sample_of(R"("args":["-c","printf '{\"pad\":\"%4076s\",\"n\":123456}' ''"],"parse":"json:n")", sample));
    CHECK(std::fabs(sample.value - 123456.0) < 1e-9);
    CHECK(!sample_of(R"("args":["-c","echo 5; exit 2"])", sample));
    CHECK(!sample_of(R"("args":["-c","echo not json"],"parse":"json:a")", sample));
}

TEST_CASE(manifest_metric_times_out) {
    const std::unique_ptr<Registry> registry{
        parse_ok(metric_manifest(R"("period_ms":150,"args":["-c","sleep 5"])"))};
    CHECK(registry != nullptr);
    if (registry != nullptr) {
        MetricSample sample{};
        CHECK(registry->metrics()[0].sample(sample) == Status::kTimeout);
    }
}

// A period of 0 means as often as possible, not that the program may take for ever.
TEST_CASE(manifest_metric_without_a_period_times_out_too) {
    const std::unique_ptr<Registry> registry{parse_ok(metric_manifest(R"("period_ms":0,"args":["-c","sleep 5"])"))};
    REQUIRE(registry != nullptr);
    MetricSample sample{};
    CHECK(registry->metrics()[0].sample(sample) == Status::kTimeout);
}

// Cancel and the end of bordwerk stop the programs of file actions and metrics, like those of commands.
TEST_CASE(manifest_programs_of_actions_and_metrics_can_be_cancelled) {
    const std::unique_ptr<Registry> registry{parse_ok(
        R"({"name":"T","program":"/bin/sh","file_actions":[{"name":"wait","args":["-c","echo begun; sleep 20"]}],
            "metrics":[{"name":"slow","args":["-c","sleep 20"],"period_ms":60000}]})")};
    REQUIRE(registry != nullptr);
    const std::vector<std::string> paths{"/a"};
    const auto begun{std::chrono::steady_clock::now()};
    {
        const CancelSoon soon{};
        Collect out{};
        out.token = &soon.token;
        CHECK(registry->file_actions()[0].run(takt::Span<const std::string>{paths}, out) == Status::kInterrupted);
        CHECK(out.lines == (std::vector<std::string>{"begun"}));
    }
    {
        const CancelSoon soon{};
        MetricSample sample{};
        sample.cancel = &soon.token;
        CHECK(registry->metrics()[0].sample(sample) == Status::kInterrupted);
    }
    CHECK((std::chrono::steady_clock::now() - begun) < std::chrono::seconds{15});
}

// The last lines of a command say how it ended, however much it has written before.
TEST_CASE(manifest_command_output_is_not_cut) {
    const std::unique_ptr<Registry> registry{parse_ok(
        R"json({"name":"T","program":"/bin/sh","commands":[{"name":"much","args":["-c",
            "i=0; while [ $i -lt 2300 ]; do printf '%3999s\n' $i; i=$((i+1)); done; echo 'error: the disk is full'"]}]})json")};
    REQUIRE(registry != nullptr);
    Collect out{};
    const bord::host::CancelToken cancel{};
    bord::host::Invocation invocation{};
    std::string error{};
    REQUIRE(make_invocation(registry->commands()[0], {}, cancel, invocation, error) == Status::kOk);
    CHECK(registry->commands()[0].run(invocation, out) == Status::kOk);
    REQUIRE(!out.lines.empty());
    CHECK(out.lines.size() == 2301U);  // 9 MB
    CHECK(out.lines.back() == "error: the disk is full");
}

TEST_CASE(manifest_file_action_gets_paths) {
    const std::unique_ptr<Registry> registry{parse_ok(
        R"({"name":"T","program":"/bin/sh","file_actions":[{"name":"show","args":["-c","echo \"$@\"","sh"]}]})")};
    CHECK(registry != nullptr);
    if (registry != nullptr) {
        const std::vector<std::string> paths{"/a", "/b c"};
        Collect out{};
        CHECK(registry->file_actions()[0].run(takt::Span<const std::string>{paths}, out) == Status::kOk);
        CHECK(out.lines.size() == 1U);
        CHECK(out.lines.size() == 1U && out.lines[0] == "/a /b c");
    }
}

TEST_CASE(manifest_file_action_may_open_files) {
    const std::unique_ptr<Registry> registry{parse_ok(
        R"({"name":"T","program":"/bin/true","file_actions":[{"name":"view","applies":"files","opens":true}]})")};
    CHECK(registry != nullptr);
    if (registry != nullptr) {
        CHECK(registry->file_actions().size() == 1U);
        CHECK(registry->file_actions().size() == 1U && registry->file_actions()[0].opens);
    }
    // An opener that applies to directories only is refused, as by the registry.
    std::unique_ptr<Registry> refused{};
    std::string error{};
    const std::string json{
        R"({"name":"n","program":"p","file_actions":[{"name":"a","applies":"directories","opens":true}]})"};
    CHECK(parse_manifest(json, refused, error) != Status::kOk);
    CHECK(!error.empty());
    CHECK(refused == nullptr);
}
