// bordwerk-run <manifest.json> [--check]: gives an existing command-line program bordwerk's terminal front end, from a
// manifest that describes its commands, metrics and file actions (format: include/bord/cli/manifest.hpp).

#include <cstdio>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "takt/core/status.hpp"
#include "bord/app/about.hpp"
#include "bord/app/app.hpp"
#include "bord/cli/manifest.hpp"
#include "bord/host/registry.hpp"

namespace {

void usage() noexcept {
    std::fprintf(stderr,
                 "usage: bordwerk-run <manifest.json>          run the program's terminal front end\n"
                 "       bordwerk-run <manifest.json> --check  validate the manifest and list what it declares\n"
                 "       bordwerk-run --version\n");
}

void print_summary(const bord::host::Registry& registry) noexcept {
    std::printf("%s — %s\n", registry.app_name().c_str(), registry.tagline().c_str());
    std::printf("commands: %zu\n", registry.commands().size());
    for (const bord::host::CommandSpec& command : registry.commands()) {
        std::printf("  %-20s %zu parameter(s)  %s\n", command.name.c_str(), command.params.size(),
                    command.summary.c_str());
    }
    std::printf("metrics: %zu\n", registry.metrics().size());
    for (const bord::host::MetricSpec& metric : registry.metrics()) {
        std::printf("  %-20s every %u ms\n", metric.name.c_str(), metric.period_ms);
    }
    std::printf("file actions: %zu, milestones: %zu\n", registry.file_actions().size(),
                registry.milestones().size());
}

}  // namespace

int main(const int argc, const char* const* const argv) {
    const std::vector<std::string_view> args{argv + 1, argv + argc};
    if ((args.size() == 1U) && (args[0] == "--version")) {
        const std::string version{bord::app::version()};
        std::printf("bordwerk-run %s\n", version.c_str());
        return 0;
    }
    const bool check{(args.size() == 2U) && (args[1] == "--check")};
    if (args.empty() || (args.size() > 2U) || ((args.size() == 2U) && !check)) {
        usage();
        return 2;
    }
    std::unique_ptr<bord::host::Registry> registry{};
    std::string error{};
    const takt::Status loaded{bord::cli::load_manifest(std::string{args[0]}, registry, error)};
    if (loaded != takt::Status::kOk) {
        std::fprintf(stderr, "bordwerk-run: %s: %s (%s)\n", std::string{args[0]}.c_str(),
                     error.empty() ? "cannot load" : error.c_str(), takt::to_string(loaded));
        return 1;
    }
    if (check) {
        print_summary(*registry);
        return 0;
    }
    const takt::Status status{bord::app::run(*registry)};
    if (status == takt::Status::kNotSupported) {
        std::fprintf(stderr, "bordwerk-run: needs a terminal; try --check to validate the manifest\n");
        return 2;
    }
    if (status != takt::Status::kOk) {
        std::fprintf(stderr, "bordwerk-run: %s\n", takt::to_string(status));
        return 1;
    }
    return 0;
}
