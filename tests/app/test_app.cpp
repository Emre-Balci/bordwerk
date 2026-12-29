#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <functional>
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
#include "bord/host/command.hpp"
#include "bord/host/registry.hpp"
#include "bord/term/backend.hpp"
#include "bord/term/cell_buffer.hpp"
#include "bord/term/event.hpp"
#include "bord/term/memory_backend.hpp"
#include "bord/term/utf8.hpp"
#include "bord/ui/canvas.hpp"
#include "test_framework.hpp"

// Tests of bord/app/app.hpp: the App driven headless, frame by frame, on a MemoryBackend.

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

/// Row @p y of the screen as UTF-8, trailing blanks removed.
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

/// BORD_TEST_DUMP=1 prints the screen, to look at a scene while writing its test.
void dump(const bord::app::App& app) noexcept {
    const char* const flag{std::getenv("BORD_TEST_DUMP")};  // NOLINT(concurrency-mt-unsafe): tests are single-threaded here
    if ((flag == nullptr) || (flag[0] != '1')) {
        return;
    }
    for (std::uint16_t y{0U}; y < app.screen().back().rows(); ++y) {
        std::printf("|%s\n", row_text(app, y).c_str());
    }
}

/// A scene that records what reaches it.
class ProbeScene final : public bord::app::Scene {
public:
    explicit ProbeScene(std::string name, std::vector<std::string>* journal, const bool consume_x = false) noexcept
        : name_{std::move(name)}, journal_{journal}, consume_x_{consume_x} {}
    [[nodiscard]] std::string_view title() const noexcept override { return name_; }
    void on_enter(bord::app::App& /*app*/) noexcept override { journal_->push_back(name_ + ":enter"); }
    void on_exit(bord::app::App& /*app*/) noexcept override { journal_->push_back(name_ + ":exit"); }
    bool on_event(bord::app::App& /*app*/, const bord::term::Event& event) noexcept override {
        if (consume_x_ && (event.type == bord::term::EventType::kKey) && (event.ch == U'x')) {
            journal_->push_back(name_ + ":x");
            return true;
        }
        return false;
    }
    void draw(bord::app::App& app, bord::ui::Canvas& canvas) noexcept override {
        static_cast<void>(canvas.text(0U, 0U, "probe " + name_, app.theme().text));
    }
    void key_hints(std::vector<bord::app::KeyHint>& out) const noexcept override { out.push_back({"x", "Poke"}); }

private:
    std::string name_;
    std::vector<std::string>* journal_;
    bool consume_x_;
};

/// A scene that writes down every key and every paste it gets, and uses them all.
class InputScene final : public bord::app::Scene {
public:
    explicit InputScene(std::vector<std::string>* journal) noexcept : journal_{journal} {}
    [[nodiscard]] std::string_view title() const noexcept override { return "input"; }
    bool on_event(bord::app::App& /*app*/, const bord::term::Event& event) noexcept override {
        if (event.type == bord::term::EventType::kPaste) {
            journal_->push_back("paste:" + event.text);
            return true;
        }
        if (event.type != bord::term::EventType::kKey) {
            return false;
        }
        std::string text{((event.mods & bord::term::mod::kCtrl) != 0U) ? "key:Ctrl+" : "key:"};
        if (event.key == bord::term::Key::kChar) {
            bord::term::append_utf8(event.ch, text);
        } else if (event.key == bord::term::Key::kEnter) {
            text += "Enter";
        } else if (event.key == bord::term::Key::kEscape) {
            text += "Escape";
        } else {
            text += "other";
        }
        journal_->push_back(text);
        return true;
    }
    void draw(bord::app::App& app, bord::ui::Canvas& canvas) noexcept override {
        static_cast<void>(canvas.text(0U, 0U, "input", app.theme().text));
    }

private:
    std::vector<std::string>* journal_;
};

/// A backend for run() whose reads a function answers at once, without waiting: a read that gives no bytes is one that
/// a wake() ended before anything arrived.
class AnsweringBackend final : public bord::term::Backend {
public:
    using Answer = std::function<takt::Status(std::string&)>;
    explicit AnsweringBackend(Answer answer) noexcept : answer_{std::move(answer)} {}
    ~AnsweringBackend() = default;
    AnsweringBackend(const AnsweringBackend&) = delete;
    AnsweringBackend& operator=(const AnsweringBackend&) = delete;
    AnsweringBackend(AnsweringBackend&&) = delete;
    AnsweringBackend& operator=(AnsweringBackend&&) = delete;

