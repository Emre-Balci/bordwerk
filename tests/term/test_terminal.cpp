#include <fcntl.h>
#include <poll.h>
#include <pty.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>

#include <array>
#include <chrono>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>

#include "takt/core/status.hpp"
#include "takt/time/clock.hpp"
#include "bord/term/terminal.hpp"
#include "test_framework.hpp"

// Tests of bord/term/terminal.hpp, on a pseudo-terminal.

namespace {

/// A pseudo-terminal pair; the Terminal under test gets the slave, the test plays the terminal emulator on the master.
class Pty final {
public:
    Pty() noexcept {
        winsize ws{};
        ws.ws_col = 100U;
        ws.ws_row = 30U;
        if (::openpty(&master_, &slave_, nullptr, nullptr, &ws) != 0) {
            master_ = -1;
            slave_ = -1;
        }
    }
    ~Pty() {
        if (master_ >= 0) {
            static_cast<void>(::close(master_));
        }
        if (slave_ >= 0) {
            static_cast<void>(::close(slave_));
        }
    }
    Pty(const Pty&) = delete;
    Pty& operator=(const Pty&) = delete;
    Pty(Pty&&) = delete;
    Pty& operator=(Pty&&) = delete;

    void close_master() noexcept {
        static_cast<void>(::close(master_));
        master_ = -1;
    }
    [[nodiscard]] bool ok() const noexcept {
        return master_ >= 0;
    }
    [[nodiscard]] int master() const noexcept {
        return master_;
    }
    [[nodiscard]] int slave() const noexcept {
        return slave_;
    }

    [[nodiscard]] bord::term::TerminalOptions options() const noexcept {
        bord::term::TerminalOptions options{};
        options.input_fd = slave_;
        options.output_fd = slave_;
        return options;
    }

    /// Reads from the master until @p text appears or about two seconds pass (bounded).
    [[nodiscard]] bool wait_for(const std::string& text, std::string& seen) const noexcept {
        for (std::int32_t i{0}; i < 200; ++i) {
            if (seen.find(text) != std::string::npos) {
                return true;
            }
            struct pollfd pfd {};
            pfd.fd = master_;
            pfd.events = POLLIN;
            if (::poll(&pfd, 1U, 10) > 0) {
                std::array<char, 512> buffer{};
                const ssize_t n{::read(master_, buffer.data(), buffer.size())};
                if (n > 0) {
                    seen.append(buffer.data(), static_cast<std::size_t>(n));
                }
            }
        }
        return seen.find(text) != std::string::npos;
    }

private:
    int master_{-1};
    int slave_{-1};
};

bool same_termios(const termios& a, const termios& b) noexcept {
    return (a.c_iflag == b.c_iflag) && (a.c_oflag == b.c_oflag) && (a.c_cflag == b.c_cflag) &&
           (a.c_lflag == b.c_lflag) && (std::memcmp(a.c_cc, b.c_cc, sizeof(a.c_cc)) == 0);
}

constexpr takt::Duration kShort{std::chrono::milliseconds{50}};

}  // namespace

TEST_CASE(terminal_start_sets_raw_mode_and_sends_the_sequences) {
    const Pty pty;
    REQUIRE(pty.ok());
    bord::term::Terminal terminal{pty.options()};
    CHECK(terminal.start() == takt::Status::kOk);
    termios now{};
    REQUIRE(::tcgetattr(pty.slave(), &now) == 0);
    CHECK((now.c_lflag & (ICANON | ECHO | ISIG | IEXTEN)) == 0U);
    CHECK((now.c_iflag & (IXON | ICRNL | BRKINT | INPCK | ISTRIP)) == 0U);
    CHECK((now.c_oflag & OPOST) == 0U);
    CHECK(now.c_cc[VMIN] == 1);
    CHECK(now.c_cc[VTIME] == 0);
    std::string seen;
    CHECK(pty.wait_for("\x1b[?2004h", seen));
    CHECK(seen.find("\x1b[?1049h") != std::string::npos);
    CHECK(seen.find("\x1b[?25l") != std::string::npos);
    CHECK(seen.find("\x1b[?7l") != std::string::npos);  // nothing in the last cell can scroll the screen
    CHECK(seen.find("\x1b[?1000h\x1b[?1002h\x1b[?1006h") != std::string::npos);
    CHECK(seen.find("\x1b[?1004h") == std::string::npos);
    terminal.stop();
}

