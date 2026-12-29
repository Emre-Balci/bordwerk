#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

#include "bord/app/app.hpp"
#include "bord/app/scenes.hpp"
#include "bord/host/command.hpp"
#include "bord/host/registry.hpp"
#include "bord/term/cell_buffer.hpp"
#include "bord/term/memory_backend.hpp"
#include "bord/term/utf8.hpp"
#include "takt/core/status.hpp"
#include "takt/time/clock.hpp"
#include "test_framework.hpp"

// Tests of the title, hub and group scenes (driven headless; see tests/app/test_app.cpp).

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

void add_command(bord::host::Registry& registry, const char* name, const char* title, const char* group) {
    bord::host::CommandSpec spec{};
    spec.name = name;
    spec.title = title;
    spec.summary = std::string{"Does "} + name;
    spec.group = group;
    spec.run = [](const bord::host::Invocation&, bord::host::Output&) noexcept { return takt::Status::kOk; };
    REQUIRE(registry.add_command(std::move(spec)) == takt::Status::kOk);
}

[[nodiscard]] bord::host::Registry make_registry(const bool with_milestones) {
    bord::host::Registry registry{"Probe", "a tagline here"};
    add_command(registry, "scan", "Scan disks", "Disk");
    add_command(registry, "clean", "Clean disks", "Disk");
    add_command(registry, "ping", "Ping host", "Net");
    add_command(registry, "solo", "Solo task", "");
    if (with_milestones) {
        bord::host::MilestoneSpec first{};
        first.name = "first";
        first.title = "First";
        first.target = "scan";
        CHECK(registry.add_milestone(std::move(first)) == takt::Status::kOk);
        bord::host::MilestoneSpec second{};
        second.name = "second";
        second.title = "Second";
        second.target = "clean";
        CHECK(registry.add_milestone(std::move(second)) == takt::Status::kOk);
    }
    return registry;
}

void frames(bord::app::App& app, const int count) noexcept {
    for (int i{0}; i < count; ++i) {
        REQUIRE(app.step(kFrame) == takt::Status::kOk);
    }
}

void press(bord::app::App& app, bord::term::MemoryBackend& backend, const std::string_view bytes) noexcept {
    backend.push_input(bytes);
    frames(app, 3);
}

constexpr std::string_view kEnter{"\r"};
constexpr std::string_view kRight{"\x1b[C"};

}  // namespace

TEST_CASE(title_shows_banner_then_hub_on_a_key) {
    const bord::host::Registry registry{make_registry(false)};
    bord::term::MemoryBackend backend{bord::term::Size{100U, 24U}};
    bord::app::App app{registry, backend, test_options()};
    app.push(bord::app::make_title_scene());
    REQUIRE(app.start() == takt::Status::kOk);
    frames(app, 5);
    dump(app);
    CHECK(app.top()->title() == "Title");
    CHECK(screen_contains(app, "\xE2\x96\x88"));  // block ink
    CHECK(screen_contains(app, "a tagline here"));
    CHECK(screen_contains(app, "Press any key"));
    press(app, backend, "z");
    CHECK(app.top()->title() == "Hub");
    CHECK(app.depth() == 1U);
    app.stop();
}

TEST_CASE(title_static_when_animations_are_off) {
    const bord::host::Registry registry{make_registry(false)};
    bord::term::MemoryBackend backend{bord::term::Size{100U, 24U}};
    bord::app::App app{registry, backend, test_options()};
    app.settings().animations = bord::app::Animations::kOff;
    app.push(bord::app::make_title_scene());
    REQUIRE(app.start() == takt::Status::kOk);
    REQUIRE(app.step(kFrame) == takt::Status::kOk);
    CHECK(screen_contains(app, "Press any key"));
    CHECK(screen_contains(app, "\xE2\x96\x88"));
    frames(app, 40);  // 1.3 s: it would have blinked
    CHECK(screen_contains(app, "Press any key"));
    app.stop();
}

TEST_CASE(title_falls_back_to_compact_and_text_on_narrow_screens) {
    const bord::host::Registry registry{"Probe Host Long", "tag"};
    bord::term::MemoryBackend backend{bord::term::Size{30U, 14U}};
    bord::app::App app{registry, backend, test_options()};
    app.push(bord::app::make_title_scene());
    REQUIRE(app.start() == takt::Status::kOk);
    frames(app, 2);
    dump(app);
    CHECK(screen_contains(app, "Press any key"));
    CHECK(screen_contains(app, "tag"));
    app.stop();
}

// The banner's font has ASCII only. A name with other letters is written as text, not with question marks.
TEST_CASE(title_writes_names_outside_ascii_as_text) {
    const bord::host::Registry registry{"Görev Yöneticisi", "tag"};
    bord::term::MemoryBackend backend{bord::term::Size{120U, 24U}};
    bord::app::App app{registry, backend, test_options()};
    app.push(bord::app::make_title_scene());
    REQUIRE(app.start() == takt::Status::kOk);
    frames(app, 2);
    CHECK(screen_contains(app, "Görev Yöneticisi"));
    CHECK(!screen_contains(app, "\xE2\x96\x88"));  // no block ink
    app.stop();
}

