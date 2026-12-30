#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "app/scenes/placeholder.hpp"
#include "app/scenes/run_state.hpp"
#include "takt/containers/span.hpp"
#include "takt/core/status.hpp"
#include "takt/numeric/float.hpp"
#include "bord/app/app.hpp"
#include "bord/app/scenes.hpp"
#include "bord/host/command.hpp"
#include "bord/term/event.hpp"
#include "bord/term/utf8.hpp"
#include "bord/ui/animation.hpp"
#include "bord/ui/canvas.hpp"
#include "bord/ui/chart.hpp"
#include "bord/ui/chrome.hpp"
#include "bord/ui/log_view.hpp"
#include "bord/ui/text.hpp"
#include "bord/ui/text_input.hpp"

namespace bord::app {

namespace {

using detail::RunState;

enum class Stage : std::uint8_t { kForm, kConfirm, kRun };

constexpr takt::Duration kLateAnswer{std::chrono::milliseconds{400}};
constexpr std::uint16_t kMargin{2U};
constexpr std::uint16_t kMaxLabel{28U};
constexpr std::size_t kSpinnerFrames{10U};
constexpr std::array<std::string_view, kSpinnerFrames> kSpinner{{"⠋", "⠙", "⠹", "⠸", "⠼", "⠴", "⠦", "⠧", "⠇", "⠏"}};

/// One row of the form.
struct Field final {
    const host::ParamSpec* spec{nullptr};
    ui::TextInput input{};
    bool flag{false};
    std::size_t choice{0U};

    [[nodiscard]] bool is_text() const noexcept {
        return (spec->kind == host::ParamKind::kText) || (spec->kind == host::ParamKind::kPath) ||
               (spec->kind == host::ParamKind::kInteger) || (spec->kind == host::ParamKind::kNumber);
    }
    [[nodiscard]] const std::string& label() const noexcept {
        return spec->title.empty() ? spec->name : spec->title;
    }
    [[nodiscard]] std::string value() const {
        std::string result{};
        if (spec->kind == host::ParamKind::kFlag) {
            result = flag ? "true" : "false";
        } else if (spec->kind == host::ParamKind::kChoice) {
            result = (choice < spec->choices.size()) ? spec->choices[choice] : std::string{};
        } else {
            result = input.text();
        }
        return result;
    }
};

[[nodiscard]] Field make_field(const host::ParamSpec& spec) noexcept {
    Field field{};
    field.spec = &spec;
    if (spec.kind == host::ParamKind::kFlag) {
        field.flag = host::is_flag_on(spec.default_value);
    } else if (spec.kind == host::ParamKind::kChoice) {
        const auto found{std::find(spec.choices.begin(), spec.choices.end(), spec.default_value)};
        field.choice = (found == spec.choices.end()) ? 0U : static_cast<std::size_t>(found - spec.choices.begin());
    } else {
        field.input.set_text(spec.default_value);
    }
    return field;
}

[[nodiscard]] bool is_plain_char(const term::Event& event, const char32_t ch) noexcept {
    return (event.type == term::EventType::kKey) && (event.key == term::Key::kChar) && (event.ch == ch) &&
           ((event.mods & (term::mod::kCtrl | term::mod::kAlt)) == 0U);
}

[[nodiscard]] bool is_ctrl_char(const term::Event& event, const char32_t ch) noexcept {
    return (event.type == term::EventType::kKey) && (event.key == term::Key::kChar) && (event.ch == ch) &&
           ((event.mods & term::mod::kCtrl) != 0U);
}

/// Numeric fields take digits and '-' (and '.' for numbers).
[[nodiscard]] bool numeric_char_ok(const host::ParamKind kind, const char32_t ch) noexcept {
    return ((ch >= U'0') && (ch <= U'9')) || (ch == U'-') || ((ch == U'.') && (kind == host::ParamKind::kNumber));
}

/// @return true when @p event must not reach a numeric field (a typed or pasted character it does not accept);
/// a paste is filtered into @p filtered instead.
[[nodiscard]] bool filter_numeric(const host::ParamKind kind, const term::Event& event,
                                  term::Event& filtered) noexcept {
    bool blocked{false};
    filtered = event;
    if ((event.type == term::EventType::kKey) && (event.key == term::Key::kChar) &&
        ((event.mods & (term::mod::kCtrl | term::mod::kAlt)) == 0U)) {
        blocked = !numeric_char_ok(kind, event.ch);
    } else if (event.type == term::EventType::kPaste) {
        filtered.text.clear();
        for (const char c : event.text) {
            if (numeric_char_ok(kind, static_cast<char32_t>(static_cast<unsigned char>(c)))) {
                filtered.text.push_back(c);
            }
        }
    } else {
        // Other events are not text.
    }
    return blocked;
}

class RunnerScene final : public Scene {
public:
    explicit RunnerScene(const host::CommandSpec& command) noexcept : command_{&command} {
        fields_.reserve(command.params.size());
        for (const host::ParamSpec& spec : command.params) {
            fields_.push_back(make_field(spec));
        }
        state_ = std::make_shared<RunState>();
    }
    ~RunnerScene() override {
        if (state_ && state_->running) {
            state_->cancel.cancel();
        }
    }
    RunnerScene(const RunnerScene&) = delete;
    RunnerScene& operator=(const RunnerScene&) = delete;
    RunnerScene(RunnerScene&&) = delete;
    RunnerScene& operator=(RunnerScene&&) = delete;

