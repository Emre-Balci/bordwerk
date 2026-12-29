// bordwerk-demo: a sample host. It registers a few commands, metrics read from /proc, a file action and milestones,
// logs through a bord::log::Logger that bordwerk shows in its log panel, then hands the terminal to bordwerk. A real host
// does the same from its own `tui` subcommand.

#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "takt/containers/span.hpp"
#include "takt/core/status.hpp"
#include "takt/file/whole_file.hpp"
#include "takt/numeric/number_text.hpp"
#include "bord/app/about.hpp"
#include "bord/app/app.hpp"
#include "bord/host/command.hpp"
#include "bord/host/registry.hpp"
#include "bord/log/logger.hpp"
#include "bord/log/source.hpp"

namespace {

/// The demo's log: any thread may write to it (the commands' and metrics' workers do); bordwerk drains it into the log
/// panel each frame (AppOptions::log_sources).
bord::log::Logger<1024U> g_log{};  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables): static storage

using bord::host::CommandSpec;
using bord::host::Invocation;
using bord::host::MetricKind;
using bord::host::MetricSample;
using bord::host::MetricSpec;
using bord::host::Output;
using bord::host::ParamSpec;

/// Reads a small /proc file into @p out. /proc files report size 0, so a fixed buffer is used.
[[nodiscard]] bool read_proc(const char* const path, std::string& out) noexcept {
    std::array<char, 8192U> buffer{};
    const takt::Result<std::size_t> size{takt::read_text_file(path, takt::Span<char>{buffer.data(), buffer.size()})};
    if (!size.has_value()) {
        return false;
    }
    out.assign(buffer.data(), size.value());
    return true;
}

/// The number after "key:" in /proc/meminfo-style text, in the file's unit.
[[nodiscard]] double field(const std::string& text, const std::string_view key) noexcept {
    const std::size_t at{text.find(key)};
    if (at == std::string::npos) {
        return 0.0;
    }
    std::size_t begin{at + key.size()};
    while ((begin < text.size()) && ((text[begin] == ' ') || (text[begin] == ':'))) {
        ++begin;
    }
    std::size_t end{begin};
    while ((end < text.size()) && (text[end] >= '0') && (text[end] <= '9')) {
        ++end;
    }
    double value{0.0};
    const std::string_view digits{std::string_view{text}.substr(begin, end - begin)};
    static_cast<void>(takt::parse_number(takt::Span<const char>{digits.data(), digits.size()}, value));
    return value;
}

