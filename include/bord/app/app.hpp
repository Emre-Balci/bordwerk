/// @file app.hpp
/// @brief The application: the main loop, the scene stack, the HUD, toasts, the log and its panel, workers and
///        metrics.

#ifndef BORD_APP_APP_HPP
#define BORD_APP_APP_HPP

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "takt/core/status.hpp"
#include "takt/time/clock.hpp"
#include "bord/app/metrics.hpp"
#include "bord/app/scene.hpp"
#include "bord/app/settings.hpp"
#include "bord/app/workers.hpp"
#include "bord/host/command.hpp"
#include "bord/host/registry.hpp"
#include "bord/log/inbox.hpp"
#include "bord/log/level.hpp"
#include "bord/log/source.hpp"
#include "bord/log/store.hpp"
#include "bord/log/wall_clock.hpp"
#include "bord/term/backend.hpp"
#include "bord/term/cell.hpp"
#include "bord/term/cell_buffer.hpp"
#include "bord/term/event.hpp"
#include "bord/term/input_decoder.hpp"
#include "bord/term/screen.hpp"
#include "bord/ui/animation.hpp"
#include "bord/ui/canvas.hpp"
#include "bord/ui/theme.hpp"

namespace bord::app {

static_assert(std::atomic<bool>::is_always_lock_free);

enum class Transition : std::uint8_t { kNone, kWipe, kSlideLeft, kSlideRight, kDissolve };
enum class ToastKind : std::uint8_t { kInfo, kGood, kWarn, kBad, kBadge };

class LogPanel;  // src/app/log_panel.hpp: the log panel's state, shared by the lower-half panel and the Log scene

struct AppOptions final {
    /// Where settings and state are kept; empty: data_directory(). Tests pass a temporary directory, or
    /// persist = false.
    std::string config_dir{};
    std::string state_dir{};
    bool persist{true};
    /// Overrides the colour depth detected from the environment when has_color_depth.
    term::ColorDepth color_depth{term::ColorDepth::kTrueColor};
    bool has_color_depth{false};
    std::uint16_t fps{30U};          ///< frames per second while something animates (1-60); idle frames wait for input
    std::size_t worker_threads{5U};  ///< see Workers: three commands at once, and still room for metrics and listings
    /// A read-only file manager: it lists, filters, previews and bookmarks, and runs the host's file actions (which
    /// apply the host's own checks), but offers no copy, move, rename, new folder or delete. For a host that runs
    /// with privileges its own rules would otherwise guard (e.g. as root). Only the host sets it: it is not a user
    /// setting, so nothing in the interface turns it off.
    bool files_read_only{false};
    /// The log panel in the lower half of the screen (search, filter, filter out, levels, export). false: no panel;
    /// the Log scene still shows the log. Whether it is shown is the user's setting (Settings::log_panel).
    bool log_panel{true};
    /// Lines the log keeps (the oldest go first); clamped to 100 … log::kMaxHistoryLines.
    std::size_t log_history_lines{10000U};
    /// The host's log sources (log::log_source() of a log::Logger or a log::LineInbox), drained into the log each
    /// frame. Each must outlive the App.
    std::vector<log::LogSource> log_sources{};
};

class App final {
public:
    /// Settings and state are loaded here (persist), the theme chosen from them.
    App(const host::Registry& registry, term::Backend& backend, AppOptions options = AppOptions{}) noexcept;
    ~App();
    App(const App&) = delete;
    App& operator=(const App&) = delete;
    App(App&&) = delete;
    App& operator=(App&&) = delete;

    /// start(), then frames until quit() (or the input is closed, or a signal asks the program to end), then stop().
    /// Pushes the title scene (or the hub, when Settings::show_title is false) if the stack is empty.
    /// @return kOk on a quit; kInterrupted when a signal ended it (quit_signal()); the backend's error otherwise.
    [[nodiscard]] takt::Status run() noexcept;