    [[nodiscard]] std::string_view title() const noexcept override {
        return command_->title;
    }

    bool on_event(App& app, const term::Event& event) noexcept override {
        bool used{false};
        if (stage_ == Stage::kForm) {
            used = form_event(app, event);
        } else if (stage_ == Stage::kConfirm) {
            used = confirm_event(app, event);
        } else {
            used = run_event(app, event);
        }
        return used;
    }

    void update(App& app, const takt::Duration dt) noexcept override {
        clock_.update(dt);
        if ((stage_ == Stage::kRun) && state_->running) {
            app.keep_animating(std::chrono::milliseconds{100});
        } else {
            close_question();  // it ended while the user was asked: nothing is left to cancel
        }
    }

    void draw(App& app, ui::Canvas& canvas) noexcept override {
        if (stage_ == Stage::kRun) {
            draw_run(app, canvas);
            if (leaving_) {
                const std::array<std::string_view, 2U> buttons{"Stay", "Cancel it and leave"};
                // Ignored: what it returns is for scrolling and for the mouse.
                static_cast<void>(ui::draw_dialog(canvas, command_->title + " is still running",
                                                  "Leaving this screen cancels it.",
                                                  takt::Span<const std::string_view>{buttons.data(), buttons.size()},
                                                  dialog_, app.theme()));
            }
        } else {
            draw_form(app, canvas);
            if (stage_ == Stage::kConfirm) {
                const std::array<std::string_view, 2U> buttons{"Run", "Cancel"};
                // Ignored: what it returns is for scrolling and for the mouse.
                static_cast<void>(ui::draw_dialog(canvas, "Run " + command_->title + "?", command_->summary,
                                                  takt::Span<const std::string_view>{buttons.data(), buttons.size()},
                                                  dialog_, app.theme()));
            }
        }
    }

    void key_hints(std::vector<KeyHint>& out) const noexcept override {
        if (stage_ == Stage::kForm) {
            out.push_back({"Tab", "Next"});
            out.push_back({"Space", "Toggle"});
            out.push_back({"Ctrl+R", "Run"});
        } else if ((stage_ == Stage::kConfirm) || leaving_) {
            out.push_back({"←/→", "Choose"});
            out.push_back({"Enter", "Select"});
        } else {
            run_hints(out);
            if (log_.cuts_lines()) {
                out.push_back({"←/→", "Long lines"});
            }
        }
    }

