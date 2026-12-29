#include <atomic>
#include <chrono>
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
#include "takt/time/clock.hpp"
#include "bord/app/app.hpp"
#include "bord/app/scenes.hpp"
#include "bord/host/registry.hpp"
#include "bord/term/cell_buffer.hpp"
#include "bord/term/memory_backend.hpp"
#include "bord/term/utf8.hpp"
#include "bord/ui/theme.hpp"
#include "test_framework.hpp"

// Tests of the dashboard, log and settings scenes (driven headless; see tests/app/test_app.cpp).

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

void add_metric(bord::host::Registry& registry, std::string name, std::string title, std::string unit,
                const bord::host::MetricKind kind, const double value, const std::string& text = {}) {
    bord::host::MetricSpec metric{};
    metric.name = std::move(name);
    metric.title = std::move(title);
    metric.unit = std::move(unit);
    metric.kind = kind;
    metric.warn_at = 70.0;
    metric.bad_at = 90.0;
    metric.period_ms = 100U;
    metric.sample = [value, text](bord::host::MetricSample& sample) noexcept {
        sample.value = value;
        sample.text = text;
        return takt::Status::kOk;
    };
    REQUIRE(registry.add_metric(std::move(metric)) == takt::Status::kOk);
}

/// Memory (normal), CPU (warn), Disk (bad), Jobs (a counter growing by 10 per sample), Status (text), Broken (error).
void fill_registry(bord::host::Registry& registry) {
    add_metric(registry, "mem", "Memory", "GiB", bord::host::MetricKind::kGauge, 30.0);
    add_metric(registry, "cpu", "CPU", "%", bord::host::MetricKind::kGauge, 75.0);
    add_metric(registry, "disk", "Disk", "%", bord::host::MetricKind::kGauge, 95.0);
    bord::host::MetricSpec jobs{};
    jobs.name = "jobs";
    jobs.title = "Jobs";
    jobs.kind = bord::host::MetricKind::kCounter;
    jobs.period_ms = 100U;
    auto total = std::make_shared<std::atomic<std::uint32_t>>(0U);
    jobs.sample = [total](bord::host::MetricSample& sample) noexcept {
        sample.value = static_cast<double>(total->fetch_add(10U) + 10U);
        return takt::Status::kOk;
    };
    REQUIRE(registry.add_metric(std::move(jobs)) == takt::Status::kOk);
    add_metric(registry, "status", "Status", {}, bord::host::MetricKind::kText, 0.0, "all systems nominal");
    bord::host::MetricSpec broken{};
    broken.name = "broken";
    broken.title = "Broken";
    broken.kind = bord::host::MetricKind::kValue;
    broken.period_ms = 100U;
    broken.sample = [](bord::host::MetricSample& /*sample*/) noexcept { return takt::Status::kInvalidArgument; };
    REQUIRE(registry.add_metric(std::move(broken)) == takt::Status::kOk);
}

/// Steps frames (sleeping a little) until every metric has a sample and the counter has two, at most 400 frames.
void wait_for_samples(bord::app::App& app) {
    for (int i{0}; i < 400; ++i) {
        REQUIRE(app.step(kFrame) == takt::Status::kOk);
        bool all{true};
        for (const bord::app::MetricState& state : app.metrics().states()) {
            all = all && (state.status != takt::Status::kNotRunning);
        }
        all = all && (app.metrics().states()[3].history.size() >= 2U);
        if (all) {
            REQUIRE(app.step(kFrame) == takt::Status::kOk);
            return;
        }
        std::this_thread::sleep_for(5ms);
    }
    REQUIRE(false);
}

void press(bord::app::App& app, bord::term::MemoryBackend& backend, const std::string_view keys) {
    backend.push_input(keys);
    REQUIRE(app.step(kFrame) == takt::Status::kOk);
}

/// A lone Escape is only an Escape after the decoder's timeout.
void press_escape(bord::app::App& app, bord::term::MemoryBackend& backend) {
    backend.push_input("\x1b");
    REQUIRE(app.step(1ms) == takt::Status::kOk);
    REQUIRE(app.step(kFrame) == takt::Status::kOk);
}