TEST_CASE(terminal_stop_restores_termios_and_sends_the_restore_sequence) {
    const Pty pty;
    REQUIRE(pty.ok());
    termios before{};
    REQUIRE(::tcgetattr(pty.slave(), &before) == 0);
    bord::term::Terminal terminal{pty.options()};
    REQUIRE(terminal.start() == takt::Status::kOk);
    terminal.stop();
    termios after{};
    REQUIRE(::tcgetattr(pty.slave(), &after) == 0);
    CHECK(same_termios(before, after));
    std::string seen;
    CHECK(pty.wait_for("\x1b[?1049l", seen));
    CHECK(seen.find("\x1b[?7h\x1b[0m\x1b[?25h\x1b[?1049l") != std::string::npos);
    CHECK(seen.find("\x1b[?2004l") != std::string::npos);
    CHECK(seen.find("\x1b[?1006l\x1b[?1002l\x1b[?1000l") != std::string::npos);
    terminal.stop();  // Safe twice.
}

TEST_CASE(terminal_destructor_restores_the_terminal) {
    const Pty pty;
    REQUIRE(pty.ok());
    termios before{};
    REQUIRE(::tcgetattr(pty.slave(), &before) == 0);
    {
        bord::term::Terminal terminal{pty.options()};
        REQUIRE(terminal.start() == takt::Status::kOk);
    }
    termios after{};
    REQUIRE(::tcgetattr(pty.slave(), &after) == 0);
    CHECK(same_termios(before, after));
}

TEST_CASE(terminal_options_choose_the_sequences) {
    const Pty pty;
    REQUIRE(pty.ok());
    bord::term::TerminalOptions options{pty.options()};
    options.alternate_screen = false;
    options.mouse = false;
    options.bracketed_paste = false;
    options.focus_events = true;
    bord::term::Terminal terminal{options};
    REQUIRE(terminal.start() == takt::Status::kOk);
    std::string seen;
    CHECK(pty.wait_for("\x1b[?1004h", seen));
    CHECK(seen.find("\x1b[?1049h") == std::string::npos);
    CHECK(seen.find("\x1b[?1000h") == std::string::npos);
    CHECK(seen.find("\x1b[?2004h") == std::string::npos);
    terminal.stop();
    CHECK(pty.wait_for("\x1b[?25h", seen));
    CHECK(seen.find("\x1b[?1004l") != std::string::npos);
    CHECK(seen.find("\x1b[?1049l") == std::string::npos);
}

TEST_CASE(terminal_set_mouse_switches_reporting_while_started) {
    const Pty pty;
    REQUIRE(pty.ok());
    bord::term::TerminalOptions options{pty.options()};
    options.mouse = false;
    bord::term::Terminal terminal{options};
    CHECK(terminal.set_mouse(true) == takt::Status::kNotRunning);
    REQUIRE(terminal.start() == takt::Status::kOk);
    std::string seen;
    CHECK(pty.wait_for("\x1b[?2004h", seen));
    CHECK(seen.find("\x1b[?1000h") == std::string::npos);
    CHECK(terminal.set_mouse(true) == takt::Status::kOk);
    CHECK(pty.wait_for("\x1b[?1000h\x1b[?1002h\x1b[?1006h", seen));
    seen.clear();
    CHECK(terminal.set_mouse(true) == takt::Status::kOk);  // already on: nothing more is sent
    CHECK(terminal.set_mouse(false) == takt::Status::kOk);
    CHECK(pty.wait_for("\x1b[?1006l\x1b[?1002l\x1b[?1000l", seen));
    CHECK(seen.find("\x1b[?1000h") == std::string::npos);
    CHECK(terminal.set_mouse(true) == takt::Status::kOk);
    terminal.stop();
    // Turned on after start(): stop() turns it off.
    seen.clear();
    CHECK(pty.wait_for("\x1b[?1049l", seen));
    CHECK(seen.find("\x1b[?1006l\x1b[?1002l\x1b[?1000l") != std::string::npos);
}

