#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "takt/core/status.hpp"
#include "takt/time/clock.hpp"
#include "bord/app/app.hpp"
#include "bord/app/scene.hpp"
#include "bord/app/scenes.hpp"
#include "bord/host/command.hpp"
#include "bord/host/registry.hpp"
#include "bord/log/level.hpp"
#include "bord/log/store.hpp"
#include "bord/term/cell_buffer.hpp"
#include "bord/term/event.hpp"
#include "bord/term/memory_backend.hpp"
#include "bord/term/utf8.hpp"
#include "bord/ui/canvas.hpp"
#include "test_framework.hpp"

// Tests of the built-in runner scene and the help and palette overlays (driven headless; see tests/app/test_app.cpp).

namespace {

using namespace std::chrono_literals;

constexpr takt::Duration kFrame{33ms};

[[nodiscard]] bord::app::AppOptions test_options() noexcept {
    bord::app::AppOptions options{};
    options.persist = false;
    options.log_panel = false;  // these tests check scenes at full height; test_log_panel.cpp tests the panel
    options.has_color_depth = true;
    options.color_depth = bord::term::ColorDepth::kIndexed256;
    options.worker_threads = 1U;
    return options;
}

[[nodiscard]] std::string row_text(const bord::app::App& app, const std::uint16_t y) noexcept {
    const bord::term::CellBuffer& buffer{app.screen().back()};
    std::string text{};
    for (std::uint16_t x{0U}; x < buffer.columns(); ++x) {
        const bord::term::Cell* const cell{buffer.cell(x, y)};
        if ((cell != nullptr) && (cell->width != 0U)) {
            bord::term::append_utf8(cell->ch, text);
        }
    }
    const std::size_t end{text.find_last_not_of(' ')};
    text.erase((end == std::string::npos) ? 0U : (end + 1U));
    return text;
}

[[nodiscard]] bool screen_contains(const bord::app::App& app, const std::string_view needle) noexcept {
    for (std::uint16_t y{0U}; y < app.screen().back().rows(); ++y) {
        if (row_text(app, y).find(needle) != std::string::npos) {
            return true;
        }
    }
    return false;
}

void dump(const bord::app::App& app) noexcept {
    const char* const flag{std::getenv("BORD_TEST_DUMP")};  // NOLINT(concurrency-mt-unsafe): single-threaded tests
    if ((flag == nullptr) || (flag[0] != '1')) {
        return;
    }
    for (std::uint16_t y{0U}; y < app.screen().back().rows(); ++y) {
        std::printf("|%s\n", row_text(app, y).c_str());
    }
}

/// What the run function of the test command received.
struct Seen final {
    std::atomic<int> runs{0};
    std::string name{};
    std::int64_t count{0};
    bool loud{false};
    std::string mode{};
    std::atomic<bool> finished{false};
};

[[nodiscard]] bord::host::CommandSpec make_command(Seen* seen, const bool confirm = false) {
    bord::host::CommandSpec spec{};
    spec.name = "greet";
    spec.title = "Greet people";
    spec.summary = "Says hello a few times";
    spec.confirm = confirm;
    spec.params.push_back(bord::host::ParamSpec::text("who", "Who", "world"));
    spec.params.back().help = "The name to greet";
    spec.params.push_back(bord::host::ParamSpec::integer("count", "Count", 2, 1, 5));
    spec.params.push_back(bord::host::ParamSpec::flag("loud", "Loud"));
    spec.params.push_back(bord::host::ParamSpec::choice("mode", "Mode", {"calm", "wild", "silly"}, "calm"));
    spec.run = [seen](const bord::host::Invocation& invocation, bord::host::Output& out) noexcept {
        seen->name = std::string{invocation.text("who")};
        seen->count = invocation.integer("count");
        seen->loud = invocation.flag("loud");
        seen->mode = std::string{invocation.text("mode")};
        out.line("hello " + seen->name);
        out.progress(0.5F, "halfway");
        seen->runs.fetch_add(1);
        seen->finished.store(true);
        return takt::Status::kOk;
    };
    return spec;
}

/// A command that runs until it is cancelled, or let go: then it succeeds.
struct Endless final {
    std::atomic<bool> release{false};
    std::atomic<bool> cancelled{false};
    std::atomic<bool> slow_to_stop{false};  ///< cancelled, it goes on until it is let go

