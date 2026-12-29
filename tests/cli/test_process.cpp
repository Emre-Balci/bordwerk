#include "test_framework.hpp"

// Tests of bord/cli/process.hpp.

#include <stdlib.h>  // NOLINT(modernize-deprecated-headers): mkdtemp is POSIX
#include <sys/wait.h>
#include <unistd.h>
#if defined(__linux__)
#include <pty.h>
#endif

#include <atomic>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "../refused_calls.hpp"
#include "bord/cli/process.hpp"

using namespace bord::cli;
using takt::Status;

namespace {

Status run_script(const std::string& script, const ProcessOptions& options, std::vector<std::string>& lines,
                  ProcessResult& result) {
    const LineSink sink{[&lines](const std::string_view line) noexcept { lines.emplace_back(line); }};
    return run_process({"/bin/sh", "-c", script}, options, sink, result);
}

double seconds_since(const std::chrono::steady_clock::time_point start) {
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
}

}  // namespace

TEST_CASE(process_lines_in_order_and_cr_stripped) {
    std::vector<std::string> lines{};
    ProcessResult result{};
    CHECK(run_script("printf 'one\\r\\ntwo\\n\\nlast'", ProcessOptions{}, lines, result) == Status::kOk);
    CHECK(lines.size() == 4U);
    CHECK(lines.size() == 4U && lines[0] == "one");
    CHECK(lines.size() == 4U && lines[1] == "two");
    CHECK(lines.size() == 4U && lines[2].empty());
    CHECK(lines.size() == 4U && lines[3] == "last");
    CHECK(result.exit_code == 0);
    CHECK(result.signal == 0);
    CHECK(!result.truncated);
}

TEST_CASE(process_long_line_is_split) {
    std::vector<std::string> lines{};
    ProcessResult result{};
    ProcessOptions options{};
    options.max_line = 4U;
    CHECK(run_script("echo abcdefghij", options, lines, result) == Status::kOk);
    CHECK(lines.size() == 3U);
    CHECK(lines.size() == 3U && lines[0] == "abcd");
    CHECK(lines.size() == 3U && lines[1] == "efgh");
    CHECK(lines.size() == 3U && lines[2] == "ij");
}

TEST_CASE(process_merges_stderr) {
    std::vector<std::string> lines{};
    ProcessResult result{};
    CHECK(run_script("echo out; echo err 1>&2", ProcessOptions{}, lines, result) == Status::kOk);
    CHECK(lines.size() == 2U);
    CHECK(lines.size() == 2U && lines[0] == "out");
    CHECK(lines.size() == 2U && lines[1] == "err");
}

TEST_CASE(process_exit_code) {
    std::vector<std::string> lines{};
    ProcessResult result{};
    CHECK(run_script("exit 3", ProcessOptions{}, lines, result) == Status::kOk);
    CHECK(result.exit_code == 3);
    CHECK(result.signal == 0);
}

TEST_CASE(process_killed_by_signal) {
    std::vector<std::string> lines{};
    ProcessResult result{};
    CHECK(run_script("kill -9 $$", ProcessOptions{}, lines, result) == Status::kOk);
    CHECK(result.exit_code == -1);
    CHECK(result.signal == 9);
}

TEST_CASE(process_stdin_is_empty) {
    std::vector<std::string> lines{};
    ProcessResult result{};
    CHECK(run_script("cat; echo done", ProcessOptions{}, lines, result) == Status::kOk);
    CHECK(lines.size() == 1U);
    CHECK(lines.size() == 1U && lines[0] == "done");
}

TEST_CASE(process_not_found_and_bad_arguments) {
    std::vector<std::string> lines{};
    ProcessResult result{};
    const LineSink sink{[&lines](const std::string_view line) noexcept { lines.emplace_back(line); }};
    CHECK(run_process({"/no/such/program-xyz"}, ProcessOptions{}, sink, result) == Status::kNotFound);
    CHECK(run_process({"no-such-program-xyz"}, ProcessOptions{}, sink, result) == Status::kNotFound);
    CHECK(run_process({}, ProcessOptions{}, sink, result) == Status::kInvalidArgument);
    CHECK(run_script("exit 127", ProcessOptions{}, lines, result) == Status::kNotFound);
}

TEST_CASE(process_cancel_stops_it) {
    std::atomic<bool> cancel{false};
    ProcessOptions options{};
    options.cancel = &cancel;
    std::thread setter{[&cancel]() noexcept {
        std::this_thread::sleep_for(std::chrono::milliseconds{100});
        cancel.store(true);
    }};
    std::vector<std::string> lines{};
    ProcessResult result{};
    const auto start{std::chrono::steady_clock::now()};
    const Status status{run_script("sleep 5", options, lines, result)};
    setter.join();
    CHECK(status == Status::kInterrupted);
    CHECK(seconds_since(start) < 3.0);
    CHECK(result.signal == 15);
}

