/// @file workers.hpp
/// @brief Worker threads for blocking work, and the queue of results back to the UI thread.

#ifndef BORD_APP_WORKERS_HPP
#define BORD_APP_WORKERS_HPP

#include <array>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

#include "takt/core/status.hpp"

namespace bord::app {

/// What a job is for: long ones must not take all the workers from what the user waits for.
enum class Lane : std::uint8_t {
    kQuick,   ///< somebody waits for it: a listing, a preview, a file operation (one at a time)
    kRun,     ///< a command, which may take hours
    kMetric,  ///< a sample of a metric
};

/// A fixed pool of threads running jobs in submission order (several at once), and a queue of functions that the UI
/// thread runs at its next frame. The UI thread's only lock is the post queue's, held just to swap the queue out,
/// never while running a job (AGENTS.md: the UI thread never waits on a lock a worker holds for long).
///
/// A job of a lane that has its share of the threads waits, and later ones of other lanes go first: all but one thread
/// may be busy with runs and metrics, and from four threads on all but two with either of them. A single thread takes
/// them all in turn.
class Workers final {
public:
    using Job = std::function<void()>;

    /// Starts @p threads threads (1 to 16; clamped).
    explicit Workers(std::size_t threads = 5U) noexcept;
    /// Stops taking jobs, lets running jobs finish, drops queued ones, joins the threads. Jobs must poll their
    /// CancelToken so this does not wait long.
    ~Workers();
    Workers(const Workers&) = delete;
    Workers& operator=(const Workers&) = delete;
    Workers(Workers&&) = delete;
    Workers& operator=(Workers&&) = delete;

    /// Queues @p job for a worker thread. @return kOk; kNotRunning after shutdown(); kResourceLimit when 1024 jobs
    /// are already queued.
    [[nodiscard]] takt::Status submit(Job job, Lane lane = Lane::kQuick) noexcept;

    /// Queues @p fn to run on the UI thread at its next drain(), then calls the wake function. Thread-safe.
    void post(Job fn) noexcept;

    /// UI thread: runs the posted functions, oldest first, at most @p max. @return how many ran.
    std::size_t drain(std::size_t max = 4096U) noexcept;
    /// Whether functions wait for a drain(): the UI thread should not sleep then.
    [[nodiscard]] bool has_posted() const noexcept;

    /// Called (from any thread) after each post(), e.g. Backend::wake. Set before submitting jobs.
    void set_wake(std::function<void()> wake) noexcept;

    /// Jobs queued or running.
    [[nodiscard]] std::size_t busy() const noexcept;

    /// Takes no more jobs and drops those that wait; the running ones go on. submit() fails afterwards.
    void close() noexcept;

    /// close(), and waits for the running jobs, as the destructor does.
    void shutdown() noexcept;

private:
    static constexpr std::size_t kLanes{3U};
    struct Queued final {
        Job job{};
        Lane lane{Lane::kQuick};
    };

    void work() noexcept;
    /// The first job whose lane has room; jobs_.end() when there is none. Under jobs_mutex_.
    [[nodiscard]] std::deque<Queued>::iterator next_job() noexcept;
    [[nodiscard]] std::size_t running() const noexcept { return running_[0U] + running_[1U] + running_[2U]; }

    mutable std::mutex jobs_mutex_{};
    std::condition_variable jobs_cv_{};
    std::deque<Queued> jobs_{};
    std::array<std::size_t, kLanes> running_{};  ///< per lane
    std::array<std::size_t, kLanes> limits_{};   ///< per lane
    std::size_t long_limit_{1U};                 ///< runs and metrics together
    bool stopping_{false};
    mutable std::mutex posted_mutex_{};
    std::vector<Job> posted_{};
    std::function<void()> wake_{};
    std::vector<std::thread> threads_{};
};

}  // namespace bord::app

#endif  // BORD_APP_WORKERS_HPP