[[nodiscard]] const bord::term::Cell* cell_at(const bord::app::App& app, const std::uint16_t x,
                                              const std::uint16_t y) noexcept {
    return app.screen().back().cell(x, y);
}

/// The style of the first cell of the screen that shows @p ch; the theme's text style when there is none.
[[nodiscard]] bord::term::Style style_of(const bord::app::App& app, const char32_t ch) noexcept {
    const bord::term::CellBuffer& buffer{app.screen().back()};
    for (std::uint16_t y{0U}; y < buffer.rows(); ++y) {
        for (std::uint16_t x{0U}; x < buffer.columns(); ++x) {
            const bord::term::Cell* const cell{buffer.cell(x, y)};
            if ((cell != nullptr) && (cell->ch == ch)) {
                return cell->style;
            }
        }
    }
    return app.theme().text;
}

}  // namespace

TEST_CASE(dashboard_shows_titles_values_and_units) {
    bord::host::Registry registry{"Host", ""};
    fill_registry(registry);
    bord::term::MemoryBackend backend{bord::term::Size{100U, 30U}};
    bord::app::App app{registry, backend, test_options()};
    app.push(bord::app::make_dashboard_scene());
    REQUIRE(app.start() == takt::Status::kOk);
    wait_for_samples(app);
    dump(app);
    for (const char* const title : {"Memory", "CPU", "Disk", "Jobs", "Status", "Broken"}) {
        CHECK(screen_contains(app, title));
    }
    CHECK(screen_contains(app, "30.0 GiB"));
    CHECK(screen_contains(app, "75.0%"));
    CHECK(screen_contains(app, "95.0%"));
    CHECK(screen_contains(app, "all systems nominal"));
    CHECK(screen_contains(app, "invalid argument"));
    CHECK(screen_contains(app, "/s"));
    CHECK(app.metrics().states()[3].rate > 0.0);
    CHECK(screen_contains(app, "+"));
    app.stop();
}

TEST_CASE(dashboard_waits_before_the_first_sample) {
    bord::host::Registry registry{"Host", ""};
    fill_registry(registry);
    bord::term::MemoryBackend backend{bord::term::Size{100U, 30U}};
    bord::app::App app{registry, backend, test_options()};
    app.push(bord::app::make_dashboard_scene());
    REQUIRE(app.start() == takt::Status::kOk);
    // Draw before any worker result can have been posted: the App posts only inside step(), after the draw of the
    // first frame is prepared, so the first frame may already hold a sample on a fast machine; accept either.
    REQUIRE(app.step(kFrame) == takt::Status::kOk);
    CHECK((screen_contains(app, "waiting…") || screen_contains(app, "GiB")));
    app.stop();
}

TEST_CASE(dashboard_borders_follow_the_level) {
    bord::host::Registry registry{"Host", ""};
    fill_registry(registry);
    bord::term::MemoryBackend backend{bord::term::Size{100U, 30U}};
    bord::app::App app{registry, backend, test_options()};
    app.push(bord::app::make_dashboard_scene());
    REQUIRE(app.start() == takt::Status::kOk);
    wait_for_samples(app);
    const bord::ui::Theme& theme{app.theme()};
    // Three tiles of 32 cells per row, one-cell gaps, the area starting under the HUD bar (row 1).
    const bord::term::Cell* const memory{cell_at(app, 0U, 1U)};   // selected, normal: the focus border
    const bord::term::Cell* const cpu{cell_at(app, 33U, 1U)};     // warn
    const bord::term::Cell* const disk{cell_at(app, 66U, 1U)};    // bad
    const bord::term::Cell* const jobs{cell_at(app, 0U, 8U)};     // normal, not selected
    const bord::term::Cell* const broken{cell_at(app, 66U, 8U)};  // error: unknown level
    REQUIRE(memory != nullptr);
    REQUIRE(cpu != nullptr);
    REQUIRE(disk != nullptr);
    REQUIRE(jobs != nullptr);
    REQUIRE(broken != nullptr);
    CHECK(memory->style == theme.border_focus);
    CHECK(cpu->style == theme.warn);
    CHECK(disk->style == theme.bad);
    CHECK(jobs->style == theme.border);
    CHECK(broken->style == theme.muted);
    app.stop();
}