    void help_keys(std::vector<KeyHint>& out) const noexcept override {
        if ((stage_ == Stage::kRun) && !leaving_) {
            run_hints(out);
            out.push_back({"↑/↓/PgUp/PgDn", "Scroll the output"});
            out.push_back({"Home/End", "Start / follow the end"});
            out.push_back({"←/→", "Move along long lines"});
        } else {
            key_hints(out);
        }
    }

private:
    /// What the command's screen can do with the run.
    void run_hints(std::vector<KeyHint>& out) const noexcept {
        if (state_->running) {
            out.push_back({"c", "Cancel"});
        } else {
            out.push_back({"r", "Run again"});
            out.push_back({"e", "Edit"});
        }
    }

    [[nodiscard]] std::size_t button_index() const noexcept {
        return fields_.size();
    }

    // --- Form events ------------------------------------------------------------------------------------------

    void move_focus(const bool forward) noexcept {
        const std::size_t count{fields_.size() + 1U};
        focus_ = forward ? ((focus_ + 1U) % count) : ((focus_ + count - 1U) % count);
    }

    bool form_event(App& app, const term::Event& event) noexcept {
        bool used{true};
        if (event.type != term::EventType::kKey) {
            used = (event.type == term::EventType::kPaste) && (focus_ < fields_.size()) && fields_[focus_].is_text() &&
                   text_event(app, event);
        } else if (is_ctrl_char(event, U'r')) {
            submit(app);
        } else if (is_ctrl_char(event, U'c') || is_ctrl_char(event, U'l') || is_ctrl_char(event, U'p') ||
                   (event.key == term::Key::kF1)) {
            used = false;
        } else if ((event.key == term::Key::kDown) ||
                   ((event.key == term::Key::kTab) && ((event.mods & term::mod::kShift) == 0U))) {
            move_focus(true);
        } else if ((event.key == term::Key::kUp) || (event.key == term::Key::kTab)) {
            move_focus(false);
        } else if (focus_ >= fields_.size()) {
            used = button_event(app, event);
        } else if (fields_[focus_].is_text()) {
            used = text_event(app, event);
        } else {
            used = toggle_event(event);
        }
        return used;
    }

    bool button_event(App& app, const term::Event& event) noexcept {
        const bool enter{event.key == term::Key::kEnter};
        if (enter) {
            submit(app);
        }
        return enter;
    }

    /// A text field consumes printable keys, ':' and '?', and Escape (which leaves the field for the Run button).
    bool text_event(App& /*app*/, const term::Event& event) noexcept {
        Field& field{fields_[focus_]};
        term::Event filtered{};
        const bool numeric{(field.spec->kind == host::ParamKind::kInteger) ||
                           (field.spec->kind == host::ParamKind::kNumber)};
        if (numeric && filter_numeric(field.spec->kind, event, filtered)) {
            return true;
        }
        const ui::InputResult result{field.input.handle(numeric ? filtered : event)};
        if (result == ui::InputResult::kSubmitted) {
            move_focus(true);
        } else if (result == ui::InputResult::kCancelled) {
            focus_ = button_index();
        } else if (result == ui::InputResult::kIgnored) {
            const bool alt_or_ctrl{(event.mods & (term::mod::kCtrl | term::mod::kAlt)) != 0U};
            return (event.key == term::Key::kChar) && !alt_or_ctrl;
        } else {
            error_.clear();
        }
        return true;
    }

    bool toggle_event(const term::Event& event) noexcept {
        Field& field{fields_[focus_]};
        const bool space{is_plain_char(event, U' ')};
        bool used{false};
        if (field.spec->kind == host::ParamKind::kFlag) {
            if (space || (event.key == term::Key::kEnter)) {
                field.flag = !field.flag;
                used = true;
            }
        } else if (event.key == term::Key::kEnter) {
            move_focus(true);
            used = true;
        } else if (!field.spec->choices.empty()) {
            const std::size_t count{field.spec->choices.size()};
            if (space || (event.key == term::Key::kRight)) {
                field.choice = (field.choice + 1U) % count;
                used = true;
            } else if (event.key == term::Key::kLeft) {
                field.choice = (field.choice + count - 1U) % count;
                used = true;
            } else {
                // Other keys are not for a choice.
            }
        } else {
            // A choice without choices has nothing to change.
        }
        return used;
    }

    // --- Validation and run -----------------------------------------------------------------------------------

