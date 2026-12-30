// The POSIX terminal: termios raw mode, VT sequences, a self-pipe for SIGWINCH and wake().
#include "bord/term/terminal.hpp"

#include <poll.h>
#include <signal.h>  // NOLINT(modernize-deprecated-headers): sigaction is POSIX, not in <csignal>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

#include <fcntl.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <climits>
#include <csignal>
#include <ctime>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>

namespace bord::term {

namespace {

static_assert(std::atomic<int>::is_always_lock_free);

constexpr std::size_t kSignalCount{9U};
// The signals in the order of State::previous: the resize; the requests to end (quit_handler); the fatal ones
// (fatal_handler).
constexpr std::array<int, kSignalCount> kSignals{SIGWINCH, SIGTERM, SIGHUP, SIGINT, SIGQUIT,
                                                 SIGSEGV,  SIGABRT, SIGBUS, SIGFPE};
constexpr std::size_t kFirstQuit{1U};
constexpr std::size_t kFirstFatal{4U};
constexpr std::size_t kLeaveCapacity{192U};
constexpr std::string_view kMouseOn{"\x1b[?1000h\x1b[?1002h\x1b[?1006h"};
constexpr std::string_view kMouseOff{"\x1b[?1006l\x1b[?1002l\x1b[?1000l"};
constexpr std::size_t kMaxReadBytes{65536U};
constexpr std::int32_t kMaxRetries{64};
constexpr std::int32_t kWritePollMs{100};
constexpr std::size_t kDrainChunk{256U};
constexpr std::size_t kDrainLimit{256U};
constexpr int kHangupSeconds{4};  ///< how long a repeated SIGHUP is the same one

/// What the signal handlers need: the one started Terminal. Plain data, no destructor.
struct State final {
    bool active{false};
    termios saved{};
    int input_fd{-1};
    int output_fd{-1};
    int pipe_read{-1};
    std::array<char, kLeaveCapacity> leave{};
    std::size_t leave_size{0U};
    std::array<struct sigaction, kSignalCount> previous{};
    std::array<bool, kSignalCount> installed{};
};

// Deviation (MISRA C++:2023 Rule 6.7.2, global variables): signal handlers cannot receive context, so the started
// Terminal's state lives at file scope. Written by start()/stop() on the owning thread only.
State g_state{};  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables): for the signal handlers
// Deviation (MISRA C++:2023 Rule 6.7.2): written by the SIGWINCH handler, read by take_resize().
volatile std::sig_atomic_t g_resized{0};  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables): for the signal handlers
// Deviation (MISRA C++:2023 Rule 6.7.2): written by quit_handler, read and cleared by take_termination().
volatile std::sig_atomic_t g_quit_signal{0};  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables): for the signal handlers
// Deviation (MISRA C++:2023 Rule 6.7.2): how many requests to end arrived since start(); never cleared by
// take_termination(), so a second request ends the process even after the App took the first.
volatile std::sig_atomic_t g_quit_requests{0};  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables): for the signal handlers
// Deviation (MISRA C++:2023 Rule 6.7.2): the first of these requests and its second on the monotonic clock.
volatile std::sig_atomic_t g_first_quit{0};         // NOLINT(cppcoreguidelines-avoid-non-const-global-variables): for the signal handlers
volatile std::sig_atomic_t g_first_quit_second{0};  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables): for the signal handlers
// The self-pipe's write end: read by wake() from any thread and by handlers; -1 when not started.
std::atomic<int> g_pipe_write{-1};  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables): for the signal handlers

/// Writes one byte to the self-pipe; a full pipe (EAGAIN) already means "wake up", so errors are ignored.
void poke_pipe() noexcept {
    const int saved_errno{errno};
    const int fd{g_pipe_write.load()};
    if (fd >= 0) {
        const char byte{'w'};
        const ssize_t written{::write(fd, &byte, 1U)};
        static_cast<void>(written);  // A full pipe already means "wake up".
    }
    errno = saved_errno;
}

/// Writes everything, best effort, with a bound; async-signal-safe.
void write_best_effort(const int fd, const char* const data, const std::size_t size) noexcept {
    std::size_t done{0U};
    for (std::int32_t attempt{0}; (attempt < kMaxRetries) && (done < size); ++attempt) {
        const ssize_t n{::write(fd, data + done, size - done)};
        if (n > 0) {
            done += static_cast<std::size_t>(n);
        } else if ((n < 0) && (errno != EINTR) && (errno != EAGAIN)) {
            break;
        } else {
            // EINTR or EAGAIN: try again, within the bound.
        }
    }
}