    /// For tests and embedding: start the backend, run frames one at a time, stop. step() reads input without
    /// waiting (timeout 0 on the backend; a MemoryBackend never waits anyway), handles events, drains worker posts,
    /// samples due metrics, updates by @p dt, draws and writes the frame.
    [[nodiscard]] takt::Status start() noexcept;
    [[nodiscard]] takt::Status step(takt::Duration dt) noexcept;
    void stop() noexcept;

    void push(std::unique_ptr<Scene> scene, Transition transition = Transition::kNone) noexcept;
    void pop(Transition transition = Transition::kNone) noexcept;
    void replace(std::unique_ptr<Scene> scene, Transition transition = Transition::kNone) noexcept;
    [[nodiscard]] Scene* top() noexcept;
    /// The scene under the top one (what an overlay covers), or nullptr.
    [[nodiscard]] Scene* below_top() noexcept;
    [[nodiscard]] std::size_t depth() const noexcept { return scenes_.size(); }
    void quit() noexcept { quitting_ = true; }
    /// Any thread (a host command's job, for instance): asks the App to quit at its next frame, as if the user had
    /// (settings saved, terminal restored), and wakes its loop. run() then returns kOk, so a host can use the terminal
    /// for something else (another program) and run an App again afterwards (D-15).
    void request_quit() noexcept;
    [[nodiscard]] bool quitting() const noexcept { return quitting_; }
    /// The signal (SIGTERM, SIGHUP, SIGINT) that made the App quit (term::Backend::take_termination()), or 0.
    [[nodiscard]] int quit_signal() const noexcept { return quit_signal_; }

    /// A message in the corner for a few seconds (also appended to the log: kBad as ERROR, kWarn as WARN, else INFO).
    void toast(std::string text, ToastKind kind = ToastKind::kInfo) noexcept;
    /// Appends a line to the session's log (the log panel and the Log scene), stamped with wall_now_ms(), its level
    /// guessed by log::detect_level(line, log::Level::kInfo). UI thread.
    void log(std::string_view line) noexcept;
    /// Appends a line of @p level to the log. UI thread.
    void log(log::Level level, std::string_view line) noexcept;
    /// Any thread: queues a line of @p level for the log, stamped now; the UI thread adds it at its next frame. When
    /// too many lines wait, the line is dropped and counted (the panel shows the count).
    void post_log(log::Level level, std::string_view line) noexcept;
    /// UI thread: a source drained into the log each frame from now on (as AppOptions::log_sources). It must outlive
    /// the App.
    void add_log_source(const log::LogSource& source) noexcept;
    /// The session's log: lines from App::log(), post_log(), toasts, commands' output and the host's sources.
    [[nodiscard]] const log::LogStore& log_store() const noexcept { return log_store_; }
    /// Maps the monotonic times of log records to Unix milliseconds (anchored when the App was made).
    [[nodiscard]] const log::WallClock& log_clock() const noexcept { return log_clock_; }

    /// Shows or hides the log panel (the user's setting, Settings::log_panel). Hiding it gives the focus back to
    /// the scene. Nothing changes when AppOptions::log_panel is false.
    void set_log_panel_visible(bool visible) noexcept;
    /// Whether the last frame drew the log panel: AppOptions::log_panel and Settings::log_panel, a scene that does
    /// not hide it (Scene::hides_log_panel()), and room for it.
    [[nodiscard]] bool log_panel_shown() const noexcept { return log_panel_shown_; }
    /// Gives the keyboard to the log panel (@p focus) or to the scene. The panel keeps the focus only while shown.
    void focus_log_panel(bool focus) noexcept;
    [[nodiscard]] bool log_panel_focused() const noexcept { return log_focus_ && log_panel_shown_; }
    /// The log panel's state (filters, search, view), for the Log scene, which shows it full size.
    [[nodiscard]] LogPanel& log_panel() noexcept { return *log_panel_; }
    /// The keys shown in the bottom bar and, with @p all, in the help overlay: the log panel's while it has the focus,
    /// else @p scene's (Scene::key_hints(), Scene::help_keys()).
    void current_key_hints(const Scene* scene, std::vector<KeyHint>& out, bool all = false) const noexcept;