    void focus_error_field() noexcept {
        std::size_t best_length{0U};
        for (std::size_t i{0U}; i < fields_.size(); ++i) {
            for (const std::string* name : {&fields_[i].spec->title, &fields_[i].spec->name}) {
                if (!name->empty() && (name->size() > best_length) && (error_.find(*name) != std::string::npos)) {
                    best_length = name->size();
                    focus_ = i;
                }
            }
        }
    }

    /// Validates the form; on success asks for confirmation or starts the run.
    void submit(App& app) noexcept {
        std::vector<std::pair<std::string, std::string>> values{};
        values.reserve(fields_.size());
        for (const Field& field : fields_) {
            values.emplace_back(field.spec->name, field.value());
        }
        state_ = std::make_shared<RunState>();
        error_.clear();
        const takt::Status status{
            host::make_invocation(*command_, takt::Span<const std::pair<std::string, std::string>>{values},
                                  state_->cancel, invocation_, error_)};
        if (status != takt::Status::kOk) {
            if (error_.empty()) {
                error_ = std::string{"Invalid value: "} + takt::to_string(status);
            }
            focus_error_field();
        } else if (command_->confirm) {
            dialog_ = ui::DialogState{};
            stage_ = Stage::kConfirm;
        } else {
            begin_run(app);
        }
    }

    void begin_run(App& app) noexcept {
        stage_ = Stage::kRun;
        leaving_ = false;
        answer_until_ = takt::TimePoint{};
        log_ = ui::LogState{};
        const host::RunFunction run{command_->run};
        const host::Invocation invocation{invocation_};
        const std::string name{command_->name};
        const std::string title{command_->title};
        const detail::RunWork work{[run, invocation](host::Output& out, const host::CancelToken& /*cancel*/) {
            return run ? run(invocation, out) : takt::Status::kNotSupported;
        }};
        // The callback runs on the UI thread and touches only the App and the state, never the scene.
        const detail::RunDone done{[name, title](App& finished_app, const RunState& state) {
            finished_app.record_command_run(name, state.status);
            if (state.status == takt::Status::kOk) {
                finished_app.toast(title + ": done", ToastKind::kGood);
            } else if (state.status == takt::Status::kInterrupted) {
                finished_app.toast(title + ": cancelled", ToastKind::kBad);
            } else {
                finished_app.toast(title + ": failed (" + takt::to_string(state.status) + ")", ToastKind::kBad);
            }
        }};
        if (detail::start_run(app, state_, work, done, "[" + name + "] ") !=
            takt::Status::kOk) {
            app.toast(title + ": could not start", ToastKind::kBad);
        }
    }

    bool confirm_event(App& app, const term::Event& event) noexcept {
        if (event.type != term::EventType::kKey) {
            return false;
        }
        if (is_ctrl_char(event, U'c') || is_ctrl_char(event, U'l')) {
            return false;
        }
        const int chosen{ui::dialog_navigate(dialog_, event, 2U)};
        if (chosen == 0) {
            begin_run(app);
        } else if (chosen >= 1) {
            stage_ = Stage::kForm;
        } else {
            // Undecided: the dialog is modal, so the key is used anyway.
        }
        return true;
    }

    // --- Run events -------------------------------------------------------------------------------------------

    /// The question goes by itself. An answer to it may be on its way: Escape, for "stay", must not leave the screen.
    void close_question() noexcept {
        if (leaving_) {
            leaving_ = false;
            answer_until_ = takt::MonotonicClock::now() + kLateAnswer;
        }
    }

    /// The question that Escape and 'q' ask while the command runs, as leaving cancels it.
    bool leave_event(App& app, const term::Event& event) noexcept {
        if ((event.type != term::EventType::kKey) || is_ctrl_char(event, U'c') || is_ctrl_char(event, U'l')) {
            return false;
        }
        const int chosen{ui::dialog_navigate(dialog_, event, 2U)};
        if (chosen == 1) {
            detail::cancel_run(app, *state_);
            if (app.depth() > 1U) {
                app.pop(Transition::kSlideRight);
            } else {
                app.quit();
            }
        }
        leaving_ = chosen < 0;
        return true;
    }