void resize_handler(const int /*signal_number*/) noexcept {
    g_resized = 1;
    poke_pipe();
}

/// The second on the monotonic clock (async-signal-safe).
[[nodiscard]] std::sig_atomic_t current_second() noexcept {
    timespec now{};
    static_cast<void>(::clock_gettime(CLOCK_MONOTONIC, &now));  // it cannot fail for this clock
    return static_cast<std::sig_atomic_t>(now.tv_sec);
}

/// SIGTERM, SIGHUP, SIGINT. The first asks the App to quit (take_termination(), and the self-pipe wakes its read), and
/// is passed on to the handler the host had installed, if it was a function: a host that cancels its own work on these
/// signals still does. A second one, before stop(), means the program did not get to quit: the terminal is restored
/// and the process ends with the signal's default action. Not so a SIGHUP soon after the first: when a terminal window
/// is closed, both the system and the shell send one, and systemd ends a session with SIGTERM and SIGHUP at once, while
/// the App is still saving its settings.
void quit_handler(const int signal_number) noexcept {
    std::size_t index{kFirstQuit};
    for (std::size_t i{kFirstQuit}; i < kFirstFatal; ++i) {
        if (kSignals[i] == signal_number) {
            index = i;
        }
    }
    if ((g_quit_requests != 0) && (signal_number == SIGHUP) &&
        ((current_second() - g_first_quit_second) <= kHangupSeconds)) {
        return;
    }
    if (g_quit_requests == 0) {
        g_first_quit = signal_number;
        g_first_quit_second = current_second();
        g_quit_signal = signal_number;
        g_quit_requests = 1;  // last: another of these signals may come in between, and is the first one as well then
        poke_pipe();
        // NOLINTBEGIN(cppcoreguidelines-pro-type-union-access): sigaction's handler member is a union by POSIX
        const struct sigaction& previous{g_state.previous[index]};
        if (((previous.sa_flags & SA_SIGINFO) == 0) && (previous.sa_handler != SIG_DFL) &&
            (previous.sa_handler != SIG_IGN) && (previous.sa_handler != nullptr)) {
            previous.sa_handler(signal_number);
        }
        // NOLINTEND(cppcoreguidelines-pro-type-union-access)
        return;
    }
    Terminal::emergency_restore();
    struct sigaction action {};
    static_cast<void>(::sigemptyset(&action.sa_mask));  // it cannot fail
    action.sa_handler = SIG_DFL;  // NOLINT(cppcoreguidelines-pro-type-union-access): as above
    static_cast<void>(::sigaction(signal_number, &action, nullptr));  // it only fails for a bad signal number
    // SA_NODEFER is set, so the re-raised signal is delivered at once, with the default action: the process ends.
    static_cast<void>(::raise(signal_number));
}

void fatal_handler(const int signal_number) noexcept {
    Terminal::emergency_restore();
    for (std::size_t i{kFirstFatal}; i < kSignalCount; ++i) {
        if (kSignals[i] == signal_number) {
            // Ignored: it only fails for a bad signal number.
            static_cast<void>(::sigaction(signal_number, &g_state.previous[i], nullptr));
        }
    }
    // SA_NODEFER is set, so the re-raised signal is delivered at once with the previous disposition.
    static_cast<void>(::raise(signal_number));
}

/// Gives the signals back what they did before. With @p quiet_hangup, SIGHUP has no effect instead of ending the
/// process (a handler that the host had installed gets it all the same). @return whether it was left so.
bool restore_handlers(const bool quiet_hangup) noexcept {
    bool quiet{false};
    for (std::size_t i{0U}; i < kSignalCount; ++i) {
        if (g_state.installed[i]) {
            struct sigaction next {g_state.previous[i]};
            // NOLINTBEGIN(cppcoreguidelines-pro-type-union-access): sigaction's handler member is a union by POSIX
            if (quiet_hangup && (kSignals[i] == SIGHUP) && ((next.sa_flags & SA_SIGINFO) == 0) &&
                (next.sa_handler == SIG_DFL)) {
                next.sa_handler = SIG_IGN;
                quiet = true;
            }
            // NOLINTEND(cppcoreguidelines-pro-type-union-access)
            static_cast<void>(::sigaction(kSignals[i], &next, nullptr));
            g_state.installed[i] = false;
        }
    }
    return quiet;
}