    [[nodiscard]] bord::host::CommandSpec command() {
        bord::host::CommandSpec spec{};
        spec.name = "endless";
        spec.title = "Endless one";
        spec.run = [this](const bord::host::Invocation& invocation, bord::host::Output& out) noexcept {
            out.line("started");
            for (std::size_t i{0U}; (i < 10000U) && !release.load(); ++i) {
                if (invocation.cancel().cancelled()) {
                    cancelled.store(true);
                    if (!slow_to_stop.load()) {
                        break;
                    }
                }
                std::this_thread::sleep_for(2ms);
            }
            return cancelled.load() ? takt::Status::kInterrupted : takt::Status::kOk;
        };
        return spec;
    }
};

class Fixture final {
public:
    explicit Fixture(bord::host::CommandSpec spec)
        : registry_{"Test Host", "tagline"}, backend_{bord::term::Size{80U, 24U}}, spec_{std::move(spec)} {
        REQUIRE(registry_.add_command(spec_) == takt::Status::kOk);
        app_ = std::make_unique<bord::app::App>(registry_, backend_, test_options());
        REQUIRE(app_->start() == takt::Status::kOk);
    }
    ~Fixture() {
        app_->stop();
    }
    Fixture(const Fixture&) = delete;
    Fixture& operator=(const Fixture&) = delete;
    Fixture(Fixture&&) = delete;
    Fixture& operator=(Fixture&&) = delete;

    bord::app::App& app() noexcept {
        return *app_;
    }
    [[nodiscard]] const bord::host::CommandSpec& command() const noexcept {
        return *registry_.find_command(spec_.name);
    }

    void open_runner() {
        app_->push(bord::app::make_runner_scene(command()));
        frames(2U);
    }
    void frames(const std::size_t count) {
        for (std::size_t i{0U}; i < count; ++i) {
            REQUIRE(app_->step(kFrame) == takt::Status::kOk);
        }
    }
    void type(const std::string_view bytes) {
        backend_.push_input(std::string{bytes});
        frames(1U);
    }
    /// A lone Escape is decoded after a timeout, so two frames follow it.
    void escape() {
        backend_.push_input("\x1b");
        frames(3U);
    }
    /// Steps frames (bounded) until @p needle is on the screen.
    bool wait_for(const std::string_view needle) {
        for (std::size_t i{0U}; i < 400U; ++i) {
            frames(1U);
            if (screen_contains(*app_, needle)) {
                return true;
            }
            std::this_thread::sleep_for(5ms);
        }
        return false;
    }

private:
    bord::host::Registry registry_;
    bord::term::MemoryBackend backend_;
    bord::host::CommandSpec spec_;
    std::unique_ptr<bord::app::App> app_{};
};

}  // namespace

// The form starts as the registry reads the default: a dry-run flag that is "True" must not start switched off.
TEST_CASE(runner_flag_default_in_any_case) {
    for (const char* const on : {"True", "YES", "On", "1", "true"}) {
        Seen seen{};
        bord::host::CommandSpec spec{make_command(&seen)};
        spec.params[2U].default_value = on;
        Fixture fixture{std::move(spec)};
        fixture.open_runner();
        CHECK(screen_contains(fixture.app(), "[x]"));
        CHECK(!screen_contains(fixture.app(), "[ ]"));
    }
    for (const char* const off : {"False", "NO", "off", "0", ""}) {
        Seen seen{};
        bord::host::CommandSpec spec{make_command(&seen)};
        spec.params[2U].default_value = off;
        Fixture fixture{std::move(spec)};
        fixture.open_runner();
        CHECK(screen_contains(fixture.app(), "[ ]"));
        CHECK(!screen_contains(fixture.app(), "[x]"));
    }
}