TEST_CASE(process_timeout) {
    ProcessOptions options{};
    options.timeout = std::chrono::milliseconds{200};
    std::vector<std::string> lines{};
    ProcessResult result{};
    const auto start{std::chrono::steady_clock::now()};
    CHECK(run_script("echo started; sleep 5", options, lines, result) == Status::kTimeout);
    CHECK(seconds_since(start) < 3.0);
    CHECK(lines.size() == 1U);
}

TEST_CASE(process_stops_grandchildren) {
    ProcessOptions options{};
    options.timeout = std::chrono::milliseconds{200};
    std::vector<std::string> lines{};
    ProcessResult result{};
    const auto start{std::chrono::steady_clock::now()};
    CHECK(run_script("sleep 30 & wait", options, lines, result) == Status::kTimeout);
    CHECK(seconds_since(start) < 3.0);
}

// A shell ends at once when it is told to stop. What it has started may have to clean up, and gets the time too.
TEST_CASE(process_stop_waits_for_what_a_shell_started) {
    ProcessOptions options{};
    options.timeout = std::chrono::milliseconds{300};
    std::vector<std::string> lines{};
    ProcessResult result{};
    const std::string tool{"trap 'sleep 0.2; echo cleaned; exit 0' TERM; echo ready; while :; do sleep 0.02; done"};
    const auto start{std::chrono::steady_clock::now()};
    CHECK(run_script("sh -c \"" + tool + "\"; true", options, lines, result) == Status::kTimeout);
    CHECK(seconds_since(start) < 2.5);
    REQUIRE(lines.size() >= 2U);  // some shells add a line about the signal
    CHECK(lines.front() == "ready");
    CHECK(lines.back() == "cleaned");
}

// One that does not end is killed when the time is over, whoever started it.
TEST_CASE(process_stop_kills_what_does_not_end) {
    ProcessOptions options{};
    options.timeout = std::chrono::milliseconds{100};
    std::vector<std::string> lines{};
    ProcessResult result{};
    const auto start{std::chrono::steady_clock::now()};
    CHECK(run_script("sh -c \"trap '' TERM; echo \\$\\$; while :; do sleep 0.05; done\"; true", options, lines, result) ==
          Status::kTimeout);
    CHECK(seconds_since(start) >= 1.9);
    CHECK(seconds_since(start) < 6.0);
    REQUIRE(lines.size() == 1U);
    const pid_t left{static_cast<pid_t>(std::strtol(lines.front().c_str(), nullptr, 10))};
    REQUIRE(left > 1);
    bool gone{false};
    for (int i{0}; (i < 200) && !gone; ++i) {
        gone = ::kill(left, 0) != 0;  // init reaps it
        std::this_thread::sleep_for(std::chrono::milliseconds{10});
    }
    CHECK(gone);
}

// A program that writes a lot fills the pipe. It can only clean up when it is still read while it is stopped.
TEST_CASE(process_output_is_read_while_it_stops) {
    std::atomic<bool> cancel{false};
    ProcessOptions options{};
    options.cancel = &cancel;
    std::string last{};
    std::size_t count{0U};
    const LineSink sink{[&](const std::string_view line) noexcept {
        ++count;
        last = line;
        cancel.store(count > 2000U);
    }};
    ProcessResult result{};
    // What it says while it cleans up, about 200 KiB, is more than a pipe holds.
    const std::string clean_up{"i=0; while [ $i -lt 10000 ]; do echo removing a file; i=$((i+1)); done; echo cleaned"};
    const std::string script{"trap '" + clean_up + "; exit 3' TERM; while :; do echo a line of a long listing; done"};
    CHECK(run_process({"/bin/sh", "-c", script}, options, sink, result) == Status::kInterrupted);
    CHECK(last == "cleaned");
    CHECK(result.exit_code == 3);
}

// A progress bar writes over its line for as long as it takes: that is one line, and its end is what counts. Pieces of
// other long lines end with a whole character.
TEST_CASE(process_long_lines_stay_readable) {
    std::vector<std::string> lines{};
    ProcessResult result{};
    const std::string bar{"i=0; while [ $i -le 400 ]; do printf '\\rdownloading big.iso %d of 400' $i; i=$((i+1)); done"};
    CHECK(run_script(bar + "; echo; echo done", ProcessOptions{}, lines, result) == Status::kOk);
    REQUIRE(lines.size() == 2U);
    CHECK(lines[0].size() < 4096U);
    CHECK(lines[0].substr(lines[0].rfind('\r') + 1U) == "downloading big.iso 400 of 400");
    CHECK(lines[1] == "done");

    lines.clear();
    ProcessOptions options{};
    options.max_line = 8U;
    CHECK(run_script("echo 'aççççççç€€€'", options, lines, result) == Status::kOk);
    CHECK(lines == (std::vector<std::string>{"aççç", "çççç", "€€", "€"}));
}