    [[nodiscard]] takt::Status start() noexcept override { return takt::Status::kOk; }
    void stop() noexcept override {}
    [[nodiscard]] takt::Status read(std::string& out, const takt::Duration /*timeout*/) noexcept override {
        return answer_(out);
    }
    [[nodiscard]] takt::Status write(const std::string_view /*bytes*/) noexcept override {
        return takt::Status::kOk;
    }
    [[nodiscard]] bord::term::Size size() const noexcept override { return bord::term::Size{40U, 10U}; }
    [[nodiscard]] bool take_resize() noexcept override { return false; }
    void wake() noexcept override {}
    void end_process() noexcept override { ended.store(true); }

    std::atomic<bool> ended{false};

private:
    Answer answer_;
};

}  // namespace

TEST_CASE(app_draws_hud_scene_and_hints) {
    const bord::host::Registry registry{"Probe Host", "testing"};
    bord::term::MemoryBackend backend{bord::term::Size{60U, 12U}};
    bord::app::App app{registry, backend, test_options()};
    std::vector<std::string> journal{};
    app.push(std::make_unique<ProbeScene>("one", &journal));
    REQUIRE(app.start() == takt::Status::kOk);
    REQUIRE(app.step(kFrame) == takt::Status::kOk);
    dump(app);
    CHECK(row_text(app, 0U).find("Probe Host") != std::string::npos);
    CHECK(row_text(app, 0U).find("one") != std::string::npos);
    CHECK(row_text(app, 1U).find("probe one") == 0U);
    CHECK(row_text(app, 11U).find("x Poke") != std::string::npos);
    CHECK(!backend.output().empty());
    app.stop();
    CHECK(!backend.started());
}

TEST_CASE(app_routes_events_to_the_top_scene_then_global_keys) {
    const bord::host::Registry registry{"Host", ""};
    bord::term::MemoryBackend backend{};
    bord::app::App app{registry, backend, test_options()};
    std::vector<std::string> journal{};
    app.push(std::make_unique<ProbeScene>("a", &journal));
    app.push(std::make_unique<ProbeScene>("b", &journal, true));
    REQUIRE(app.start() == takt::Status::kOk);
    backend.push_input("x");
    REQUIRE(app.step(kFrame) == takt::Status::kOk);
    CHECK(journal.back() == "b:x");
    backend.push_input("q");  // not used by b: the global key pops it
    REQUIRE(app.step(kFrame) == takt::Status::kOk);
    CHECK(app.depth() == 1U);
    CHECK(journal.back() == "a:enter");
    backend.push_input("q");  // the last scene: quits
    REQUIRE(app.step(kFrame) == takt::Status::kOk);
    CHECK(app.quitting());
}

TEST_CASE(app_lone_escape_needs_the_timeout) {
    const bord::host::Registry registry{"Host", ""};
    bord::term::MemoryBackend backend{};
    bord::app::App app{registry, backend, test_options()};
    std::vector<std::string> journal{};
    app.push(std::make_unique<ProbeScene>("a", &journal));
    app.push(std::make_unique<ProbeScene>("b", &journal));
    REQUIRE(app.start() == takt::Status::kOk);
    backend.push_input("\x1b");
    REQUIRE(app.step(1ms) == takt::Status::kOk);
    CHECK(app.depth() == 2U);  // still ambiguous
    REQUIRE(app.step(kFrame) == takt::Status::kOk);
    CHECK(app.depth() == 1U);  // Escape after the timeout: back
}

// Over a slow connection a paste comes in pieces. Its text must never be taken for keys, whatever it holds.
TEST_CASE(app_paste_may_pause) {
    const bord::host::Registry registry{"Host", ""};
    bord::term::MemoryBackend backend{};
    bord::app::App app{registry, backend, test_options()};
    std::vector<std::string> journal{};
    app.push(std::make_unique<InputScene>(&journal));
    REQUIRE(app.start() == takt::Status::kOk);
    backend.push_input("\x1b[200~one ");
    REQUIRE(app.step(kFrame) == takt::Status::kOk);
    for (int i{0}; i < 30; ++i) {  // a second without a byte
        REQUIRE(app.step(kFrame) == takt::Status::kOk);
    }
    CHECK(journal.empty());
    backend.push_input("d\rtwo\x1b[201~z");
    REQUIRE(app.step(kFrame) == takt::Status::kOk);
    CHECK(journal == (std::vector<std::string>{"paste:one d\rtwo", "key:z"}));
}