    bool run_event(App& app, const term::Event& event) noexcept {
        if (leaving_ && state_->running) {
            return leave_event(app, event);
        }
        close_question();
        const bool escape{(event.type == term::EventType::kKey) && (event.key == term::Key::kEscape)};
        if (escape || is_plain_char(event, U'q')) {
            if (takt::MonotonicClock::now() < answer_until_) {
                return true;
            }
        }
        bool used{false};
        if (state_->running) {
            // Once it is cancelled, 'c' has nothing left to do, and leaving takes nothing away.
            const bool can_cancel{(event.type == term::EventType::kKey) && !state_->cancel.cancelled()};
            if (can_cancel && is_plain_char(event, U'c')) {
                detail::cancel_run(app, *state_);
                used = true;
            } else if (can_cancel && ((event.key == term::Key::kEscape) || is_plain_char(event, U'q'))) {
                dialog_ = ui::DialogState{};
                leaving_ = true;
                used = true;
            } else {
                // Falls through to scrolling below.
            }
        } else if (is_plain_char(event, U'r')) {
            submit(app);
            used = true;
        } else if (is_plain_char(event, U'e')) {
            stage_ = Stage::kForm;
            used = true;
        } else {
            // Falls through to log scrolling below.
        }
        if (!used) {
            const auto page{static_cast<std::uint16_t>(log_page_ > 0U ? log_page_ : 1U)};
            used = ui::log_navigate(log_, event, state_->lines.size(), page);
        }
        return used;
    }

    // --- Drawing ----------------------------------------------------------------------------------------------

    [[nodiscard]] std::uint16_t label_width() const noexcept {
        std::size_t width{0U};
        for (const Field& field : fields_) {
            width = std::max(width, term::text_width(field.label()));
        }
        return static_cast<std::uint16_t>(std::min<std::size_t>(width, kMaxLabel));
    }

    void draw_field(App& app, ui::Canvas& canvas, const std::uint16_t y, const std::size_t index,
                    const std::uint16_t label_w) noexcept {
        Field& field{fields_[index]};
        const ui::Theme& theme{app.theme()};
        const bool focused{(index == focus_) && (stage_ == Stage::kForm)};
        if (focused) {
            canvas.text(0U, y, "▸", theme.accent);
        }
        canvas.text(kMargin, y, ui::fit_text(field.label(), label_w), focused ? theme.accent : theme.text);
        const auto fx{static_cast<std::uint16_t>(kMargin + label_w + 2U)};
        if (fx >= canvas.width()) {
            return;
        }
        const auto fw{static_cast<std::uint16_t>(canvas.width() - fx)};
        if (field.is_text()) {
            ui::Canvas input_canvas{canvas.sub(ui::Rect{fx, y, fw, 1U})};
            const std::uint16_t cursor_x{field.input.draw(input_canvas, theme)};
            if (focused) {
                app.show_cursor(static_cast<std::uint16_t>(input_canvas.area().x + cursor_x), input_canvas.area().y);
            }
        } else if (field.spec->kind == host::ParamKind::kFlag) {
            canvas.text(fx, y, field.flag ? "[x]" : "[ ]", focused ? theme.accent : theme.text);
        } else {
            canvas.text(fx, y, "‹ " + field.value() + " ›", focused ? theme.accent : theme.text);
        }
    }