#if defined(__linux__)
// timeout(1) makes a process group of its own, and is stopped all the same.
TEST_CASE(process_stop_reaches_programs_that_left_the_group) {
    std::vector<std::string> lines{};
    ProcessResult result{};
    if ((run_script("timeout 1 true", ProcessOptions{}, lines, result) != Status::kOk) || (result.exit_code != 0)) {
        std::printf("  (skipped: there is no timeout(1) here)\n");
        return;
    }
    lines.clear();
    ProcessOptions options{};
    options.timeout = std::chrono::milliseconds{400};
    const auto start{std::chrono::steady_clock::now()};
    CHECK(run_script("timeout 40 sh -c 'echo $$; while :; do sleep 0.05; done'; true", options, lines, result) ==
          Status::kTimeout);
    CHECK(seconds_since(start) < 10.0);
    REQUIRE(!lines.empty());
    const pid_t left{static_cast<pid_t>(std::strtol(lines.front().c_str(), nullptr, 10))};
    REQUIRE(left > 1);
    bool gone{false};
    for (int i{0}; (i < 200) && !gone; ++i) {
        gone = ::kill(left, 0) != 0;
        std::this_thread::sleep_for(std::chrono::milliseconds{10});
    }
    CHECK(gone);
}

// A program that runs as another user (sudo) cannot be stopped. It is waited for, and its output is read: otherwise it
// would come to a stop when the pipe is full, and bordwerk with it.
TEST_CASE(process_that_may_not_be_stopped_is_waited_for) {
    const int code{with_refused_calls({{SYS_kill, EPERM}}, []() {
        std::vector<std::string> lines{};
        ProcessResult result{};
        ProcessOptions options{};
        options.timeout = std::chrono::milliseconds{200};
        int told{0};
        options.on_refused = [&told]() { ++told; };
        const std::string script{
            "echo begun; sleep 3; i=0; while [ $i -lt 6000 ]; do echo a line after the stop; i=$((i+1)); done; echo end"};
        if (run_script(script, options, lines, result) != Status::kTimeout) {
            return 1;
        }
        return ((told == 1) && (lines.size() == 6002U) && (lines.back() == "end") && (result.exit_code == 0)) ? 0 : 2;
    })};
    if (code == 77) {
        std::printf("  (skipped: this system does not let a test refuse system calls)\n");
        return;
    }
    CHECK(code == 0);
}
#endif

#if defined(__linux__)
// What a host has blocked or ignored is not passed on, or the child would not learn that it is to stop.
TEST_CASE(process_child_hears_the_signals_that_the_host_does_not) {
    sigset_t blocked{};
    sigset_t before{};
    CHECK(::sigemptyset(&blocked) == 0);
    CHECK(::sigaddset(&blocked, SIGTERM) == 0);
    REQUIRE(::pthread_sigmask(SIG_BLOCK, &blocked, &before) == 0);
    const auto handler{::signal(SIGTERM, SIG_IGN)};
    std::string text{};
    ProcessResult result{};
    // Without a shell, which may set its signals right by itself.
    const Status status{capture_process({"grep", "-E", "^Sig(Blk|Ign)", "/proc/self/status"}, ProcessOptions{}, text,
                                        result)};
    static_cast<void>(::signal(SIGTERM, handler));
    CHECK(::pthread_sigmask(SIG_SETMASK, &before, nullptr) == 0);
    CHECK(status == Status::kOk);
    for (const char* const name : {"SigBlk:\t", "SigIgn:\t"}) {
        const std::size_t at{text.find(name)};
        REQUIRE(at != std::string::npos);
        const std::uint64_t signals{std::strtoull(text.c_str() + at + 8U, nullptr, 16)};
        CHECK((signals & (std::uint64_t{1U} << (static_cast<unsigned>(SIGTERM) - 1U))) == 0U);
    }
}
#endif

// The command has ended, but left a program running that writes without end: that is not waited for.
TEST_CASE(process_ends_although_a_program_it_left_goes_on_writing) {
    ProcessOptions options{};
    options.timeout = std::chrono::seconds{20};
    std::size_t bytes{0U};
    const LineSink sink{[&bytes](const std::string_view line) noexcept { bytes += line.size() + 1U; }};
    ProcessResult result{};
    const auto start{std::chrono::steady_clock::now()};
    CHECK(run_process({"/bin/sh", "-c", "yes & exit 4"}, options, sink, result) == Status::kOk);
    CHECK(result.exit_code == 4);
    CHECK(seconds_since(start) < 10.0);
    CHECK(!result.truncated);
    CHECK(bytes < options.max_output);
}

