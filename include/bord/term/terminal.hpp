/// @file terminal.hpp
/// @brief The real terminal (POSIX: termios and file descriptors; Windows: later, D-6).

#ifndef BORD_TERM_TERMINAL_HPP
#define BORD_TERM_TERMINAL_HPP

#include <cstdint>
#include <string>
#include <string_view>

#include "bord/term/backend.hpp"
#include "takt/core/status.hpp"
#include "takt/time/clock.hpp"

namespace bord::term {

struct TerminalOptions final {
    bool alternate_screen{true};  ///< Use the alternate screen (the shell's screen comes back on stop()).
    bool mouse{true};             ///< Report mouse buttons, drags and wheel (SGR 1006) from start(); see set_mouse().
    bool bracketed_paste{true};
    bool focus_events{false};
    int input_fd{0};   ///< POSIX: the terminal's input (standard input by default; tests pass a pseudo-terminal).
    int output_fd{1};  ///< POSIX: the terminal's output.
};

/// The terminal on TerminalOptions' descriptors (standard input and output by default). One Terminal may be started
/// at a time in a process.
///
/// start() saves the termios settings, switches to raw mode (no echo, no canonical input, no signals from keys:
/// Ctrl+C arrives as a key; output post-processing kept off), enters the alternate screen, hides the cursor and
/// turns on the reporting @p options ask for; it installs a SIGWINCH handler (self-pipe) and these handlers:
/// - SIGTERM, SIGHUP, SIGINT ask the program to end: the first is recorded for take_termination() and wakes read(), so
///   the App quits as if the user had (scenes end, settings saved, terminal restored), whatever handler the host had
///   installed for them before. A second one while the first is pending restores the terminal and ends the process
///   with the signal's default action, for a program that does not get to its next frame; but not a SIGHUP within a few
///   seconds, which comes along when a window or a session is closed.
/// - SIGQUIT, SIGSEGV, SIGABRT, SIGBUS, SIGFPE restore the terminal and then re-raise the signal with its previous
///   disposition.
/// stop() and the destructor undo all of it, in reverse order.
class Terminal final : public Backend {
public:
    explicit Terminal(const TerminalOptions& options = TerminalOptions{}) noexcept;
    ~Terminal();
    Terminal(const Terminal&) = delete;
    Terminal& operator=(const Terminal&) = delete;
    Terminal(Terminal&&) = delete;
    Terminal& operator=(Terminal&&) = delete;

    /// kNotSupported when the input or output descriptor is not a terminal; kAlreadyRunning when this or another
    /// Terminal is started; kSystemError when termios or the self-pipe fails (nothing is left changed).
    [[nodiscard]] takt::Status start() noexcept override;
    /// Gives back the terminal and the signal handlers. When a signal or the end of the input was the reason (a closed
    /// window), SIGHUP stays without effect until this object goes: the shell sends it once more, and the App still has
    /// to stop what it has running.
    void stop() noexcept override;
    /// Ends the process as SIGHUP does, if the window was closed and stop() has left it without effect; else nothing.
    void end_process() noexcept override;
    [[nodiscard]] takt::Status read(std::string& out, takt::Duration timeout) noexcept override;
    [[nodiscard]] takt::Status write(std::string_view bytes) noexcept override;
    [[nodiscard]] Size size() const noexcept override;
    [[nodiscard]] bool take_resize() noexcept override;
    [[nodiscard]] int take_termination() noexcept override;
    [[nodiscard]] takt::Status set_mouse(bool on) noexcept override;
    void wake() noexcept override;

    /// Restores the started terminal using only async-signal-safe calls (write, tcsetattr). For fatal paths, such as
    /// an assertion handler, that end the process without running destructors. Does nothing if none is started.
    static void emergency_restore() noexcept;

private:
    void end_quiet_hangup() noexcept;

    TerminalOptions options_;
    bool started_{false};
    bool mouse_on_{false};
    bool input_ended_{false};
    bool window_gone_{false};
    bool quiet_hangup_{false};  ///< stop() has left SIGHUP without effect
};

}  // namespace bord::term

#endif  // BORD_TERM_TERMINAL_HPP