TEST_CASE(runner_form_shows_labels_defaults_and_help) {
    Seen seen{};
    Fixture fixture{make_command(&seen)};
    fixture.open_runner();
    dump(fixture.app());
    CHECK(screen_contains(fixture.app(), "Greet people"));
    CHECK(screen_contains(fixture.app(), "Says hello a few times"));
    CHECK(screen_contains(fixture.app(), "Who"));
    CHECK(screen_contains(fixture.app(), "world"));
    CHECK(screen_contains(fixture.app(), "[ ]"));
    CHECK(screen_contains(fixture.app(), "‹ calm ›"));
    CHECK(screen_contains(fixture.app(), "The name to greet"));
    CHECK(screen_contains(fixture.app(), "[ Run ]"));
}

TEST_CASE(runner_typing_flag_and_choice_reach_the_run_function) {
    Seen seen{};
    Fixture fixture{make_command(&seen)};
    fixture.open_runner();
    fixture.type("\x15");  // Ctrl+U: clear the field
    fixture.type("q:?x");  // printable keys, including the global ones, are text
    CHECK(fixture.app().depth() == 1U);
    fixture.type("\t");
    fixture.type("\x15");
    fixture.type("a3b");  // 'a' and 'b' are refused by an integer field
    fixture.type("\t");
    fixture.type(" ");  // toggle the flag
    fixture.type("\t");
    fixture.type("\x1b[C");  // Right: next choice
    CHECK(fixture.wait_for("‹ wild ›"));
    fixture.type("\x12");  // Ctrl+R
    CHECK(fixture.wait_for("Done"));
    CHECK(seen.name == "q:?x");
    CHECK(seen.count == 3);
    CHECK(seen.loud);
    CHECK(seen.mode == "wild");
}

TEST_CASE(runner_out_of_range_integer_shows_the_error_and_does_not_run) {
    Seen seen{};
    Fixture fixture{make_command(&seen)};
    fixture.open_runner();
    fixture.type("\t");
    fixture.type("\x15");
    fixture.type("99");
    fixture.type("\x12");
    fixture.frames(3U);
    dump(fixture.app());
    CHECK(screen_contains(fixture.app(), "Count must be between"));
    CHECK(seen.runs.load() == 0);
    // The failing field has the focus: fixing it and pressing Enter twice (field, then Run) runs.
    fixture.type("\x15");
    fixture.type("4");
    fixture.type("\r");
    fixture.type("\r");  // flag: toggles
    fixture.type("\x12");
    CHECK(fixture.wait_for("Done"));
    CHECK(seen.count == 4);
    CHECK(seen.loud);
}

TEST_CASE(runner_confirm_dialog_then_run) {
    Seen seen{};
    Fixture fixture{make_command(&seen, true)};
    fixture.open_runner();
    fixture.type("\x12");
    dump(fixture.app());
    CHECK(screen_contains(fixture.app(), "Run Greet people?"));
    CHECK(seen.runs.load() == 0);
    fixture.type("\x1b[C");  // Cancel
    fixture.type("\r");
    CHECK(!screen_contains(fixture.app(), "Run Greet people?"));
    CHECK(seen.runs.load() == 0);
    fixture.type("\x12");
    fixture.type("\r");  // [ Run ]
    CHECK(fixture.wait_for("Done"));
    CHECK(seen.runs.load() == 1);
}

TEST_CASE(runner_output_is_debug_in_the_log_unless_it_names_a_level) {
    Seen seen{};
    bord::host::CommandSpec spec{make_command(&seen)};
    spec.run = [](const bord::host::Invocation& /*invocation*/, bord::host::Output& out) noexcept {
        out.line("plain output");
        out.line("error: the disk is full");
        out.line("warning: almost full");
        return takt::Status::kOk;
    };
    Fixture fixture{std::move(spec)};
    fixture.open_runner();
    fixture.type("\x12");
    REQUIRE(fixture.wait_for("Done"));
    bool plain{false};
    bool error{false};
    bool warning{false};
    const bord::log::LogStore& log{fixture.app().log_store()};
    for (std::size_t i{0U}; i < log.size(); ++i) {
        const bord::log::StoredLine& line{log.line(i)};
        plain = plain || ((line.text == "[greet] plain output") && (line.level == bord::log::Level::kDebug));
        error = error || ((line.text == "[greet] error: the disk is full") && (line.level == bord::log::Level::kError));
        warning = warning || ((line.text == "[greet] warning: almost full") && (line.level == bord::log::Level::kWarn));
    }
    CHECK(plain);
    CHECK(error);    // shown with the panel's default levels
    CHECK(warning);
}