TEST_CASE(dashboard_detail_overlay_opens_and_closes) {
    bord::host::Registry registry{"Host", ""};
    fill_registry(registry);
    bord::term::MemoryBackend backend{bord::term::Size{100U, 30U}};
    bord::app::App app{registry, backend, test_options()};
    app.push(bord::app::make_dashboard_scene());
    REQUIRE(app.start() == takt::Status::kOk);
    wait_for_samples(app);
    press(app, backend, "\r");
    CHECK(screen_contains(app, "Enter or Esc closes"));
    CHECK(screen_contains(app, "min 30.0 GiB"));
    CHECK(screen_contains(app, "warn at or above 70.0 GiB"));
    press_escape(app, backend);
    CHECK(!screen_contains(app, "Enter or Esc closes"));
    CHECK(!app.quitting());
    CHECK(app.depth() == 1U);
    app.stop();
}

TEST_CASE(dashboard_move_hide_and_reset_write_the_settings) {
    bord::host::Registry registry{"Host", ""};
    fill_registry(registry);
    bord::term::MemoryBackend backend{bord::term::Size{100U, 30U}};
    bord::app::App app{registry, backend, test_options()};
    app.push(bord::app::make_dashboard_scene());
    REQUIRE(app.start() == takt::Status::kOk);
    wait_for_samples(app);
    CHECK(app.settings().dashboard.empty());

    press(app, backend, "m");  // Memory one place later, the selection follows it
    const std::vector<std::string> moved{"cpu", "mem", "disk", "jobs", "status", "broken"};
    CHECK(app.settings().dashboard == moved);
    press(app, backend, "M");
    const std::vector<std::string> back{"mem", "cpu", "disk", "jobs", "status", "broken"};
    CHECK(app.settings().dashboard == back);

    press(app, backend, "l");  // select CPU, then hide it
    press(app, backend, "x");
    const std::vector<std::string> hidden{"mem", "disk", "jobs", "status", "broken"};
    CHECK(app.settings().dashboard == hidden);
    CHECK(!screen_contains(app, "CPU"));

    press(app, backend, "R");
    CHECK(app.settings().dashboard.empty());
    CHECK(screen_contains(app, "CPU"));
    app.stop();
}

TEST_CASE(dashboard_skips_unknown_names_and_follows_the_list) {
    bord::host::Registry registry{"Host", ""};
    fill_registry(registry);
    bord::term::MemoryBackend backend{bord::term::Size{100U, 30U}};
    bord::app::App app{registry, backend, test_options()};
    app.settings().dashboard = {"nope", "disk", "mem"};
    app.push(bord::app::make_dashboard_scene());
    REQUIRE(app.start() == takt::Status::kOk);
    wait_for_samples(app);
    CHECK(screen_contains(app, "Disk"));
    CHECK(screen_contains(app, "Memory"));
    CHECK(!screen_contains(app, "CPU"));
    const std::string row{row_text(app, 1U)};
    CHECK(row.find("Disk") < row.find("Memory"));
    app.stop();
}

TEST_CASE(dashboard_scrolls_to_keep_the_selection_visible) {
    bord::host::Registry registry{"Host", ""};
    fill_registry(registry);
    bord::term::MemoryBackend backend{bord::term::Size{40U, 10U}};  // one column, one tile row of 6 fits
    bord::app::App app{registry, backend, test_options()};
    app.push(bord::app::make_dashboard_scene());
    REQUIRE(app.start() == takt::Status::kOk);
    wait_for_samples(app);
    CHECK(screen_contains(app, "Memory"));
    CHECK(!screen_contains(app, "Disk"));
    press(app, backend, "j");
    press(app, backend, "j");
    CHECK(screen_contains(app, "Disk"));
    CHECK(!screen_contains(app, "Memory"));
    app.stop();
}

