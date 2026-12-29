#include "bord/host/command.hpp"
#include "test_framework.hpp"

// Tests of bord/host/command.hpp.

TEST_CASE(cancel_token_starts_clear_and_stays_cancelled) {
    bord::host::CancelToken token{};
    CHECK(!token.cancelled());
    token.cancel();
    CHECK(token.cancelled());
}

#include <array>
#include <cstdint>
#include <limits>
#include <string>
#include <utility>
#include <vector>

using bord::host::CancelToken;
using bord::host::CommandSpec;
using bord::host::Invocation;
using bord::host::ParamSpec;
using Pairs = std::vector<std::pair<std::string, std::string>>;

namespace {

bool near(const double a, const double b) noexcept {
    return a - b < 1e-9 && b - a < 1e-9;
}

CommandSpec sample_command() {
    CommandSpec spec{};
    spec.name = "scan";
    spec.params.push_back(ParamSpec::path("root", "Folder to scan", "/tmp"));
    spec.params.push_back(ParamSpec::integer("depth", "Depth", 3, 1, 64));
    spec.params.push_back(ParamSpec::flag("hidden", "Hidden files"));
    spec.params.push_back(ParamSpec::number("ratio", "Ratio", 0.5));
    spec.params.push_back(ParamSpec::choice("mode", "Mode", {"fast", "deep"}));
    spec.params.push_back(ParamSpec::text("tag", "Tag"));
    return spec;
}

takt::Status run_make(const CommandSpec& spec, const Pairs& values, Invocation& out, std::string& error) {
    static const CancelToken token{};
    return bord::host::make_invocation(spec, takt::Span<const std::pair<std::string, std::string>>{values}, token,
                                       out, error);
}

}  // namespace

TEST_CASE(invocation_fills_defaults) {
    const CommandSpec spec{sample_command()};
    Invocation inv{};
    std::string error{};
    REQUIRE(run_make(spec, {}, inv, error) == takt::Status::kOk);
    CHECK(inv.values().size() == 6U);
    CHECK(inv.text("root") == "/tmp");
    CHECK(inv.integer("depth") == 3);
    CHECK(!inv.flag("hidden"));
    CHECK(near(inv.number("ratio"), 0.5));
    CHECK(inv.text("mode") == "fast");
    CHECK(inv.text("tag").empty());
    CHECK(inv.text("nope").empty());
    CHECK(inv.integer("nope") == 0);
}

TEST_CASE(invocation_unknown_name_is_not_found) {
    const CommandSpec spec{sample_command()};
    Invocation inv{};
    std::string error{};
    CHECK(run_make(spec, Pairs{{"foo", "1"}}, inv, error) == takt::Status::kNotFound);
    CHECK(error == "Unknown parameter: foo.");
}

TEST_CASE(invocation_flag_spellings) {
    const CommandSpec spec{sample_command()};
    const std::array<const char*, 5U> on{"true", "TRUE", "1", "yes", "On"};
    const std::array<const char*, 5U> off{"false", "False", "0", "no", "OFF"};
    for (const char* const word : on) {
        Invocation inv{};
        std::string error{};
        REQUIRE(run_make(spec, Pairs{{"hidden", word}}, inv, error) == takt::Status::kOk);
        CHECK(inv.flag("hidden"));
        CHECK(inv.text("hidden") == "true");
    }
    for (const char* const word : off) {
        Invocation inv{};
        std::string error{};
        REQUIRE(run_make(spec, Pairs{{"hidden", word}}, inv, error) == takt::Status::kOk);
        CHECK(!inv.flag("hidden"));
        CHECK(inv.text("hidden") == "false");
    }
    Invocation inv{};
    std::string error{};
    CHECK(run_make(spec, Pairs{{"hidden", "maybe"}}, inv, error) == takt::Status::kInvalidArgument);
    CHECK(error == "Hidden files must be true or false.");
}

// The range of a number may be one of whole numbers, and may have one side only.
TEST_CASE(invocation_number_with_one_bound) {
    CommandSpec spec{};
    spec.name = "c";
    spec.params.push_back(bord::host::ParamSpec::number("rate", "Rate", 1.0));
    spec.params.back().min = std::numeric_limits<std::int64_t>::min();
    spec.params.back().max = 5;
    Invocation inv{};
    std::string error{};
    CHECK(run_make(spec, Pairs{{"rate", "7"}}, inv, error) == takt::Status::kInvalidArgument);
    CHECK(error == "Rate must be at most 5.");
    CHECK(run_make(spec, Pairs{{"rate", "-10000000000000"}}, inv, error) == takt::Status::kOk);
}

TEST_CASE(invocation_integer_checks) {
    const CommandSpec spec{sample_command()};
    Invocation inv{};
    std::string error{};
    CHECK(run_make(spec, Pairs{{"depth", "0"}}, inv, error) == takt::Status::kInvalidArgument);
    CHECK(error == "Depth must be between 1 and 64.");
    CHECK(run_make(spec, Pairs{{"depth", "65"}}, inv, error) == takt::Status::kInvalidArgument);
    CHECK(run_make(spec, Pairs{{"depth", "x"}}, inv, error) == takt::Status::kInvalidArgument);
    CHECK(error == "Depth must be a whole number.");
    CHECK(run_make(spec, Pairs{{"depth", ""}}, inv, error) == takt::Status::kInvalidArgument);
    CHECK(run_make(spec, Pairs{{"depth", "99999999999999999999"}}, inv, error) == takt::Status::kInvalidArgument);
    CHECK(run_make(spec, Pairs{{"depth", "64"}}, inv, error) == takt::Status::kOk);
    CHECK(inv.integer("depth") == 64);
    CHECK(run_make(spec, Pairs{{"depth", "-0"}}, inv, error) == takt::Status::kInvalidArgument);
}