TEST_CASE(runner_shows_output_progress_and_counts_the_run) {
    Seen seen{};
    Fixture fixture{make_command(&seen)};
    fixture.open_runner();
    fixture.type("\x12");
    REQUIRE(fixture.wait_for("Done"));
    dump(fixture.app());
    CHECK(screen_contains(fixture.app(), "hello world"));
    CHECK(fixture.app().state().command_runs["greet"] == 1U);
    bool logged{false};
    const bord::log::LogStore& log{fixture.app().log_store()};
    for (std::size_t i{0U}; i < log.size(); ++i) {
        // The output is already in the runner's pane: DEBUG in the log.
        logged = logged || ((log.line(i).text.find("[greet] hello world") != std::string::npos) &&
                            (log.line(i).level == bord::log::Level::kDebug));
    }
    CHECK(logged);
    // 'r' runs again with the same values; 'e' edits.
    fixture.type("r");
    for (std::size_t i{0U}; (i < 400U) && (seen.runs.load() < 2); ++i) {
        fixture.frames(1U);
        std::this_thread::sleep_for(5ms);
    }
    CHECK(seen.runs.load() == 2);
    CHECK(fixture.wait_for("Done"));
    CHECK(fixture.app().state().command_runs["greet"] == 2U);
    fixture.type("e");
    CHECK(screen_contains(fixture.app(), "[ Run ]"));
    CHECK(screen_contains(fixture.app(), "world"));
}

TEST_CASE(runner_progress_gauge_shows_ratio_and_label) {
    std::atomic<bool> release{false};
    bord::host::CommandSpec spec{};
    spec.name = "slow";
    spec.title = "Slow one";
    spec.run = [&release](const bord::host::Invocation&, bord::host::Output& out) noexcept {
        out.progress(0.5F, "halfway there");
        for (std::size_t i{0U}; (i < 2000U) && !release.load(); ++i) {
            std::this_thread::sleep_for(2ms);
        }
        return takt::Status::kOk;
    };
    Fixture fixture{std::move(spec)};
    fixture.open_runner();
    fixture.type("\r");  // no params: the Run button has the focus
    CHECK(fixture.wait_for("halfway there"));
    dump(fixture.app());
    release.store(true);
    CHECK(fixture.wait_for("Done"));
}

TEST_CASE(runner_cancel_ends_a_long_run_as_cancelled) {
    bord::host::CommandSpec spec{};
    spec.name = "long";
    spec.title = "Long one";
    spec.run = [](const bord::host::Invocation& invocation, bord::host::Output& out) noexcept {
        out.line("started");
        for (std::size_t i{0U}; i < 3000U; ++i) {
            if (invocation.cancel().cancelled()) {
                return takt::Status::kInterrupted;
            }
            std::this_thread::sleep_for(2ms);
        }
        return takt::Status::kOk;
    };
    Fixture fixture{std::move(spec)};
    fixture.open_runner();
    fixture.type("\r");
    CHECK(fixture.wait_for("started"));
    fixture.type("c");
    CHECK(fixture.wait_for("Cancelled"));
    dump(fixture.app());
    CHECK(fixture.app().state().command_runs.count("long") == 0U);
}

// Leaving cancels the command, so 'q' and Escape ask first, and the question starts on the harmless button.
TEST_CASE(runner_asks_before_leaving_a_running_command) {
    Endless endless{};
    Fixture fixture{endless.command()};
    fixture.app().push(bord::app::make_hub_scene());
    fixture.open_runner();
    const std::size_t depth{fixture.app().depth()};
    fixture.type("\r");
    REQUIRE(fixture.wait_for("started"));
    fixture.type("q");
    dump(fixture.app());
    CHECK(screen_contains(fixture.app(), "Endless one is still running"));
    CHECK(screen_contains(fixture.app(), "Cancel it and leave"));
    fixture.type("q");  // the question waits for one of its buttons
    CHECK(screen_contains(fixture.app(), "is still running"));
    fixture.type("\r");
    CHECK(!screen_contains(fixture.app(), "is still running"));
    fixture.escape();
    CHECK(screen_contains(fixture.app(), "is still running"));
    fixture.escape();  // Escape twice changes nothing
    CHECK(!screen_contains(fixture.app(), "is still running"));
    fixture.frames(3U);
    CHECK(!endless.cancelled.load());
    CHECK(fixture.app().depth() == depth);

    fixture.type("q");
    fixture.type("\x1b[C");
    fixture.type("\r");
    CHECK(fixture.app().depth() == (depth - 1U));
    CHECK(fixture.wait_for("cancelled"));  // the toast
    CHECK(endless.cancelled.load());
}