TEST_CASE(app_rest_of_a_paste_that_broke_off_is_dropped) {
    const bord::host::Registry registry{"Host", ""};
    bord::term::MemoryBackend backend{bord::term::Size{60U, 10U}};
    bord::app::App app{registry, backend, test_options()};
    std::vector<std::string> journal{};
    app.push(std::make_unique<InputScene>(&journal));
    REQUIRE(app.start() == takt::Status::kOk);
    const auto type = [&](const std::string_view bytes, const takt::Duration silence) {
        backend.push_input(bytes);
        REQUIRE(app.step(kFrame) == takt::Status::kOk);
        REQUIRE(app.step(silence) == takt::Status::kOk);
    };
    type("\x1b[200~one ", 4900ms);
    CHECK(journal.empty());
    REQUIRE(app.step(200ms) == takt::Status::kOk);
    CHECK(journal == (std::vector<std::string>{"paste:one "}));  // delivered as far as it came
    CHECK(screen_contains(app, "The paste broke off"));
    // The connection comes back, and stops again: the rest is not typed, up to the end marker. What follows it is.
    type("two ", 60s);
    type("d\r", 60s);
    type("y\x1b[201~z", kFrame);
    CHECK(journal == (std::vector<std::string>{"paste:one ", "key:z"}));

    // An end marker that never comes does not take the keyboard away: a key that is no text brings it back.
    for (const auto& [bytes, name] : {std::pair{"\x1b[B", "key:other"}, std::pair{"\x1b", "key:Escape"}}) {
        journal.clear();
        type("\x1b[200~three", 60s);
        type("a", kFrame);
        type(bytes, kFrame);
        type("b", kFrame);
        CHECK(journal == (std::vector<std::string>{"paste:three", name, "key:b"}));
    }
}

// The start marker may be cut by a pause as well. Its first bytes look like a key, the rest like text.
TEST_CASE(app_paste_may_pause_in_its_start_marker) {
    const std::string marker{"\x1b[200~"};
    for (std::size_t cut{1U}; cut < marker.size(); ++cut) {
        for (const takt::Duration pause : {takt::Duration{60ms}, takt::Duration{2s}, takt::Duration{60s}}) {
            const bord::host::Registry registry{"Host", ""};
            bord::term::MemoryBackend backend{};
            bord::app::App app{registry, backend, test_options()};
            std::vector<std::string> journal{};
            app.push(std::make_unique<InputScene>(&journal));
            REQUIRE(app.start() == takt::Status::kOk);
            backend.push_input(marker.substr(0U, cut));
            REQUIRE(app.step(kFrame) == takt::Status::kOk);
            REQUIRE(app.step(pause) == takt::Status::kOk);
            backend.push_input(marker.substr(cut) + "d\r\x1b[201~z");
            REQUIRE(app.step(kFrame) == takt::Status::kOk);
            std::vector<std::string> expected{"paste:d\r", "key:z"};
            if (cut == 1U) {
                expected.insert(expected.begin(), "key:Escape");
            }
            CHECK(journal == expected);
        }
    }
}

// No key sends the beginning of a longer sequence alone, so its rest may take a while; it must not be typed.
TEST_CASE(app_rest_of_a_sequence_may_take_its_time) {
    const bord::host::Registry registry{"Host", ""};
    bord::term::MemoryBackend backend{};
    bord::app::App app{registry, backend, test_options()};
    std::vector<std::string> journal{};
    app.push(std::make_unique<InputScene>(&journal));
    REQUIRE(app.start() == takt::Status::kOk);
    for (const std::string_view bytes : {"\x1b[1;5", "A", "\xc3", "\xa9"}) {
        backend.push_input(bytes);
        REQUIRE(app.step(kFrame) == takt::Status::kOk);
        REQUIRE(app.step(1s) == takt::Status::kOk);
    }
    CHECK(journal == (std::vector<std::string>{"key:Ctrl+other", "key:\xc3\xa9"}));
}

