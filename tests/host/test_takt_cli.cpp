#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "takt/cli/command_line.hpp"
#include "takt/core/status.hpp"
#include "bord/host/command.hpp"
#include "bord/host/takt_cli.hpp"
#include "test_framework.hpp"

// Tests of bord/host/takt_cli.hpp: a taktwerk CommandLine command run through bordwerk's host API.

namespace {

class Lines final : public bord::host::Output {
public:
    Lines() noexcept = default;
    ~Lines() = default;
    Lines(const Lines&) = delete;
    Lines& operator=(const Lines&) = delete;
    Lines(Lines&&) = delete;
    Lines& operator=(Lines&&) = delete;
    void line(const std::string_view text) noexcept override { lines.emplace_back(text); }
    void progress(const float /*ratio*/, const std::string_view /*label*/) noexcept override {}
    std::vector<std::string> lines{};
};

}  // namespace

TEST_CASE(common_command_receives_leading_tokens_and_options) {
    takt::CommandLine<4U> cli{};
    REQUIRE(cli.add("greet", "Greets", "<who> [--loud]",
                    [](const takt::CommandArguments& args, const takt::CommandOutput& out) noexcept {
                        const takt::Result<std::string_view> who{args.positional(0U)};
                        out.write("hello ");
                        out.write(who.has_value() ? who.value() : std::string_view{"?"});
                        out.line(args.has_flag("loud") ? "!" : ".");
                        out.write("partial");
                        return takt::Status::kOk;
                    }) == takt::Status::kOk);
    bord::host::CommandSpec spec{};
    spec.name = "greet";
    spec.params.push_back(bord::host::ParamSpec::flag("loud", "Loud", true));
    const takt::Command* const command{cli.find("greet")};
    REQUIRE(command != nullptr);
    spec.run = bord::host::run_common_command(*command, {"bob"});
    const bord::host::CancelToken token{};
    bord::host::Invocation invocation{};
    std::string error{};
    REQUIRE(bord::host::make_invocation(spec, {}, token, invocation, error) == takt::Status::kOk);
    Lines out{};
    CHECK(spec.run(invocation, out) == takt::Status::kOk);
    REQUIRE(out.lines.size() == 2U);
    CHECK(out.lines[0] == "hello bob!");
    CHECK(out.lines[1] == "partial");
}