TEST_CASE(runner_question_goes_when_the_command_ends) {
    Endless endless{};
    Fixture fixture{endless.command()};
    fixture.app().push(bord::app::make_hub_scene());
    fixture.open_runner();
    const std::size_t depth{fixture.app().depth()};
    fixture.type("\r");
    REQUIRE(fixture.wait_for("started"));
    fixture.type("q");
    CHECK(screen_contains(fixture.app(), "is still running"));
    endless.release.store(true);
    CHECK(fixture.wait_for("✓ Done"));
    CHECK(!screen_contains(fixture.app(), "is still running"));
    CHECK(fixture.app().depth() == depth);
    fixture.escape();  // was to say "stay": it must not leave
    CHECK(fixture.app().depth() == depth);
    std::this_thread::sleep_for(450ms);
    fixture.type("q");  // nothing to ask any more
    CHECK(fixture.app().depth() == (depth - 1U));
}

TEST_CASE(runner_leaves_a_cancelled_command_at_once) {
    Endless endless{};
    endless.slow_to_stop.store(true);
    Fixture fixture{endless.command()};
    fixture.app().push(bord::app::make_hub_scene());
    fixture.open_runner();
    const std::size_t depth{fixture.app().depth()};
    fixture.type("\r");
    REQUIRE(fixture.wait_for("started"));
    fixture.type("c");
    CHECK(fixture.wait_for("Cancelling"));
    fixture.type("q");
    CHECK(fixture.app().depth() == (depth - 1U));
    endless.release.store(true);
}

// As the only screen: leaving it ends bordwerk, as 'q' does everywhere on the last screen.
TEST_CASE(runner_asks_as_the_last_screen_too) {
    Endless endless{};
    Fixture fixture{endless.command()};
    fixture.open_runner();
    REQUIRE(fixture.app().depth() == 1U);
    fixture.type("\r");
    REQUIRE(fixture.wait_for("started"));
    fixture.type("q");
    CHECK(!fixture.app().quitting());
    fixture.type("\x1b[C");
    fixture.type("\r");
    CHECK(fixture.app().quitting());
}

TEST_CASE(runner_moves_along_long_lines) {
    bord::host::CommandSpec spec{};
    spec.name = "wide";
    spec.title = "Wide";
    spec.run = [](const bord::host::Invocation& /*invocation*/, bord::host::Output& out) noexcept {
        out.line("the start " + std::string(180U, '.') + " the end");
        return takt::Status::kOk;
    };
    Fixture fixture{std::move(spec)};
    fixture.open_runner();
    fixture.type("\r");
    REQUIRE(fixture.wait_for("✓ Done"));
    CHECK(screen_contains(fixture.app(), "the start"));
    CHECK(!screen_contains(fixture.app(), "the end"));
    CHECK(screen_contains(fixture.app(), "←/→ Long lines"));
    for (std::size_t i{0U}; i < 20U; ++i) {
        fixture.type("\x1b[C");
    }
    dump(fixture.app());
    CHECK(screen_contains(fixture.app(), "the end"));
    CHECK(!screen_contains(fixture.app(), "the start"));
    fixture.type("\x1b[H");
    CHECK(screen_contains(fixture.app(), "the start"));
}

