#include "test_framework.hpp"

// Tests of the file manager scene (driven headless; see tests/app/test_app.cpp). Every test works in its own
// temporary directory; jobs run on workers, so frames are stepped until the screen or the file system shows the
// result.
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <sys/stat.h>
#if defined(__linux__)
#include <sys/xattr.h>
#endif
#include <unistd.h>

#include "takt/core/status.hpp"
#include "takt/time/clock.hpp"
#include "bord/app/app.hpp"
#include "bord/app/scenes.hpp"
#include "bord/fs/file_ops.hpp"
#include "bord/host/registry.hpp"
#include "bord/log/level.hpp"
#include "bord/log/store.hpp"
#include "bord/term/backend.hpp"
#include "bord/term/cell_buffer.hpp"
#include "bord/term/memory_backend.hpp"
#include "bord/term/utf8.hpp"
#include "refused_calls.hpp"

namespace {

using namespace std::chrono_literals;
namespace stdfs = std::filesystem;

constexpr takt::Duration kFrame{33ms};

[[nodiscard]] bord::app::AppOptions test_options() noexcept {
    bord::app::AppOptions options{};
    options.persist = false;
    options.log_panel = false;  // these tests check scenes at full height; test_log_panel.cpp tests the panel
    options.has_color_depth = true;
    options.color_depth = bord::term::ColorDepth::kIndexed256;
    options.worker_threads = 2U;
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

/// The first row holding @p needle, or -1.
[[nodiscard]] int find_row(const bord::app::App& app, const std::string_view needle) noexcept {
    for (std::uint16_t y{0U}; y < app.screen().back().rows(); ++y) {
        if (row_text(app, y).find(needle) != std::string::npos) {
            return static_cast<int>(y);
        }
    }
    return -1;
}

/// Whether the first @p needle (ASCII) on the screen is drawn as the selected button or row.
[[nodiscard]] bool is_selected(const bord::app::App& app, const std::string_view needle) noexcept {
    const bord::term::CellBuffer& buffer{app.screen().back()};
    const int row{find_row(app, needle)};
    if (row < 0) {
        return false;
    }
    const auto y{static_cast<std::uint16_t>(row)};
    std::string text{};  // one byte per cell, so that a position in it is a column
    for (std::uint16_t x{0U}; x < buffer.columns(); ++x) {
        const char32_t ch{buffer.cell(x, y)->ch};
        text += (ch < U'\x80') ? static_cast<char>(ch) : '?';
    }
    const std::size_t at{text.find(needle)};
    return (at != std::string::npos) &&
           (buffer.cell(static_cast<std::uint16_t>(at), y)->style.bg == app.theme().selection.bg);
}

void dump(const bord::app::App& app) noexcept {
    const char* const flag{std::getenv("BORD_TEST_DUMP")};  // NOLINT(concurrency-mt-unsafe): single-threaded here
    if ((flag == nullptr) || (flag[0] != '1')) {
        return;
    }
    for (std::uint16_t y{0U}; y < app.screen().back().rows(); ++y) {
        std::printf("|%s\n", row_text(app, y).c_str());
    }
}

void write_file(const stdfs::path& path, const std::string& text) noexcept {
    std::ofstream out{path};
    out << text;
}

[[nodiscard]] bool present(const stdfs::path& path) noexcept {
    std::error_code ec{};
    return stdfs::exists(stdfs::symlink_status(path, ec));
}

[[nodiscard]] std::string read_text(const stdfs::path& path) {
    const std::ifstream in{path, std::ios::binary};
    std::ostringstream text{};
    text << in.rdbuf();
    return text.str();
}

class EnvVar final {
public:
    EnvVar(const char* name, const std::string& value) noexcept : name_{name} {
        const char* const old{std::getenv(name)};  // NOLINT(concurrency-mt-unsafe)
        had_ = (old != nullptr);
        if (had_) {
            old_ = old;
        }
        setenv(name, value.c_str(), 1);  // NOLINT(concurrency-mt-unsafe)
    }
    ~EnvVar() {
        if (had_) {
            setenv(name_, old_.c_str(), 1);  // NOLINT(concurrency-mt-unsafe)
        } else {
            unsetenv(name_);  // NOLINT(concurrency-mt-unsafe)
        }
    }
    EnvVar(const EnvVar&) = delete;
    EnvVar& operator=(const EnvVar&) = delete;
    EnvVar(EnvVar&&) = delete;
    EnvVar& operator=(EnvVar&&) = delete;

private:
    const char* name_;
    bool had_{false};
    std::string old_{};
};

/// A private tree: root/a (the start folder: alpha.txt, beta.txt, zeta.txt, sub/inner.txt, .hidden), root/home (HOME),
/// root/data (XDG_DATA_HOME). Removed at the end.
class Tree final {
public:
    Tree() noexcept {
        const char* const base{std::getenv("TMPDIR")};  // NOLINT(concurrency-mt-unsafe)
        std::string pattern{std::string{(base != nullptr) && (base[0] != '\0') ? base : "/tmp"} + "/bord-files-XXXXXX"};
        const char* const made{mkdtemp(pattern.data())};
        root_ = (made != nullptr) ? stdfs::path{made} : stdfs::path{};
        std::error_code ec{};
        stdfs::create_directories(a(), ec);
        stdfs::create_directories(a() / "sub", ec);
        stdfs::create_directories(home(), ec);
        stdfs::create_directories(data(), ec);
        write_file(a() / "alpha.txt", "first line\nsecond line\n" + std::string(200U, 'a'));
        write_file(a() / "beta.txt", "beta body");
        write_file(a() / "zeta.txt", "z");
        write_file(a() / "sub" / "inner.txt", "inner");
        write_file(a() / ".hidden", "h");
        write_file(home() / "homefile.txt", "home");
        home_env_ = std::make_unique<EnvVar>("HOME", home().string());
        data_env_ = std::make_unique<EnvVar>("XDG_DATA_HOME", data().string());
    }
    ~Tree() {
        data_env_.reset();
        home_env_.reset();
        if (!root_.empty()) {
            std::error_code ec{};
            stdfs::remove_all(root_, ec);
        }
    }
    Tree(const Tree&) = delete;
    Tree& operator=(const Tree&) = delete;
    Tree(Tree&&) = delete;
    Tree& operator=(Tree&&) = delete;

    [[nodiscard]] stdfs::path a() const noexcept { return root_ / "a"; }
    [[nodiscard]] stdfs::path home() const noexcept { return root_ / "home"; }
    [[nodiscard]] stdfs::path data() const noexcept { return root_ / "data"; }

private:
    stdfs::path root_{};
    std::unique_ptr<EnvVar> home_env_{};
    std::unique_ptr<EnvVar> data_env_{};
};

[[nodiscard]] bord::app::AppOptions read_only_options() noexcept {
    bord::app::AppOptions options{test_options()};
    options.files_read_only = true;
    return options;
}

/// An App with the files scene on a 100x30 screen.
struct Rig final {
    bord::host::Registry registry;
    bord::term::MemoryBackend backend{bord::term::Size{100U, 30U}};
    bord::app::App app;

    explicit Rig(bord::host::Registry reg, const std::string& directory,
                 const bord::app::AppOptions& options = test_options()) noexcept
        : registry{std::move(reg)}, app{registry, backend, options} {
        app.push(bord::app::make_files_scene(directory));
        static_cast<void>(app.start());
    }
    ~Rig() { app.stop(); }
    Rig(const Rig&) = delete;
    Rig& operator=(const Rig&) = delete;
    Rig(Rig&&) = delete;
    Rig& operator=(Rig&&) = delete;

    /// Steps frames (at most 300, 5 ms apart) until @p done holds. @return whether it did.
    [[nodiscard]] bool pump(const std::function<bool()>& done) noexcept {
        for (int i{0}; i < 300; ++i) {
            static_cast<void>(app.step(kFrame));
            if (done()) {
                return true;
            }
            std::this_thread::sleep_for(5ms);
        }
        return false;
    }
    [[nodiscard]] bool until_shows(const std::string_view text) noexcept {
        return pump([this, text]() { return screen_contains(app, text); });
    }
    void press(const std::string_view bytes) noexcept {
        backend.push_input(bytes);
        static_cast<void>(app.step(kFrame));
    }
    /// A few frames, for effects that must not happen.
    void settle() noexcept {
        for (int i{0}; i < 20; ++i) {
            static_cast<void>(app.step(kFrame));
            std::this_thread::sleep_for(5ms);
        }
    }
};

constexpr std::string_view kDown{"\x1b[B"};
constexpr std::string_view kRight{"\x1b[C"};
constexpr std::string_view kLeft{"\x1b[D"};
constexpr std::string_view kEnd{"\x1b[F"};

[[nodiscard]] bord::host::Registry plain_registry() noexcept {
    return bord::host::Registry{"Files Host", "testing"};
}

/// A registry whose action opens files (Enter) and notes their paths in @p seen, without asking.
[[nodiscard]] bord::host::Registry opener_registry(const std::shared_ptr<std::vector<std::string>>& seen) noexcept {
    bord::host::Registry registry{plain_registry()};
    bord::host::FileActionSpec spec{};
    spec.name = "edit";
    spec.title = "Edit it";
    spec.applies = bord::host::Applies::kFiles;
    spec.multiple = false;
    spec.confirm = false;
    spec.opens = true;
    spec.run = [seen](const takt::Span<const std::string> paths, bord::host::Output& /*out*/) {
        for (const std::string& p : paths) {
            seen->push_back(p);
        }
        return takt::Status::kOk;
    };
    CHECK(registry.add_file_action(std::move(spec)) == takt::Status::kOk);
    return registry;
}

/// Keeps the App's only worker busy until release(), as a slow disk does, so that a listing asked for meanwhile
/// arrives when the test says so.
class BusyWorker final {
public:
    explicit BusyWorker(bord::app::App& app) noexcept {
        const takt::Status submitted{app.workers().submit([gate = gate_]() {
            const takt::TimePoint until{takt::MonotonicClock::now() + 10s};
            while (!gate->load() && (takt::MonotonicClock::now() < until)) {
                std::this_thread::sleep_for(1ms);
            }
        })};
        CHECK(submitted == takt::Status::kOk);
    }
    ~BusyWorker() { release(); }
    BusyWorker(const BusyWorker&) = delete;
    BusyWorker& operator=(const BusyWorker&) = delete;
    BusyWorker(BusyWorker&&) = delete;
    BusyWorker& operator=(BusyWorker&&) = delete;

    void release() noexcept { gate_->store(true); }

private:
    std::shared_ptr<std::atomic<bool>> gate_{std::make_shared<std::atomic<bool>>(false)};
};

/// A MemoryBackend whose wake() can hold the job that calls it: every report of a job wakes the loop, so the job stands
/// still in the middle of its work until the test lets it go on.
class HoldingBackend final : public bord::term::Backend {
public:
    HoldingBackend() noexcept = default;
    ~HoldingBackend() = default;
    HoldingBackend(const HoldingBackend&) = delete;
    HoldingBackend& operator=(const HoldingBackend&) = delete;
    HoldingBackend(HoldingBackend&&) = delete;
    HoldingBackend& operator=(HoldingBackend&&) = delete;

    [[nodiscard]] takt::Status start() noexcept override { return inner_.start(); }
    void stop() noexcept override { inner_.stop(); }
    [[nodiscard]] takt::Status read(std::string& out, const takt::Duration timeout) noexcept override {
        return inner_.read(out, timeout);
    }
    [[nodiscard]] takt::Status write(const std::string_view bytes) noexcept override { return inner_.write(bytes); }
    [[nodiscard]] bord::term::Size size() const noexcept override { return inner_.size(); }
    [[nodiscard]] bool take_resize() noexcept override { return inner_.take_resize(); }
    void wake() noexcept override {
        inner_.wake();
        if ((wakes_left_.load() > 0) && (wakes_left_.fetch_sub(1) == 1)) {
            holding_.store(true);
            const takt::TimePoint until{takt::MonotonicClock::now() + 10s};
            while (holding_.load() && (takt::MonotonicClock::now() < until)) {
                std::this_thread::sleep_for(1ms);
            }
        }
    }

    void type(const std::string_view bytes) noexcept { inner_.push_input(bytes); }
    /// The @p count-th wake() from now on is held.
    void hold_after(const std::int32_t count) noexcept { wakes_left_.store(count); }
    [[nodiscard]] bool holding() const noexcept { return holding_.load(); }
    void let_go() noexcept { holding_.store(false); }

private:
    bord::term::MemoryBackend inner_{bord::term::Size{100U, 30U}};
    std::atomic<std::int32_t> wakes_left_{0};
    std::atomic<bool> holding_{false};
};

/// Steps @p app (at most 300 frames, 5 ms apart) until @p done holds. @return whether it did.
[[nodiscard]] bool pump_app(bord::app::App& app, const std::function<bool()>& done) noexcept {
    for (int i{0}; i < 300; ++i) {
        static_cast<void>(app.step(kFrame));
        if (done()) {
            return true;
        }
        std::this_thread::sleep_for(5ms);
    }
    return false;
}

/// A directory of the test's own in /dev/shm, which is a file system of its own on Linux; removed at the end.
class OtherFileSystem final {
public:
    OtherFileSystem() noexcept {
        std::string pattern{"/dev/shm/bord-files-XXXXXX"};
        const char* const made{mkdtemp(pattern.data())};
        path_ = (made != nullptr) ? stdfs::path{made} : stdfs::path{};
    }
    ~OtherFileSystem() {
        if (!path_.empty()) {
            std::error_code ec{};
            stdfs::remove_all(path_, ec);
        }
    }
    OtherFileSystem(const OtherFileSystem&) = delete;
    OtherFileSystem& operator=(const OtherFileSystem&) = delete;
    OtherFileSystem(OtherFileSystem&&) = delete;
    OtherFileSystem& operator=(OtherFileSystem&&) = delete;

    [[nodiscard]] const stdfs::path& path() const noexcept { return path_; }
    /// Whether it is there, and on another file system than @p there.
    [[nodiscard]] bool usable(const stdfs::path& there) const noexcept {
        struct stat own{};
        struct stat others{};
        return !path_.empty() && (::stat(path_.c_str(), &own) == 0) && (::stat(there.c_str(), &others) == 0) &&
               (own.st_dev != others.st_dev);
    }

private:
    stdfs::path path_{};
};

/// Selects alpha.txt: the rows are "..", "sub/", "alpha.txt", ...
void select_alpha(Rig& rig) noexcept {
    rig.press(kDown);
    rig.press(kDown);
}

}  // namespace

TEST_CASE(files_lists_both_panes) {
    const Tree tree{};
    Rig rig{plain_registry(), tree.a().string()};
    REQUIRE(rig.until_shows("alpha.txt"));
    REQUIRE(rig.until_shows("homefile.txt"));
    dump(rig.app);
    CHECK(screen_contains(rig.app, "sub/"));
    CHECK(screen_contains(rig.app, "<dir>"));
    CHECK(screen_contains(rig.app, "../"));
    CHECK(!screen_contains(rig.app, ".hidden"));
    CHECK(screen_contains(rig.app, tree.a().string().substr(tree.a().string().size() - 12U)));
}

TEST_CASE(files_enters_a_directory_and_goes_back) {
    const Tree tree{};
    Rig rig{plain_registry(), tree.a().string()};
    REQUIRE(rig.until_shows("alpha.txt"));
    rig.press(kDown);  // sub/
    rig.press("\r");
    REQUIRE(rig.until_shows("inner.txt"));
    CHECK(!screen_contains(rig.app, "alpha.txt"));
    rig.press(kLeft);
    REQUIRE(rig.until_shows("alpha.txt"));
    rig.press(kRight);  // the selection went back onto sub/, so Right enters it again
    CHECK(rig.until_shows("inner.txt"));
}

TEST_CASE(files_toggles_hidden_entries) {
    const Tree tree{};
    Rig rig{plain_registry(), tree.a().string()};
    REQUIRE(rig.until_shows("alpha.txt"));
    CHECK(!screen_contains(rig.app, ".hidden"));
    rig.press(".");
    CHECK(rig.until_shows(".hidden"));
    rig.press(".");
    CHECK(rig.pump([&]() { return !screen_contains(rig.app, ".hidden"); }));
}

TEST_CASE(files_changes_the_sort_key) {
    const Tree tree{};
    Rig rig{plain_registry(), tree.a().string()};
    REQUIRE(rig.until_shows("zeta.txt"));
    CHECK(find_row(rig.app, "alpha.txt") < find_row(rig.app, "zeta.txt"));
    rig.press("s");  // by size: zeta.txt (1 byte) is the smallest file
    CHECK(rig.pump([&]() { return find_row(rig.app, "zeta.txt") < find_row(rig.app, "alpha.txt"); }));
    CHECK(screen_contains(rig.app, "sort: size"));
}

TEST_CASE(files_filters_by_name) {
    const Tree tree{};
    Rig rig{plain_registry(), tree.a().string()};
    REQUIRE(rig.until_shows("alpha.txt"));
    rig.press("/");
    rig.press("BET");
    CHECK(!screen_contains(rig.app, "alpha.txt"));
    CHECK(screen_contains(rig.app, "beta.txt"));
    rig.press("\r");
    CHECK(screen_contains(rig.app, "beta.txt"));
    CHECK(!screen_contains(rig.app, "zeta.txt"));
    rig.press("\x1b");  // clears the filter (and does not leave the scene)
    rig.settle();
    CHECK(screen_contains(rig.app, "zeta.txt"));
    CHECK(rig.app.depth() == 1U);
}

TEST_CASE(files_marks_entries) {
    const Tree tree{};
    Rig rig{plain_registry(), tree.a().string()};
    REQUIRE(rig.until_shows("alpha.txt"));
    select_alpha(rig);
    rig.press(" ");
    rig.press(" ");
    CHECK(screen_contains(rig.app, "2 marked"));
    CHECK(screen_contains(rig.app, "\xE2\x9C\x93" "alpha.txt"));
    rig.press("*");  // inverts: everything but alpha.txt and beta.txt
    CHECK(!screen_contains(rig.app, "\xE2\x9C\x93" "alpha.txt"));
    CHECK(screen_contains(rig.app, "\xE2\x9C\x93" "zeta.txt"));
}

TEST_CASE(files_copies_marked_entries_after_confirming) {
    const Tree tree{};
    Rig rig{plain_registry(), tree.a().string()};
    REQUIRE(rig.until_shows("alpha.txt"));     // both panes load on workers: wait for each
    REQUIRE(rig.until_shows("homefile.txt"));
    select_alpha(rig);
    rig.press(" ");
    rig.press("c");
    CHECK(screen_contains(rig.app, "alpha.txt"));
    CHECK(screen_contains(rig.app, "Copy to "));
    rig.press("\r");
    REQUIRE(rig.pump([&]() { return present(tree.home() / "alpha.txt"); }));
    CHECK(present(tree.a() / "alpha.txt"));
    CHECK(rig.until_shows("Copied 1"));
}

TEST_CASE(files_cancel_in_the_confirmation_does_nothing) {
    const Tree tree{};
    Rig rig{plain_registry(), tree.a().string()};
    REQUIRE(rig.until_shows("alpha.txt"));     // both panes load on workers: wait for each
    REQUIRE(rig.until_shows("homefile.txt"));
    select_alpha(rig);
    rig.press("c");
    rig.press(kRight);
    rig.press("\r");  // [Cancel]
    rig.settle();
    CHECK(!present(tree.home() / "alpha.txt"));
    CHECK(present(tree.a() / "alpha.txt"));
    CHECK(!screen_contains(rig.app, "Copy to "));
}

TEST_CASE(files_deletes_to_the_trash) {
    const Tree tree{};
    Rig rig{plain_registry(), tree.a().string()};
    REQUIRE(rig.until_shows("alpha.txt"));
    select_alpha(rig);
    rig.press("d");
    CHECK(screen_contains(rig.app, "Trash"));
    rig.press("\r");
    REQUIRE(rig.pump([&]() { return !present(tree.a() / "alpha.txt"); }));
    CHECK(rig.pump([&]() { return present(tree.data() / "Trash" / "files" / "alpha.txt"); }));
}

TEST_CASE(files_renames_an_entry) {
    const Tree tree{};
    Rig rig{plain_registry(), tree.a().string()};
    REQUIRE(rig.until_shows("alpha.txt"));
    select_alpha(rig);
    rig.press("R");
    CHECK(screen_contains(rig.app, "Rename"));
    rig.press("\x15");  // Ctrl+U: the prefilled name goes
    rig.press("a/b");
    rig.press("\r");  // refused: contains '/'
    rig.settle();
    CHECK(present(tree.a() / "alpha.txt"));
    rig.press("\x15");
    rig.press("gamma.txt");
    rig.press("\r");
    REQUIRE(rig.pump([&]() { return present(tree.a() / "gamma.txt"); }));
    CHECK(!present(tree.a() / "alpha.txt"));
    CHECK(rig.until_shows("gamma.txt"));
}

TEST_CASE(files_makes_a_directory) {
    const Tree tree{};
    Rig rig{plain_registry(), tree.a().string()};
    REQUIRE(rig.until_shows("alpha.txt"));
    rig.press("n");
    rig.press("newdir");
    rig.press("\r");
    REQUIRE(rig.pump([&]() { return present(tree.a() / "newdir"); }));
    CHECK(rig.until_shows("newdir/"));
}

TEST_CASE(files_runs_a_host_file_action_on_absolute_paths) {
    const Tree tree{};
    auto seen{std::make_shared<std::vector<std::string>>()};
    bord::host::Registry registry{"Files Host", ""};
    bord::host::FileActionSpec spec{};
    spec.name = "probe";
    spec.title = "Probe action";
    spec.confirm = false;
    spec.run = [seen](const takt::Span<const std::string> paths, bord::host::Output& out) {
        for (const std::string& p : paths) {
            seen->push_back(p);
            out.line("saw " + p);
        }
        return takt::Status::kOk;
    };
    REQUIRE(registry.add_file_action(std::move(spec)) == takt::Status::kOk);
    Rig rig{std::move(registry), tree.a().string()};
    REQUIRE(rig.until_shows("alpha.txt"));
    select_alpha(rig);
    rig.press("a");
    REQUIRE(screen_contains(rig.app, "Probe action"));
    rig.press("\r");
    REQUIRE(rig.until_shows("Probe action: done"));
    REQUIRE(seen->size() == 1U);
    CHECK((*seen)[0] == (tree.a() / "alpha.txt").string());
    bool logged{false};
    const bord::log::LogStore& log{rig.app.log_store()};
    for (std::size_t i{0U}; i < log.size(); ++i) {
        logged = logged || (log.line(i).text.find("[probe] saw ") != std::string::npos);
    }
    CHECK(logged);
}

TEST_CASE(files_previews_a_text_file) {
    const Tree tree{};
    Rig rig{plain_registry(), tree.a().string()};
    REQUIRE(rig.until_shows("alpha.txt"));
    rig.press("p");
    select_alpha(rig);
    CHECK(rig.until_shows("first line"));
    CHECK(screen_contains(rig.app, "Preview: alpha.txt"));
}

TEST_CASE(files_stores_the_last_directory_on_exit) {
    const Tree tree{};
    Rig rig{plain_registry(), tree.a().string()};
    REQUIRE(rig.until_shows("alpha.txt"));
    rig.press(kDown);
    rig.press("\r");
    REQUIRE(rig.until_shows("inner.txt"));
    rig.app.pop();
    static_cast<void>(rig.app.step(kFrame));
    CHECK(rig.app.state().last_directory == (tree.a() / "sub").string());
}

TEST_CASE(files_read_only_refuses_every_operation) {
    const Tree tree{};
    Rig rig{plain_registry(), tree.a().string(), read_only_options()};
    REQUIRE(rig.until_shows("alpha.txt"));
    REQUIRE(rig.until_shows("homefile.txt"));
    CHECK(screen_contains(rig.app, "read-only"));
    select_alpha(rig);
    rig.press(" ");  // marking still works: host file actions use it
    CHECK(screen_contains(rig.app, "1 marked"));
    // c m d n R, then F5 F6 F7 F8 Delete F2: every key that starts a copy, move, delete, new folder or rename.
    for (const std::string_view key : {std::string_view{"c"}, std::string_view{"m"}, std::string_view{"d"},
                                       std::string_view{"n"}, std::string_view{"R"}, std::string_view{"\x1b[15~"},
                                       std::string_view{"\x1b[17~"}, std::string_view{"\x1b[18~"},
                                       std::string_view{"\x1b[19~"}, std::string_view{"\x1b[3~"},
                                       std::string_view{"\x1b[12~"}}) {
        rig.press(key);
        CHECK(screen_contains(rig.app, "Read-only file manager"));
        CHECK(!screen_contains(rig.app, "Copy to "));
        CHECK(!screen_contains(rig.app, "Move to "));
        CHECK(!screen_contains(rig.app, "Rename"));
        CHECK(!screen_contains(rig.app, "New folder"));
        rig.press("\r");  // would confirm a dialog or submit a name if one had opened
    }
    rig.settle();
    CHECK(present(tree.a() / "alpha.txt"));
    CHECK(present(tree.a() / "beta.txt"));
    CHECK(!present(tree.home() / "alpha.txt"));
    CHECK(!present(tree.data() / "Trash"));
    std::error_code ec{};
    std::size_t count{0U};
    for (const stdfs::directory_entry& entry : stdfs::directory_iterator{tree.a(), ec}) {
        static_cast<void>(entry);
        ++count;
    }
    CHECK(count == 5U);  // alpha, beta, zeta, sub, .hidden: nothing made, renamed or removed
    std::vector<bord::app::KeyHint> hints{};
    REQUIRE(rig.app.top() != nullptr);
    rig.app.top()->key_hints(hints);
    bool offers_change{false};
    bool offers_actions{false};
    for (const bord::app::KeyHint& hint : hints) {
        offers_change = offers_change || (hint.action == "Copy") || (hint.action == "Move") ||
                        (hint.action == "Delete");
        offers_actions = offers_actions || (hint.action == "Actions");
    }
    CHECK(!offers_change);
    CHECK(offers_actions);
}

TEST_CASE(files_read_only_still_browses_and_runs_host_file_actions) {
    const Tree tree{};
    auto seen{std::make_shared<std::vector<std::string>>()};
    bord::host::Registry registry{"Files Host", ""};
    bord::host::FileActionSpec spec{};
    spec.name = "probe";
    spec.title = "Probe action";
    spec.confirm = false;
    spec.run = [seen](const takt::Span<const std::string> paths, bord::host::Output& /*out*/) {
        for (const std::string& p : paths) {
            seen->push_back(p);
        }
        return takt::Status::kOk;
    };
    REQUIRE(registry.add_file_action(std::move(spec)) == takt::Status::kOk);
    Rig rig{std::move(registry), tree.a().string(), read_only_options()};
    REQUIRE(rig.until_shows("alpha.txt"));
    rig.press(kDown);
    rig.press("\r");
    REQUIRE(rig.until_shows("inner.txt"));
    rig.press(kLeft);
    REQUIRE(rig.until_shows("alpha.txt"));
    rig.press(kDown);  // back from sub/, the cursor is on sub/: alpha.txt is next
    rig.press("p");
    CHECK(rig.until_shows("first line"));
    rig.press("a");
    REQUIRE(screen_contains(rig.app, "Probe action"));
    rig.press("\r");
    REQUIRE(rig.until_shows("Probe action: done"));
    REQUIRE(seen->size() == 1U);
    CHECK((*seen)[0] == (tree.a() / "alpha.txt").string());
}

TEST_CASE(files_writable_by_default_shows_no_read_only_mark) {
    const Tree tree{};
    Rig rig{plain_registry(), tree.a().string()};
    REQUIRE(rig.until_shows("alpha.txt"));
    CHECK(!rig.app.options().files_read_only);
    CHECK(!screen_contains(rig.app, "read-only"));
}

TEST_CASE(files_enter_on_a_file_runs_the_hosts_opener_and_still_opens_directories) {
    const Tree tree{};
    auto seen{std::make_shared<std::vector<std::string>>()};
    Rig rig{opener_registry(seen), tree.a().string()};
    REQUIRE(rig.until_shows("alpha.txt"));
    CHECK(screen_contains(rig.app, "Open / Edit it"));  // the key bar says what Enter does on a file
    select_alpha(rig);
    rig.press("\r");
    REQUIRE(rig.until_shows("Edit it: done"));
    REQUIRE(seen->size() == 1U);
    CHECK((*seen)[0] == (tree.a() / "alpha.txt").string());
    rig.settle();  // the listing refreshes after an action and keeps the cursor on alpha.txt: let it land first
    rig.press("\x1b[A");  // up to sub/
    rig.press("\r");
    CHECK(rig.until_shows("inner.txt"));  // a directory still opens
    CHECK(seen->size() == 1U);
}

TEST_CASE(files_enter_on_a_file_does_nothing_without_an_opener) {
    const Tree tree{};
    Rig rig{plain_registry(), tree.a().string()};
    REQUIRE(rig.until_shows("alpha.txt"));
    select_alpha(rig);
    rig.press("\r");
    rig.settle();
    CHECK(screen_contains(rig.app, "alpha.txt"));  // still the same listing
    CHECK(!screen_contains(rig.app, "Open / "));
}

// '*' turns the marks around of what the pane shows: files the filter hides must not go along unseen.
TEST_CASE(files_invert_leaves_what_the_filter_hides) {
    const Tree tree{};
    Rig rig{plain_registry(), tree.a().string()};
    REQUIRE(rig.until_shows("alpha.txt"));
    rig.press("/");
    rig.press("bet");
    rig.press("\r");
    CHECK(!screen_contains(rig.app, "alpha.txt"));
    rig.press("*");
    CHECK(screen_contains(rig.app, "1 marked"));  // said next to the filter too
    rig.press("d");
    CHECK(screen_contains(rig.app, "Move to the trash"));
    CHECK(!screen_contains(rig.app, "alpha.txt"));
    rig.press("\r");
    REQUIRE(rig.pump([&]() { return !present(tree.a() / "beta.txt"); }));
    CHECK(rig.until_shows("Trashed 1"));
    CHECK(present(tree.a() / "alpha.txt"));
    CHECK(present(tree.a() / "zeta.txt"));
    CHECK(present(tree.a() / "sub" / "inner.txt"));
}

// A paste that pauses in the middle: its rest holds the keys that would trash the file under the cursor.
TEST_CASE(files_paste_with_a_pause_presses_no_keys) {
    const Tree tree{};
    Rig rig{plain_registry(), tree.a().string()};
    REQUIRE(rig.until_shows("alpha.txt"));
    select_alpha(rig);
    rig.press("\x1b[200~some text ");
    rig.settle();
    rig.press("d\r and the rest\x1b[201~");
    rig.settle();
    CHECK(present(tree.a() / "alpha.txt"));
    CHECK(!screen_contains(rig.app, "Trash"));
}

// While a directory is being read no key acts on a row: the old ones are not its files. They stay in sight for a
// moment, so that the pane does not flicker, and then it says that it is loading.
TEST_CASE(files_keys_do_nothing_while_a_directory_is_read) {
    const Tree tree{};
    auto seen{std::make_shared<std::vector<std::string>>()};
    bord::app::AppOptions options{test_options()};
    options.worker_threads = 1U;
    Rig rig{opener_registry(seen), tree.a().string(), options};
    REQUIRE(rig.until_shows("alpha.txt"));
    REQUIRE(rig.until_shows("homefile.txt"));
    rig.press(kDown);  // sub/
    BusyWorker busy{rig.app};
    const takt::TimePoint entered{takt::MonotonicClock::now()};
    rig.press("\r");
    const bool old_rows{screen_contains(rig.app, "alpha.txt")};
    CHECK(old_rows || ((takt::MonotonicClock::now() - entered) > 100ms));  // unless this machine was busy for so long
    const auto press_keys = [&rig]() {
        rig.press(kEnd);  // was zeta.txt, the last row
        rig.press("\r");  // would have run the opener on sub/zeta.txt
        rig.press(" ");
        rig.press("*");
        rig.press("d");
        CHECK(!screen_contains(rig.app, "Move to the trash"));
    };
    press_keys();
    REQUIRE(rig.until_shows("Loading"));
    CHECK(!screen_contains(rig.app, "alpha.txt"));
    press_keys();
    busy.release();
    REQUIRE(rig.until_shows("inner.txt"));
    rig.settle();
    CHECK(seen->empty());
    CHECK(rig.app.depth() == 1U);
}

// A refresh that brings fewer files than the pane showed: the row the cursor was on is past the new end. The names are
// too long for std::string's own buffer, so that the address sanitizer sees it when a row that is gone is read.
TEST_CASE(files_survives_a_listing_that_got_shorter) {
    const Tree tree{};
    const std::vector<std::string> names{"zz_1_a_name_of_forty_characters_or_so.txt",
                                         "zz_2_a_name_of_forty_characters_or_so.txt",
                                         "zz_3_a_name_of_forty_characters_or_so.txt"};
    for (const std::string& name : names) {
        write_file(tree.a() / name, "z");
    }
    bord::app::AppOptions options{test_options()};
    options.worker_threads = 1U;
    Rig rig{plain_registry(), tree.a().string(), options};
    REQUIRE(rig.until_shows("alpha.txt"));
    REQUIRE(rig.until_shows("homefile.txt"));
    rig.press(kEnd);  // the third
    BusyWorker busy{rig.app};
    rig.press("r");
    rig.press(" ");  // rebuilds the rows while the listing is on its way
    std::error_code ec{};
    for (const std::string& name : names) {
        stdfs::remove(tree.a() / name, ec);
    }
    busy.release();
    REQUIRE(rig.pump([&]() { return !screen_contains(rig.app, "forty"); }));
    CHECK(screen_contains(rig.app, "sub/"));
    rig.press("\x1b[A");  // the cursor is on a row that exists
    rig.press("\r");
    rig.settle();
    CHECK(rig.app.depth() == 1U);
}

// The cursor stays on its file when a refresh brings another one before it: a key must not hit the neighbour.
TEST_CASE(files_cursor_stays_on_its_file_when_the_listing_grows) {
    const Tree tree{};
    bord::app::AppOptions options{test_options()};
    options.worker_threads = 1U;
    Rig rig{plain_registry(), tree.a().string(), options};
    REQUIRE(rig.until_shows("alpha.txt"));
    REQUIRE(rig.until_shows("homefile.txt"));
    rig.press(kEnd);  // zeta.txt
    BusyWorker busy{rig.app};
    rig.press("r");
    rig.press(" ");  // rebuilds the rows while the listing is on its way
    write_file(tree.a() / "aaa.txt", "a");
    write_file(tree.a() / "zzz.txt", "z");
    busy.release();
    REQUIRE(rig.until_shows("zzz.txt"));
    CHECK(is_selected(rig.app, "zeta.txt"));
    CHECK(!is_selected(rig.app, "beta.txt"));
}

// A cursor that the user moves while a refresh is on its way stays where they put it.
TEST_CASE(files_cursor_stays_where_it_was_moved_during_a_refresh) {
    const Tree tree{};
    bord::app::AppOptions options{test_options()};
    options.worker_threads = 1U;
    Rig rig{plain_registry(), tree.a().string(), options};
    REQUIRE(rig.until_shows("alpha.txt"));
    REQUIRE(rig.until_shows("homefile.txt"));
    select_alpha(rig);
    {
        const BusyWorker busy{rig.app};
        rig.press("r");
        rig.press(kDown);  // beta.txt
    }
    write_file(tree.a() / "new.txt", "n");
    rig.press("r");
    REQUIRE(rig.until_shows("new.txt"));
    CHECK(is_selected(rig.app, "beta.txt"));

    // The file under the cursor is gone, and the cursor was moved on before the listing came: no row is skipped.
    {
        const BusyWorker busy{rig.app};
        rig.press("r");
        rig.press(kDown);  // new.txt
        stdfs::remove(tree.a() / "beta.txt");
    }
    REQUIRE(rig.pump([&]() { return !screen_contains(rig.app, "beta.txt"); }));
    CHECK(is_selected(rig.app, "new.txt"));
}

// Going up puts the cursor on the folder one comes from, whatever is pressed while the listing is on its way.
TEST_CASE(files_going_up_selects_the_folder_one_comes_from) {
    const Tree tree{};
    bord::app::AppOptions options{test_options()};
    options.worker_threads = 1U;
    Rig rig{plain_registry(), (tree.a() / "sub").string(), options};
    REQUIRE(rig.until_shows("inner.txt"));
    REQUIRE(rig.until_shows("homefile.txt"));
    {
        const BusyWorker busy{rig.app};
        rig.press(kLeft);
        rig.press("*");
        rig.press("s");
    }
    REQUIRE(rig.until_shows("alpha.txt"));
    CHECK(is_selected(rig.app, "sub/"));
}

// A mark on a file that is not listed any more would be counted, but the next key would act on another file.
TEST_CASE(files_marks_go_with_their_files) {
    const Tree tree{};
    Rig rig{plain_registry(), tree.a().string()};
    REQUIRE(rig.until_shows("alpha.txt"));
    rig.press(".");
    REQUIRE(rig.until_shows(".hidden"));
    rig.press("/");
    rig.press("hidden");
    rig.press("\r");
    rig.press(kEnd);
    rig.press(" ");
    rig.press("\x1b");
    rig.settle();
    CHECK(screen_contains(rig.app, "1 marked"));
    rig.press(".");
    REQUIRE(rig.pump([&]() { return !screen_contains(rig.app, ".hidden"); }));
    CHECK(!screen_contains(rig.app, "marked"));
}

// A confirmation names every file, however many there are and however low the window is.
TEST_CASE(files_confirmation_names_all_files) {
    const Tree tree{};
    for (int i{10}; i < 60; ++i) {
        write_file(tree.a() / ("many_" + std::to_string(i)), "m");
    }
    Rig rig{plain_registry(), tree.a().string()};
    REQUIRE(rig.until_shows("many_10"));
    rig.press("/");
    rig.press("many_");
    rig.press("\r");
    rig.press("*");
    rig.press("d");
    REQUIRE(screen_contains(rig.app, "Move to the trash:"));
    CHECK(screen_contains(rig.app, "a/many_10"));
    CHECK(!screen_contains(rig.app, "a/many_59"));
    CHECK(screen_contains(rig.app, "[ Trash ]"));
    rig.press(kEnd);
    CHECK(screen_contains(rig.app, "a/many_59"));
    CHECK(screen_contains(rig.app, "[ Trash ]"));
    rig.press("\x1b");
    rig.settle();
    CHECK(present(tree.a() / "many_10"));
}

// A picture is decoded when the cursor rests on it, not for each one it passes.
TEST_CASE(files_preview_waits_for_the_cursor_to_rest_on_a_picture) {
    const Tree tree{};
    const std::string pixels(std::size_t{3U} * 16U * 64U, '\x7F');
    write_file(tree.a() / "p1.ppm", "P6\n16 64\n255\n" + pixels);
    write_file(tree.a() / "p2.ppm", "P6\n16 64\n255\n" + pixels);
    Rig rig{plain_registry(), tree.a().string()};
    REQUIRE(rig.until_shows("p1.ppm"));
    rig.press("p");
    rig.press(kEnd);  // zeta.txt
    REQUIRE(rig.until_shows("Preview: zeta.txt"));
    const takt::TimePoint begun{takt::MonotonicClock::now()};
    rig.press("\x1b[A");  // p2.ppm
    rig.press("\x1b[A");  // p1.ppm
    const bool early{screen_contains(rig.app, "Preview: p")};
    CHECK(!early || ((takt::MonotonicClock::now() - begun) > 100ms));  // unless this machine was busy for so long
    REQUIRE(rig.until_shows("Preview: p1.ppm"));
    REQUIRE(rig.pump([&]() { return !screen_contains(rig.app, "Loading"); }));
    // 16 x 64 pixels are higher than the pane: the whole picture is shown, narrower, down to its last row.
    CHECK(!screen_contains(rig.app, "Cannot"));
}

// Passing a picture says nothing about the next time the cursor comes to it.
TEST_CASE(files_preview_waits_each_time_the_cursor_comes_to_a_picture) {
    const Tree tree{};
    write_file(tree.a() / "p.ppm", "P6\n16 16\n255\n" + std::string(std::size_t{3U} * 16U * 16U, '\x7F'));
    Rig rig{plain_registry(), tree.a().string()};
    REQUIRE(rig.until_shows("p.ppm"));
    rig.press("p");
    rig.press(kEnd);
    REQUIRE(rig.until_shows("Preview: zeta.txt"));
    rig.press("\x1b[A");  // onto the picture and back
    rig.press(kDown);
    std::this_thread::sleep_for(250ms);
    rig.settle();
    CHECK(screen_contains(rig.app, "Preview: zeta.txt"));
    const takt::TimePoint begun{takt::MonotonicClock::now()};
    rig.press("\x1b[A");
    static_cast<void>(rig.app.step(kFrame));
    const bool early{screen_contains(rig.app, "Preview: p.ppm")};
    CHECK(!early || ((takt::MonotonicClock::now() - begun) > 100ms));  // unless this machine was busy for so long
    CHECK(rig.until_shows("Preview: p.ppm"));
}

// A picture is made for the room it has, also after the window got another size.
TEST_CASE(files_preview_fits_a_picture_after_a_resize) {
    const Tree tree{};
    // Dark, but for its last rows: they are in sight as long as the whole picture is.
    const std::string dark(std::size_t{3U} * 32U * 56U, '\x30');
    const std::string light(std::size_t{3U} * 32U * 8U, '\xFF');
    write_file(tree.a() / "p.ppm", "P6\n32 64\n255\n" + dark + light);
    Rig rig{plain_registry(), tree.a().string()};
    REQUIRE(rig.until_shows("p.ppm"));
    const auto lowest = [&rig]() {  // the last cell of the picture in the right half, as the screen is read
        const bord::term::CellBuffer& buffer{rig.app.screen().back()};
        bord::term::Cell last{};
        for (std::uint16_t y{2U}; (y + 2U) < buffer.rows(); ++y) {
            for (auto x{static_cast<std::uint16_t>((buffer.columns() / 2U) + 1U)}; (x + 1U) < buffer.columns(); ++x) {
                const bord::term::Cell& cell{*buffer.cell(x, y)};
                const bool drawn{(cell.ch != U' ') && (cell.ch != U'─') && (cell.ch != U'│')};
                last = drawn ? cell : last;
            }
        }
        return last;
    };
    rig.press("p");
    rig.press(kEnd);
    rig.press("\x1b[A");  // p.ppm
    REQUIRE(rig.until_shows("Preview: p.ppm"));
    REQUIRE(rig.pump([&]() { return !screen_contains(rig.app, "Loading"); }));
    const bord::term::Cell bright{lowest()};
    CHECK(bright.ch != U' ');
    rig.backend.set_size(bord::term::Size{100U, 14U});
    rig.settle();
    std::this_thread::sleep_for(200ms);
    REQUIRE(rig.pump([&]() { return !screen_contains(rig.app, "Loading"); }));
    CHECK(lowest().ch == bright.ch);
    CHECK(lowest().style == bright.style);
}

// An operation that waits for a worker is given up at once, not when a worker is free at last.
TEST_CASE(files_a_waiting_operation_can_be_cancelled) {
    const Tree tree{};
    bord::app::AppOptions options{test_options()};
    options.worker_threads = 1U;
    Rig rig{plain_registry(), tree.a().string(), options};
    REQUIRE(rig.until_shows("alpha.txt"));
    REQUIRE(rig.until_shows("homefile.txt"));
    select_alpha(rig);
    {
        const BusyWorker busy{rig.app};
        rig.press("d");
        rig.press("\r");
        REQUIRE(rig.until_shows("Waiting: other jobs are running"));
        rig.press("\r");  // its one button
        CHECK(!screen_contains(rig.app, "Waiting: other jobs are running"));
        CHECK(screen_contains(rig.app, "Trashed 0 before cancelling"));
    }
    rig.settle();
    CHECK(present(tree.a() / "alpha.txt"));
    std::size_t said{0U};  // it ends once, not again when a worker comes to it
    for (std::size_t i{0U}; i < rig.app.log_store().size(); ++i) {
        said += (rig.app.log_store().line(i).text.find("before cancelling") != std::string::npos) ? 1U : 0U;
    }
    CHECK(said == 1U);
}

// What a copy does not contain is said, not only written to the log.
TEST_CASE(files_copy_says_what_it_left_out) {
    const Tree tree{};
    REQUIRE(::mkfifo((tree.a() / "sub" / "pipe").c_str(), 0600) == 0);
    Rig rig{plain_registry(), tree.a().string()};
    REQUIRE(rig.until_shows("alpha.txt"));
    REQUIRE(rig.until_shows("homefile.txt"));
    rig.press(kDown);  // sub
    rig.press("c");
    rig.press("\r");
    CHECK(rig.until_shows("Copied 1 item(s), 1 entry left out (see the log)"));
    CHECK(present(tree.home() / "sub" / "inner.txt"));
    CHECK(!present(tree.home() / "sub" / "pipe"));
}

// A rename that fails leaves the cursor where it is: not on the file that has the new name, which the next key would
// mean then.
TEST_CASE(files_failed_rename_leaves_the_cursor_on_the_file) {
    const Tree tree{};
    Rig rig{plain_registry(), tree.a().string()};
    REQUIRE(rig.until_shows("alpha.txt"));
    select_alpha(rig);
    rig.press("R");
    CHECK(screen_contains(rig.app, "New name for alpha.txt:"));
    rig.press("\x15" "beta.txt");
    rig.press("\r");
    REQUIRE(rig.until_shows("already exists"));
    REQUIRE(rig.pump([&]() { return !screen_contains(rig.app, "already exists"); }));  // it names the file as well
    CHECK(is_selected(rig.app, "alpha.txt"));
    rig.press("R");
    CHECK(screen_contains(rig.app, "New name for alpha.txt:"));
    rig.press("\x15" "gamma.txt");
    rig.press("\r");
    REQUIRE(rig.until_shows("gamma.txt"));
    CHECK(present(tree.a() / "gamma.txt"));
    CHECK(read_text(tree.a() / "beta.txt") == "beta body");
}

// No key acts on a question that the window has no room for.
TEST_CASE(files_a_question_nobody_can_see_is_not_answered) {
    const Tree tree{};
    Rig rig{plain_registry(), tree.a().string()};
    REQUIRE(rig.until_shows("alpha.txt"));
    select_alpha(rig);
    rig.press("d");
    CHECK(screen_contains(rig.app, "[ Trash ]"));
    rig.backend.set_size(bord::term::Size{100U, 5U});
    rig.settle();
    rig.press("\r");
    rig.settle();
    CHECK(present(tree.a() / "alpha.txt"));
    rig.backend.set_size(bord::term::Size{100U, 30U});
    rig.settle();
    CHECK(screen_contains(rig.app, "[ Trash ]"));  // it still waits
    rig.press("\x1b");
    rig.settle();
    rig.press("R");
    rig.backend.set_size(bord::term::Size{100U, 6U});
    rig.settle();
    rig.press("x");
    rig.press("\r");
    rig.settle();
    CHECK(present(tree.a() / "alpha.txt"));
}

TEST_CASE(files_help_lists_all_keys_and_scrolls) {
    const Tree tree{};
    Rig rig{plain_registry(), tree.a().string()};
    REQUIRE(rig.until_shows("alpha.txt"));
    rig.press("?");
    REQUIRE(screen_contains(rig.app, "Help"));
    for (const char* const text : {"Other pane", "New folder", "Rename", "Sort by", "hidden files", "Bookmark this"}) {
        CHECK(screen_contains(rig.app, text));
    }
    rig.backend.set_size(bord::term::Size{100U, 16U});  // a low window
    rig.settle();
    CHECK(screen_contains(rig.app, "Other pane"));
    CHECK(!screen_contains(rig.app, "Ctrl+C"));  // the keys that work everywhere are further down
    rig.press(kEnd);
    CHECK(screen_contains(rig.app, "Ctrl+C"));
    CHECK(rig.app.depth() == 2U);  // scrolling does not close it
    rig.press("x");
    CHECK(rig.app.depth() == 1U);
}

// Quitting stops a copy inside one selected folder, not only between two (D-16).
TEST_CASE(files_quitting_stops_a_running_copy) {
    const Tree tree{};
    constexpr int kFolders{12};
    std::error_code ec{};
    for (int i{0}; i < kFolders; ++i) {
        const stdfs::path folder{tree.a() / "big" / ("d" + std::to_string(i))};
        stdfs::create_directories(folder, ec);
        write_file(folder / "file", "x");
        REQUIRE(::mkfifo((folder / "pipe").c_str(), 0600) == 0);  // skipped and reported: there the copy is held
    }
    const bord::host::Registry registry{plain_registry()};
    HoldingBackend backend{};
    {
        bord::app::App app{registry, backend, test_options()};
        app.push(bord::app::make_files_scene(tree.a().string()));
        REQUIRE(app.start() == takt::Status::kOk);
        REQUIRE(pump_app(app, [&]() { return screen_contains(app, "big/") && screen_contains(app, "homefile.txt"); }));
        backend.type(kDown);
        static_cast<void>(app.step(kFrame));
        backend.type("c");
        static_cast<void>(app.step(kFrame));
        REQUIRE(screen_contains(app, "Copy to "));
        backend.hold_after(2);  // the job's first report is its start, the second the first pipe it skips
        backend.type("\r");
        REQUIRE(pump_app(app, [&]() { return backend.holding(); }));
        app.stop();
        backend.let_go();
    }
    int copied{0};
    for (int i{0}; i < kFolders; ++i) {
        copied += present(tree.home() / "big" / ("d" + std::to_string(i)) / "file") ? 1 : 0;
    }
    CHECK(copied <= 1);  // the folder it was held in, at most
}

// The question whether to delete for good comes by itself, after the trash refused: an Enter too many must not
// answer it.
TEST_CASE(files_permanent_delete_must_be_chosen) {
    const Tree tree{};
    const OtherFileSystem other{};
    if (!other.usable(tree.a())) {
        std::printf("  (skipped: /dev/shm is not another file system here)\n");
        return;
    }
    const EnvVar data{"XDG_DATA_HOME", other.path().string()};
    Rig rig{plain_registry(), tree.a().string()};
    REQUIRE(rig.until_shows("alpha.txt"));
    select_alpha(rig);
    rig.press("d");
    rig.press("\r");
    REQUIRE(rig.until_shows("Delete it permanently?"));
    CHECK(is_selected(rig.app, "[ Skip ]"));
    rig.press("\r");
    REQUIRE(rig.until_shows("1 skipped"));
    rig.settle();
    CHECK(present(tree.a() / "alpha.txt"));
    rig.press("n");  // the next prompt shows what Enter does there, whatever was chosen before
    REQUIRE(screen_contains(rig.app, "New folder name:"));
    CHECK(is_selected(rig.app, "[ OK ]"));
    CHECK(!is_selected(rig.app, "[ Cancel ]"));
    rig.press("\x1b");
    rig.settle();

    rig.press("d");
    rig.press("\r");
    REQUIRE(rig.until_shows("Delete it permanently?"));
    rig.press(kLeft);
    rig.press("\r");
    CHECK(rig.pump([&]() { return !present(tree.a() / "alpha.txt"); }));
    CHECK(present(tree.a() / "beta.txt"));
}

#if defined(__linux__)
// The original is gone after a move, so the user is told when the new file lacks something of it.
TEST_CASE(files_move_says_what_was_lost) {
    const Tree tree{};
    const OtherFileSystem other{};
    if (!other.usable(tree.a()) || (::setxattr((tree.a() / "alpha.txt").c_str(), "user.bord", "v", 1U, 0) != 0)) {
        std::printf("  (skipped: /dev/shm is not another file system here, or there are no user attributes)\n");
        return;
    }
    write_file(other.path() / "beta.txt", "in the way");
    const EnvVar home{"HOME", other.path().string()};  // what the other pane shows
    const int code{with_refused_calls({{SYS_fsetxattr, EOPNOTSUPP}}, [&]() {
        Rig rig{plain_registry(), tree.a().string()};
        if (!rig.until_shows("alpha.txt")) {
            return 1;
        }
        rig.settle();
        select_alpha(rig);
        rig.press("  ");  // alpha.txt and beta.txt, which cannot be moved: that must not hide the loss
        rig.press("m");
        rig.press("\r");
        if (!rig.until_shows("Moved 1 (not all about them could be kept, see the log), 1 failed: beta.txt")) {
            return 2;
        }
        bool logged{false};
        for (std::size_t i{0U}; i < rig.app.log_store().size(); ++i) {
            logged = logged || (rig.app.log_store().line(i).text.find("not kept: attributes: ") != std::string::npos);
        }
        return logged ? 0 : 3;
    })};
    if (code == 77) {
        std::printf("  (skipped: this system does not let a test refuse system calls)\n");
        return;
    }
    CHECK(code == 0);
    CHECK(present(other.path() / "alpha.txt"));
    CHECK(!present(tree.a() / "alpha.txt"));
}
#endif

// A mounted file system may be copied: when that fails, it is not because it is one.
TEST_CASE(files_failed_copy_of_a_mount_names_the_reason) {
    const Tree tree{};
    if ((::geteuid() == 0U) || !bord::fs::is_mount_point("/dev/shm")) {
        std::printf("  (skipped: runs as root, or /dev/shm is no mount point here)\n");
        return;
    }
    REQUIRE(::chmod(tree.home().c_str(), 0555) == 0);  // the other pane: nothing can be copied there
    Rig rig{plain_registry(), "/dev"};
    REQUIRE(rig.until_shows("homefile.txt"));
    rig.press("/");
    rig.press("shm");
    rig.press("\r");
    REQUIRE(rig.until_shows("shm/"));
    rig.press(kEnd);
    rig.press("c");
    REQUIRE(screen_contains(rig.app, "/dev/shm"));
    rig.press("\r");
    REQUIRE(rig.until_shows("1 failed"));
    CHECK(screen_contains(rig.app, "permission denied"));
    CHECK(!screen_contains(rig.app, "left alone"));
    CHECK(::chmod(tree.home().c_str(), 0755) == 0);
}

// A move to another file system that leaves something behind says so.
TEST_CASE(files_move_says_what_it_kept) {
    const Tree tree{};
    const OtherFileSystem other{};
    if (!other.usable(tree.a())) {
        std::printf("  (skipped: /dev/shm is not another file system here)\n");
        return;
    }
    const EnvVar home{"HOME", other.path().string()};  // what the other pane shows
    REQUIRE(::mkfifo((tree.a() / "sub" / "pipe").c_str(), 0600) == 0);
    Rig rig{plain_registry(), tree.a().string()};
    REQUIRE(rig.until_shows("alpha.txt"));
    rig.settle();
    rig.press(kDown);  // sub/
    rig.press("m");
    REQUIRE(screen_contains(rig.app, "Move to "));
    rig.press("\r");
    REQUIRE(rig.until_shows("not all of it could be moved"));
    CHECK(present(other.path() / "sub" / "inner.txt"));
    CHECK(!present(tree.a() / "sub" / "inner.txt"));
    CHECK(present(tree.a() / "sub" / "pipe"));
    bool said{false};
    for (std::size_t i{0U}; i < rig.app.log_store().size(); ++i) {
        const bord::log::StoredLine& line{rig.app.log_store().line(i)};
        said = said || ((line.level == bord::log::Level::kWarn) && (line.text.find("kept: ") != std::string::npos) &&
                        (line.text.find("sub/pipe") != std::string::npos));
    }
    CHECK(said);
}