TEST_CASE(invocation_integer_without_range_accepts_any) {
    CommandSpec spec{};
    spec.params.push_back(ParamSpec::integer("n", "N", 0, 0, 0));
    Invocation inv{};
    std::string error{};
    REQUIRE(run_make(spec, Pairs{{"n", "-9223372036854775808"}}, inv, error) == takt::Status::kOk);
    CHECK(inv.integer("n") == INT64_MIN);
}

TEST_CASE(invocation_choice_and_required) {
    CommandSpec spec{sample_command()};
    spec.params[0].required = true;
    Invocation inv{};
    std::string error{};
    CHECK(run_make(spec, Pairs{{"mode", "slow"}}, inv, error) == takt::Status::kInvalidArgument);
    CHECK(error == "Mode must be one of: fast, deep.");
    CHECK(run_make(spec, Pairs{{"mode", "deep"}}, inv, error) == takt::Status::kOk);
    CHECK(inv.text("mode") == "deep");
    CHECK(run_make(spec, Pairs{{"root", ""}}, inv, error) == takt::Status::kInvalidArgument);
    CHECK(error == "Folder to scan must not be empty.");
}

TEST_CASE(invocation_number_parse) {
    const CommandSpec spec{sample_command()};
    Invocation inv{};
    std::string error{};
    REQUIRE(run_make(spec, Pairs{{"ratio", "-2.25"}}, inv, error) == takt::Status::kOk);
    CHECK(near(inv.number("ratio"), -2.25));
    REQUIRE(run_make(spec, Pairs{{"ratio", "+7"}}, inv, error) == takt::Status::kOk);
    CHECK(near(inv.number("ratio"), 7.0));
    CHECK(run_make(spec, Pairs{{"ratio", "abc"}}, inv, error) == takt::Status::kInvalidArgument);
    CHECK(error == "Ratio must be a number.");
    CHECK(run_make(spec, Pairs{{"ratio", "1e3"}}, inv, error) == takt::Status::kInvalidArgument);
    CHECK(run_make(spec, Pairs{{"ratio", "."}}, inv, error) == takt::Status::kInvalidArgument);
    CHECK(run_make(spec, Pairs{{"ratio", "1.2.3"}}, inv, error) == takt::Status::kInvalidArgument);
}

TEST_CASE(number_default_round_trips) {
    const ParamSpec spec{ParamSpec::number("x", "X", 0.125)};
    CHECK(spec.default_value == "0.125");
    CommandSpec cmd{};
    cmd.params.push_back(spec);
    Invocation inv{};
    std::string error{};
    REQUIRE(run_make(cmd, {}, inv, error) == takt::Status::kOk);
    CHECK(near(inv.number("x"), 0.125));
}

TEST_CASE(invocation_to_arguments) {
    const CommandSpec spec{sample_command()};
    Invocation inv{};
    std::string error{};
    REQUIRE(run_make(spec, Pairs{{"hidden", "yes"}, {"depth", "5"}}, inv, error) == takt::Status::kOk);
    std::vector<std::string> args{};
    inv.to_arguments(args);
    REQUIRE(args.size() == 6U);
    CHECK(args[0] == "--root=/tmp");
    CHECK(args[1] == "--depth=5");
    CHECK(args[2] == "--hidden");
    CHECK(args[3] == "--ratio=0.5");
    CHECK(args[4] == "--mode=fast");
    CHECK(args[5] == "--tag=");
    REQUIRE(run_make(spec, {}, inv, error) == takt::Status::kOk);
    args.clear();
    inv.to_arguments(args);
    CHECK(args.size() == 5U);
}

TEST_CASE(invocation_cancel_reflects_token) {
    const CommandSpec spec{sample_command()};
    const Invocation fresh{};
    CHECK(!fresh.cancel().cancelled());
    CancelToken token{};
    Invocation inv{};
    std::string error{};
    const Pairs none{};
    REQUIRE(bord::host::make_invocation(spec, takt::Span<const std::pair<std::string, std::string>>{none}, token,
                                        inv, error) == takt::Status::kOk);
    CHECK(!inv.cancel().cancelled());
    token.cancel();
    CHECK(inv.cancel().cancelled());
}

TEST_CASE(to_arguments_tells_flags_from_text_that_reads_true) {
    bord::host::CommandSpec spec{};
    spec.name = "c";
    spec.params.push_back(bord::host::ParamSpec::flag("force", "Force", true));
    spec.params.push_back(bord::host::ParamSpec::text("word", "Word", "true"));
    spec.params.push_back(bord::host::ParamSpec::flag("quiet", "Quiet", false));
    const bord::host::CancelToken token{};
    bord::host::Invocation inv{};
    std::string error{};
    REQUIRE(bord::host::make_invocation(spec, {}, token, inv, error) == takt::Status::kOk);
    std::vector<std::string> args{};
    inv.to_arguments(args);
    REQUIRE(args.size() == 2U);
    CHECK(args[0] == "--force");
    CHECK(args[1] == "--word=true");
}