TEST_CASE(dashboard_shows_a_metric_that_says_not_running_as_failing) {
    bord::host::Registry registry{"Host", ""};
    bord::host::MetricSpec down{};
    down.name = "queue";
    down.title = "Queue";
    down.kind = bord::host::MetricKind::kValue;
    down.period_ms = 100U;
    down.sample = [](bord::host::MetricSample& /*sample*/) noexcept { return takt::Status::kNotRunning; };
    REQUIRE(registry.add_metric(std::move(down)) == takt::Status::kOk);
    bord::term::MemoryBackend backend{bord::term::Size{80U, 20U}};
    bord::app::App app{registry, backend, test_options()};
    app.push(bord::app::make_dashboard_scene());
    REQUIRE(app.start() == takt::Status::kOk);
    for (int i{0}; (i < 400) && !screen_contains(app, "not running"); ++i) {
        REQUIRE(app.step(kFrame) == takt::Status::kOk);
        std::this_thread::sleep_for(5ms);
    }
    CHECK(screen_contains(app, "not running"));
    CHECK(!screen_contains(app, "waiting…"));
    press(app, backend, "\r");  // the details say it too
    CHECK(!screen_contains(app, "waiting…"));
    app.stop();
}

// Memory (normal), CPU (warn) / Disk (bad), Jobs (normal) / Status (normal), Broken (failing): two tiles to a row.
TEST_CASE(dashboard_says_how_many_tiles_are_out_of_sight_and_their_worst_level) {
    bord::host::Registry registry{"Host", ""};
    fill_registry(registry);
    bord::term::MemoryBackend backend{bord::term::Size{80U, 11U}};  // nine rows for the tiles: one row of them
    bord::app::App app{registry, backend, test_options()};
    app.push(bord::app::make_dashboard_scene());
    REQUIRE(app.start() == takt::Status::kOk);
    wait_for_samples(app);
    dump(app);
    CHECK(screen_contains(app, "Memory"));
    CHECK(!screen_contains(app, "Disk"));
    CHECK(row_text(app, 9U).find("▼ 4 more, 2 bad") != std::string::npos);
    CHECK(style_of(app, U'▼') == app.theme().bad);
    CHECK(!screen_contains(app, "▲"));
    press(app, backend, "j");
    dump(app);
    CHECK(screen_contains(app, "Disk"));
    CHECK(row_text(app, 1U).find("▲ 2 more, 1 warn") != std::string::npos);  // on the tile's border
    CHECK(row_text(app, 1U).find("Jobs") != std::string::npos);              // whose title stays
    CHECK(style_of(app, U'▲') == app.theme().warn);
    CHECK(screen_contains(app, "▼ 2 more, 1 bad"));
    press(app, backend, "j");
    CHECK(screen_contains(app, "▲ 4 more, 1 bad"));
    CHECK(!screen_contains(app, "▼"));
    app.stop();
}

TEST_CASE(dashboard_says_nothing_when_all_tiles_are_in_sight) {
    bord::host::Registry registry{"Host", ""};
    fill_registry(registry);
    bord::term::MemoryBackend backend{bord::term::Size{100U, 30U}};
    bord::app::App app{registry, backend, test_options()};
    app.push(bord::app::make_dashboard_scene());
    REQUIRE(app.start() == takt::Status::kOk);
    wait_for_samples(app);
    CHECK(!screen_contains(app, "▲"));
    CHECK(!screen_contains(app, "▼"));
    app.stop();
}

TEST_CASE(dashboard_without_metrics_says_so) {
    const bord::host::Registry registry{"Host", ""};
    bord::term::MemoryBackend backend{bord::term::Size{80U, 20U}};
    bord::app::App app{registry, backend, test_options()};
    app.push(bord::app::make_dashboard_scene());
    REQUIRE(app.start() == takt::Status::kOk);
    REQUIRE(app.step(kFrame) == takt::Status::kOk);
    CHECK(screen_contains(app, "This program has no metrics."));
    app.stop();
}