// Ctrl+C is a byte of the paste while that is coming in, and the user once it is quiet: the way out when the end marker
// of a paste was lost.
TEST_CASE(app_ctrl_c_works_in_a_paste_that_is_quiet) {
    const bord::host::Registry registry{"Host", ""};
    bord::term::MemoryBackend backend{};
    bord::app::App app{registry, backend, test_options()};
    std::vector<std::string> journal{};
    app.push(std::make_unique<InputScene>(&journal));
    REQUIRE(app.start() == takt::Status::kOk);
    for (const std::string_view bytes : {"\x1b[200~a", "\x03", "b\x1b[201~"}) {
        backend.push_input(bytes);
        REQUIRE(app.step(kFrame) == takt::Status::kOk);
    }
    CHECK(journal == (std::vector<std::string>{"paste:a\x03" "b"}));

    journal.clear();
    for (const takt::Duration quiet : {takt::Duration{1s}, takt::Duration{60s}}) {  // before and after it is given up
        backend.push_input("\x1b[200~a");
        REQUIRE(app.step(kFrame) == takt::Status::kOk);
        REQUIRE(app.step(quiet) == takt::Status::kOk);
        backend.push_input("\x03");
        REQUIRE(app.step(kFrame) == takt::Status::kOk);
        REQUIRE(!journal.empty());
        CHECK(journal.back() == "key:Ctrl+c");
        backend.push_input("d\r\x1b[201~");  // the rest of the paste still is none of the user's keys
        REQUIRE(app.step(kFrame) == takt::Status::kOk);
        CHECK(journal.back() != "key:Enter");
    }
}

// A run that ends in the middle of a paste must not take the keys of the next one.
TEST_CASE(app_starts_again_after_half_a_paste) {
    const bord::host::Registry registry{"Host", ""};
    bord::term::MemoryBackend backend{};
    bord::app::App app{registry, backend, test_options()};
    std::vector<std::string> journal{};
    app.push(std::make_unique<InputScene>(&journal));
    REQUIRE(app.start() == takt::Status::kOk);
    backend.push_input("\x1b[200~one");
    REQUIRE(app.step(kFrame) == takt::Status::kOk);
    app.stop();
    REQUIRE(app.start() == takt::Status::kOk);
    backend.push_input("a");
    REQUIRE(app.step(kFrame) == takt::Status::kOk);
    CHECK(journal == (std::vector<std::string>{"key:a"}));
}

// In run() a worker's wake() ends a read early: that is no pause in the input.
TEST_CASE(app_wakes_do_not_end_a_paste) {
    const bord::host::Registry registry{"Host", ""};
    const std::vector<std::string> script{"\x1b[200~one ", "", "", "", "d\rtwo\x1b[201~", "", "z"};
    std::size_t next{0U};
    AnsweringBackend backend{[&script, &next](std::string& out) {
        if (next >= script.size()) {
            return takt::Status::kDisconnected;
        }
        out += script[next];
        ++next;
        return takt::Status::kOk;
    }};
    bord::app::App app{registry, backend, test_options()};
    std::vector<std::string> journal{};
    app.push(std::make_unique<InputScene>(&journal));
    CHECK(app.run() == takt::Status::kOk);
    CHECK(journal == (std::vector<std::string>{"paste:one d\rtwo", "key:z"}));
}

// Nor do wakes split a cursor key whose bytes come in two reads. The App has 25 ms for that, so a busy machine may need
// more than one attempt.
TEST_CASE(app_wakes_do_not_split_a_cursor_key) {
    const bord::host::Registry registry{"Host", ""};
    const std::vector<std::string> script{"\x1b", "", "", "[A"};
    bool checked{false};
    for (int attempt{0}; (attempt < 50) && !checked; ++attempt) {
        std::size_t next{0U};
        takt::TimePoint first{};
        takt::Duration apart{};
        AnsweringBackend backend{[&script, &next, &first, &apart](std::string& out) {
            if (next >= script.size()) {
                return takt::Status::kDisconnected;
            }
            first = (next == 0U) ? takt::MonotonicClock::now() : first;
            apart = takt::MonotonicClock::now() - first;
            out += script[next];
            ++next;
            return takt::Status::kOk;
        }};
        bord::app::App app{registry, backend, test_options()};
        std::vector<std::string> journal{};
        app.push(std::make_unique<InputScene>(&journal));
        CHECK(app.run() == takt::Status::kOk);
        if (apart < 25ms) {
            CHECK(journal == (std::vector<std::string>{"key:other"}));
            checked = true;
        }
    }
    CHECK(checked);
}