TEST_CASE(terminal_write_reaches_the_master_and_input_comes_back) {
    const Pty pty;
    REQUIRE(pty.ok());
    bord::term::Terminal terminal{pty.options()};
    std::string out;
    CHECK(terminal.read(out, kShort) == takt::Status::kNotRunning);
    CHECK(terminal.write("x") == takt::Status::kNotRunning);
    REQUIRE(terminal.start() == takt::Status::kOk);
    CHECK(terminal.write("hello\r\n") == takt::Status::kOk);
    std::string seen;
    CHECK(pty.wait_for("hello\r\n", seen));

    const std::string typed{"a\x1b[Ab"};
    REQUIRE(::write(pty.master(), typed.data(), typed.size()) == static_cast<ssize_t>(typed.size()));
    std::string got;
    for (std::int32_t i{0}; (i < 100) && (got.size() < typed.size()); ++i) {
        CHECK(terminal.read(got, kShort) == takt::Status::kOk);
    }
    CHECK(got == typed);
    terminal.stop();
}

TEST_CASE(terminal_write_handles_a_large_buffer) {
    const Pty pty;
    REQUIRE(pty.ok());
    bord::term::Terminal terminal{pty.options()};
    REQUIRE(terminal.start() == takt::Status::kOk);
    const std::string big(200000U, 'q');
    // The master is drained in this same thread, through a nonblocking descriptor, between slices.
    REQUIRE(::fcntl(pty.master(), F_SETFL, ::fcntl(pty.master(), F_GETFL) | O_NONBLOCK) == 0);
    std::size_t received{0U};
    std::int32_t guard{0};
    // Write in slices so each write() fits what the master side can take, then drain.
    for (std::size_t offset{0U}; (offset < big.size()) && (guard < 100000); offset += 2048U, ++guard) {
        CHECK(terminal.write(std::string_view{big}.substr(offset, 2048U)) == takt::Status::kOk);
        std::array<char, 4096> buffer{};
        const ssize_t n{::read(pty.master(), buffer.data(), buffer.size())};
        if (n > 0) {
            received += static_cast<std::size_t>(n);
        }
    }
    CHECK(received > 0U);
    terminal.stop();
}

TEST_CASE(terminal_size_follows_the_window_size) {
    const Pty pty;
    REQUIRE(pty.ok());
    const bord::term::Terminal terminal{pty.options()};
    CHECK(terminal.size().columns == 100U);
    CHECK(terminal.size().rows == 30U);
    winsize ws{};
    ws.ws_col = 132U;
    ws.ws_row = 43U;
    REQUIRE(::ioctl(pty.master(), TIOCSWINSZ, &ws) == 0);
    CHECK(terminal.size().columns == 132U);
    CHECK(terminal.size().rows == 43U);
    ws.ws_col = 0U;
    ws.ws_row = 0U;
    REQUIRE(::ioctl(pty.master(), TIOCSWINSZ, &ws) == 0);
    CHECK(terminal.size().columns == 80U);
    CHECK(terminal.size().rows == 24U);
}

TEST_CASE(terminal_sigwinch_is_reported_once) {
    const Pty pty;
    REQUIRE(pty.ok());
    bord::term::Terminal terminal{pty.options()};
    REQUIRE(terminal.start() == takt::Status::kOk);
    CHECK(!terminal.take_resize());
    winsize ws{};
    ws.ws_col = 90U;
    ws.ws_row = 25U;
    REQUIRE(::ioctl(pty.master(), TIOCSWINSZ, &ws) == 0);
    REQUIRE(::kill(::getpid(), SIGWINCH) == 0);
    std::string out;
    // The signal's byte in the self-pipe ends this read well before the long timeout.
    const takt::TimePoint begin{takt::MonotonicClock::now()};
    CHECK(terminal.read(out, std::chrono::seconds{10}) == takt::Status::kOk);
    CHECK((takt::MonotonicClock::now() - begin) < std::chrono::seconds{5});
    CHECK(out.empty());
    CHECK(terminal.take_resize());
    CHECK(!terminal.take_resize());
    CHECK(terminal.size().columns == 90U);
    CHECK(terminal.size().rows == 25U);
    terminal.stop();
}