TEST_CASE(log_scene_shows_lines_and_filters) {
    const bord::host::Registry registry{"Host", ""};
    bord::term::MemoryBackend backend{bord::term::Size{80U, 20U}};
    bord::app::App app{registry, backend, test_options()};
    app.log("alpha one");
    app.log("Beta two");
    app.log("gamma three");
    app.push(bord::app::make_log_scene());
    REQUIRE(app.start() == takt::Status::kOk);
    REQUIRE(app.step(kFrame) == takt::Status::kOk);
    CHECK(screen_contains(app, "alpha one"));
    CHECK(screen_contains(app, "Beta two"));

    press(app, backend, "f");
    press(app, backend, "BETA");
    CHECK(screen_contains(app, "Beta two"));
    CHECK(!screen_contains(app, "alpha one"));
    CHECK(!screen_contains(app, "gamma three"));
    press(app, backend, "\r");  // keeps the filter, leaves the input
    CHECK(!screen_contains(app, "gamma three"));

    press(app, backend, "f");
    press_escape(app, backend);  // clears the filter
    CHECK(screen_contains(app, "gamma three"));
    CHECK(app.depth() == 1U);
    CHECK(!app.quitting());
    app.stop();
}

TEST_CASE(log_scene_follows_new_lines) {
    const bord::host::Registry registry{"Host", ""};
    bord::term::MemoryBackend backend{bord::term::Size{80U, 8U}};
    bord::app::App app{registry, backend, test_options()};
    app.push(bord::app::make_log_scene());
    REQUIRE(app.start() == takt::Status::kOk);
    for (int i{0}; i < 20; ++i) {
        app.log("line " + std::to_string(i));
    }
    REQUIRE(app.step(kFrame) == takt::Status::kOk);
    CHECK(screen_contains(app, "line 19"));
    CHECK(!screen_contains(app, "line 0"));
    app.stop();
}

TEST_CASE(settings_scene_changes_values) {
    const bord::host::Registry registry{"Host", ""};
    bord::term::MemoryBackend backend{bord::term::Size{80U, 20U}};
    bord::app::App app{registry, backend, test_options()};
    app.push(bord::app::make_settings_scene());
    REQUIRE(app.start() == takt::Status::kOk);
    REQUIRE(app.step(kFrame) == takt::Status::kOk);
    CHECK(screen_contains(app, "‹ classic ›"));
    CHECK(screen_contains(app, "‹ full ›"));
    CHECK(screen_contains(app, "The colours of every screen"));

    press(app, backend, "\r");  // theme: the next one
    CHECK(app.theme().name != "classic");
    CHECK(app.settings().theme == app.theme().name);
    CHECK(screen_contains(app, "‹ " + std::string{app.theme().name} + " ›"));
    press(app, backend, "\x1b[D");  // Left: back
    CHECK(app.theme().name == "classic");

    press(app, backend, "\x1b[B");  // Down: animations
    press(app, backend, " ");
    CHECK(app.settings().animations == bord::app::Animations::kReduced);
    press(app, backend, "\x1b[C");
    CHECK(app.settings().animations == bord::app::Animations::kOff);
    press(app, backend, "\x1b[C");
    CHECK(app.settings().animations == bord::app::Animations::kFull);

    press(app, backend, "\x1b[B");  // badges
    press(app, backend, "\r");
    CHECK(!app.settings().badges);
    press(app, backend, "\x1b[B");  // title screen
    press(app, backend, "\r");
    CHECK(!app.settings().show_title);
    press(app, backend, "\x1b[B");  // hidden files
    press(app, backend, "\r");
    CHECK(app.settings().show_hidden);
    press(app, backend, "\x1b[B");  // mouse
    CHECK(screen_contains(app, "Takes effect next start."));
    press(app, backend, "\r");
    CHECK(!app.settings().mouse);
    CHECK(screen_contains(app, "Mouse"));
    app.stop();
}

TEST_CASE(settings_scene_toasts_on_exit) {
    const bord::host::Registry registry{"Host", ""};
    bord::term::MemoryBackend backend{bord::term::Size{80U, 20U}};
    bord::app::App app{registry, backend, test_options()};  // persist = false: save() is kOk without writing
    app.push(bord::app::make_settings_scene());
    REQUIRE(app.start() == takt::Status::kOk);
    REQUIRE(app.step(kFrame) == takt::Status::kOk);
    app.pop();
    app.push(bord::app::make_log_scene());
    REQUIRE(app.step(kFrame) == takt::Status::kOk);
    CHECK(screen_contains(app, "Settings saved"));
    app.stop();
}
