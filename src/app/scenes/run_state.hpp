/// @file run_state.hpp
/// @brief A job on a worker thread whose output and progress the UI thread shows: commands, file actions, file
/// operations. The job writes through PostingOutput into a RunInbox, which the UI thread empties at its next frame
/// (Workers::post); the scene only reads RunState on the UI thread. Jobs hold the state by shared_ptr, never a scene
/// pointer, so a scene that is closed while its job runs is safe.

#ifndef BORD_SRC_APP_SCENES_RUN_STATE_HPP
#define BORD_SRC_APP_SCENES_RUN_STATE_HPP

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "takt/core/status.hpp"
#include "takt/time/clock.hpp"
#include "bord/app/app.hpp"
#include "bord/app/workers.hpp"
#include "bord/host/command.hpp"
#include "bord/log/level.hpp"
#include "bord/log/text.hpp"
#include "bord/term/utf8.hpp"

namespace bord::app::detail {

static_assert(std::atomic<bool>::is_always_lock_free);

/// What a job has reported and the UI thread has not taken yet. It is bounded: a job that writes faster than the UI can
/// follow waits for it, as it would for a terminal. Once it is cancelled it does not wait any more (the App may be
/// ending, and then nobody takes anything): the oldest lines go, for a program may still say how it cleans up.
class RunInbox final {
public:
    /// What the UI thread takes in one go, which has to fit into a frame.
    static constexpr std::size_t kMaxLines{1024U};
    static constexpr std::size_t kMaxBytes{std::size_t{256U} << 10U};

    struct Content final {
        std::vector<std::string> lines{};
        bool has_progress{false};
        float progress{-1.0F};
        std::string label{};
    };

    /// The job. @return true when the UI thread has to be told: nothing was waiting for it.
    [[nodiscard]] bool add_line(const std::string_view text, const host::CancelToken& cancel) noexcept {
        std::unique_lock<std::mutex> lock{mutex_};
        for (std::uint64_t waits{0U}; full() && !cancel.cancelled() && (waits < kMaxWaits); ++waits) {
            static_cast<void>(room_.wait_for(lock, std::chrono::milliseconds{20}));  // the token has no condition
        }
        if (full()) {
            const auto half{static_cast<std::ptrdiff_t>((content_.lines.size() + 1U) / 2U)};
            std::for_each(content_.lines.begin(), content_.lines.begin() + half,
                          [this](const std::string& line) { bytes_ -= line.size(); });
            content_.lines.erase(content_.lines.begin(), content_.lines.begin() + half);
        }
        content_.lines.emplace_back(text);
        bytes_ += text.size();
        return tell();
    }

    [[nodiscard]] bool set_progress(const float progress, const std::string_view label) noexcept {
        const std::scoped_lock<std::mutex> lock{mutex_};
        content_.has_progress = true;
        content_.progress = progress;
        content_.label = label;
        return tell();
    }

    /// The UI thread: everything that waits.
    [[nodiscard]] Content take() noexcept {
        Content taken{};
        {
            const std::scoped_lock<std::mutex> lock{mutex_};
            std::swap(taken, content_);
            bytes_ = 0U;
            told_ = false;
        }
        room_.notify_all();
        return taken;
    }

private:
    static constexpr std::uint64_t kMaxWaits{1ULL << 40U};

    [[nodiscard]] bool full() const noexcept {
        return (content_.lines.size() >= kMaxLines) || (bytes_ >= kMaxBytes);
    }
    [[nodiscard]] bool tell() noexcept { return !std::exchange(told_, true); }