namespace {

volatile std::sig_atomic_t g_host_term_calls{0};  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

void count_host_term(const int /*signal_number*/) noexcept {
    g_host_term_calls = g_host_term_calls + 1;
}

}  // namespace

// The first SIGTERM asks to quit: the process goes on, read() wakes, take_termination() reports it once, and the
// handler the host had is called too; stop() puts that handler back.
TEST_CASE(terminal_sigterm_asks_to_quit_and_reaches_the_host_handler) {
    struct sigaction host {};
    static_cast<void>(::sigemptyset(&host.sa_mask));
    host.sa_handler = &count_host_term;  // NOLINT(cppcoreguidelines-pro-type-union-access): POSIX's union
    struct sigaction saved {};
    REQUIRE(::sigaction(SIGTERM, &host, &saved) == 0);
    g_host_term_calls = 0;
    {
        const Pty pty;
        REQUIRE(pty.ok());
        bord::term::Terminal terminal{pty.options()};
        REQUIRE(terminal.start() == takt::Status::kOk);
        CHECK(terminal.take_termination() == 0);
        REQUIRE(::kill(::getpid(), SIGTERM) == 0);
        std::string out;
        const takt::TimePoint begin{takt::MonotonicClock::now()};
        CHECK(terminal.read(out, std::chrono::seconds{10}) == takt::Status::kOk);
        CHECK((takt::MonotonicClock::now() - begin) < std::chrono::seconds{5});
        CHECK(terminal.take_termination() == SIGTERM);
        CHECK(terminal.take_termination() == 0);
        CHECK(g_host_term_calls == 1);
        terminal.stop();
    }
    // The host's handler is back: SIGTERM reaches it, and does not end this process.
    REQUIRE(::kill(::getpid(), SIGTERM) == 0);
    CHECK(g_host_term_calls == 2);
    REQUIRE(::sigaction(SIGTERM, &saved, nullptr) == 0);
}

// A second request before stop() ends the process with the signal's default action, after restoring the terminal.
// In a child process, which is the one that ends.
TEST_CASE(terminal_second_sigterm_restores_and_ends_the_process) {
    const Pty pty;
    REQUIRE(pty.ok());
    const pid_t child{::fork()};
    REQUIRE(child >= 0);
    if (child == 0) {
        bord::term::Terminal terminal{pty.options()};
        if (terminal.start() != takt::Status::kOk) {
            ::_exit(3);
        }
        static_cast<void>(::kill(::getpid(), SIGTERM));  // asks to quit: this process goes on
        if (terminal.take_termination() != SIGTERM) {
            ::_exit(4);
        }
        static_cast<void>(::kill(::getpid(), SIGTERM));  // the second: restored, then ended
        ::_exit(5);
    }
    int wait_status{0};
    pid_t waited{-1};
    for (std::int32_t i{0}; (i < 500) && (waited <= 0); ++i) {
        waited = ::waitpid(child, &wait_status, WNOHANG);
        if (waited == 0) {
            ::usleep(10000U);
        }
    }
    if (waited <= 0) {
        static_cast<void>(::kill(child, SIGKILL));
        static_cast<void>(::waitpid(child, &wait_status, 0));
    }
    REQUIRE(waited == child);
    CHECK(WIFSIGNALED(wait_status) && (WTERMSIG(wait_status) == SIGTERM));
    std::string seen;
    CHECK(pty.wait_for("\x1b[?1049l", seen));  // the restore sequence reached the terminal before the end
}