// Reads that never wait, because a busy job wakes the loop all the time, must not keep Escape from working either.
TEST_CASE(app_escape_works_while_the_loop_is_woken_all_the_time) {
    const bord::host::Registry registry{"Host", ""};
    std::vector<std::string> journal{};
    const takt::TimePoint until{takt::MonotonicClock::now() + 10s};
    bool sent{false};
    AnsweringBackend backend{[&journal, &sent, until](std::string& out) {
        if (!sent) {
            sent = true;
            out += '\x1b';
            return takt::Status::kOk;
        }
        return (journal.empty() && (takt::MonotonicClock::now() < until)) ? takt::Status::kOk
                                                                           : takt::Status::kDisconnected;
    }};
    bord::app::App app{registry, backend, test_options()};
    app.push(std::make_unique<InputScene>(&journal));
    CHECK(app.run() == takt::Status::kOk);
    CHECK(journal == (std::vector<std::string>{"key:Escape"}));
}

TEST_CASE(app_toasts_show_then_expire) {
    const bord::host::Registry registry{"Host", ""};
    bord::term::MemoryBackend backend{bord::term::Size{60U, 10U}};
    bord::app::App app{registry, backend, test_options()};
    std::vector<std::string> journal{};
    app.push(std::make_unique<ProbeScene>("a", &journal));
    REQUIRE(app.start() == takt::Status::kOk);
    app.toast("Saved the thing", bord::app::ToastKind::kGood);
    REQUIRE(app.step(kFrame) == takt::Status::kOk);
    CHECK(screen_contains(app, "Saved the thing"));
    CHECK(app.log_store().size() > 0U);
    REQUIRE(app.step(4s) == takt::Status::kOk);
    REQUIRE(app.step(kFrame) == takt::Status::kOk);
    CHECK(!screen_contains(app, "Saved the thing"));
}

TEST_CASE(app_samples_metrics_on_workers) {
    bord::host::Registry registry{"Host", ""};
    bord::host::MetricSpec metric{};
    metric.name = "answer";
    metric.kind = bord::host::MetricKind::kValue;
    metric.sample = [](bord::host::MetricSample& s) noexcept {
        s.value = 42.0;
        return takt::Status::kOk;
    };
    REQUIRE(registry.add_metric(std::move(metric)) == takt::Status::kOk);
    bord::term::MemoryBackend backend{};
    bord::app::App app{registry, backend, test_options()};
    std::vector<std::string> journal{};
    app.push(std::make_unique<ProbeScene>("a", &journal));
    REQUIRE(app.start() == takt::Status::kOk);
    bool sampled{false};
    for (int i{0}; (i < 200) && !sampled; ++i) {
        REQUIRE(app.step(kFrame) == takt::Status::kOk);
        sampled = app.metrics().states()[0].status == takt::Status::kOk;
        if (!sampled) {
            std::this_thread::sleep_for(5ms);
        }
    }
    REQUIRE(sampled);
    CHECK(app.metrics().states()[0].last.value > 41.0);
}

TEST_CASE(app_unlocks_milestones_only_with_badges_on) {
    bord::host::Registry registry{"Host", ""};
    bord::host::MilestoneSpec milestone{};
    milestone.name = "first";
    milestone.title = "First run";
    milestone.target = "go";
    milestone.threshold = 1.0;
    REQUIRE(registry.add_milestone(std::move(milestone)) == takt::Status::kOk);
    bord::term::MemoryBackend backend{};
    bord::app::App app{registry, backend, test_options()};
    app.settings().badges = false;
    app.record_command_run("go", takt::Status::kSystemError);
    CHECK(app.state().unlocked.empty());
    app.record_command_run("go", takt::Status::kOk);
    REQUIRE(app.state().unlocked.size() == 1U);
    CHECK(app.log_store().size() == 0U);  // no toast with badges off
}

