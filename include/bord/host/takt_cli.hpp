/// @file takt_cli.hpp
/// @brief For hosts whose CLI is built on taktwerk's CommandLine: run one of its commands as a bordwerk command.
///
/// A host keeps its command handlers as they are; it declares each command's parameters once for bordwerk's form
/// (ParamSpec) and uses run_common_command() as the RunFunction:
/// @code
///   bord::host::CommandSpec scan{};
///   scan.name = "scan";
///   scan.title = "Scan disks";
///   scan.params.push_back(bord::host::ParamSpec::path("root", "Folder", "/"));
///   scan.run = bord::host::run_common_command(*cli.find("scan"));   // --root=<value> reaches the handler
///   registry.add_command(std::move(scan));
/// @endcode
/// The handler runs on a bordwerk worker thread, not the host's console thread: a host whose handlers touch state that
/// is not thread-safe must not let two of them run at once (bordwerk runs one command per runner scene, but the user can
/// open two). The CommandLine must outlive bordwerk's run().

#ifndef BORD_HOST_TAKT_CLI_HPP
#define BORD_HOST_TAKT_CLI_HPP

#include <cstddef>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "takt/cli/command_line.hpp"
#include "takt/containers/span.hpp"
#include "takt/core/status.hpp"
#include "bord/host/command.hpp"

namespace bord::host {

/// A RunFunction that calls @p command's handler with the tokens @p leading (e.g. a positional argument the
/// handler expects first), then the invocation's arguments (Invocation::to_arguments()), and forwards what it writes
/// to Output::line, one call per line (a last line without '\n' is forwarded when the handler returns).
[[nodiscard]] inline RunFunction run_common_command(const takt::Command& command,
                                                    const std::vector<std::string>& leading = {}) noexcept {
    const takt::Command* const target{&command};
    return [target, leading](const Invocation& invocation, Output& out) noexcept -> takt::Status {
        std::vector<std::string> words{leading};
        invocation.to_arguments(words);
        std::vector<std::string_view> tokens{};
        tokens.reserve(words.size());
        for (const std::string& word : words) {
            tokens.emplace_back(word);
        }
        std::string pending{};
        Output* const sink{&out};
        std::string* const buffer{&pending};
        const takt::CommandOutput command_out{[sink, buffer](const std::string_view text) noexcept {
            buffer->append(text);
            std::size_t start{0U};
            for (std::size_t guard{0U}; guard <= buffer->size(); ++guard) {
                const std::size_t end{buffer->find('\n', start)};
                if (end == std::string::npos) {
                    break;
                }
                sink->line(std::string_view{*buffer}.substr(start, end - start));
                start = end + 1U;
            }
            buffer->erase(0U, start);
        }};
        const takt::CommandArguments arguments{
            takt::Span<const std::string_view>{tokens.data(), tokens.size()}};
        const takt::Status status{target->handler(arguments, command_out)};
        if (!pending.empty()) {
            out.line(pending);
        }
        return status;
    };
}

}  // namespace bord::host

#endif  // BORD_HOST_TAKT_CLI_HPP