void add_commands(bord::host::Registry& registry) noexcept {
    CommandSpec hello{};
    hello.name = "hello";
    hello.title = "Say hello";
    hello.summary = "Greets someone, a few times";
    hello.group = "Basics";
    hello.icon = U'☺';
    hello.params.push_back(ParamSpec::text("name", "Name", "world"));
    hello.params.push_back(ParamSpec::integer("times", "Times", 3, 1, 20));
    hello.params.push_back(ParamSpec::flag("shout", "Shout"));
    hello.run = [](const Invocation& in, Output& out) noexcept {
        const std::int64_t times{in.integer("times")};
        for (std::int64_t i{0}; i < times; ++i) {
            if (in.cancel().cancelled()) {
                return takt::Status::kInterrupted;
            }
            std::string line{in.flag("shout") ? "HELLO, " : "Hello, "};
            line += in.text("name");
            line += '!';
            out.line(line);
            g_log.debug("hello: greeted {} ({} of {})", in.text("name"), i + 1, times);
            out.progress(static_cast<float>(i + 1) / static_cast<float>(times));
            std::this_thread::sleep_for(std::chrono::milliseconds{300});
        }
        return takt::Status::kOk;
    };
    static_cast<void>(registry.add_command(std::move(hello)));

    CommandSpec count{};
    count.name = "count";
    count.title = "Count down";
    count.summary = "A long task with progress you can cancel";
    count.group = "Basics";
    count.icon = U'⏱';
    count.params.push_back(ParamSpec::integer("from", "From", 10, 1, 100));
    count.params.push_back(ParamSpec::choice("speed", "Speed", {"slow", "fast"}, "fast"));
    count.run = [](const Invocation& in, Output& out) noexcept {
        const std::int64_t from{in.integer("from")};
        const std::chrono::milliseconds pause{(in.text("speed") == "slow") ? 800 : 200};
        for (std::int64_t i{from}; i > 0; --i) {
            if (in.cancel().cancelled()) {
                out.line("Cancelled.");
                g_log.warn("count: cancelled at {}", i);
                return takt::Status::kInterrupted;
            }
            out.line(std::to_string(i) + "...");
            out.progress(static_cast<float>(from - i + 1) / static_cast<float>(from), "counting");
            std::this_thread::sleep_for(pause);
        }
        out.line("Lift-off!");
        g_log.info("count: lift-off after {} steps", from);
        return takt::Status::kOk;
    };
    static_cast<void>(registry.add_command(std::move(count)));

    CommandSpec burst{};
    burst.name = "burst";
    burst.title = "Log a burst";
    burst.summary = "Writes lines of every level to the log, to try its search and filters";
    burst.group = "Basics";
    burst.icon = U'≡';
    burst.params.push_back(ParamSpec::integer("lines", "Lines", 60, 1, 1000));
    burst.run = [](const Invocation& in, Output& out) noexcept {
        static constexpr std::array<std::string_view, 6U> kSubsystems{
            {"disk", "network", "cache", "scheduler", "auth", "ui"}};
        const std::int64_t lines{in.integer("lines")};
        for (std::int64_t i{0}; (i < lines) && !in.cancel().cancelled(); ++i) {
            const char* const subsystem{kSubsystems[static_cast<std::size_t>(i) % kSubsystems.size()].data()};
            switch (i % 9) {
                case 0:
                    g_log.trace("{}: poll {} took {} us", subsystem, i, 40 + (i % 7));
                    break;
                case 1:
                case 2:
                    g_log.debug("{}: state {} -> {}", subsystem, i, i + 1);
                    break;
                case 3:
                case 4:
                case 5:
                    g_log.info("{}: request {} done", subsystem, i);
                    break;
                case 6:
                case 7:
                    g_log.warn("{}: slow answer ({} ms) for request {}", subsystem, 200 + i, i);
                    break;
                default:
                    g_log.error("{}: request {} failed, retrying", subsystem, i);
                    break;
            }
            if ((i % 20) == 19) {
                std::this_thread::sleep_for(std::chrono::milliseconds{50});
            }
        }
        g_log.fatal("burst: this FATAL line is only a demonstration");
        out.line("Wrote " + std::to_string(lines + 1) + " lines to the log: Ctrl+G to search and filter them.");
        return takt::Status::kOk;
    };
    static_cast<void>(registry.add_command(std::move(burst)));

    CommandSpec fail{};
    fail.name = "fail";
    fail.title = "Fail on purpose";
    fail.summary = "Shows how an error looks";
    fail.icon = U'✗';
    fail.confirm = true;
    fail.run = [](const Invocation& /*in*/, Output& out) noexcept {
        out.line("error: something went wrong (on purpose)");
        g_log.error("fail: returning kSystemError on purpose");
        return takt::Status::kSystemError;
    };
    static_cast<void>(registry.add_command(std::move(fail)));
}

