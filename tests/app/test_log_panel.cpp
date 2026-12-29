#include <unistd.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "../../src/app/log_panel.hpp"
#include "takt/core/status.hpp"
#include "takt/time/clock.hpp"
#include "bord/app/app.hpp"
#include "bord/app/scene.hpp"
#include "bord/app/scenes.hpp"
#include "bord/term/cell.hpp"
#include "bord/host/registry.hpp"
#include "bord/log/level.hpp"
#include "bord/log/logger.hpp"
#include "bord/log/source.hpp"
#include "bord/term/cell_buffer.hpp"
#include "bord/term/event.hpp"
#include "bord/term/memory_backend.hpp"
#include "bord/term/utf8.hpp"
#include "bord/ui/canvas.hpp"
#include "test_framework.hpp"

// Tests of the log panel (src/app/log_panel.hpp) through the App (bord/app/app.hpp): layout, focus, search, filter,
// filter-out words, levels, export, and the log's sources.

namespace {

using namespace std::chrono_literals;

constexpr takt::Duration kFrame{33ms};

[[nodiscard]] bord::app::AppOptions panel_options() noexcept {
    bord::app::AppOptions options{};
    options.persist = false;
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

/// The first row containing @p needle, or the screen's height.
[[nodiscard]] std::uint16_t row_of(const bord::app::App& app, const std::string_view needle) noexcept {
    const std::uint16_t rows{app.screen().back().rows()};
    for (std::uint16_t y{0U}; y < rows; ++y) {
        if (row_text(app, y).find(needle) != std::string::npos) {
            return y;
        }
    }
    return rows;
}

void dump(const bord::app::App& app) noexcept {
    const char* const flag{std::getenv("BORD_TEST_DUMP")};  // NOLINT(concurrency-mt-unsafe): read before threads use it
    if ((flag == nullptr) || (flag[0] != '1')) {
        return;
    }
    for (std::uint16_t y{0U}; y < app.screen().back().rows(); ++y) {
        std::printf("|%s\n", row_text(app, y).c_str());
    }
}

void press(bord::app::App& app, bord::term::MemoryBackend& backend, const std::string_view bytes) noexcept {
    backend.push_input(bytes);
    for (int i{0}; i < 3; ++i) {
        REQUIRE(app.step(kFrame) == takt::Status::kOk);
    }
}

void press_escape(bord::app::App& app, bord::term::MemoryBackend& backend) noexcept {
    backend.push_input("\x1b");
    REQUIRE(app.step(1ms) == takt::Status::kOk);
    REQUIRE(app.step(kFrame) == takt::Status::kOk);
}

constexpr std::string_view kCtrlG{"\x07"};
constexpr std::string_view kCtrlT{"\x14"};
constexpr std::string_view kCtrlU{"\x15"};

/// A scene that writes its name and counts the keys that reach it.
class CountingScene final : public bord::app::Scene {
public:
    explicit CountingScene(int* keys) noexcept : keys_{keys} {}
    [[nodiscard]] std::string_view title() const noexcept override { return "Probe"; }
    bool on_event(bord::app::App& /*app*/, const bord::term::Event& event) noexcept override {
        if ((event.type == bord::term::EventType::kKey) && (event.key == bord::term::Key::kChar) &&
            (event.ch == U'z')) {
            ++*keys_;
            return true;
        }
        return false;
    }
    void draw(bord::app::App& app, bord::ui::Canvas& canvas) noexcept override {
        static_cast<void>(canvas.text(0U, 0U, "probe scene", app.theme().text));
        static_cast<void>(canvas.text(0U, static_cast<std::uint16_t>(canvas.height() - 1U), "scene bottom",
                                      app.theme().text));
    }

private:
    int* keys_;
};

/// An App on an 80x24 MemoryBackend with a CountingScene, started.
struct Rig final {
    explicit Rig(bord::app::AppOptions options = panel_options(), const bord::term::Size size = {80U, 24U}) noexcept
        : backend{size}, app{registry, backend, std::move(options)} {
        app.push(std::make_unique<CountingScene>(&keys));
        REQUIRE(app.start() == takt::Status::kOk);
        REQUIRE(app.step(kFrame) == takt::Status::kOk);
    }
    ~Rig() { app.stop(); }
    Rig(const Rig&) = delete;
    Rig& operator=(const Rig&) = delete;
    Rig(Rig&&) = delete;
    Rig& operator=(Rig&&) = delete;

    void press(const std::string_view bytes) noexcept { ::press(app, backend, bytes); }
    void escape() noexcept { press_escape(app, backend); }
    void frames(const int count) noexcept {
        for (int i{0}; i < count; ++i) {
            REQUIRE(app.step(kFrame) == takt::Status::kOk);
        }
    }
    [[nodiscard]] const bord::app::LogPanel& panel() noexcept { return app.log_panel(); }

    const bord::host::Registry registry{"Host", ""};
    bord::term::MemoryBackend backend;
    bord::app::App app;
    int keys{0};
};

/// A temporary directory removed with its files at the end of the test.
struct TempDir final {
    TempDir() noexcept {
        std::string pattern{"/tmp/bordwerk-log-panel-XXXXXX"};
        if (mkdtemp(pattern.data()) != nullptr) {
            path = pattern;
        }
    }
    ~TempDir() {
        for (const std::string& file : files) {
            static_cast<void>(std::remove(file.c_str()));
        }
        if (!path.empty()) {
            static_cast<void>(rmdir(path.c_str()));
        }
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
    TempDir(TempDir&&) = delete;
    TempDir& operator=(TempDir&&) = delete;

    [[nodiscard]] std::string file(const std::string& name) {
        files.push_back(path + "/" + name);
        return files.back();
    }

    std::string path{};
    std::vector<std::string> files{};
};

[[nodiscard]] std::string read_all(const std::string& path) {
    const std::ifstream in{path, std::ios::binary};
    std::ostringstream text{};
    text << in.rdbuf();
    return text.str();
}

/// Steps until the panel's export is written (bounded).
void wait_export(Rig& rig) noexcept {
    for (int i{0}; (i < 400) && rig.panel().exporting(); ++i) {
        rig.frames(1);
        std::this_thread::sleep_for(5ms);
    }
    rig.frames(1);
    CHECK(!rig.panel().exporting());
}

}  // namespace

TEST_CASE(log_panel_takes_the_lower_half) {
    Rig rig{};
    rig.app.log("hello panel");
    rig.frames(1);
    dump(rig.app);
    // 24 rows: the bars take 2, the scene the upper 11 (rows 1-11) and the panel the lower 11 (rows 12-22).
    CHECK(rig.app.log_panel_shown());
    CHECK(row_of(rig.app, "probe scene") == 1U);
    CHECK(row_of(rig.app, "scene bottom") == 11U);
    CHECK(row_text(rig.app, 12U).find("Log") != std::string::npos);
    CHECK(row_of(rig.app, "hello panel") == 13U);
    CHECK(screen_contains(rig.app, "INFO"));
    CHECK(screen_contains(rig.app, "^G Log"));
}

TEST_CASE(log_panel_is_hidden_on_a_small_screen_and_by_the_host) {
    const Rig small{panel_options(), bord::term::Size{80U, 12U}};
    CHECK(!small.app.log_panel_shown());
    CHECK(row_of(small.app, "scene bottom") == 10U);

    bord::app::AppOptions options{panel_options()};
    options.log_panel = false;
    Rig off{options};
    CHECK(!off.app.log_panel_shown());
    off.press(kCtrlT);
    CHECK(!off.app.log_panel_shown());
    off.press(kCtrlG);
    CHECK(!off.app.log_panel_focused());
}

TEST_CASE(log_panel_ctrl_t_and_f12_show_and_hide_it) {
    Rig rig{};
    rig.press(kCtrlT);
    CHECK(!rig.app.settings().log_panel);
    CHECK(!rig.app.log_panel_shown());
    CHECK(row_of(rig.app, "scene bottom") == 22U);
    rig.press("\x1b[24~");  // F12
    CHECK(rig.app.settings().log_panel);
    CHECK(rig.app.log_panel_shown());
    CHECK(rig.keys == 0);
}

TEST_CASE(log_panel_focus_keeps_keys_from_the_scene) {
    Rig rig{};
    rig.press("z");
    CHECK(rig.keys == 1);
    rig.press(kCtrlG);
    CHECK(rig.app.log_panel_focused());
    CHECK(screen_contains(rig.app, "/ n N Search"));
    rig.press("z");
    CHECK(rig.keys == 1);  // the panel has the keyboard
    rig.escape();          // back to the scene, which stays
    CHECK(!rig.app.log_panel_focused());
    CHECK(rig.app.depth() == 1U);
    CHECK(!rig.app.quitting());
    rig.press("\x1b[20~");  // F9 focuses again
    CHECK(rig.app.log_panel_focused());
    rig.press("q");  // 'q' also gives the keyboard back instead of quitting
    CHECK(!rig.app.log_panel_focused());
    CHECK(!rig.app.quitting());
    rig.press(kCtrlG);
    rig.press(kCtrlT);  // hiding the panel gives the keyboard back
    CHECK(!rig.app.log_panel_focused());
}

TEST_CASE(log_panel_filter_shows_only_matching_lines) {
    Rig rig{};
    rig.app.log("alpha one");
    rig.app.log("Beta two");
    rig.app.log("gamma three");
    rig.press(kCtrlG);
    rig.press("f");
    CHECK(screen_contains(rig.app, "Filter:"));
    rig.press("beta");
    CHECK(screen_contains(rig.app, "Beta two"));
    CHECK(!screen_contains(rig.app, "alpha one"));
    CHECK(rig.panel().shown_count() == 1U);
    rig.press("\r");
    CHECK(!rig.panel().prompting());
    CHECK(screen_contains(rig.app, "1/3 lines"));
    CHECK(screen_contains(rig.app, "+beta"));
    rig.press("c");  // match case: "beta" no longer matches "Beta"
    CHECK(rig.panel().shown_count() == 0U);
    CHECK(screen_contains(rig.app, "No lines match."));
    rig.press("c");
    rig.press("f");
    rig.escape();  // Escape in the prompt clears the filter
    CHECK(rig.panel().filter().text.empty());
    CHECK(screen_contains(rig.app, "gamma three"));
    CHECK(rig.app.log_panel_focused());
}

TEST_CASE(log_panel_search_marks_counts_and_moves) {
    Rig rig{};
    rig.app.log("disk one");
    rig.app.log("other");
    rig.app.log("disk two");
    rig.press(kCtrlG);
    rig.press("/");
    rig.press("disk");
    CHECK(rig.panel().match_count() == 2U);
    CHECK(rig.panel().shown_count() == 3U);  // the search hides nothing
    rig.press("\r");
    dump(rig.app);
    CHECK(screen_contains(rig.app, "/disk 2/2"));  // the newest match is current
    rig.press("n");                                // wraps to the oldest
    CHECK(screen_contains(rig.app, "/disk 1/2"));
    rig.press("N");
    CHECK(screen_contains(rig.app, "/disk 2/2"));
    rig.press("/");
    rig.press(std::string{kCtrlU} + "nothing");
    CHECK(screen_contains(rig.app, "no match"));
    rig.escape();
    CHECK(rig.panel().search().empty());
}

TEST_CASE(log_panel_filter_out_words_hide_lines) {
    Rig rig{};
    rig.app.log("keep this");
    rig.app.log("noise here");
    rig.app.log("more noise");
    rig.press(kCtrlG);
    rig.press("x");
    rig.press("noise\r");
    CHECK(rig.panel().filter().out.size() == 1U);
    CHECK(rig.panel().shown_count() == 1U);
    CHECK(!screen_contains(rig.app, "noise here"));
    CHECK(screen_contains(rig.app, "\xE2\x88\x92noise"));  // "−noise" in the header
    rig.press("X");
    CHECK(rig.panel().filter().out.empty());
    CHECK(screen_contains(rig.app, "noise here"));
}

TEST_CASE(log_panel_levels_toggle_with_digits) {
    Rig rig{};
    rig.app.log(bord::log::Level::kDebug, "a debug line");
    rig.app.log(bord::log::Level::kError, "an error line");
    rig.app.log("warning: guessed level");  // App::log guesses WARN
    rig.frames(1);
    CHECK(rig.app.log_store().line(2U).level == bord::log::Level::kWarn);
    rig.press(kCtrlG);
    // The panel starts with INFO and above: the DEBUG line is kept, not shown.
    CHECK(rig.panel().filter().levels == bord::log::kPanelDefaultLevels);
    CHECK(!screen_contains(rig.app, "a debug line"));
    CHECK(screen_contains(rig.app, "an error line"));
    CHECK(rig.panel().shown_count() == 2U);
    rig.press("2");  // DEBUG on
    CHECK(screen_contains(rig.app, "a debug line"));
    rig.press("2");  // DEBUG off again
    CHECK(!screen_contains(rig.app, "a debug line"));
    rig.press("5");  // ERROR off
    CHECK(!screen_contains(rig.app, "an error line"));
    CHECK(rig.panel().shown_count() == 1U);
    rig.press("0");  // all on
    CHECK(rig.panel().shown_count() == 3U);
}

TEST_CASE(log_panel_exports_and_asks_before_overwriting) {
    TempDir dir{};
    REQUIRE(!dir.path.empty());
    const std::string path{dir.file("out.txt")};
    Rig rig{};
    rig.app.log("first line");
    rig.app.log("second line");
    rig.press(kCtrlG);
    rig.press("e");
    CHECK(screen_contains(rig.app, "Export 2 lines as text to:"));
    CHECK(screen_contains(rig.app, "bordwerk-log-"));
    rig.press(std::string{kCtrlU} + path + "\r");
    wait_export(rig);
    dump(rig.app);
    CHECK(screen_contains(rig.app, "Exported 2 lines"));
    const std::string written{read_all(path)};
    CHECK(written.find("INFO  first line\n") != std::string::npos);
    CHECK(written.find("INFO  second line\n") != std::string::npos);

    // The same file again: asked, refused, file untouched; then asked and overwritten.
    rig.press("f");
    rig.press("second\r");
    rig.press("e");
    rig.press(std::string{kCtrlU} + path + "\r");
    wait_export(rig);
    CHECK(screen_contains(rig.app, "Overwrite"));
    CHECK(screen_contains(rig.app, "y/n"));
    rig.press("z");  // waits for y or n
    CHECK(rig.panel().prompting());
    rig.press("\r");  // Enter is not an answer
    CHECK(rig.panel().prompting());
    CHECK(read_all(path) == written);
    rig.press("n");
    CHECK(!rig.panel().prompting());
    CHECK(read_all(path) == written);
    rig.press("e");
    rig.press(std::string{kCtrlU} + path + "\r");
    wait_export(rig);
    rig.escape();  // Escape is "no" too
    CHECK(!rig.panel().prompting());
    CHECK(read_all(path) == written);
    rig.press("e");
    rig.press(std::string{kCtrlU} + path + "\r");
    wait_export(rig);
    rig.press("y");
    wait_export(rig);
    CHECK(screen_contains(rig.app, "Exported 1 line to"));
    const std::string rewritten{read_all(path)};
    CHECK(rewritten.find("second line") != std::string::npos);
    CHECK(rewritten.find("first line") == std::string::npos);
}

TEST_CASE(log_panel_exports_csv_after_tab) {
    TempDir dir{};
    REQUIRE(!dir.path.empty());
    const std::string path{dir.file("out.csv")};
    Rig rig{};
    rig.app.log("=1+1 \"quoted\"");
    rig.press(kCtrlG);
    rig.press("e");
    rig.press("\t");
    CHECK(screen_contains(rig.app, "as CSV to:"));
    CHECK(screen_contains(rig.app, ".csv"));
    rig.press(std::string{kCtrlU} + path + "\r");
    wait_export(rig);
    const std::string written{read_all(path)};
    CHECK(written.rfind("\xEF\xBB\xBFtime,level,message\r\n", 0U) == 0U);
    CHECK(written.find(",INFO,\"'=1+1 \"\"quoted\"\"\"\r\n") != std::string::npos);
}

TEST_CASE(log_panel_shows_post_log_and_host_sources) {
    static bord::log::Logger<16U> host_log{};
    bord::app::AppOptions options{panel_options()};
    options.log_sources.push_back(bord::log::log_source(host_log));
    Rig rig{options};
    host_log.warn("host says {}", 42);
    std::thread worker{[&rig]() { rig.app.post_log(bord::log::Level::kError, "from a worker"); }};
    worker.join();
    rig.frames(1);
    dump(rig.app);
    CHECK(screen_contains(rig.app, "host says 42"));
    CHECK(screen_contains(rig.app, "from a worker"));
    bool warn{false};
    bool error{false};
    const bord::log::LogStore& store{rig.app.log_store()};
    for (std::size_t i{0U}; i < store.size(); ++i) {
        warn = warn || ((store.line(i).text == "host says 42") && (store.line(i).level == bord::log::Level::kWarn));
        error = error || ((store.line(i).text == "from a worker") && (store.line(i).level == bord::log::Level::kError));
    }
    CHECK(warn);
    CHECK(error);
}

TEST_CASE(log_panel_toasts_are_logged_with_their_level) {
    Rig rig{};
    rig.app.toast("it broke", bord::app::ToastKind::kBad);
    rig.frames(1);
    const bord::log::LogStore& store{rig.app.log_store()};
    REQUIRE(store.size() == 1U);
    CHECK(store.line(0U).level == bord::log::Level::kError);
    CHECK(store.line(0U).text == "it broke");
}

TEST_CASE(log_panel_is_the_log_scene_full_size) {
    Rig rig{};
    rig.app.log("shared line");
    rig.press(kCtrlG);
    rig.press("f");
    rig.press("shared\r");
    rig.app.push(bord::app::make_log_scene());
    rig.frames(1);
    CHECK(!rig.app.log_panel_shown());  // the Log scene shows the log instead
    CHECK(screen_contains(rig.app, "+shared"));  // the same filter
    CHECK(screen_contains(rig.app, "shared line"));
    rig.escape();  // Escape leaves the Log scene
    CHECK(rig.app.depth() == 1U);
    CHECK(rig.app.log_panel_shown());
}

TEST_CASE(log_panel_mouse_focuses_and_scrolls) {
    Rig rig{};
    for (int i{0}; i < 40; ++i) {
        rig.app.log("line " + std::to_string(i));
    }
    rig.frames(1);
    CHECK(screen_contains(rig.app, "line 39"));
    rig.press("\x1b[<0;10;18M");  // press at row 18 (1-based): in the panel
    CHECK(rig.app.log_panel_focused());
    rig.press("\x1b[<64;10;18M");  // wheel up
    CHECK(!rig.panel().view().follow);
    CHECK(!screen_contains(rig.app, "line 39"));
    rig.press("\x1b[<0;10;3M");  // a press in the scene gives it the keyboard
    CHECK(!rig.app.log_panel_focused());
}

TEST_CASE(log_panel_help_shows_its_keys_while_focused) {
    Rig rig{};
    rig.press(kCtrlG);
    rig.press("?");
    dump(rig.app);
    CHECK(screen_contains(rig.app, "Search"));
    CHECK(screen_contains(rig.app, "Log panel: focus"));
}

TEST_CASE(log_panel_marks_matches_and_the_current_one) {
    Rig rig{};
    rig.app.log("first disk");
    rig.app.log("second disk");
    rig.press(kCtrlG);
    rig.press("/");
    rig.press("disk\r");
    const std::uint16_t older{row_of(rig.app, "first disk")};
    const std::uint16_t newer{row_of(rig.app, "second disk")};
    REQUIRE(older < 24U);
    REQUIRE(newer < 24U);
    const std::size_t older_x{row_text(rig.app, older).find("disk")};
    const std::size_t newer_x{row_text(rig.app, newer).find("disk")};
    const bord::term::CellBuffer& buffer{rig.app.screen().back()};
    const auto attrs{[&buffer](const std::size_t x, const std::uint16_t y) {
        const bord::term::Cell* const cell{buffer.cell(static_cast<std::uint16_t>(x), y)};
        return (cell != nullptr) ? cell->style.attrs : std::uint8_t{0U};
    }};
    // Every occurrence is reversed; the current match (the newest) is bold too; the text before is not marked.
    CHECK((attrs(older_x, older) & bord::term::attr::kReverse) != 0U);
    CHECK((attrs(older_x + 3U, older) & bord::term::attr::kReverse) != 0U);
    CHECK((attrs(older_x - 2U, older) & bord::term::attr::kReverse) == 0U);
    CHECK((attrs(newer_x, newer) & bord::term::attr::kBold) != 0U);
    CHECK((attrs(older_x, older) & bord::term::attr::kBold) == 0U);
    // The current match's row is drawn in the selection style.
    const bord::term::Cell* const start{buffer.cell(0U, newer)};
    REQUIRE(start != nullptr);
    CHECK(start->style.bg == rig.app.theme().selection.bg);
}

TEST_CASE(log_panel_search_brings_an_old_match_into_view_and_arrows_move) {
    Rig rig{};
    rig.app.log("needle at the start");
    for (int i{0}; i < 40; ++i) {
        rig.app.log("filler " + std::to_string(i));
    }
    rig.app.log("needle at the end");
    rig.press(kCtrlG);
    rig.press("/");
    rig.press("needle");
    CHECK(screen_contains(rig.app, "needle at the end"));
    rig.press("\x1b[A");  // Up in the search prompt: the older match, scrolled into view
    CHECK(screen_contains(rig.app, "needle at the start"));
    CHECK(screen_contains(rig.app, "/needle 1/2"));
    CHECK(!rig.panel().view().follow);
    rig.press("\x1b[B");  // Down: the newer one again
    CHECK(screen_contains(rig.app, "needle at the end"));
    CHECK(rig.panel().prompting());
}

// Once the user has scrolled, the text stands still: also when the log is full and its oldest lines leave.
TEST_CASE(log_panel_keeps_its_place_in_a_full_log) {
    bord::app::AppOptions options{panel_options()};
    options.log_history_lines = 100U;
    Rig rig{std::move(options)};
    for (int i{0}; i < 120; ++i) {
        rig.app.log("line " + std::to_string(i) + ".");
    }
    rig.press(kCtrlG);
    rig.press("\x1b[5~\x1b[5~");  // PageUp twice
    const std::uint16_t header{row_of(rig.app, " Log ")};
    REQUIRE(header < 22U);
    const auto top{static_cast<std::uint16_t>(header + 1U)};
    const std::string first{row_text(rig.app, top)};
    REQUIRE(first.find("line ") != std::string::npos);
    for (int i{120}; i < 150; ++i) {
        rig.app.log("line " + std::to_string(i) + ".");
        rig.frames(1);
    }
    dump(rig.app);
    CHECK(row_text(rig.app, top) == first);
    // What has left the log cannot be shown: the view is at the oldest line then.
    for (int i{150}; i < 250; ++i) {
        rig.app.log("line " + std::to_string(i) + ".");
    }
    rig.frames(1);
    CHECK(row_text(rig.app, top).find("line 150.") != std::string::npos);
    rig.press("\x1b[F");  // End follows again
    CHECK(rig.panel().view().follow);
    CHECK(screen_contains(rig.app, "line 249."));
}

TEST_CASE(log_panel_keeps_its_place_when_levels_and_filters_change) {
    Rig rig{};
    for (int i{0}; i < 100; ++i) {
        rig.app.log(bord::log::Level::kDebug, "detail " + std::to_string(i) + ".");
        rig.app.log(bord::log::Level::kInfo, "step " + std::to_string(i) + ".");
    }
    rig.press(kCtrlG);
    rig.press("\x1b[5~\x1b[5~\x1b[5~");
    const auto top{static_cast<std::uint16_t>(row_of(rig.app, " Log ") + 1U)};
    REQUIRE(top < 22U);
    const std::string first{row_text(rig.app, top)};
    REQUIRE(first.find("step ") != std::string::npos);
    rig.press("2");  // DEBUG on: twice as many lines
    CHECK(screen_contains(rig.app, "detail "));
    CHECK(row_text(rig.app, top) == first);
    rig.press("2");
    CHECK(row_text(rig.app, top) == first);
    // A filter that hides the line shows others; without the filter the line is at the top again.
    rig.press("f");
    rig.press("step 9");
    CHECK(row_text(rig.app, top) != first);
    rig.press("9");  // only "step 99."
    CHECK(screen_contains(rig.app, "step 99."));
    rig.escape();
    dump(rig.app);
    CHECK(row_text(rig.app, top) == first);
}

// Few lines pass the filter, so the view is at the end though the user does not follow it: the text stands still there
// too when more of them come.
TEST_CASE(log_panel_keeps_its_place_at_the_end_of_a_filter) {
    Rig rig{};
    for (int i{0}; i < 100; ++i) {
        rig.app.log(((i % 5) == 0 ? "fifth " : "other ") + std::to_string(i) + ".");
    }
    rig.press(kCtrlG);
    rig.press("\x1b[5~");
    rig.press("f");
    rig.press("fifth\r");
    const auto top{static_cast<std::uint16_t>(row_of(rig.app, " Log ") + 1U)};
    REQUIRE(top < 22U);
    const std::string first{row_text(rig.app, top)};
    CHECK(screen_contains(rig.app, "fifth 95."));
    rig.app.log("fifth 100.");
    rig.app.log("fifth 105.");
    rig.frames(1);
    dump(rig.app);
    CHECK(row_text(rig.app, top) == first);
    CHECK(screen_contains(rig.app, "↓ more"));
}

TEST_CASE(log_panel_moves_along_long_lines) {
    Rig rig{};
    rig.app.log("the start " + std::string(180U, '.') + " the end");
    rig.press(kCtrlG);
    CHECK(screen_contains(rig.app, "the start"));
    CHECK(!screen_contains(rig.app, "the end"));
    CHECK(screen_contains(rig.app, "←→ Move"));
    for (int i{0}; i < 20; ++i) {
        rig.press("\x1b[C");
    }
    dump(rig.app);
    CHECK(screen_contains(rig.app, "the end"));
    CHECK(!screen_contains(rig.app, "the start"));
    CHECK(screen_contains(rig.app, "INFO"));  // the time and the level stay where they are
    for (int i{0}; i < 20; ++i) {
        rig.press("\x1b[D");
    }
    CHECK(screen_contains(rig.app, "the start"));
}

TEST_CASE(log_panel_search_brings_a_match_at_the_end_of_a_long_line_into_sight) {
    Rig rig{};
    rig.app.log("needle " + std::string(100U, '-'));
    rig.app.log(std::string(200U, '.') + " needle " + std::string(40U, '-'));
    rig.press(kCtrlG);
    rig.press("/");
    rig.press("needle\r");  // the newest match: the one far along its line
    dump(rig.app);
    const std::uint16_t row{row_of(rig.app, ". needle -")};
    REQUIRE(row < 24U);
    const bord::term::CellBuffer& buffer{rig.app.screen().back()};
    std::string marked{};
    for (std::uint16_t x{0U}; x < buffer.columns(); ++x) {
        const bord::term::Cell* const cell{buffer.cell(x, row)};
        if ((cell != nullptr) && ((cell->style.attrs & bord::term::attr::kReverse) != 0U)) {
            bord::term::append_utf8(cell->ch, marked);
        }
    }
    CHECK(marked == "needle");
    CHECK(rig.panel().view().column > 0U);
    rig.press("n");  // the older one is in sight at the start of the lines
    CHECK(rig.panel().view().column == 0U);
    CHECK(screen_contains(rig.app, "needle ---"));
}

// The search moved the view sideways, not the user: without it, short lines can be read again.
TEST_CASE(log_panel_goes_back_to_the_start_of_the_lines_after_a_search) {
    for (const bool reset : {false, true}) {
        Rig rig{};
        rig.app.log(std::string(150U, '.') + " needle");
        rig.press(kCtrlG);
        rig.press("/");
        rig.press("needle");
        CHECK(rig.panel().view().column > 0U);
        if (reset) {
            rig.press("\r");
            rig.press("r");
        } else {
            rig.escape();
        }
        rig.app.log("error: short");
        rig.frames(1);
        CHECK(rig.panel().view().column == 0U);
        CHECK(screen_contains(rig.app, "error: short"));
    }
    // End follows new lines, which can be read then.
    Rig rig{};
    rig.app.log(std::string(150U, '.'));
    rig.press(kCtrlG);
    rig.press("\x1b[C");
    CHECK(rig.panel().view().column > 0U);
    rig.press("\x1b[F");
    CHECK(rig.panel().view().column == 0U);
}

// In a larger window more lines are in sight; in the old one the user's line is at the top again.
TEST_CASE(log_panel_keeps_its_place_when_the_window_changes) {
    Rig rig{};
    for (int i{0}; i < 100; ++i) {
        rig.app.log("line " + std::to_string(i) + ".");
    }
    rig.press(kCtrlG);
    rig.press("\x1b[A\x1b[A");
    const auto top{static_cast<std::uint16_t>(row_of(rig.app, " Log ") + 1U)};
    REQUIRE(top < 22U);
    const std::string first{row_text(rig.app, top)};
    rig.backend.set_size(bord::term::Size{80U, 50U});
    rig.frames(2);
    rig.backend.set_size(bord::term::Size{80U, 24U});
    rig.frames(2);
    CHECK(row_text(rig.app, top) == first);
}

// A question about a file names the file, also when its path is longer than the window.
TEST_CASE(log_panel_overwrite_question_shows_the_name_of_a_long_path) {
    TempDir dir{};
    REQUIRE(!dir.path.empty());
    static_cast<void>(dir.file("report.txt"));
    std::string path{dir.path};
    for (int i{0}; i < 40; ++i) {
        path += "/.";
    }
    path += "/report.txt";
    Rig rig{};
    rig.app.log("a line");
    rig.press(kCtrlG);
    for (int i{0}; i < 2; ++i) {
        rig.press("e");
        rig.press(std::string{kCtrlU} + path + "\r");
        wait_export(rig);
    }
    dump(rig.app);
    const std::uint16_t row{row_of(rig.app, "Overwrite ")};
    REQUIRE(row < 24U);
    CHECK(row_text(rig.app, row).find("/report.txt? y/n") != std::string::npos);
    rig.press("n");
}

TEST_CASE(log_panel_escape_cancels_the_word_and_export_prompts) {
    Rig rig{};
    rig.app.log("a line");
    rig.press(kCtrlG);
    rig.press("x");
    rig.press("line");
    rig.escape();
    CHECK(rig.panel().filter().out.empty());
    CHECK(!rig.panel().prompting());
    rig.press("e");
    rig.escape();
    CHECK(!rig.panel().prompting());
    CHECK(!rig.panel().exporting());
    CHECK(rig.app.log_panel_focused());
}

TEST_CASE(log_panel_keeps_at_most_64_filter_out_words) {
    Rig rig{};
    rig.press(kCtrlG);
    for (int i{0}; i < 65; ++i) {
        rig.press("x");
        rig.press("w" + std::to_string(i) + "\r");
    }
    CHECK(rig.panel().filter().out.size() == 64U);
    CHECK(screen_contains(rig.app, "At most 64 filter-out words"));
}

TEST_CASE(log_panel_reports_a_failed_export) {
    Rig rig{};
    rig.app.log("a line");
    rig.press(kCtrlG);
    rig.press("e");
    rig.press(std::string{kCtrlU} + "/nonexistent-bord-folder/x/out.txt\r");
    wait_export(rig);
    CHECK(screen_contains(rig.app, "Export failed (not found)"));
    CHECK(!rig.panel().prompting());
}

TEST_CASE(log_panel_takes_csv_from_the_file_name) {
    TempDir dir{};
    REQUIRE(!dir.path.empty());
    const std::string path{dir.file("named.csv")};
    Rig rig{};
    rig.app.log("plain");
    rig.press(kCtrlG);
    rig.press("e");
    rig.press(std::string{kCtrlU} + path + "\r");  // no Tab: the name says CSV
    wait_export(rig);
    CHECK(read_all(path).rfind("\xEF\xBB\xBFtime,level,message\r\n", 0U) == 0U);
}

TEST_CASE(log_panel_counts_dropped_records) {
    static bord::log::Logger<2U> tiny{};
    bord::app::AppOptions options{panel_options()};
    options.log_sources.push_back(bord::log::log_source(tiny));
    Rig rig{options};
    for (int i{0}; i < 5; ++i) {
        tiny.info("record {}", i);
    }
    rig.frames(1);
    CHECK(rig.app.log_store().dropped() == 3U);
    CHECK(screen_contains(rig.app, " 3 dropped "));
}

TEST_CASE(log_panel_focus_follows_the_screens_and_the_window) {
    Rig rig{};
    rig.press(kCtrlT);  // hidden
    rig.press(kCtrlG);  // shows it, focused
    CHECK(rig.app.log_panel_shown());
    CHECK(rig.app.log_panel_focused());
    rig.app.push(std::make_unique<CountingScene>(&rig.keys));  // a new screen gets the keyboard
    rig.frames(1);
    CHECK(!rig.app.log_panel_focused());
    rig.press("z");
    CHECK(rig.keys == 1);
    rig.press(kCtrlG);
    CHECK(rig.app.log_panel_focused());
    rig.backend.set_size(bord::term::Size{80U, 12U});  // too small: the panel and its focus go
    rig.frames(1);
    CHECK(!rig.app.log_panel_shown());
    CHECK(!rig.app.log_panel_focused());
    rig.press(kCtrlG);
    CHECK(screen_contains(rig.app, "too small for the log panel"));
    rig.backend.set_size(bord::term::Size{80U, 24U});
    rig.frames(1);
    CHECK(rig.app.log_panel_shown());
    CHECK(!rig.app.log_panel_focused());  // it does not take the keyboard back by itself
}

TEST_CASE(log_panel_under_the_built_in_scenes) {
    const bord::host::Registry registry{"Host", ""};
    bord::term::MemoryBackend backend{bord::term::Size{80U, 24U}};
    bord::app::App app{registry, backend, panel_options()};
    app.log("visible under the hub");
    app.push(bord::app::make_hub_scene());
    REQUIRE(app.start() == takt::Status::kOk);
    for (int i{0}; i < 3; ++i) {
        REQUIRE(app.step(kFrame) == takt::Status::kOk);
    }
    dump(app);
    CHECK(app.log_panel_shown());
    CHECK(screen_contains(app, "visible under the hub"));
    CHECK(screen_contains(app, "Dashboard"));  // a hub card, in the upper half
    app.push(bord::app::make_title_scene());
    REQUIRE(app.step(kFrame) == takt::Status::kOk);
    CHECK(!app.log_panel_shown());  // the title screen hides it
    app.stop();
}

TEST_CASE(log_panel_settings_row_only_when_the_host_has_a_panel) {
    for (const bool panel : {true, false}) {
        const bord::host::Registry registry{"Host", ""};
        bord::term::MemoryBackend backend{bord::term::Size{80U, 24U}};
        bord::app::AppOptions options{panel_options()};
        options.log_panel = panel;
        bord::app::App app{registry, backend, options};
        app.push(bord::app::make_settings_scene());
        REQUIRE(app.start() == takt::Status::kOk);
        REQUIRE(app.step(kFrame) == takt::Status::kOk);
        CHECK(screen_contains(app, "Log panel") == panel);
        app.stop();
    }
}

TEST_CASE(log_panel_r_resets_every_filter_and_the_search) {
    Rig rig{};
    rig.app.log(bord::log::Level::kDebug, "debug disk line");
    rig.app.log("info disk line");
    rig.app.log("noise line");
    rig.press(kCtrlG);
    CHECK(screen_contains(rig.app, "c Case"));  // nothing to reset: 'c' is offered
    CHECK(!screen_contains(rig.app, "r Reset"));
    rig.press("r");
    CHECK(screen_contains(rig.app, "No filters to reset"));

    rig.press("2");  // DEBUG on: a change from the default levels
    rig.press("f");
    rig.press("line\r");
    rig.press("x");
    rig.press("noise\r");
    rig.press("/");
    rig.press("disk\r");
    rig.press("c");
    CHECK(rig.panel().shown_count() == 2U);  // the debug and the info "disk line"
    CHECK(screen_contains(rig.app, "r Reset"));  // something to reset: 'r' is offered
    CHECK(screen_contains(rig.app, "Aa"));

    rig.press("r");
    CHECK(screen_contains(rig.app, "Filters reset"));
    const bord::log::LogFilter& filter{rig.panel().filter()};
    CHECK(filter.text.empty());
    CHECK(filter.out.empty());
    CHECK(!filter.match_case);
    CHECK(filter.levels == bord::log::kPanelDefaultLevels);  // INFO and above, not every level
    CHECK(rig.panel().search().empty());
    CHECK(rig.panel().match_count() == 0U);
    // Every line of INFO and above again: two of the three above and the toasts, which the log keeps too.
    const std::size_t held{rig.app.log_store().size()};
    CHECK(held > 3U);
    CHECK(rig.panel().shown_count() == held - 1U);
    CHECK(rig.panel().view().follow);
    CHECK(!screen_contains(rig.app, "debug disk line"));
    CHECK(screen_contains(rig.app, "info disk line"));
    CHECK(screen_contains(rig.app, "noise line"));
    CHECK(screen_contains(rig.app, std::to_string(held - 1U) + "/" + std::to_string(held) + " lines"));
    CHECK(!screen_contains(rig.app, "+line"));
    CHECK(!screen_contains(rig.app, "/disk"));

    // Every level on is a change too: 'r' brings the default back.
    rig.press("0");
    CHECK(screen_contains(rig.app, "debug disk line"));
    rig.press("r");
    CHECK(rig.panel().filter().levels == bord::log::kPanelDefaultLevels);
    CHECK(!screen_contains(rig.app, "debug disk line"));
}

TEST_CASE(log_panel_r_resets_in_the_log_scene_too) {
    Rig rig{};
    rig.app.log("alpha");
    rig.app.log("beta");
    rig.app.push(bord::app::make_log_scene());
    rig.frames(1);
    rig.press("f");
    rig.press("alpha\r");
    CHECK(!screen_contains(rig.app, "beta"));
    rig.press("r");
    CHECK(screen_contains(rig.app, "beta"));
    CHECK(rig.app.depth() == 2U);  // 'r' is the panel's, not "back"
}
