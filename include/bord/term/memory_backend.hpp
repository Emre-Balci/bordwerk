/// @file memory_backend.hpp
/// @brief A Backend in memory, for headless tests: scripted input, captured output, a size that tests set.

#ifndef BORD_TERM_MEMORY_BACKEND_HPP
#define BORD_TERM_MEMORY_BACKEND_HPP

#include <atomic>
#include <cstdint>
#include <deque>
#include <string>
#include <string_view>

#include "takt/core/status.hpp"
#include "takt/time/clock.hpp"
#include "bord/term/backend.hpp"

namespace bord::term {

static_assert(std::atomic<bool>::is_always_lock_free);
static_assert(std::atomic<int>::is_always_lock_free);

/// Not thread-safe except wake() (an atomic flag). read() never sleeps: with no scripted input it returns kOk and
/// no bytes at once, so a test loop runs as fast as it is driven.
class MemoryBackend final : public Backend {
public:
    explicit MemoryBackend(Size size = Size{80U, 24U}) noexcept;
    ~MemoryBackend() = default;
    MemoryBackend(const MemoryBackend&) = delete;
    MemoryBackend& operator=(const MemoryBackend&) = delete;
    MemoryBackend(MemoryBackend&&) = delete;
    MemoryBackend& operator=(MemoryBackend&&) = delete;

    [[nodiscard]] takt::Status start() noexcept override;
    void stop() noexcept override;
    /// Returns the next scripted chunk (one push_input() call per read()), or no bytes when none is left; after
    /// close_input() and the last chunk, kDisconnected.
    [[nodiscard]] takt::Status read(std::string& out, takt::Duration timeout) noexcept override;
    [[nodiscard]] takt::Status write(std::string_view bytes) noexcept override;
    [[nodiscard]] Size size() const noexcept override { return size_; }
    [[nodiscard]] bool take_resize() noexcept override;
    [[nodiscard]] int take_termination() noexcept override { return termination_.exchange(0); }
    /// Records the state (mouse()); writes nothing. kNotRunning before start().
    [[nodiscard]] takt::Status set_mouse(bool on) noexcept override;
    void wake() noexcept override;

    /// As if @p signal_number (SIGTERM, SIGHUP, SIGINT) had asked the program to end: take_termination() returns it
    /// once. Any thread.
    void signal_termination(const int signal_number) noexcept {
        termination_.store(signal_number);
        wake();
    }

    /// Queues bytes that a later read() returns, as one chunk.
    void push_input(std::string_view bytes) noexcept;
    /// After the queued chunks, read() reports kDisconnected.
    void close_input() noexcept { closed_ = true; }
    /// Changes the size; take_resize() then returns true once.
    void set_size(Size size) noexcept;

    [[nodiscard]] bool started() const noexcept { return started_; }
    /// Whether mouse reporting is on: as set_mouse() left it (on from start(), as a Terminal's default is).
    [[nodiscard]] bool mouse() const noexcept { return mouse_; }
    /// Everything written since the last clear_output().
    [[nodiscard]] const std::string& output() const noexcept { return output_; }
    void clear_output() noexcept { output_.clear(); }

private:
    std::deque<std::string> input_{};
    std::string output_{};
    Size size_{};
    bool started_{false};
    bool resized_{false};
    bool closed_{false};
    bool mouse_{false};
    std::atomic<bool> woken_{false};
    std::atomic<int> termination_{0};
};

}  // namespace bord::term

#endif  // BORD_TERM_MEMORY_BACKEND_HPP