void add_metrics(bord::host::Registry& registry) noexcept {
    MetricSpec load{};
    load.name = "load";
    load.title = "Load (1 min)";
    load.kind = MetricKind::kValue;
    load.warn_at = 4.0;
    load.bad_at = 8.0;
    load.period_ms = 1000U;
    load.sample = [](MetricSample& s) noexcept {
        std::string text{};
        if (!read_proc("/proc/loadavg", text)) {
            return takt::Status::kNotFound;
        }
        const std::string_view first{std::string_view{text}.substr(0U, text.find(' '))};
        return takt::parse_number(takt::Span<const char>{first.data(), first.size()}, s.value);
    };
    static_cast<void>(registry.add_metric(std::move(load)));

    MetricSpec memory{};
    memory.name = "memory.used";
    memory.title = "Memory used";
    memory.unit = "%";
    memory.kind = MetricKind::kGauge;
    memory.min = 0.0;
    memory.max = 100.0;
    memory.warn_at = 80.0;
    memory.bad_at = 95.0;
    memory.period_ms = 1000U;
    memory.sample = [](MetricSample& s) noexcept {
        std::string text{};
        if (!read_proc("/proc/meminfo", text)) {
            return takt::Status::kNotFound;
        }
        const double total{field(text, "MemTotal")};
        const double available{field(text, "MemAvailable")};
        if (total <= 0.0) {
            return takt::Status::kInvalidArgument;
        }
        s.value = 100.0 * (total - available) / total;
        g_log.trace("memory.used sampled: {} %", s.value);
        if (s.value >= 80.0) {
            g_log.warn("memory.used is high: {} %", s.value);
        }
        return takt::Status::kOk;
    };
    static_cast<void>(registry.add_metric(std::move(memory)));

    MetricSpec switches{};
    switches.name = "context.switches";
    switches.title = "Context switches";
    switches.kind = MetricKind::kCounter;
    switches.period_ms = 1000U;
    switches.sample = [](MetricSample& s) noexcept {
        std::string text{};
        if (!read_proc("/proc/stat", text)) {
            return takt::Status::kNotFound;
        }
        s.value = field(text, "ctxt");
        return takt::Status::kOk;
    };
    static_cast<void>(registry.add_metric(std::move(switches)));

    MetricSpec kernel{};
    kernel.name = "kernel";
    kernel.title = "Kernel";
    kernel.kind = MetricKind::kText;
    kernel.period_ms = 60000U;
    kernel.sample = [](MetricSample& s) noexcept {
        std::string text{};
        if (!read_proc("/proc/sys/kernel/osrelease", text)) {
            return takt::Status::kNotFound;
        }
        while (!text.empty() && ((text.back() == '\n') || (text.back() == ' '))) {
            text.pop_back();
        }
        s.text = text;
        return takt::Status::kOk;
    };
    static_cast<void>(registry.add_metric(std::move(kernel)));
}

void add_file_actions(bord::host::Registry& registry) noexcept {
    bord::host::FileActionSpec size{};
    size.name = "sum";
    size.title = "Sum the sizes";
    size.applies = bord::host::Applies::kFiles;
    size.confirm = false;
    size.run = [](const takt::Span<const std::string> paths, Output& out) noexcept {
        out.line("Selected " + std::to_string(paths.size()) + " file(s):");
        for (const std::string& path : paths) {
            out.line("  " + path);
        }
        return takt::Status::kOk;
    };
    static_cast<void>(registry.add_file_action(std::move(size)));
}

void add_milestones(bord::host::Registry& registry) noexcept {
    bord::host::MilestoneSpec first{};
    first.name = "first-hello";
    first.title = "Polite";
    first.description = "Say hello once";
    first.badge = U'☺';
    first.target = "hello";
    first.threshold = 1.0;
    static_cast<void>(registry.add_milestone(std::move(first)));

    bord::host::MilestoneSpec counter{};
    counter.name = "launch-crew";
    counter.title = "Launch crew";
    counter.description = "Count down three times";
    counter.badge = U'🚀';
    counter.target = "count";
    counter.threshold = 3.0;
    static_cast<void>(registry.add_milestone(std::move(counter)));
}

}  // namespace

int main(const int argc, const char* const* const argv) {
    const std::vector<std::string_view> args{argv + 1, argv + argc};
    if (!args.empty() && ((args[0] == "--version") || (args[0] == "version"))) {
        std::string art{};
        if (bord::app::banner("BORDWERK", art) == takt::Status::kOk) {
            std::printf("%s", art.c_str());
        }
        const std::string version{bord::app::version()};
        std::printf("\nbordwerk %s\n", version.c_str());
        return 0;
    }
    bord::host::Registry registry{"bordwerk Demo", "A tour of the terminal front end"};
    add_commands(registry);
    add_metrics(registry);
    add_file_actions(registry);
    add_milestones(registry);

    bord::app::AppOptions options{};
    options.log_sources.push_back(bord::log::log_source(g_log));
    g_log.info("bordwerk-demo started: {} commands, {} metrics", registry.commands().size(), registry.metrics().size());
    const takt::Status status{bord::app::run(registry, options)};
    if (status == takt::Status::kNotSupported) {
        std::fprintf(stderr, "bordwerk-demo: needs a terminal (standard input and output must be a TTY)\n");
        return 2;
    }
    if (status != takt::Status::kOk) {
        std::fprintf(stderr, "bordwerk-demo: %s\n", takt::to_string(status));
        return 1;
    }
    return 0;
}