// SIGTERM (as the backend reports it) quits like the user would, and run() says why.
TEST_CASE(app_termination_signal_quits_and_run_reports_it) {
    const bord::host::Registry registry{"Host", ""};
    bord::term::MemoryBackend backend{};
    {
        bord::app::App app{registry, backend, test_options()};
        std::vector<std::string> journal{};
        app.push(std::make_unique<ProbeScene>("a", &journal));
        REQUIRE(app.start() == takt::Status::kOk);
        CHECK(app.step(std::chrono::milliseconds{16}) == takt::Status::kOk);
        CHECK(!app.quitting());
        backend.signal_termination(SIGTERM);
        CHECK(app.step(std::chrono::milliseconds{16}) == takt::Status::kOk);
        CHECK(app.quitting());
        CHECK(app.quit_signal() == SIGTERM);
        app.stop();
    }
    bord::app::App app{registry, backend, test_options()};
    std::vector<std::string> journal{};
    app.push(std::make_unique<ProbeScene>("a", &journal));
    backend.signal_termination(SIGHUP);
    CHECK(app.run() == takt::Status::kInterrupted);
    CHECK(app.quit_signal() == SIGHUP);
    CHECK(!backend.started());
}

// request_quit() from another thread: the next frame quits, and run() reports a normal quit (D-15).
TEST_CASE(app_quit_requested_from_another_thread_quits_at_the_next_frame) {
    const bord::host::Registry registry{"Host", ""};
    bord::term::MemoryBackend backend{};
    {
        bord::app::App app{registry, backend, test_options()};
        std::vector<std::string> journal{};
        app.push(std::make_unique<ProbeScene>("a", &journal));
        REQUIRE(app.start() == takt::Status::kOk);
        CHECK(app.step(std::chrono::milliseconds{16}) == takt::Status::kOk);
        CHECK(!app.quitting());
        std::thread other{[&app]() { app.request_quit(); }};
        other.join();
        CHECK(app.step(std::chrono::milliseconds{16}) == takt::Status::kOk);
        CHECK(app.quitting());
        CHECK(app.quit_signal() == 0);
        app.stop();
    }
    bord::app::App app{registry, backend, test_options()};
    std::vector<std::string> journal{};
    app.push(std::make_unique<ProbeScene>("a", &journal));
    app.request_quit();
    CHECK(app.run() == takt::Status::kOk);
    CHECK(!backend.started());
}

TEST_CASE(app_input_closed_ends_run) {
    const bord::host::Registry registry{"Host", ""};
    bord::term::MemoryBackend backend{};
    bord::app::App app{registry, backend, test_options()};
    std::vector<std::string> journal{};
    app.push(std::make_unique<ProbeScene>("a", &journal));
    backend.close_input();
    CHECK(app.run() == takt::Status::kOk);
    CHECK(!backend.started());
}

TEST_CASE(app_mouse_follows_the_setting) {
    const bord::host::Registry registry{"Host", ""};
    bord::term::MemoryBackend backend{};
    bord::app::App app{registry, backend, test_options()};
    std::vector<std::string> journal{};
    app.push(std::make_unique<ProbeScene>("a", &journal));
    app.settings().mouse = false;  // as if loaded from settings.json before start()
    REQUIRE(app.start() == takt::Status::kOk);
    CHECK(!backend.mouse());
    app.settings().mouse = true;  // as the settings scene toggles it
    REQUIRE(app.step(kFrame) == takt::Status::kOk);
    CHECK(backend.mouse());
    app.settings().mouse = false;
    REQUIRE(app.step(kFrame) == takt::Status::kOk);
    CHECK(!backend.mouse());
    app.stop();
}