    /// Records a finished command run (State::command_runs) and checks the milestones; unlocks give a kBadge toast
    /// when Settings::badges.
    void record_command_run(std::string_view command, takt::Status result) noexcept;

    [[nodiscard]] const host::Registry& registry() const noexcept { return *registry_; }
    /// The options the App was made with (fps and worker_threads as clamped).
    [[nodiscard]] const AppOptions& options() const noexcept { return options_; }
    [[nodiscard]] Workers& workers() noexcept { return workers_; }
    /// UI thread: @p token is cancelled when the App stops (quit by a key, a signal or request_quit()), so a job that
    /// polls it ends instead of keeping the program waiting (D-16). The runner and the file manager register their
    /// jobs' tokens; a scene that submits its own job may too. Tokens that are gone are forgotten.
    void cancel_on_stop(std::weak_ptr<host::CancelToken> token) noexcept;
    [[nodiscard]] MetricStore& metrics() noexcept { return metrics_; }
    [[nodiscard]] Settings& settings() noexcept { return settings_; }
    [[nodiscard]] State& state() noexcept { return state_; }
    /// Writes settings and state now (also done by stop()), each only when something in it was changed here, and
    /// together with what another bordwerk has written since (merge_settings(), merge_state()). A file that cannot be read
    /// is set aside, not overwritten (set_aside()). kOk without writing when not persisting.
    [[nodiscard]] takt::Status save() noexcept;

    [[nodiscard]] const ui::Theme& theme() const noexcept { return *theme_; }
    /// Selects a built-in theme and stores it in the settings. @return kNotFound for an unknown name.
    [[nodiscard]] takt::Status set_theme(std::string_view name) noexcept;
    [[nodiscard]] bool animate() const noexcept { return settings_.animations != Animations::kOff; }
    [[nodiscard]] term::ColorDepth color_depth() const noexcept { return depth_; }

    /// Shows the cursor at (@p x, @p y) of the screen after this frame (text inputs call it from draw()).
    void show_cursor(std::uint16_t x, std::uint16_t y) noexcept;
    /// Asks for frames at the full rate for @p duration even without input (animations call it).
    void keep_animating(takt::Duration duration) noexcept;

    /// The screen, for tests that inspect what was drawn.
    [[nodiscard]] const term::Screen& screen() const noexcept { return screen_; }

private:
    struct Toast final {
        std::string text{};
        ToastKind kind{ToastKind::kInfo};
        takt::Duration left{};
    };
    struct TransitionState final {
        Transition kind{Transition::kNone};
        ui::Tween progress{1.0F};
        term::CellBuffer from{};
    };

    [[nodiscard]] takt::Status frame(takt::Duration timeout, takt::Duration dt) noexcept;
    /// Turns input_ into events_, or ends what the decoder waits for when nothing has come for long enough. @p waited:
    /// the read could wait for input, so the time is measured; otherwise it is the sum of the @p dt.
    void decode_input(bool waited, takt::Duration dt) noexcept;
    [[nodiscard]] bool busy_animating() const noexcept;
    void begin_transition(Transition transition) noexcept;
    void composite_transition(const ui::Rect& area) noexcept;
    void draw_toasts(ui::Canvas& canvas) noexcept;
    void handle_event(const term::Event& event) noexcept;
    bool handle_global_key(const term::Event& event) noexcept;
    void draw_frame() noexcept;
    /// Splits @p middle between the scene and the log panel; sets log_panel_shown_ and log_panel_area_.
    [[nodiscard]] ui::Rect layout_log_panel(const ui::Rect& middle, const Scene& base) noexcept;
    /// The App's own keys and mouse routing for the log panel. @return true when @p event was used.
    bool handle_log_panel_event(const term::Event& event) noexcept;
    bool handle_log_panel_mouse(const term::Event& event) noexcept;
    void drain_logs() noexcept;
    /// A resize (an event) and a request to end (SIGTERM, SIGHUP, SIGINT: quit, D-14) from the backend.
    void take_backend_signals() noexcept;
    void sample_metrics() noexcept;
    /// Tells the user that save() has given the unreadable @p file the name @p aside; nothing when that is empty.
    void tell_aside(std::string_view file, const std::string& aside) noexcept;
    void check_milestones() noexcept;
    /// Cancels the tokens given to cancel_on_stop().
    void cancel_jobs() noexcept;
    /// Makes the backend's mouse reporting follow Settings::mouse (at start() and whenever the setting changes).
    void apply_mouse(bool force) noexcept;