    void draw_form(App& app, ui::Canvas& canvas) noexcept {
        const ui::Theme& theme{app.theme()};
        const std::uint16_t width{canvas.width()};
        const std::uint16_t height{canvas.height()};
        canvas.text(kMargin, 0U,
                    ui::fit_text(command_->summary, static_cast<std::uint16_t>(width > 4U ? width - 4U : 0U)),
                    theme.muted);
        // Rows: fields from y 2, then help, error and the button, scrolled so that the focus is visible.
        const std::size_t room{height > 6U ? std::size_t{height} - 6U : 1U};
        const std::size_t visible{std::min(fields_.size(), room)};
        if (focus_ < fields_.size()) {
            if (focus_ < first_) {
                first_ = focus_;
            } else if (focus_ >= (first_ + visible)) {
                first_ = focus_ + 1U - visible;
            } else {
                // Already visible.
            }
        }
        first_ = std::min(first_, fields_.size() - visible);
        const std::uint16_t label_w{label_width()};
        for (std::size_t i{0U}; i < visible; ++i) {
            draw_field(app, canvas, static_cast<std::uint16_t>(2U + i), first_ + i, label_w);
        }
        const auto help_y{static_cast<std::uint16_t>(3U + visible)};
        if ((focus_ < fields_.size()) && !fields_[focus_].spec->help.empty()) {
            canvas.text(
                kMargin, help_y,
                ui::fit_text(fields_[focus_].spec->help, static_cast<std::uint16_t>(width > 4U ? width - 4U : 0U)),
                theme.muted);
        }
        if (!error_.empty()) {
            canvas.text(kMargin, static_cast<std::uint16_t>(help_y + 1U),
                        ui::fit_text(error_, static_cast<std::uint16_t>(width > 4U ? width - 4U : 0U)), theme.bad);
        }
        const bool button_focus{(focus_ >= fields_.size()) && (stage_ == Stage::kForm)};
        canvas.text(kMargin, static_cast<std::uint16_t>(help_y + 2U), "[ Run ]",
                    button_focus ? theme.selection : theme.text);
    }

    void draw_progress(App& app, ui::Canvas& canvas, const std::uint16_t y) noexcept {
        const ui::Theme& theme{app.theme()};
        const RunState& state{*state_};
        if (state.done) {
            if (state.status == takt::Status::kOk) {
                canvas.text(0U, y, "✓ Done", theme.good);
            } else if (state.status == takt::Status::kInterrupted) {
                canvas.text(0U, y, "✗ Cancelled", theme.bad);
            } else {
                canvas.text(0U, y, std::string{"✗ Failed: "} + takt::to_string(state.status), theme.bad);
            }
        } else if (state.cancel.cancelled()) {
            canvas.text(0U, y, "Cancelling…", theme.warn);
        } else if (state.waiting()) {
            canvas.text(0U, y, detail::kWaitingText, theme.warn);
        } else if (state.progress >= 0.0F) {
            ui::Canvas row{canvas.sub(ui::Rect{0U, y, canvas.width(), 1U})};
            ui::draw_gauge(row, 0U, state.progress, state.label, theme.accent, theme.muted);
        } else {
            const auto frame{takt::saturating_cast<std::size_t>(clock_.phase(std::chrono::milliseconds{800}) *
                                                                  static_cast<float>(kSpinnerFrames))};
            const std::string spinner{kSpinner[std::min(frame, kSpinnerFrames - 1U)]};
            canvas.text(0U, y, spinner + " " + state.label, theme.accent);
        }
    }

    void draw_run(App& app, ui::Canvas& canvas) noexcept {
        if (canvas.height() == 0U) {
            return;
        }
        const auto log_height{static_cast<std::uint16_t>(canvas.height() - 1U)};
        log_page_ = log_height;
        ui::Canvas log_canvas{canvas.sub(ui::Rect{0U, 0U, canvas.width(), log_height})};
        ui::draw_log(log_canvas, log_, takt::Span<const std::string>{state_->lines}, app.theme());
        draw_progress(app, canvas, log_height);
    }

    const host::CommandSpec* command_;
    std::vector<Field> fields_{};
    std::size_t focus_{0U};
    std::size_t first_{0U};
    Stage stage_{Stage::kForm};
    bool leaving_{false};       ///< asking whether to leave, though the command is running
    takt::TimePoint answer_until_{};  ///< until then a key may be a late answer to that question
    ui::DialogState dialog_{};  ///< of that question, or of the one before a run
    std::string error_{};
    host::Invocation invocation_{};
    std::shared_ptr<RunState> state_{};
    ui::LogState log_{};
    std::uint16_t log_page_{1U};
    ui::FrameClock clock_{};
};

}  // namespace

std::unique_ptr<Scene> make_runner_scene(const host::CommandSpec& command) noexcept {
    return std::make_unique<RunnerScene>(command);
}

}  // namespace bord::app
