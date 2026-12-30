#include "bord/app/app.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "takt/core/status.hpp"
#include "takt/numeric/float.hpp"
#include "takt/time/clock.hpp"
#include "bord/app/clock.hpp"
#include "bord/app/scenes.hpp"
#include "bord/app/settings.hpp"
#include "bord/log/level.hpp"
#include "bord/log/source.hpp"
#include "bord/log/store.hpp"
#include "bord/term/cell.hpp"
#include "bord/term/cell_buffer.hpp"
#include "bord/term/event.hpp"
#include "bord/term/terminal.hpp"
#include "bord/term/utf8.hpp"
#include "bord/ui/canvas.hpp"
#include "bord/ui/chrome.hpp"
#include "bord/ui/text.hpp"
#include "bord/ui/theme.hpp"
#include "log_panel.hpp"

namespace bord::app {

namespace {

using namespace std::chrono_literals;

/// Without a byte for so long, an ESC that came last is the Escape key.
constexpr takt::Duration kEscapeTimeout{25ms};
/// Without a byte for so long, the rest of a sequence or of a paste is not coming. A slow connection pauses for less.
constexpr takt::Duration kRestTimeout{5s};
/// Ctrl+C on its own, after so long without a byte, is the user also in the middle of a paste.
constexpr takt::Duration kCtrlCQuiet{500ms};
constexpr std::string_view kCtrlC{"\x03"};
constexpr takt::Duration kToastTime{3s};
constexpr takt::Duration kIdleWait{250ms};
constexpr takt::Duration kNoWait{1ms};  ///< more is waiting than one frame takes
/// How long the App waits, when it ends, for cancelled jobs before it says on stderr that it is waiting.
constexpr takt::Duration kStopGrace{500ms};
constexpr takt::Duration kWindowlessGrace{5s};
constexpr std::uint32_t kStopGracePolls{50U};
constexpr std::size_t kMaxToasts{3U};
constexpr std::size_t kMinLogHistory{100U};
/// post_log()'s inbox: lines waiting for the next frame, and the longest line it keeps.
constexpr std::size_t kLogInboxLines{1024U};
constexpr std::size_t kLogInboxLineBytes{1024U};
/// Records taken from each log source per frame.
constexpr std::size_t kLogDrainPerFrame{4096U};
/// The log panel takes the lower half of the area between the bars when it has at least this many rows.
constexpr std::uint16_t kMinLogPanelSplit{14U};
/// The run loop's bound: about 4.5 years of frames at 30 fps; a session never gets there.
constexpr std::uint64_t kMaxFrames{1ULL << 32U};

[[nodiscard]] takt::Duration transition_time(const Animations animations) noexcept {
    return (animations == Animations::kReduced) ? takt::Duration{120ms} : takt::Duration{260ms};
}

[[nodiscard]] term::ColorDepth environment_depth() noexcept {
    // getenv is not thread-safe against setenv; bordwerk reads the environment once, here, before workers start.
    return term::detect_color_depth(std::getenv("TERM"),       // NOLINT(concurrency-mt-unsafe): see above
                                    std::getenv("COLORTERM"),  // NOLINT(concurrency-mt-unsafe): see above
                                    std::getenv("NO_COLOR"));  // NOLINT(concurrency-mt-unsafe): see above
}

[[nodiscard]] term::ColorDepth choose_depth(const AppOptions& options) noexcept {
    return options.has_color_depth ? options.color_depth : environment_depth();
}

[[nodiscard]] log::Level toast_level(const ToastKind kind) noexcept {
    log::Level level{log::Level::kInfo};
    if (kind == ToastKind::kBad) {
        level = log::Level::kError;
    } else if (kind == ToastKind::kWarn) {
        level = log::Level::kWarn;
    } else {
        // Information, good news and badges are INFO.
    }
    return level;
}

[[nodiscard]] bool is_ctrl_char(const term::Event& event, const char32_t ch) noexcept {
    return (event.type == term::EventType::kKey) && (event.key == term::Key::kChar) && (event.ch == ch) &&
           ((event.mods & term::mod::kCtrl) != 0U);
}

[[nodiscard]] const term::Style& toast_style(const ui::Theme& theme, const ToastKind kind) noexcept {
    const term::Style* style{&theme.accent};
    if (kind == ToastKind::kGood) {
        style = &theme.good;
    } else if (kind == ToastKind::kWarn) {
        style = &theme.warn;
    } else if (kind == ToastKind::kBad) {
        style = &theme.bad;
    } else {
        // kInfo and kBadge use the accent.
    }
    return *style;
}

/// A deterministic per-cell threshold in [0, 1) for the dissolve transition.
[[nodiscard]] float cell_noise(const std::uint32_t x, const std::uint32_t y) noexcept {
    std::uint32_t h{(x * 73856093U) ^ (y * 19349663U)};
    h ^= h >> 13U;
    h *= 0x5bd1e995U;
    h ^= h >> 15U;
    return static_cast<float>(h & 0xFFFFU) / 65536.0F;
}

}  // namespace

// --- App --------------------------------------------------------------------------------------------------------

App::App(const host::Registry& registry, term::Backend& backend, AppOptions options) noexcept
    : registry_{&registry},
      backend_{&backend},
      options_{std::move(options)},
      depth_{choose_depth(options_)},
      theme_{&ui::default_theme()},
      workers_{options_.worker_threads},
      metrics_{registry},
      log_clock_{make_log_clock()},
      log_panel_{std::make_unique<LogPanel>()} {
    std::string settings_problem{};
    std::string state_problem{};
    if (options_.persist) {
        std::string config_dir{options_.config_dir};
        std::string state_dir{options_.state_dir};
        if (config_dir.empty()) {
            // Ignored: without HOME nothing is saved, and the program still runs.
            static_cast<void>(data_directory(registry.app_name(), "config", config_dir));
        }
        if (state_dir.empty()) {
            // Ignored: without HOME nothing is saved, and the program still runs.
            static_cast<void>(data_directory(registry.app_name(), "state", state_dir));
        }
        if (!config_dir.empty()) {
            settings_path_ = config_dir + "/settings.json";
            // Ignored: the defaults stay; the problem is told below.
            static_cast<void>(load_settings(settings_path_, settings_, &settings_problem));
        }
        if (!state_dir.empty()) {
            state_path_ = state_dir + "/state.json";
            // Ignored: the defaults stay; the problem is told below.
            static_cast<void>(load_state(state_path_, state_, &state_problem));
        }
        known_settings_ = settings_;
        known_state_ = state_;
    }
    const ui::Theme* const chosen{ui::find_theme(settings_.theme)};
    if (chosen != nullptr) {
        theme_ = chosen;
    }
    if (depth_ == term::ColorDepth::kMono) {
        const ui::Theme* const mono{ui::find_theme("mono")};
        if (mono != nullptr) {
            theme_ = mono;
        }
    }
    if (options_.fps < 1U) {
        options_.fps = 1U;
    } else if (options_.fps > 60U) {
        options_.fps = 60U;
    } else {
        // In range.
    }
    log::StoreConfig log_config{};
    log_config.history_lines = std::min(std::max(options_.log_history_lines, kMinLogHistory), log::kMaxHistoryLines);
    options_.log_history_lines = log_config.history_lines;
    static_cast<void>(log_store_.init(log_config));  // the sizes are constants in range
    static_cast<void>(log_inbox_.init(kLogInboxLines, kLogInboxLineBytes));  // the sizes are constants in range
    log_sources_.push_back(log::log_source(log_inbox_));
    for (const log::LogSource& source : options_.log_sources) {
        add_log_source(source);
    }
    term::Backend* const wake_target{backend_};
    workers_.set_wake([wake_target]() { wake_target->wake(); });
    if (!settings_problem.empty()) {
        toast("settings.json is not used: " + settings_problem, ToastKind::kWarn);
    }
    if (!state_problem.empty()) {
        toast("state.json is not used: " + state_problem, ToastKind::kWarn);
    }
}

App::~App() {
    stop();
    cancel_jobs();  // stop() did unless the App never started
    // Jobs may hold state shared with scenes; join them before the scenes go. A job that polls its CancelToken has
    // ended or ends soon; one that does not keeps the program waiting, so say so (the terminal is restored by now).
    workers_.close();  // what has not begun does not begin now
    const takt::TimePoint until{takt::MonotonicClock::now() + kStopGrace};
    for (std::uint32_t n{0U}; (n < kStopGracePolls) && (workers_.busy() > 0U); ++n) {
        if (takt::MonotonicClock::now() >= until) {
            break;
        }
        std::this_thread::sleep_for(kStopGrace / kStopGracePolls);
    }
    if (workers_.busy() > 0U) {
        std::fprintf(stderr, "%s: waiting for a running job to end\n", registry_->app_name().c_str());  // NOLINT(cppcoreguidelines-pro-type-vararg,hicpp-vararg): the C library
    }
    // When the window was closed nobody could end the program any more. It gets longer than a program takes that is
    // stopped (2 s), and ends then whatever its jobs do.
    const takt::TimePoint last{takt::MonotonicClock::now() + kWindowlessGrace};
    for (std::uint32_t n{0U}; (n < kStopGracePolls * 100U) && (workers_.busy() > 0U); ++n) {
        if (takt::MonotonicClock::now() >= last) {
            backend_->end_process();
            break;
        }
        std::this_thread::sleep_for(kStopGrace / kStopGracePolls);
    }
    workers_.shutdown();
    scenes_.clear();
    retired_.clear();
}

takt::Status App::start() noexcept {
    if (started_) {
        return takt::Status::kAlreadyRunning;
    }
    const takt::Status status{backend_->start()};
    if (status != takt::Status::kOk) {
        return status;
    }
    const term::Size size{backend_->size()};
    static_cast<void>(screen_.resize(size.columns, size.rows));  // a size out of range leaves the screen blank
    started_ = true;
    quitting_ = false;
    quit_signal_ = 0;
    sampling_ = std::make_shared<host::CancelToken>();
    decoder_ = term::InputDecoder{};  // an earlier run may have ended in the middle of a paste
    input_at_ = takt::MonotonicClock::now();
    input_quiet_ = takt::Duration{0};
    apply_mouse(true);
    // A request made before start() (or by an earlier run of this App) counts too: it is taken at the first frame.
    return takt::Status::kOk;
}

void App::stop() noexcept {
    if (!started_) {
        return;
    }
    cancel_jobs();
    const takt::Status saved{save()};
    backend_->stop();
    started_ = false;
    if (saved != takt::Status::kOk) {
        last_words_.push_back(std::string{"settings could not be saved: "} + takt::to_string(saved));
    }
    for (const std::string& words : last_words_) {
        const std::string text{registry_->app_name() + ": " + words};
        static_cast<void>(std::fprintf(stderr, "%s\n", text.c_str()));  // NOLINT(cppcoreguidelines-pro-type-vararg,hicpp-vararg): the C library
    }
    last_words_.clear();
}

takt::Status App::save() noexcept {
    // The paths are empty without AppOptions::persist, and where the user has no home directory.
    std::string aside{};
    const takt::Status settings{settings_path_.empty()
                                      ? takt::Status::kOk
                                      : update_settings(settings_path_, settings_, known_settings_, &aside)};
    tell_aside("settings.json", aside);
    aside.clear();
    const takt::Status state{state_path_.empty() ? takt::Status::kOk
                                                   : update_state(state_path_, state_, known_state_, &aside)};
    tell_aside("state.json", aside);
    return (settings != takt::Status::kOk) ? settings : state;
}

void App::tell_aside(const std::string_view file, const std::string& aside) noexcept {
    if (!aside.empty()) {
        std::string text{file};
        text += " could not be read, so there is a new one; the old one is now " + aside;
        last_words_.push_back(text);  // a toast is not seen any more when bordwerk ends
        toast(std::move(text), ToastKind::kWarn);
    }
}

takt::Status App::run() noexcept {
    takt::Status status{start()};
    if (status != takt::Status::kOk) {
        return status;
    }
    if (scenes_.empty()) {
        push(settings_.show_title ? make_title_scene() : make_hub_scene());
    }
    takt::TimePoint last{takt::MonotonicClock::now()};
    for (std::uint64_t n{0U}; (n < kMaxFrames) && !quitting_ && !scenes_.empty(); ++n) {
        const takt::Duration period{std::chrono::duration_cast<takt::Duration>(1s) / options_.fps};
        const takt::Duration pause{busy_animating() ? period : kIdleWait};
        const takt::Duration wait{workers_.has_posted() ? kNoWait : pause};
        const takt::TimePoint now{takt::MonotonicClock::now()};
        status = frame(wait, now - last);
        last = now;
        if (status == takt::Status::kDisconnected) {
            status = takt::Status::kOk;
            break;
        }
        if (status != takt::Status::kOk) {
            break;
        }
    }
    stop();
    if ((status == takt::Status::kOk) && (quit_signal_ != 0)) {
        status = takt::Status::kInterrupted;
    }
    return status;
}

takt::Status App::step(const takt::Duration dt) noexcept {
    if (!started_) {
        return takt::Status::kNotRunning;
    }
    return frame(takt::Duration{0}, dt);
}

bool App::busy_animating() const noexcept {
    return !transition_.progress.done() || !toasts_.empty() || (animate_left_ > takt::Duration{0}) ||
           decoder_.pending();
}

void App::request_quit() noexcept {
    quit_requested_.store(true, std::memory_order_release);
    backend_->wake();
}

void App::take_backend_signals() noexcept {
    if (quit_requested_.exchange(false, std::memory_order_acq_rel)) {
        quit();
    }
    if (backend_->take_resize()) {
        const term::Size size{backend_->size()};
        static_cast<void>(screen_.resize(size.columns, size.rows));  // a size out of range leaves the screen blank
        events_.push_back(term::Event::resize_event(size.columns, size.rows));
    }
    const int termination{backend_->take_termination()};
    if ((termination != 0) && (quit_signal_ == 0)) {
        // As if the user had quit: settings are saved and the terminal restored. A host that cancels its work on the
        // signal got it too (the Terminal passes it on to the handler it had).
        quit_signal_ = termination;
        quit();
    }
}

void App::cancel_on_stop(std::weak_ptr<host::CancelToken> token) noexcept {
    stop_tokens_.erase(std::remove_if(stop_tokens_.begin(), stop_tokens_.end(),
                                      [](const std::weak_ptr<host::CancelToken>& t) { return t.expired(); }),
                       stop_tokens_.end());
    stop_tokens_.push_back(std::move(token));
}

void App::cancel_jobs() noexcept {
    sampling_->cancel();
    for (const std::weak_ptr<host::CancelToken>& weak : stop_tokens_) {
        const std::shared_ptr<host::CancelToken> token{weak.lock()};
        if (token) {
            token->cancel();
        }
    }
    stop_tokens_.clear();
}

void App::apply_mouse(const bool force) noexcept {
    if (!force && (settings_.mouse == mouse_on_)) {
        return;
    }
    // A backend without a mouse, or a failed write: remembered all the same, so it is not tried every frame.
    static_cast<void>(backend_->set_mouse(settings_.mouse));
    mouse_on_ = settings_.mouse;
}

takt::Status App::frame(const takt::Duration timeout, const takt::Duration dt) noexcept {
    input_.clear();
    const takt::Status read_status{backend_->read(input_, decoder_.pending() ? kEscapeTimeout : timeout)};
    if ((read_status != takt::Status::kOk) && (read_status != takt::Status::kDisconnected)) {
        return read_status;
    }
    events_.clear();
    decode_input(timeout > takt::Duration{0}, std::max(dt, takt::Duration{0}));
    take_backend_signals();
    apply_mouse(false);
    for (const term::Event& event : events_) {
        handle_event(event);
        if (quitting_) {
            break;
        }
    }
    workers_.drain();
    drain_logs();
    sample_metrics();

    // Update.
    const takt::Duration step{(dt > takt::Duration{0}) ? dt : takt::Duration{0}};
    transition_.progress.update(step);
    animate_left_ = (animate_left_ > step) ? (animate_left_ - step) : takt::Duration{0};
    for (Toast& toast : toasts_) {
        toast.left = (toast.left > step) ? (toast.left - step) : takt::Duration{0};
    }
    toasts_.erase(
        std::remove_if(toasts_.begin(), toasts_.end(), [](const Toast& t) { return t.left <= takt::Duration{0}; }),
        toasts_.end());
    Scene* const scene{top()};
    if (scene != nullptr) {
        scene->update(*this, step);
    }

    if (!quitting_ && !scenes_.empty()) {
        draw_frame();
    }
    retired_.clear();
    if (read_status == takt::Status::kDisconnected) {
        return takt::Status::kDisconnected;
    }
    return takt::Status::kOk;
}

void App::decode_input(const bool waited, const takt::Duration dt) noexcept {
    // run() measures the time without input: a wake() ends a read early, so an empty read alone says nothing. step()
    // does not wait, so its dt is added up.
    const takt::TimePoint now{takt::MonotonicClock::now()};
    input_quiet_ = waited ? (now - input_at_) : (input_quiet_ + dt);
    if (!input_.empty()) {
        if (decoder_.pasting() && (input_quiet_ >= kCtrlCQuiet) && (input_ == kCtrlC)) {
            // The way out when the end marker of a paste was lost, and with it the keys.
            events_.push_back(term::Event::char_event(U'c', term::mod::kCtrl));
        } else {
            decoder_.feed(input_, events_);
        }
        input_at_ = now;
        input_quiet_ = takt::Duration{0};
    } else if (decoder_.pending() && (input_quiet_ >= (decoder_.ambiguous() ? kEscapeTimeout : kRestTimeout))) {
        decoder_.flush(events_);
        if (!events_.empty() && (events_.back().type == term::EventType::kPaste)) {
            toast("The paste broke off: only its beginning arrived", ToastKind::kWarn);
        }
    } else {
        // Nothing came, and nothing is waiting for more or it still has time.
    }
}

void App::handle_event(const term::Event& event) noexcept {
    if (event.type == term::EventType::kResize) {
        screen_.invalidate();
        return;
    }
    Scene* const scene{top()};
    if ((scene != nullptr) && !scene->overlay() && options_.log_panel) {
        if (handle_log_panel_event(event)) {
            return;
        }
        if (log_panel_focused() && (event.type != term::EventType::kMouse)) {
            // The scene gets nothing while the panel has the keyboard; the global keys still work.
            static_cast<void>(handle_global_key(event));
            return;
        }
    }
    if ((scene != nullptr) && scene->on_event(*this, event)) {
        return;
    }
    static_cast<void>(handle_global_key(event));  // the last one asked: nobody is left to take it
}

bool App::handle_log_panel_event(const term::Event& event) noexcept {
    const Scene* const scene{top()};
    if ((scene == nullptr) || scene->hides_log_panel()) {
        return false;
    }
    if (is_ctrl_char(event, U'g') || ((event.type == term::EventType::kKey) && (event.key == term::Key::kF9))) {
        if (screen_.back().rows() < (kMinLogPanelSplit + 2U)) {
            toast("The window is too small for the log panel", ToastKind::kWarn);
        } else if (!settings_.log_panel) {
            set_log_panel_visible(true);
            log_focus_ = true;
        } else {
            log_focus_ = !log_focus_;
        }
        return true;
    }
    if (is_ctrl_char(event, U't') || ((event.type == term::EventType::kKey) && (event.key == term::Key::kF12))) {
        set_log_panel_visible(!settings_.log_panel);
        return true;
    }
    if (!log_panel_shown_) {
        return false;
    }
    if (event.type == term::EventType::kMouse) {
        return handle_log_panel_mouse(event);
    }
    if (!log_focus_) {
        return false;
    }
    if (log_panel_->handle_event(*this, event)) {
        return true;
    }
    const bool plain{(event.type == term::EventType::kKey) &&
                     ((event.mods & (term::mod::kCtrl | term::mod::kAlt)) == 0U)};
    if (plain && ((event.key == term::Key::kEscape) || (event.key == term::Key::kTab) ||
                  ((event.key == term::Key::kChar) && (event.ch == U'q')))) {
        log_focus_ = false;
        return true;
    }
    return false;
}

bool App::handle_log_panel_mouse(const term::Event& event) noexcept {
    const bool press{event.mouse_action == term::MouseAction::kPress};
    if (log_panel_area_.contains(event.x, event.y)) {
        if (press) {
            log_focus_ = true;
        }
        static_cast<void>(log_panel_->handle_event(*this, event));  // a click on the panel is the panel's, used or not
        return true;
    }
    if (press) {
        log_focus_ = false;  // A click in the scene gives it the keyboard, and the click.
    }
    return false;
}

void App::set_log_panel_visible(const bool visible) noexcept {
    if (!options_.log_panel) {
        return;
    }
    settings_.log_panel = visible;
    if (!visible) {
        log_focus_ = false;
    }
}

void App::focus_log_panel(const bool focus) noexcept {
    log_focus_ = focus;
}

bool App::handle_global_key(const term::Event& event) noexcept {
    if (event.type != term::EventType::kKey) {
        return false;
    }
    const bool ctrl{(event.mods & term::mod::kCtrl) != 0U};
    const bool plain_char{(event.key == term::Key::kChar) &&
                          ((event.mods & (term::mod::kCtrl | term::mod::kAlt)) == 0U)};
    bool used{true};
    if (ctrl && (event.key == term::Key::kChar) && (event.ch == U'c')) {
        quit();
    } else if (ctrl && (event.key == term::Key::kChar) && (event.ch == U'l')) {
        screen_.invalidate();
    } else if ((ctrl && (event.key == term::Key::kChar) && (event.ch == U'p')) || (plain_char && (event.ch == U':'))) {
        push(make_palette_scene());
    } else if ((event.key == term::Key::kF1) || (plain_char && (event.ch == U'?'))) {
        push(make_help_scene());
    } else if ((event.key == term::Key::kEscape) || (plain_char && (event.ch == U'q'))) {
        if (scenes_.size() <= 1U) {
            quit();
        } else {
            pop(Transition::kSlideRight);
        }
    } else {
        used = false;
    }
    return used;
}

// --- Scene stack ------------------------------------------------------------------------------------------------

Scene* App::below_top() noexcept {
    return (scenes_.size() >= 2U) ? scenes_[scenes_.size() - 2U].get() : nullptr;
}

Scene* App::top() noexcept {
    return scenes_.empty() ? nullptr : scenes_.back().get();
}

void App::begin_transition(const Transition transition) noexcept {
    if ((transition == Transition::kNone) || !animate() || (screen_.back().columns() == 0U)) {
        transition_.kind = Transition::kNone;
        transition_.progress.finish();
        return;
    }
    transition_.kind = transition;
    transition_.from.copy_from(screen_.back());
    if ((transition_.from.columns() != screen_.back().columns()) ||
        (transition_.from.rows() != screen_.back().rows())) {
        // Ignored: the size of a buffer that exists.
        static_cast<void>(transition_.from.resize(screen_.back().columns(), screen_.back().rows()));
        transition_.from.copy_from(screen_.back());
    }
    transition_.progress.start(0.0F, 1.0F, transition_time(settings_.animations), ui::Ease::kOutCubic);
}

void App::push(std::unique_ptr<Scene> scene, const Transition transition) noexcept {
    if (scene == nullptr) {
        return;
    }
    Scene* const covered{top()};
    if ((covered != nullptr) && !scene->overlay()) {
        covered->on_exit(*this);
    }
    if (!scene->overlay()) {
        log_focus_ = false;  // A new screen gets the keyboard.
    }
    begin_transition(scene->overlay() ? Transition::kNone : transition);
    scenes_.push_back(std::move(scene));
    scenes_.back()->on_enter(*this);
}

void App::pop(const Transition transition) noexcept {
    if (scenes_.empty()) {
        return;
    }
    const bool was_overlay{scenes_.back()->overlay()};
    if (!was_overlay) {
        log_focus_ = false;  // The screen uncovered gets the keyboard.
    }
    scenes_.back()->on_exit(*this);
    begin_transition(was_overlay ? Transition::kNone : transition);
    retired_.push_back(std::move(scenes_.back()));
    scenes_.pop_back();
    Scene* const uncovered{top()};
    if ((uncovered != nullptr) && !was_overlay) {
        uncovered->on_enter(*this);
    }
}

void App::replace(std::unique_ptr<Scene> scene, const Transition transition) noexcept {
    if (scene == nullptr) {
        return;
    }
    if (!scenes_.empty()) {
        scenes_.back()->on_exit(*this);
        retired_.push_back(std::move(scenes_.back()));
        scenes_.pop_back();
    }
    log_focus_ = false;
    begin_transition(transition);
    scenes_.push_back(std::move(scene));
    scenes_.back()->on_enter(*this);
}

// --- Messages, log, milestones ------------------------------------------------------------------------------------

void App::toast(std::string text, const ToastKind kind) noexcept {
    log(toast_level(kind), text);
    if (toasts_.size() >= kMaxToasts) {
        toasts_.erase(toasts_.begin());
    }
    toasts_.push_back(Toast{std::move(text), kind, kToastTime});
}

void App::log(const std::string_view line) noexcept {
    log(log::detect_level(line, log::Level::kInfo), line);
}

void App::log(const log::Level level, const std::string_view line) noexcept {
    log_store_.add(level, wall_now_ms(), line);
}

void App::post_log(const log::Level level, const std::string_view line) noexcept {
    static_cast<void>(log_inbox_.push(level, wall_now_ms(), line));  // a full inbox counts what it drops
}

void App::add_log_source(const log::LogSource& source) noexcept {
    if (source.drain != nullptr) {
        log_sources_.push_back(source);
    }
}

void App::drain_logs() noexcept {
    // Ignored: the rest comes with the next frame.
    static_cast<void>(log::drain_sources(takt::Span<const log::LogSource>{log_sources_.data(), log_sources_.size()},
                                         log_store_, log_clock_, kLogDrainPerFrame));
}

void App::record_command_run(const std::string_view command, const takt::Status result) noexcept {
    if (result == takt::Status::kOk) {
        ++state_.command_runs[std::string{command}];
        check_milestones();
    }
}

namespace {

/// Whether a command-runs milestone has been reached.
[[nodiscard]] bool command_milestone_reached(const State& state, const host::MilestoneSpec& milestone) noexcept {
    const auto found{state.command_runs.find(milestone.target)};
    return (found != state.command_runs.end()) && (static_cast<double>(found->second) >= milestone.threshold);
}

/// Records the best value seen for a metric milestone.
void note_best(State& state, const host::MilestoneSpec& milestone, const double value, const bool at_least) noexcept {
    const auto best{state.milestone_best.find(milestone.name)};
    if ((best == state.milestone_best.end()) || (at_least ? (value > best->second) : (value < best->second))) {
        state.milestone_best[milestone.name] = value;
    }
}

/// Whether a metric milestone has been reached, updating the best value seen.
[[nodiscard]] bool metric_milestone_reached(State& state, const host::MilestoneSpec& milestone,
                                            const std::vector<MetricState>& states,
                                            const takt::Span<const host::MetricSpec> metric_specs) noexcept {
    bool reached{false};
    for (std::size_t i{0U}; (i < metric_specs.size()) && (i < states.size()); ++i) {
        if ((metric_specs[i].name != milestone.target) || (states[i].status != takt::Status::kOk)) {
            continue;
        }
        const double value{states[i].last.value};
        const bool at_least{milestone.kind == host::MilestoneSpec::Kind::kMetricAtLeast};
        note_best(state, milestone, value, at_least);
        reached = at_least ? (value >= milestone.threshold) : (value <= milestone.threshold);
    }
    return reached;
}

}  // namespace

void App::check_milestones() noexcept {
    const std::vector<MetricState>& states{metrics_.states()};
    const auto metric_specs{registry_->metrics()};
    for (const host::MilestoneSpec& milestone : registry_->milestones()) {
        if (std::find(state_.unlocked.begin(), state_.unlocked.end(), milestone.name) != state_.unlocked.end()) {
            continue;
        }
        const bool reached{(milestone.kind == host::MilestoneSpec::Kind::kCommandRuns)
                               ? command_milestone_reached(state_, milestone)
                               : metric_milestone_reached(state_, milestone, states, metric_specs)};
        if (reached) {
            state_.unlocked.push_back(milestone.name);
            if (settings_.badges) {
                std::string text{};
                term::append_utf8(milestone.badge, text);
                text += " Unlocked: ";
                text += milestone.title;
                toast(std::move(text), ToastKind::kBadge);
            }
        }
    }
}

void App::sample_metrics() noexcept {
    std::vector<std::size_t> due{};
    metrics_.take_due(takt::MonotonicClock::now(), due);
    const auto specs{registry_->metrics()};
    for (const std::size_t index : due) {
        if (index >= specs.size()) {
            continue;
        }
        const host::SampleFunction sample{specs[index].sample};
        Workers* const workers{&workers_};
        MetricStore* const store{&metrics_};
        App* const app{this};
        const std::shared_ptr<host::CancelToken> cancel{sampling_};
        const takt::Status submitted{workers_.submit([sample, workers, store, app, index, cancel]() {
            host::MetricSample reading{};
            reading.cancel = cancel.get();
            const takt::Status status{sample ? sample(reading) : takt::Status::kNotSupported};
            reading.cancel = nullptr;
            workers->post([store, app, index, status, reading]() {
                store->record(index, status, reading, takt::MonotonicClock::now());
                app->check_milestones();
            });
        }, Lane::kMetric)};
        if (submitted != takt::Status::kOk) {
            metrics_.record(index, submitted, host::MetricSample{}, takt::MonotonicClock::now());
        }
    }
}

// --- Theme, cursor, animation ---------------------------------------------------------------------------------------

takt::Status App::set_theme(const std::string_view name) noexcept {
    const ui::Theme* const theme{ui::find_theme(name)};
    if (theme == nullptr) {
        return takt::Status::kNotFound;
    }
    theme_ = theme;
    settings_.theme = std::string{name};
    screen_.invalidate();
    return takt::Status::kOk;
}

void App::show_cursor(const std::uint16_t x, const std::uint16_t y) noexcept {
    cursor_visible_ = true;
    cursor_x_ = x;
    cursor_y_ = y;
}

void App::keep_animating(const takt::Duration duration) noexcept {
    if (animate() && (duration > animate_left_)) {
        animate_left_ = duration;
    }
}

// --- Drawing ----------------------------------------------------------------------------------------------------

void App::draw_frame() noexcept {
    term::CellBuffer& buffer{screen_.back()};
    ui::Canvas whole{buffer};
    whole.fill(theme_->base);
    const std::uint16_t width{whole.width()};
    const std::uint16_t height{whole.height()};
    if ((width == 0U) || (height == 0U)) {
        return;
    }
    cursor_visible_ = false;

    // Between the two bars: the topmost scene that is not an overlay (above the log panel when it is shown), the
    // panel, then the overlays over both.
    const auto middle_height{static_cast<std::uint16_t>((height > 2U) ? (height - 2U) : 0U)};
    const ui::Rect middle{0U, 1U, width, middle_height};
    std::size_t first{scenes_.size() - 1U};
    for (std::size_t i{scenes_.size()}; i > 0U; --i) {
        first = i - 1U;
        if (!scenes_[first]->overlay()) {
            break;
        }
    }
    const ui::Rect scene_area{layout_log_panel(middle, *scenes_[first])};
    {
        ui::Canvas canvas{buffer, scene_area};
        scenes_[first]->draw(*this, canvas);
    }
    if (!transition_.progress.done() && (transition_.kind != Transition::kNone)) {
        composite_transition(scene_area);
    }
    if (log_panel_shown_) {
        const bool focused{log_focus_ && ((first + 1U) == scenes_.size())};
        if (focused) {
            cursor_visible_ = false;  // The scene's text cursor, if any, is not where the keys go.
        }
        ui::Canvas canvas{buffer, log_panel_area_};
        log_panel_->draw(*this, canvas, focused);
    }
    for (std::size_t i{first + 1U}; i < scenes_.size(); ++i) {
        ui::Canvas canvas{buffer, middle};
        scenes_[i]->draw(*this, canvas);
    }

    // The HUD: name, scene, time; and the key hints.
    const Scene* const scene{top()};
    const std::string clock{format_local_time(wall_now(), true).substr(0U, 5U)};
    ui::draw_bar(whole, 0U, registry_->app_name(), (scene != nullptr) ? scene->title() : std::string_view{}, clock,
                 *theme_);
    std::vector<KeyHint> hints{};
    current_key_hints(scene, hints);
    std::string bottom{};
    for (const KeyHint& hint : hints) {
        bottom += hint.keys;
        bottom += ' ';
        bottom += hint.action;
        bottom += "  ";
    }
    if ((scene == nullptr) || scene->overlay() || !log_panel_focused()) {
        bottom += "? Help  q Back";  // The focused panel's own keys fill the bar; '?' still opens the help.
    }
    if (height > 1U) {
        ui::draw_bar(whole, static_cast<std::uint16_t>(height - 1U), bottom, {}, {}, *theme_);
    }
    draw_toasts(whole);

    screen_.set_cursor(cursor_visible_, cursor_x_, cursor_y_);
    output_.clear();
    screen_.render(output_, depth_);
    if (!output_.empty()) {
        static_cast<void>(backend_->write(output_));  // a terminal that is gone is noticed by the next read
    }
}

ui::Rect App::layout_log_panel(const ui::Rect& middle, const Scene& base) noexcept {
    log_panel_shown_ = false;
    log_panel_area_ = ui::Rect{};
    if (!options_.log_panel || !settings_.log_panel || base.hides_log_panel() || (middle.height < kMinLogPanelSplit)) {
        log_focus_ = false;  // A panel not drawn has no keyboard, and does not take it back when it shows again.
        return middle;
    }
    const auto panel_height{static_cast<std::uint16_t>(middle.height / 2U)};
    const auto scene_height{static_cast<std::uint16_t>(middle.height - panel_height)};
    log_panel_area_ = ui::Rect{middle.x, static_cast<std::uint16_t>(middle.y + scene_height), middle.width, panel_height};
    log_panel_shown_ = true;
    return ui::Rect{middle.x, middle.y, middle.width, scene_height};
}

void App::current_key_hints(const Scene* const scene, std::vector<KeyHint>& out, const bool all) const noexcept {
    if (scene == nullptr) {
        return;
    }
    if (log_panel_focused() && !scene->overlay()) {
        log_panel_->key_hints(out, all);
        if (!log_panel_->prompting()) {
            out.push_back({"Esc", "Back"});
        }
        return;
    }
    if (all) {
        scene->help_keys(out);
        return;
    }
    scene->key_hints(out);
    if (log_panel_shown_ && !scene->overlay()) {
        out.push_back({"^G", "Log"});
    }
}

namespace {

/// Picks the cell shown at (x, y) of a transition frame: from the old screen or the fresh one.
[[nodiscard]] const term::Cell* transition_cell(const Transition kind, const term::CellBuffer& from,
                                                const term::CellBuffer& fresh, const std::uint16_t x,
                                                const std::uint16_t y, const std::uint32_t w, const std::uint32_t shift,
                                                const float p) noexcept {
    if (kind == Transition::kWipe) {
        return (x >= shift) ? from.cell(x, y) : fresh.cell(x, y);
    }
    if (kind == Transition::kSlideLeft) {
        const std::uint32_t src{x + shift};
        return (src < w) ? from.cell(static_cast<std::uint16_t>(src), y)
                         : fresh.cell(static_cast<std::uint16_t>(src - w), y);
    }
    if (kind == Transition::kSlideRight) {
        return (x >= shift) ? from.cell(static_cast<std::uint16_t>(x - shift), y)
                            : fresh.cell(static_cast<std::uint16_t>(w - shift + x), y);
    }
    return (cell_noise(x, y) < p) ? fresh.cell(x, y) : from.cell(x, y);
}

}  // namespace

void App::composite_transition(const ui::Rect& area) noexcept {
    term::CellBuffer& buffer{screen_.back()};
    if ((transition_.from.columns() != buffer.columns()) || (transition_.from.rows() != buffer.rows())) {
        return;
    }
    term::CellBuffer fresh{};
    static_cast<void>(fresh.resize(buffer.columns(), buffer.rows()));  // the size of a buffer that exists
    fresh.copy_from(buffer);
    const float p{std::min(1.0F, std::max(0.0F, transition_.progress.value()))};
    const auto w{static_cast<std::uint32_t>(area.width)};
    const auto shift{takt::saturating_cast<std::uint32_t>(p * static_cast<float>(w))};
    for (std::uint16_t y{area.y}; (y - area.y) < area.height; ++y) {
        for (std::uint16_t x{0U}; x < area.width; ++x) {
            const term::Cell* const cell{transition_cell(transition_.kind, transition_.from, fresh, x, y, w, shift, p)};
            if ((cell != nullptr) && (cell->width != 0U)) {
                static_cast<void>(buffer.put(x, y, *cell));  // what is outside is cut off
            }
        }
    }
}

void App::draw_toasts(ui::Canvas& canvas) noexcept {
    std::uint16_t y{2U};
    for (const Toast& toast : toasts_) {
        if ((y + 1U) >= canvas.height()) {
            break;
        }
        const std::uint16_t max_width{static_cast<std::uint16_t>((canvas.width() > 4U) ? (canvas.width() - 4U) : 0U)};
        const std::string text{
            ui::fit_text(toast.text, (max_width > 2U) ? static_cast<std::uint16_t>(max_width - 2U) : 0U)};
        const auto width{static_cast<std::uint16_t>(term::text_width(text) + 2U)};
        if (width > canvas.width()) {
            break;
        }
        const auto x{static_cast<std::uint16_t>(canvas.width() - width - 1U)};
        term::Style style{toast_style(*theme_, toast.kind)};
        style.attrs = static_cast<std::uint8_t>(style.attrs | term::attr::kReverse);
        canvas.fill_rect(ui::Rect{x, y, width, 1U}, style);
        // Ignored: what is outside is cut off.
        static_cast<void>(canvas.text(static_cast<std::uint16_t>(x + 1U), y, text, style));
        ++y;
    }
}

// --- run() ------------------------------------------------------------------------------------------------------

takt::Status run(const host::Registry& registry, AppOptions options) noexcept {
    term::Terminal terminal{};
    App app{registry, terminal, std::move(options)};
    return app.run();
}

}  // namespace bord::app