// Closing a terminal window sends SIGHUP twice, from the system and from the shell: the App still gets to quit. Another
// request ends the process as before.
TEST_CASE(terminal_repeated_hangup_is_one) {
    const Pty pty;
    REQUIRE(pty.ok());
    const pid_t child{::fork()};
    REQUIRE(child >= 0);
    if (child == 0) {
        bord::term::Terminal terminal{pty.options()};
        if (terminal.start() != takt::Status::kOk) {
            ::_exit(3);
        }
        static_cast<void>(::kill(::getpid(), SIGHUP));
        static_cast<void>(::kill(::getpid(), SIGHUP));
        if (terminal.take_termination() != SIGHUP) {
            ::_exit(4);
        }
        static_cast<void>(::kill(::getpid(), SIGHUP));
        if (terminal.take_termination() != 0) {
            ::_exit(5);
        }
        static_cast<void>(::kill(::getpid(), SIGTERM));
        ::_exit(6);
    }
    int wait_status{0};
    REQUIRE(::waitpid(child, &wait_status, 0) == child);
    CHECK(WIFSIGNALED(wait_status) && (WTERMSIG(wait_status) == SIGTERM));
}

// systemd ends a session with SIGTERM and SIGHUP at once: the App still gets to save. Another SIGTERM ends the process.
TEST_CASE(terminal_hangup_right_after_another_request_changes_nothing) {
    const Pty pty;
    REQUIRE(pty.ok());
    for (const int first : {SIGTERM, SIGINT}) {
        const pid_t child{::fork()};
        REQUIRE(child >= 0);
        if (child == 0) {
            bord::term::Terminal terminal{pty.options()};
            if (terminal.start() != takt::Status::kOk) {
                ::_exit(3);
            }
            static_cast<void>(::kill(::getpid(), first));
            static_cast<void>(::kill(::getpid(), SIGHUP));
            if ((terminal.take_termination() != first) || (terminal.take_termination() != 0)) {
                ::_exit(4);
            }
            terminal.stop();
            static_cast<void>(::kill(::getpid(), SIGHUP));  // and one that comes late
            terminal.end_process();                         // the window is still there: nothing
            ::_exit(0);
        }
        int wait_status{0};
        REQUIRE(::waitpid(child, &wait_status, 0) == child);
        CHECK(WIFEXITED(wait_status) && (WEXITSTATUS(wait_status) == 0));
    }
}

// Without its window, and with a job that does not end, the process ends as the signal ends it.
TEST_CASE(terminal_end_process_is_the_hangup_that_was_put_off) {
    const Pty pty;
    REQUIRE(pty.ok());
    const pid_t child{::fork()};
    REQUIRE(child >= 0);
    if (child == 0) {
        static_cast<void>(::signal(SIGHUP, SIG_DFL));
        bord::term::Terminal terminal{pty.options()};
        if (terminal.start() != takt::Status::kOk) {
            ::_exit(3);
        }
        static_cast<void>(::kill(::getpid(), SIGHUP));
        terminal.stop();
        terminal.end_process();
        ::_exit(4);
    }
    int wait_status{0};
    REQUIRE(::waitpid(child, &wait_status, 0) == child);
    CHECK(WIFSIGNALED(wait_status) && (WTERMSIG(wait_status) == SIGHUP));
}