bool install_handlers() noexcept {
    for (std::size_t i{0U}; i < kSignalCount; ++i) {
        struct sigaction action {};
        static_cast<void>(::sigemptyset(&action.sa_mask));  // it cannot fail
        if (i == 0U) {
            action.sa_handler = &resize_handler;
            action.sa_flags = 0;
        } else if (i < kFirstFatal) {
            action.sa_handler = &quit_handler;
            action.sa_flags = SA_NODEFER;
        } else {
            action.sa_handler = &fatal_handler;
            action.sa_flags = SA_NODEFER;
        }
        if (::sigaction(kSignals[i], &action, &g_state.previous[i]) != 0) {
            static_cast<void>(restore_handlers(false));  // start() fails already
            return false;
        }
        g_state.installed[i] = true;
    }
    return true;
}

bool make_pipe(int& read_fd, int& write_fd) noexcept {
    int fds[2]{-1, -1};  // NOLINT(cppcoreguidelines-avoid-c-arrays,hicpp-avoid-c-arrays,modernize-avoid-c-arrays): POSIX takes one
#ifdef __linux__
    if (::pipe2(fds, O_NONBLOCK | O_CLOEXEC) != 0) {
        return false;
    }
#else
    if (::pipe(fds) != 0) {
        return false;
    }
    for (const int fd : fds) {
        const int flags{::fcntl(fd, F_GETFL)};
        if ((flags < 0) || (::fcntl(fd, F_SETFL, flags | O_NONBLOCK) != 0) || (::fcntl(fd, F_SETFD, FD_CLOEXEC) != 0)) {
            static_cast<void>(::close(fds[0]));  // nothing was written through it, or it is given up
            static_cast<void>(::close(fds[1]));  // nothing was written through it, or it is given up
            return false;
        }
    }
#endif
    read_fd = fds[0];
    write_fd = fds[1];
    return true;
}

void drain_pipe(const int fd) noexcept {
    std::array<char, kDrainChunk> buffer{};
    for (std::size_t i{0U}; i < kDrainLimit; ++i) {
        const ssize_t n{::read(fd, buffer.data(), buffer.size())};
        if (n < static_cast<ssize_t>(buffer.size())) {
            break;  // Short, empty (EAGAIN) or failed: nothing more to take.
        }
    }
}

takt::Status write_status(const int error) noexcept {
    takt::Status status{takt::Status::kSystemError};
    if ((error == EPIPE) || (error == EIO) || (error == ECONNRESET)) {
        status = takt::Status::kDisconnected;
    } else if (error == EBADF) {
        status = takt::Status::kInvalidArgument;
    } else {
        // Anything else is a plain system error.
    }
    return status;
}

int timeout_ms(const takt::Duration timeout) noexcept {
    const std::int64_t ns{timeout.count()};
    if (ns <= 0) {
        return 0;
    }
    constexpr std::int64_t kNsPerMs{1'000'000};
    const std::int64_t ms{(ns / kNsPerMs) + (((ns % kNsPerMs) != 0) ? 1 : 0)};
    return (ms > static_cast<std::int64_t>(INT_MAX)) ? INT_MAX : static_cast<int>(ms);
}

}  // namespace

Terminal::Terminal(const TerminalOptions& options) noexcept : options_{options} {}

Terminal::~Terminal() {
    stop();
    end_quiet_hangup();
}

void Terminal::end_quiet_hangup() noexcept {
    struct sigaction now {};
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-union-access): sigaction's handler member is a union by POSIX
    const bool ours{quiet_hangup_ && (::sigaction(SIGHUP, nullptr, &now) == 0) && (now.sa_handler == SIG_IGN)};
    quiet_hangup_ = false;
    if (ours) {  // the host may have set one of its own meanwhile
        static_cast<void>(::signal(SIGHUP, SIG_DFL));  // it only fails for a bad signal number
    }
}

void Terminal::end_process() noexcept {
    if (window_gone_ && quiet_hangup_) {
        end_quiet_hangup();
        static_cast<void>(::raise(SIGHUP));  // if it fails, the App waits for its jobs
    }
}