TEST_CASE(hub_shows_cards_and_opens_groups) {
    const bord::host::Registry registry{make_registry(false)};
    bord::term::MemoryBackend backend{bord::term::Size{80U, 24U}};
    bord::app::App app{registry, backend, test_options()};
    app.push(bord::app::make_hub_scene());
    REQUIRE(app.start() == takt::Status::kOk);
    frames(app, 12);
    dump(app);
    for (const char* const name : {"Disk", "Net", "Solo task", "Files", "Dashboard", "Log"}) {
        CHECK(screen_contains(app, name));
    }
    CHECK(screen_contains(app, "2 commands"));
    CHECK(!screen_contains(app, "badges"));
    press(app, backend, kEnter);
    CHECK(app.depth() == 2U);
    CHECK(app.top()->title() == "Disk");
    frames(app, 12);
    dump(app);
    CHECK(screen_contains(app, "Scan disks"));
    CHECK(screen_contains(app, "Clean disks"));
    press(app, backend, "\x1b[B");
    press(app, backend, kEnter);
    CHECK(app.depth() == 3U);
    CHECK(app.top()->title().find("Clean disks") != std::string_view::npos);
    app.stop();
}

TEST_CASE(hub_arrows_and_number_jump_open_the_right_card) {
    const bord::host::Registry registry{make_registry(false)};
    bord::term::MemoryBackend backend{bord::term::Size{80U, 24U}};
    bord::app::App app{registry, backend, test_options()};
    app.push(bord::app::make_hub_scene());
    REQUIRE(app.start() == takt::Status::kOk);
    frames(app, 3);
    press(app, backend, kRight);
    press(app, backend, kEnter);  // Net: a single command, so the runner opens
    CHECK(app.depth() == 2U);
    CHECK(app.top()->title().find("Ping host") != std::string_view::npos);
    app.pop();
    frames(app, 3);
    press(app, backend, "5");  // the fifth card is Dashboard (Disk, Net, Solo task, Files, Dashboard)
    press(app, backend, kEnter);
    CHECK(app.depth() == 2U);
    CHECK(app.top()->title().find("Dashboard") != std::string_view::npos);
    app.stop();
}

TEST_CASE(hub_badges_row_follows_the_setting) {
    const bord::host::Registry registry{make_registry(true)};
    bord::term::MemoryBackend backend{bord::term::Size{80U, 24U}};
    bord::app::App app{registry, backend, test_options()};
    app.state().unlocked.emplace_back("first");
    app.settings().badges = true;
    app.push(bord::app::make_hub_scene());
    REQUIRE(app.start() == takt::Status::kOk);
    frames(app, 3);
    dump(app);
    CHECK(screen_contains(app, "1/2 badges"));
    app.settings().badges = false;
    frames(app, 2);
    CHECK(!screen_contains(app, "badges"));
    app.stop();
}

TEST_CASE(hub_renders_at_once_without_animations) {
    const bord::host::Registry registry{make_registry(false)};
    bord::term::MemoryBackend backend{bord::term::Size{80U, 24U}};
    bord::app::App app{registry, backend, test_options()};
    app.settings().animations = bord::app::Animations::kOff;
    app.push(bord::app::make_hub_scene());
    REQUIRE(app.start() == takt::Status::kOk);
    REQUIRE(app.step(kFrame) == takt::Status::kOk);
    CHECK(screen_contains(app, "Dashboard"));
    app.stop();
}

TEST_CASE(hub_scrolls_on_a_small_screen) {
    const bord::host::Registry registry{make_registry(false)};
    bord::term::MemoryBackend backend{bord::term::Size{30U, 16U}};
    bord::app::App app{registry, backend, test_options()};
    app.push(bord::app::make_hub_scene());
    REQUIRE(app.start() == takt::Status::kOk);
    frames(app, 3);
    press(app, backend, "9");  // no ninth card: nothing moves
    press(app, backend, "7");
    frames(app, 3);
    dump(app);
    CHECK(screen_contains(app, "Settings"));
    app.stop();
}

TEST_CASE(hub_files_card_says_when_the_file_manager_is_read_only) {
    const bord::host::Registry registry{make_registry(false)};
    for (const bool read_only : {false, true}) {
        bord::term::MemoryBackend backend{bord::term::Size{120U, 30U}};
        bord::app::AppOptions options{test_options()};
        options.files_read_only = read_only;
        bord::app::App app{registry, backend, options};
        app.push(bord::app::make_hub_scene());
        REQUIRE(app.start() == takt::Status::kOk);
        frames(app, 12);
        dump(app);
        CHECK(screen_contains(app, "Browse (read-only)") == read_only);
        CHECK(screen_contains(app, "Browse and manage") == !read_only);
        app.stop();
    }
}