// The shell's SIGHUP comes when bordwerk has given the terminal back already, but still stops what it has running: it must
// not end the process then. Afterwards it does what it did before.
TEST_CASE(terminal_hangup_has_no_effect_until_all_is_stopped) {
    const Pty pty;
    REQUIRE(pty.ok());
    const pid_t child{::fork()};
    REQUIRE(child >= 0);
    if (child == 0) {
        static_cast<void>(::signal(SIGHUP, SIG_DFL));  // whatever the tests were started with
        {
            bord::term::Terminal terminal{pty.options()};
            if (terminal.start() != takt::Status::kOk) {
                ::_exit(3);
            }
            terminal.stop();  // as the user has asked for
            struct sigaction now {};
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-union-access): sigaction's handler member is a union by POSIX
            if ((::sigaction(SIGHUP, nullptr, &now) != 0) || (now.sa_handler != SIG_DFL)) {
                ::_exit(4);
            }
            if (terminal.start() != takt::Status::kOk) {
                ::_exit(5);
            }
            static_cast<void>(::kill(::getpid(), SIGHUP));
            terminal.stop();
            static_cast<void>(::kill(::getpid(), SIGHUP));  // the process goes on
        }
        struct sigaction last {};
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-union-access): as above
        if ((::sigaction(SIGHUP, nullptr, &last) != 0) || (last.sa_handler != SIG_DFL)) {
            ::_exit(6);
        }
        const auto of_host = [](int /*signal*/) {};
        {
            bord::term::Terminal terminal{pty.options()};
            if (terminal.start() != takt::Status::kOk) {
                ::_exit(7);
            }
            static_cast<void>(::kill(::getpid(), SIGHUP));
            terminal.stop();
            static_cast<void>(::signal(SIGHUP, of_host));  // the host sets one of its own: it keeps it
        }
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-union-access): as above
        ::_exit(((::sigaction(SIGHUP, nullptr, &last) == 0) && (last.sa_handler == +of_host)) ? 0 : 8);
    }
    int wait_status{0};
    REQUIRE(::waitpid(child, &wait_status, 0) == child);
    CHECK(WIFEXITED(wait_status) && (WEXITSTATUS(wait_status) == 0));
}

TEST_CASE(terminal_start_on_a_pipe_is_not_supported) {
    int fds[2]{-1, -1};  // NOLINT(cppcoreguidelines-avoid-c-arrays,hicpp-avoid-c-arrays,modernize-avoid-c-arrays)
    REQUIRE(::pipe(fds) == 0);
    bord::term::TerminalOptions options{};
    options.input_fd = fds[0];
    options.output_fd = fds[1];
    {
        bord::term::Terminal terminal{options};
        CHECK(terminal.start() == takt::Status::kNotSupported);
        std::string out;
        CHECK(terminal.read(out, kShort) == takt::Status::kNotRunning);
    }
    static_cast<void>(::close(fds[0]));
    static_cast<void>(::close(fds[1]));
}

TEST_CASE(terminal_second_start_is_already_running) {
    const Pty first;
    const Pty second;
    REQUIRE(first.ok());
    REQUIRE(second.ok());
    bord::term::Terminal one{first.options()};
    bord::term::Terminal two{second.options()};
    REQUIRE(one.start() == takt::Status::kOk);
    CHECK(one.start() == takt::Status::kAlreadyRunning);
    CHECK(two.start() == takt::Status::kAlreadyRunning);
    one.stop();
    CHECK(two.start() == takt::Status::kOk);
    two.stop();
}

TEST_CASE(terminal_wake_ends_a_long_read) {
    const Pty pty;
    REQUIRE(pty.ok());
    bord::term::Terminal terminal{pty.options()};
    REQUIRE(terminal.start() == takt::Status::kOk);
    terminal.wake();
    std::string out;
    const takt::TimePoint begin{takt::MonotonicClock::now()};
    CHECK(terminal.read(out, std::chrono::seconds{30}) == takt::Status::kOk);
    CHECK((takt::MonotonicClock::now() - begin) < std::chrono::seconds{5});
    CHECK(out.empty());
    // The wake byte was consumed: the next read waits for its (short) timeout.
    CHECK(terminal.read(out, kShort) == takt::Status::kOk);
    CHECK(out.empty());
    terminal.stop();
}

TEST_CASE(terminal_read_reports_a_closed_input) {
    Pty pty;
    REQUIRE(pty.ok());
    bord::term::Terminal terminal{pty.options()};
    REQUIRE(terminal.start() == takt::Status::kOk);
    pty.close_master();
    std::string out;
    CHECK(terminal.read(out, std::chrono::seconds{5}) == takt::Status::kDisconnected);
    terminal.stop();
}