takt::Status Terminal::start() noexcept {
    if (started_ || g_state.active) {
        return takt::Status::kAlreadyRunning;
    }
    if ((::isatty(options_.input_fd) == 0) || (::isatty(options_.output_fd) == 0)) {
        return takt::Status::kNotSupported;
    }
    State& state{g_state};
    termios saved{};
    if (::tcgetattr(options_.input_fd, &saved) != 0) {
        return takt::Status::kSystemError;
    }
    int pipe_read{-1};
    int pipe_write{-1};
    if (!make_pipe(pipe_read, pipe_write)) {
        return takt::Status::kSystemError;
    }

    // The sequences that undo the start, in reverse order, kept in a fixed buffer for the signal handlers.
    std::string enter;
    std::string leave;
    if (options_.alternate_screen) {
        enter += "\x1b[?1049h";
    }
    // No automatic line breaks: a glyph in the last cell that the terminal takes for a wide one would scroll the screen.
    enter += "\x1b[?25l\x1b[?7l";
    // Mouse reporting can be turned on later (set_mouse()), so leaving always turns it off.
    if (options_.mouse) {
        enter += kMouseOn;
    }
    leave += kMouseOff;
    if (options_.bracketed_paste) {
        enter += "\x1b[?2004h";
        leave = "\x1b[?2004l" + leave;
    }
    if (options_.focus_events) {
        enter += "\x1b[?1004h";
        leave = "\x1b[?1004l" + leave;
    }
    leave += "\x1b[?7h\x1b[0m\x1b[?25h";
    if (options_.alternate_screen) {
        leave += "\x1b[?1049l";
    }
    if (leave.size() > kLeaveCapacity) {
        static_cast<void>(::close(pipe_read));  // nothing was written through it, or it is given up
        static_cast<void>(::close(pipe_write));  // nothing was written through it, or it is given up
        return takt::Status::kSystemError;
    }

    // Raw mode, by hand (cfmakeraw without its platform differences).
    termios raw{saved};
    raw.c_iflag &= ~static_cast<tcflag_t>(IXON | ICRNL | BRKINT | INPCK | ISTRIP);
    raw.c_oflag &= ~static_cast<tcflag_t>(OPOST);
    raw.c_cflag |= static_cast<tcflag_t>(CS8);
    raw.c_lflag &= ~static_cast<tcflag_t>(ICANON | ECHO | ISIG | IEXTEN);
    raw.c_cc[VMIN] = 1;
    raw.c_cc[VTIME] = 0;

    state.saved = saved;
    state.input_fd = options_.input_fd;
    state.output_fd = options_.output_fd;
    state.pipe_read = pipe_read;
    std::memcpy(state.leave.data(), leave.data(), leave.size());
    state.leave_size = leave.size();
    g_resized = 0;
    g_quit_signal = 0;
    g_quit_requests = 0;
    g_first_quit = 0;
    input_ended_ = false;
    end_quiet_hangup();
    g_pipe_write.store(pipe_write);

    bool ok{install_handlers()};
    if (ok && (::tcsetattr(options_.input_fd, TCSAFLUSH, &raw) != 0)) {
        static_cast<void>(restore_handlers(false));  // start() fails already
        ok = false;
    }
    if (!ok) {
        g_pipe_write.store(-1);
        static_cast<void>(::close(pipe_read));  // nothing was written through it, or it is given up
        static_cast<void>(::close(pipe_write));  // nothing was written through it, or it is given up
        state.pipe_read = -1;
        return takt::Status::kSystemError;
    }
    state.active = true;
    started_ = true;
    mouse_on_ = options_.mouse;

    const takt::Status written{write(enter)};
    if (written != takt::Status::kOk) {
        stop();
        return takt::Status::kSystemError;
    }
    return takt::Status::kOk;
}

void Terminal::stop() noexcept {
    if (!started_) {
        return;
    }
    started_ = false;
    State& state{g_state};
    if (state.active) {
        state.active = false;
        write_best_effort(state.output_fd, state.leave.data(), state.leave_size);
        // Ignored: a terminal that is gone needs no restoring.
        static_cast<void>(::tcsetattr(state.input_fd, TCSADRAIN, &state.saved));
    }
    window_gone_ = input_ended_ || (g_first_quit == SIGHUP);
    quiet_hangup_ = restore_handlers(input_ended_ || (g_first_quit != 0));
    const int pipe_write{g_pipe_write.exchange(-1)};
    if (pipe_write >= 0) {
        static_cast<void>(::close(pipe_write));  // nothing was written through it, or it is given up
    }
    if (state.pipe_read >= 0) {
        static_cast<void>(::close(state.pipe_read));  // nothing was written through it, or it is given up
        state.pipe_read = -1;
    }
}

takt::Status Terminal::set_mouse(const bool on) noexcept {
    if (!started_) {
        return takt::Status::kNotRunning;
    }
    if (on == mouse_on_) {
        return takt::Status::kOk;
    }
    const takt::Status status{write(on ? kMouseOn : kMouseOff)};
    if (status == takt::Status::kOk) {
        mouse_on_ = on;
    }
    return status;
}