// A job that does not listen keeps the process from ending. When the window is closed nobody could end it any more, so
// the backend is asked to, after a while.
TEST_CASE(app_asks_the_backend_to_end_a_process_that_does_not_end) {
    const bord::host::Registry registry{"Host", ""};
    AnsweringBackend backend{[](std::string& /*out*/) { return takt::Status::kDisconnected; }};
    std::vector<std::string> journal{};
    {
        bord::app::App app{registry, backend, test_options()};
        app.push(std::make_unique<ProbeScene>("a", &journal));
        std::atomic<bool> begun{false};
        REQUIRE(app.workers().submit([&begun, &backend]() {
            begun.store(true);
            const takt::TimePoint until{takt::MonotonicClock::now() + std::chrono::seconds{30}};
            while (!backend.ended.load() && (takt::MonotonicClock::now() < until)) {
                std::this_thread::sleep_for(std::chrono::milliseconds{1});
            }
        }) == takt::Status::kOk);
        for (int i{0}; (i < 2000) && !begun.load(); ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds{5});
        }
        CHECK(app.run() == takt::Status::kOk);
        CHECK(!backend.ended.load());
    }
    CHECK(backend.ended.load());
}

// A metric whose sample takes long learns that bordwerk ends. Started again, the App samples again.
TEST_CASE(app_stop_tells_the_samples_of_metrics) {
    bord::host::Registry registry{"Host", ""};
    const auto calls{std::make_shared<std::atomic<int>>(0)};
    const auto stopped{std::make_shared<std::atomic<int>>(0)};
    bord::host::MetricSpec metric{};
    metric.name = "slow";
    metric.sample = [calls, stopped](bord::host::MetricSample& sample) noexcept {
        ++*calls;
        const takt::TimePoint until{takt::MonotonicClock::now() + std::chrono::seconds{10}};
        while (!sample.cancel->cancelled() && (takt::MonotonicClock::now() < until)) {
            std::this_thread::sleep_for(std::chrono::milliseconds{1});
        }
        *stopped += sample.cancel->cancelled() ? 1 : 0;
        return takt::Status::kOk;
    };
    REQUIRE(registry.add_metric(std::move(metric)) == takt::Status::kOk);
    bord::term::MemoryBackend backend{};
    std::vector<std::string> journal{};
    bord::app::App app{registry, backend, test_options()};
    app.push(std::make_unique<ProbeScene>("a", &journal));
    for (int round{1}; round <= 2; ++round) {
        REQUIRE(app.start() == takt::Status::kOk);
        for (int i{0}; (i < 1000) && (calls->load() < round); ++i) {
            REQUIRE(app.step(kFrame) == takt::Status::kOk);
            std::this_thread::sleep_for(std::chrono::milliseconds{5});
        }
        CHECK(calls->load() == round);
        CHECK(stopped->load() == (round - 1));
        app.stop();
        for (int i{0}; (i < 1000) && (stopped->load() < round); ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds{5});
        }
        CHECK(stopped->load() == round);
    }
}

TEST_CASE(app_stop_cancels_registered_jobs) {
    const bord::host::Registry registry{"Host", ""};
    bord::term::MemoryBackend backend{};
    auto token{std::make_shared<bord::host::CancelToken>()};
    auto ended{std::make_shared<std::atomic<bool>>(false)};
    {
        bord::app::App app{registry, backend, test_options()};
        std::vector<std::string> journal{};
        app.push(std::make_unique<ProbeScene>("a", &journal));
        REQUIRE(app.start() == takt::Status::kOk);
        app.cancel_on_stop(token);
        const auto gone{std::make_shared<bord::host::CancelToken>()};
        app.cancel_on_stop(gone);  // a token that is gone by then is skipped
        // A job that runs until it is cancelled (bounded: 10 s).
        const auto begun{std::make_shared<std::atomic<bool>>(false)};
        REQUIRE(app.workers().submit([token, begun, ended]() {
            begun->store(true);
            const takt::TimePoint until{takt::MonotonicClock::now() + std::chrono::seconds{10}};
            while (!token->cancelled() && (takt::MonotonicClock::now() < until)) {
                std::this_thread::sleep_for(std::chrono::milliseconds{1});
            }
            ended->store(true);
        }) == takt::Status::kOk);
        for (int i{0}; (i < 2000) && !begun->load(); ++i) {  // one that has not begun would not begin any more
            std::this_thread::sleep_for(std::chrono::milliseconds{5});
        }
        backend.push_input("q");  // quit by a key
        REQUIRE(app.step(kFrame) == takt::Status::kOk);
        CHECK(app.quitting());
        CHECK(!token->cancelled());  // quitting is not stopping yet
        app.stop();
        CHECK(token->cancelled());
    }
    CHECK(ended->load());  // the App's end joined the job, which ended on its token
}