    const host::Registry* registry_;
    term::Backend* backend_;
    AppOptions options_;
    term::Screen screen_{};
    term::ColorDepth depth_{term::ColorDepth::kAnsi16};
    Settings settings_{};
    State state_{};
    Settings known_settings_{};  ///< as last read or written: what differs in settings_ was changed here
    State known_state_{};
    std::string settings_path_{};
    std::string state_path_{};
    const ui::Theme* theme_;
    Workers workers_;
    MetricStore metrics_;
    std::vector<std::unique_ptr<Scene>> scenes_{};
    std::vector<std::unique_ptr<Scene>> retired_{};  ///< popped scenes, destroyed after the frame
    std::vector<Toast> toasts_{};
    log::LogStore log_store_{};
    log::LineInbox log_inbox_{};                ///< post_log()'s lines; the first of log_sources_
    std::vector<log::LogSource> log_sources_{};
    log::WallClock log_clock_{};
    std::unique_ptr<LogPanel> log_panel_;
    ui::Rect log_panel_area_{};                 ///< where the last frame drew the panel (screen cells)
    bool log_panel_shown_{false};
    bool log_focus_{false};
    TransitionState transition_{};
    term::InputDecoder decoder_{};
    std::vector<term::Event> events_{};
    std::string input_{};
    std::string output_{};
    takt::TimePoint input_at_{};    ///< when the last input came
    takt::Duration input_quiet_{};  ///< how long there has been none
    takt::Duration animate_left_{};
    bool started_{false};
    bool quitting_{false};
    std::atomic<bool> quit_requested_{false};  ///< request_quit(), from any thread; taken by the next frame
    int quit_signal_{0};
    std::vector<std::string> last_words_{};  ///< what stop() writes to standard error, once the terminal is given back
    bool mouse_on_{false};  ///< What apply_mouse() last set.
    std::vector<std::weak_ptr<host::CancelToken>> stop_tokens_{};
    /// What the samples of the metrics poll: cancelled when the App stops.
    std::shared_ptr<host::CancelToken> sampling_{std::make_shared<host::CancelToken>()};
    bool cursor_visible_{false};
    std::uint16_t cursor_x_{0U};
    std::uint16_t cursor_y_{0U};
};

/// Runs bordwerk on the real terminal for @p registry: creates a Terminal and an App, runs it (the App turns mouse
/// reporting on or off per Settings::mouse).
/// @return kOk on a normal quit; kInterrupted when SIGTERM, SIGHUP or SIGINT ended it (after a clean quit: settings
/// saved, terminal restored; a second such signal ends the process at once, but not a SIGHUP soon after the first);
/// kNotSupported when standard input or output is not a terminal (the host should then fall back to its plain CLI);
/// other errors from the terminal.
[[nodiscard]] takt::Status run(const host::Registry& registry, AppOptions options = AppOptions{}) noexcept;

}  // namespace bord::app

#endif  // BORD_APP_APP_HPP
