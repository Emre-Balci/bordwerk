/// @file process.hpp
/// @brief Running another program and reading its output (POSIX). Blocking: call from workers only.

#ifndef BORD_CLI_PROCESS_HPP
#define BORD_CLI_PROCESS_HPP

#include <atomic>
#include <cstddef>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "takt/core/status.hpp"
#include "takt/time/clock.hpp"

namespace bord::cli {

static_assert(std::atomic<bool>::is_always_lock_free);

/// Receives the child's output line by line (stdout and stderr merged, in arrival order), without the line end.
/// A line longer than ProcessOptions::max_line is delivered in pieces.
using LineSink = std::function<void(std::string_view line)>;

struct ProcessOptions final {
    const std::atomic<bool>* cancel{nullptr};  ///< polled every 50 ms; when set the child is stopped (see run_process)
    takt::Duration timeout{0};               ///< 0: none; else the child is stopped when it runs longer
    std::size_t max_output{8U << 20U};         ///< bytes read at most; more output is discarded (the child keeps going)
    std::size_t max_line{4096U};
    std::string working_directory{};           ///< empty: the parent's
    bool drop_errors{false};                   ///< stderr goes to /dev/null, for output that is read by a program
    /// Called once when the child is to be stopped but may not be signalled: it runs as another user (sudo).
    std::function<void()> on_refused{};
};

struct ProcessResult final {
    int exit_code{-1};          ///< the exit status, or -1 when killed by a signal
    int signal{0};              ///< the signal that ended it, else 0
    bool truncated{false};      ///< output went past max_output
};

/// Runs @p argv (argv[0] looked up in PATH, as execvp does) with stdin from /dev/null and its stdout and stderr on a
/// pipe, calling @p sink for every line, until it ends. What it has started and left running is not stopped then, but
/// the pipe is closed: a daemon needs its output redirected, or its next line ends it (SIGPIPE).
///
/// A line that is longer than ProcessOptions::max_line comes in pieces. Of one that writes over itself with '\r', a
/// progress bar, only what it ends as is kept then.
///
/// The child is in a session of its own, without a terminal: a program that asks for a password (sudo, ssh, git) fails
/// with a message of its own instead of waiting for an answer nobody can give, or writing over bordwerk's screen.
///
/// Stopping (cancel or timeout): SIGTERM to the child's process group, on Linux to its whole session, so what it has
/// started stops too, then SIGKILL to what is left after 2 s. Output is read until then: a program may say how it
/// cleans up. One that may not be signalled (ProcessOptions::on_refused) is waited for, however long it takes: it would
/// come to a stop in the middle of its work if nobody read its output.
/// @return kOk when it ran to the end (whatever its exit code: see @p result); kInterrupted when cancelled (when that
/// was so before, nothing is started); kTimeout on timeout; kNotFound when argv[0] cannot be found or executed;
/// kInvalidArgument for an empty argv; kSystemError when spawning fails.
[[nodiscard]] takt::Status run_process(const std::vector<std::string>& argv, const ProcessOptions& options,
                                         const LineSink& sink, ProcessResult& result) noexcept;

/// Runs @p argv like run_process() and collects its whole output in @p out: the lines as they are, however long, joined
/// with '\n'.
[[nodiscard]] takt::Status capture_process(const std::vector<std::string>& argv, const ProcessOptions& options,
                                             std::string& out, ProcessResult& result) noexcept;

}  // namespace bord::cli

#endif  // BORD_CLI_PROCESS_HPP