    std::mutex mutex_{};
    std::condition_variable room_{};
    Content content_{};
    std::size_t bytes_{0U};
    bool told_{false};  ///< the UI thread knows that something waits
};

struct RunState;
/// Called on the UI thread when the job ends, after state.done is set.
using RunDone = std::function<void(App& app, const RunState& state)>;

/// What the UI shows of a run. Written only on the UI thread (by posted functions); cancel, inbox and taken are
/// thread-safe.
struct RunState final {
    static constexpr std::size_t kMaxLines{10000U};
    host::CancelToken cancel{};
    RunInbox inbox{};
    std::atomic<bool> taken{false};  ///< by the worker that does it, or by a cancel that came before one did
    std::weak_ptr<const RunDone> on_done{};  ///< the job holds it: what it holds may hold this state
    std::vector<std::string> lines{};
    float progress{-1.0F};  ///< < 0: unknown
    std::string label{};
    bool running{false};
    bool begun{false};  ///< a worker is at it
    takt::TimePoint submitted{};
    bool done{false};
    takt::Status status{takt::Status::kOk};

    /// Whether it has been waiting for a free worker for long enough to say so.
    [[nodiscard]] bool waiting() const noexcept {
        return running && !begun && ((takt::MonotonicClock::now() - submitted) > std::chrono::milliseconds{300});
    }
};

constexpr std::string_view kWaitingText{"Waiting: other jobs are running"};

/// @p text as the run's pane shows it: no escape sequences and control characters (log::sanitize()), tabs as spaces up
/// to the next of every eight columns, and of a line that writes over itself (a progress bar with '\r') what it ends as.
[[nodiscard]] inline std::string pane_text(std::string_view text) noexcept {
    constexpr std::size_t kTab{8U};
    while (!text.empty() && (text.back() == '\r')) {
        text.remove_suffix(1U);
    }
    const std::size_t over{text.rfind('\r')};
    text.remove_prefix((over == std::string_view::npos) ? 0U : (over + 1U));
    std::string out{};
    std::size_t width{0U};
    const std::size_t pieces{text.size() + 1U};  // at most: every round but the last takes a tab away
    for (std::size_t piece{0U}; piece < pieces; ++piece) {
        const std::size_t tab{text.find('\t')};
        const std::size_t begin{out.size()};
        log::sanitize(text.substr(0U, tab), out);
        width += term::text_width(std::string_view{out}.substr(begin));
        if (tab == std::string_view::npos) {
            break;
        }
        const std::size_t spaces{kTab - (width % kTab)};
        out.append(spaces, ' ');
        width += spaces;
        text.remove_prefix(tab + 1U);
    }
    return out;
}

/// host::Output that hands over to the UI thread. Lines with '\n' are split.
class PostingOutput final : public host::Output {
public:
    PostingOutput(Workers& workers, std::shared_ptr<RunState> state, std::string log_prefix, App* app) noexcept
        : workers_{&workers}, state_{std::move(state)}, prefix_{std::move(log_prefix)}, app_{app} {}
    ~PostingOutput() = default;
    PostingOutput(const PostingOutput&) = delete;
    PostingOutput& operator=(const PostingOutput&) = delete;
    PostingOutput(PostingOutput&&) = delete;
    PostingOutput& operator=(PostingOutput&&) = delete;

    void line(const std::string_view text) noexcept override {
        std::size_t start{0U};
        for (std::size_t guard{0U}; guard <= text.size(); ++guard) {
            const std::size_t end{text.find('\n', start)};
            const std::string_view piece{text.substr(start, (end == std::string_view::npos) ? std::string_view::npos
                                                                                          : (end - start))};
            if (state_->inbox.add_line(piece, state_->cancel)) {
                post_content();
            }
            if (end == std::string_view::npos) {
                break;
            }
            start = end + 1U;
        }
    }

    void progress(const float ratio, const std::string_view label) noexcept override {
        float clamped{ratio};
        if (ratio < 0.0F) {
            clamped = -1.0F;
        } else if (ratio > 1.0F) {
            clamped = 1.0F;
        } else {
            // In range.
        }
        if (state_->inbox.set_progress(clamped, label)) {
            post_content();
        }
    }

