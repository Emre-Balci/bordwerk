/// @file backend.hpp
/// @brief Where the screen is written and input read from: the real terminal or memory (tests).

#ifndef BORD_TERM_BACKEND_HPP
#define BORD_TERM_BACKEND_HPP

#include <cstdint>
#include <string>
#include <string_view>

#include "takt/core/status.hpp"
#include "takt/time/clock.hpp"

namespace bord::term {

struct Size final {
    std::uint16_t columns{0U};
    std::uint16_t rows{0U};
};

/// What the application loop needs from a terminal. Implementations: Terminal (the real one) and MemoryBackend.
/// Only wake() may be called from another thread.
class Backend {
public:
    Backend(const Backend&) = delete;
    Backend& operator=(const Backend&) = delete;
    Backend(Backend&&) = delete;
    Backend& operator=(Backend&&) = delete;

    /// Takes over the terminal (raw mode, alternate screen, mouse and paste reporting). kAlreadyRunning if started.
    [[nodiscard]] virtual takt::Status start() noexcept = 0;
    /// Gives the terminal back as it was. Safe to call when not started.
    virtual void stop() noexcept = 0;

    /// Waits up to @p timeout for input, a resize or wake(), and appends the input bytes that arrived to @p out.
    /// @return kOk (possibly with no bytes: timeout, resize or wake), kNotRunning before start(), kDisconnected
    /// when the input is closed, kSystemError on a read error.
    [[nodiscard]] virtual takt::Status read(std::string& out, takt::Duration timeout) noexcept = 0;

    /// Writes @p bytes completely. kSystemError, kDisconnected or kNotRunning on failure.
    [[nodiscard]] virtual takt::Status write(std::string_view bytes) noexcept = 0;

    /// The current size; {80, 24} when it cannot be known.
    [[nodiscard]] virtual Size size() const noexcept = 0;

    /// @return true once after each change of size (then call size()).
    [[nodiscard]] virtual bool take_resize() noexcept = 0;

    /// @return once, the signal (SIGTERM, SIGHUP or SIGINT) that asked the program to end since the last call, or 0.
    /// The App answers by quitting as if the user had (App::quit_signal()). A backend that cannot receive signals
    /// keeps this default.
    [[nodiscard]] virtual int take_termination() noexcept { return 0; }

    /// Turns mouse reporting on or off while started (Terminal: SGR 1006 buttons, drags and wheel; stop() turns it off
    /// either way). @return kOk, kNotRunning before start(), kNotSupported for a backend without a mouse (this
    /// default), or what writing the sequence returned.
    [[nodiscard]] virtual takt::Status set_mouse(bool on) noexcept {
        static_cast<void>(on);  // for backends without this
        return takt::Status::kNotSupported;
    }

    /// Makes a read() in progress, or the next one, return at once. Async-signal-safe and thread-safe.
    virtual void wake() noexcept = 0;

    /// The App has waited in vain for a job of its host to end, after stop(): ends the process if its window was
    /// closed, for nobody could end it any more. A backend without a window keeps this default, which does nothing.
    virtual void end_process() noexcept {}

protected:
    Backend() noexcept = default;
    ~Backend() = default;
};

}  // namespace bord::term

#endif  // BORD_TERM_BACKEND_HPP