TEST_CASE(runner_stopping_the_app_cancels_a_running_command) {
    auto saw_cancel{std::make_shared<std::atomic<bool>>(false)};
    bord::host::CommandSpec spec{};
    spec.name = "endless";
    spec.title = "Endless one";
    spec.run = [saw_cancel](const bord::host::Invocation& invocation, bord::host::Output& out) noexcept {
        out.line("started");
        for (std::size_t i{0U}; i < 5000U; ++i) {
            if (invocation.cancel().cancelled()) {
                saw_cancel->store(true);
                return takt::Status::kInterrupted;
            }
            std::this_thread::sleep_for(2ms);
        }
        return takt::Status::kOk;
    };
    Fixture fixture{std::move(spec)};
    fixture.open_runner();
    fixture.type("\r");
    CHECK(fixture.wait_for("started"));
    fixture.app().stop();  // as after quitting by a key or a signal
    for (std::size_t i{0U}; (i < 1000U) && !saw_cancel->load(); ++i) {
        std::this_thread::sleep_for(2ms);
    }
    CHECK(saw_cancel->load());
}

// Lines are shown as a terminal would show them: tabs line up, colour codes go, and of a progress bar the end stays.
TEST_CASE(runner_shows_tabs_colours_and_progress_bars_as_text) {
    bord::host::CommandSpec spec{};
    spec.name = "du";
    spec.title = "Sizes";
    spec.run = [](const bord::host::Invocation&, bord::host::Output& out) noexcept {
        out.line("748M\t/var");
        out.line("\x1b[32m12345678\x1b[0m\t/home\tx");
        out.line("çığ\tend");
        out.line("\ta\t\tb");
        out.line("10%\r55%\r100% done\r");
        return takt::Status::kOk;
    };
    Fixture fixture{std::move(spec)};
    fixture.open_runner();
    fixture.type("\x12");  // Ctrl+R
    REQUIRE(fixture.wait_for("Done"));
    fixture.frames(120U);  // until the message about the end is gone from the corner
    CHECK(screen_contains(fixture.app(), "748M    /var"));
    CHECK(screen_contains(fixture.app(), "12345678        /home   x"));
    CHECK(screen_contains(fixture.app(), "çığ     end"));
    CHECK(screen_contains(fixture.app(), "        a               b"));
    CHECK(screen_contains(fixture.app(), "100% done"));
    CHECK(!screen_contains(fixture.app(), "55%"));
    CHECK(!screen_contains(fixture.app(), "[32m"));
}

// A command that writes faster than the screen can follow waits for it, as it would for a terminal: what waits is
// bounded, and nothing is lost.
TEST_CASE(runner_fast_output_waits_for_the_screen) {
    constexpr int kLines{60000};
    auto written{std::make_shared<std::atomic<int>>(0)};
    bord::host::CommandSpec spec{};
    spec.name = "flood";
    spec.title = "Flood";
    spec.run = [written](const bord::host::Invocation&, bord::host::Output& out) noexcept {
        for (int i{1}; i <= kLines; ++i) {
            out.line("line " + std::to_string(i));
            written->store(i);
        }
        return takt::Status::kOk;
    };
    Fixture fixture{std::move(spec)};
    fixture.open_runner();
    fixture.type("\x12");  // Ctrl+R
    int before{0};
    // Until it has begun and stands still: no frame takes what it writes.
    for (int i{0}; (i < 1000) && ((before < 1000) || (written->load() != before)); ++i) {
        before = written->load();
        std::this_thread::sleep_for(20ms);
    }
    CHECK(before >= 1000);
    CHECK(before < 20000);
    REQUIRE(fixture.wait_for("Done"));
    CHECK(screen_contains(fixture.app(), "line " + std::to_string(kLines)));
    CHECK(written->load() == kLines);
}

// It must not wait for a screen that is gone: quitting ends it.
TEST_CASE(runner_fast_output_does_not_keep_bord_from_ending) {
    auto lines{std::make_shared<std::atomic<int>>(0)};
    auto ended{std::make_shared<std::atomic<bool>>(false)};
    bord::host::CommandSpec spec{};
    spec.name = "flood";
    spec.title = "Flood";
    spec.run = [lines, ended](const bord::host::Invocation& invocation, bord::host::Output& out) noexcept {
        for (int i{0}; (i < 10000000) && !invocation.cancel().cancelled(); ++i) {
            out.line("line");
            ++*lines;
        }
        for (int i{0}; i < 20000; ++i) {
            out.line("cleaning up");  // still accepted, though nobody takes it
        }
        ended->store(true);
        return takt::Status::kInterrupted;
    };
    const takt::TimePoint begun{takt::MonotonicClock::now()};
    {
        Fixture fixture{std::move(spec)};
        fixture.open_runner();
        fixture.type("\x12");  // Ctrl+R
        for (int i{0}; (i < 2000) && (lines->load() < 5000); ++i) {
            std::this_thread::sleep_for(5ms);
        }
    }
    CHECK(ended->load());
    CHECK((takt::MonotonicClock::now() - begun) < 20s);
}