    [[nodiscard]] const host::CancelToken* cancel() const noexcept override { return &state_->cancel; }

private:
    /// Has the UI thread take what is in the inbox, all of it at once.
    void post_content() noexcept {
        workers_->post([state = state_, app = app_, prefix = prefix_]() {
            RunInbox::Content content{state->inbox.take()};
            for (const std::string& line : content.lines) {
                std::string text{pane_text(line)};
                if (state->lines.size() >= RunState::kMaxLines) {
                    state->lines.erase(state->lines.begin(),
                                       state->lines.begin() + static_cast<std::ptrdiff_t>(RunState::kMaxLines / 10U));
                }
                if ((app != nullptr) && !prefix.empty()) {
                    // The line is already in the run's own pane: DEBUG in the log, unless it names a level ("error:",
                    // "[WARN]"), so its warnings and errors still show with the panel's default levels.
                    app->log(log::detect_level(text, log::Level::kDebug), prefix + text);
                }
                state->lines.push_back(std::move(text));
            }
            if (content.has_progress) {
                state->progress = content.progress;
                state->label = std::move(content.label);
            }
        });
    }

    Workers* workers_;
    std::shared_ptr<RunState> state_;
    std::string prefix_;
    App* app_;
};

using RunWork = std::function<takt::Status(host::Output& out, const host::CancelToken& cancel)>;

/// The end of a run (UI thread).
inline void end_run(App& app, RunState& state, const takt::Status status, const RunDone& on_done) noexcept {
    state.running = false;
    state.done = true;
    state.status = status;
    if (on_done) {
        on_done(app, state);
    }
}

/// Cancels a run (UI thread). One that still waits for a worker ends at once: it may be hours until one is free.
inline void cancel_run(App& app, RunState& state) noexcept {
    const std::shared_ptr<const RunDone> on_done{state.on_done.lock()};
    state.cancel.cancel();
    if (state.running && !state.taken.exchange(true)) {
        end_run(app, state, takt::Status::kInterrupted, on_done ? *on_done : RunDone{});
    }
}

/// Starts @p work on a worker. @p log_prefix (e.g. "[scan] "): each output line is also appended to the App's log.
/// @return kOk, or Workers::submit's error (then state is marked done with that status, and on_done is not called).
[[nodiscard]] inline takt::Status start_run(App& app, const std::shared_ptr<RunState>& state, const RunWork& work,
                                              const RunDone& on_done, const std::string& log_prefix = {},
                                              const Lane lane = Lane::kRun) noexcept {
    state->lines.clear();
    state->progress = -1.0F;
    state->label.clear();
    state->running = true;
    state->begun = false;
    state->taken = false;
    state->submitted = takt::MonotonicClock::now();
    state->done = false;
    state->status = takt::Status::kOk;
    const auto done{std::make_shared<const RunDone>(on_done)};
    state->on_done = done;
    Workers* const workers{&app.workers()};
    App* const app_ptr{&app};
    app.cancel_on_stop(std::shared_ptr<host::CancelToken>{state, &state->cancel});  // quitting cancels the run
    const takt::Status submitted{workers->submit([workers, app_ptr, state, work, done, log_prefix]() {
        if (state->taken.exchange(true)) {
            return;  // cancelled while it waited for a worker, and ended then
        }
        PostingOutput out{*workers, state, log_prefix, app_ptr};
        workers->post([state]() { state->begun = true; });
        takt::Status status{takt::Status::kInterrupted};
        if (!state->cancel.cancelled()) {
            status = work ? work(out, state->cancel) : takt::Status::kNotSupported;
        }
        workers->post([app_ptr, state, status, done]() { end_run(*app_ptr, *state, status, *done); });
    }, lane)};
    if (submitted != takt::Status::kOk) {
        state->running = false;
        state->done = true;
        state->status = submitted;
    }
    return submitted;
}

}  // namespace bord::app::detail

#endif  // BORD_SRC_APP_SCENES_RUN_STATE_HPP