TEST_CASE(process_cancelled_before_does_not_start) {
    const std::atomic<bool> cancel{true};
    ProcessOptions options{};
    options.cancel = &cancel;
    char path[] = "/tmp/bord_cli_test_XXXXXX";  // NOLINT(cppcoreguidelines-avoid-c-arrays,hicpp-avoid-c-arrays,modernize-avoid-c-arrays)
    REQUIRE(::mkdtemp(path) != nullptr);
    std::vector<std::string> lines{};
    ProcessResult result{};
    CHECK(run_script("echo x > " + std::string{path} + "/begun", options, lines, result) == Status::kInterrupted);
    CHECK(::rmdir(path) == 0);   // still empty
    CHECK(result.signal == 0);  // and it was not stopped just in time either
}

TEST_CASE(process_can_drop_errors) {
    ProcessOptions options{};
    options.drop_errors = true;
    std::vector<std::string> lines{};
    ProcessResult result{};
    CHECK(run_script("echo 'warning: 7 left' 1>&2; echo 42", options, lines, result) == Status::kOk);
    CHECK(lines == (std::vector<std::string>{"42"}));
}

#if defined(__linux__)
// bordwerk runs on a terminal. The child must not have it: a password prompt would stop it, or write over the screen.
TEST_CASE(process_has_no_terminal) {
    int master{-1};
    const pid_t child{::forkpty(&master, nullptr, nullptr, nullptr)};
    REQUIRE(child >= 0);
    if (child == 0) {
        std::vector<std::string> lines{};
        ProcessResult result{};
        ProcessOptions options{};
        options.timeout = std::chrono::seconds{5};
        const bool own{::access("/dev/tty", R_OK) == 0};
        const Status status{run_script("if (: < /dev/tty) 2> /dev/null; then echo has; else echo none; fi", options,
                                       lines, result)};
        ::_exit(((status == Status::kOk) && own && (lines == std::vector<std::string>{"none"})) ? 0 : 1);
    }
    int status{0};
    CHECK(::waitpid(child, &status, 0) == child);
    CHECK(WIFEXITED(status) && (WEXITSTATUS(status) == 0));
    CHECK(::close(master) == 0);
}
#endif

TEST_CASE(process_max_output_truncates) {
    ProcessOptions options{};
    options.max_output = 100U;
    std::vector<std::string> lines{};
    ProcessResult result{};
    CHECK(run_script("i=0; while [ $i -lt 2000 ]; do echo 0123456789; i=$((i+1)); done; echo end", options, lines,
                     result) == Status::kOk);
    CHECK(result.truncated);
    CHECK(result.exit_code == 0);
    std::size_t bytes{0U};
    for (const std::string& line : lines) {
        bytes += line.size();
    }
    CHECK(bytes <= 100U);
}

TEST_CASE(process_working_directory) {
    char path[] = "/tmp/bord_cli_test_XXXXXX";  // NOLINT(cppcoreguidelines-avoid-c-arrays,hicpp-avoid-c-arrays,modernize-avoid-c-arrays)
    CHECK(::mkdtemp(path) != nullptr);
    ProcessOptions options{};
    options.working_directory = path;
    std::string out{};
    ProcessResult result{};
    CHECK(capture_process({"/bin/sh", "-c", "pwd"}, options, out, result) == Status::kOk);
    CHECK(out.find("bord_cli_test_") != std::string::npos);
    options.working_directory = "/no/such/dir/xyz";
    CHECK(capture_process({"/bin/sh", "-c", "pwd"}, options, out, result) != Status::kOk);
    CHECK(::rmdir(path) == 0);
}

TEST_CASE(process_capture_joins_lines) {
    std::string out{"old"};
    ProcessResult result{};
    CHECK(capture_process({"/bin/sh", "-c", "echo a; echo b"}, ProcessOptions{}, out, result) == Status::kOk);
    CHECK(out == "a\nb");
}

// A long line stays one line: a number that was cut in two would be read as a smaller one.
TEST_CASE(process_capture_keeps_long_lines_whole) {
    std::string out{};
    ProcessResult result{};
    CHECK(capture_process({"/bin/sh", "-c", "printf '%4093s123456\\nend' ''"}, ProcessOptions{}, out, result) ==
          Status::kOk);
    CHECK(out == (std::string(4093U, ' ') + "123456\nend"));
}