// All workers are busy: the run says that it waits, and does not look as if it ran. Cancelled then, it never starts.
TEST_CASE(runner_says_that_it_waits_for_a_worker) {
    for (const bool cancel : {false, true}) {
        Seen seen{};
        Fixture fixture{make_command(&seen)};
        auto release{std::make_shared<std::atomic<bool>>(false)};
        const auto other_job{[release]() {
            for (int i{0}; (i < 2000) && !release->load(); ++i) {
                std::this_thread::sleep_for(5ms);
            }
        }};
        REQUIRE(fixture.app().workers().submit(other_job) == takt::Status::kOk);
        fixture.open_runner();
        fixture.type("\x12");  // Ctrl+R
        REQUIRE(fixture.wait_for("Waiting: other jobs are running"));
        if (cancel) {
            fixture.type("c");
            CHECK(screen_contains(fixture.app(), "Cancelled"));  // at once, not when a worker is free
        }
        release->store(true);
        REQUIRE(fixture.wait_for(cancel ? "Cancelled" : "Done"));
        for (int i{0}; (i < 400) && (fixture.app().workers().busy() > 0U); ++i) {
            std::this_thread::sleep_for(5ms);
        }
        CHECK(seen.runs.load() == (cancel ? 0 : 1));
    }
}

TEST_CASE(help_overlay_lists_hints_and_closes_on_a_key) {
    Seen seen{};
    Fixture fixture{make_command(&seen)};
    fixture.open_runner();
    fixture.type("?");
    // The focus is in a text field: '?' is text, so move to the Run button first.
    CHECK(fixture.app().depth() == 1U);
    fixture.escape();  // leaves the field for the Run button
    fixture.type("?");
    REQUIRE(fixture.app().depth() == 2U);
    dump(fixture.app());
    CHECK(screen_contains(fixture.app(), "Help"));
    CHECK(screen_contains(fixture.app(), "Ctrl+R"));
    CHECK(screen_contains(fixture.app(), "Palette"));
    CHECK(screen_contains(fixture.app(), "Ctrl+C"));
    fixture.type("z");
    CHECK(fixture.app().depth() == 1U);
}

TEST_CASE(palette_filters_and_enter_opens_a_scene) {
    Seen seen{};
    Fixture fixture{make_command(&seen)};
    fixture.open_runner();
    fixture.type("\x10");  // Ctrl+P (the focus is in a text field, but Ctrl+P is not text)
    REQUIRE(fixture.app().depth() == 2U);
    fixture.type("dash");
    dump(fixture.app());
    CHECK(screen_contains(fixture.app(), "Go: Dashboard"));
    CHECK(!screen_contains(fixture.app(), "Go: Settings"));
    fixture.type("\r");
    REQUIRE(fixture.app().depth() == 2U);
    CHECK(fixture.app().top()->title() == "Dashboard");
}

TEST_CASE(palette_takes_q_and_runs_commands_and_themes) {
    Seen seen{};
    Fixture fixture{make_command(&seen)};
    fixture.open_runner();
    fixture.type("\x10");
    fixture.type("q");
    CHECK(!fixture.app().quitting());
    CHECK(fixture.app().depth() == 2U);
    fixture.type("\x7f");
    fixture.type("greet");
    CHECK(screen_contains(fixture.app(), "Run: Greet people"));
    fixture.type("\r");
    CHECK(fixture.app().top()->title() == "Greet people");
    CHECK(fixture.app().depth() == 2U);
    fixture.escape();  // field -> Run button
    fixture.type(":");
    fixture.type("neon");
    CHECK(screen_contains(fixture.app(), "Theme: neon"));
    fixture.type("\r");
    CHECK(fixture.app().theme().name == "neon");
    fixture.type(":");
    fixture.escape();
    CHECK(fixture.app().depth() == 2U);
}