takt::Status Terminal::read(std::string& out, const takt::Duration timeout) noexcept {
    if (!started_) {
        return takt::Status::kNotRunning;
    }
    const int wait_ms{timeout_ms(timeout)};
    struct pollfd fds[2]{};  // NOLINT(cppcoreguidelines-avoid-c-arrays,hicpp-avoid-c-arrays,modernize-avoid-c-arrays): POSIX takes one
    fds[0].fd = options_.input_fd;
    fds[0].events = POLLIN;
    fds[1].fd = g_state.pipe_read;
    fds[1].events = POLLIN;

    int ready{-1};
    for (std::int32_t attempt{0}; attempt < kMaxRetries; ++attempt) {
        ready = ::poll(fds, 2U, wait_ms);
        if ((ready >= 0) || (errno != EINTR)) {
            break;
        }
    }
    if (ready < 0) {
        // Still interrupted after the bound: report an empty read, the loop comes back.
        return (errno == EINTR) ? takt::Status::kOk : takt::Status::kSystemError;
    }
    if ((fds[1].revents & POLLIN) != 0) {
        drain_pipe(g_state.pipe_read);
    }
    if ((fds[0].revents & (POLLIN | POLLHUP | POLLERR)) == 0) {
        return takt::Status::kOk;
    }

    int available{0};
    std::size_t want{4096U};
    if ((::ioctl(options_.input_fd, FIONREAD, &available) == 0) && (available > 0)) {
        want = static_cast<std::size_t>(available);
    }
    want = std::min(want, kMaxReadBytes);
    const std::size_t old_size{out.size()};
    out.resize(old_size + want);
    ssize_t n{-1};
    for (std::int32_t attempt{0}; attempt < kMaxRetries; ++attempt) {
        n = ::read(options_.input_fd, &out[old_size], want);
        if ((n >= 0) || (errno != EINTR)) {
            break;
        }
    }
    if (n > 0) {
        out.resize(old_size + static_cast<std::size_t>(n));
        return takt::Status::kOk;
    }
    out.resize(old_size);
    if ((n < 0) && ((errno == EAGAIN) || (errno == EINTR))) {
        return takt::Status::kOk;
    }
    // A pseudo-terminal whose other side closed reports EIO.
    input_ended_ = (n == 0) || (errno == EIO);
    return input_ended_ ? takt::Status::kDisconnected : takt::Status::kSystemError;
}

takt::Status Terminal::write(const std::string_view bytes) noexcept {
    if (!started_) {
        return takt::Status::kNotRunning;
    }
    std::size_t done{0U};
    std::int32_t retries{0};
    // Every pass writes at least one byte or spends one of the bounded retries.
    const std::size_t limit{bytes.size() + static_cast<std::size_t>(kMaxRetries)};
    for (std::size_t pass{0U}; (pass < limit) && (done < bytes.size()); ++pass) {
        const ssize_t n{::write(options_.output_fd, bytes.data() + done, bytes.size() - done)};
        if (n > 0) {
            done += static_cast<std::size_t>(n);
            continue;
        }
        const int error{errno};
        if (error == EINTR) {
            continue;
        }
        if ((error == EAGAIN) && (retries < kMaxRetries)) {
            ++retries;
            struct pollfd out_fd {};
            out_fd.fd = options_.output_fd;
            out_fd.events = POLLOUT;
            static_cast<void>(::poll(&out_fd, 1U, kWritePollMs));  // the next write says whether it helped
            continue;
        }
        return write_status(error);
    }
    return (done == bytes.size()) ? takt::Status::kOk : takt::Status::kTimeout;
}

Size Terminal::size() const noexcept {
    winsize ws{};
    if ((::ioctl(options_.output_fd, TIOCGWINSZ, &ws) == 0) && (ws.ws_col > 0U) && (ws.ws_row > 0U)) {
        return Size{static_cast<std::uint16_t>(ws.ws_col), static_cast<std::uint16_t>(ws.ws_row)};
    }
    return Size{80U, 24U};
}

bool Terminal::take_resize() noexcept {
    if (g_resized == 0) {
        return false;
    }
    g_resized = 0;
    return true;
}

int Terminal::take_termination() noexcept {
    const int signal_number{static_cast<int>(g_quit_signal)};
    g_quit_signal = 0;
    return signal_number;
}

void Terminal::wake() noexcept {
    poke_pipe();
}

void Terminal::emergency_restore() noexcept {
    State& state{g_state};
    if (!state.active) {
        return;
    }
    state.active = false;
    write_best_effort(state.output_fd, state.leave.data(), state.leave_size);
    static_cast<void>(::tcsetattr(state.input_fd, TCSANOW, &state.saved));  // a terminal that is gone needs no restoring
}

}  // namespace bord::term
