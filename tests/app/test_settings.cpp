#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

#include "takt/numeric/float.hpp"
#include "bord/app/app.hpp"
#include "bord/app/scenes.hpp"
#include "bord/app/settings.hpp"
#include "bord/host/registry.hpp"
#include "bord/term/cell_buffer.hpp"
#include "bord/term/memory_backend.hpp"
#include "bord/term/utf8.hpp"
#include "../refused_calls.hpp"
#include "test_framework.hpp"

// Tests of bord/app/settings.hpp. Files live only in a mkdtemp directory.

using namespace bord::app;

// The tests change the environment while no other thread runs.
// NOLINTBEGIN(concurrency-mt-unsafe)
namespace {

/// Sets or unsets an environment variable and restores it on destruction.
class EnvGuard final {
public:
    EnvGuard(const char* const name, const char* const value) : name_{name} {
        const char* const old{std::getenv(name)};
        had_ = old != nullptr;
        if (had_) {
            old_ = old;
        }
        set(value);
    }
    ~EnvGuard() {
        set(had_ ? old_.c_str() : nullptr);
    }
    EnvGuard(const EnvGuard&) = delete;
    EnvGuard& operator=(const EnvGuard&) = delete;
    EnvGuard(EnvGuard&&) = delete;
    EnvGuard& operator=(EnvGuard&&) = delete;

private:
    void set(const char* const value) const {
        if (value != nullptr) {
            setenv(name_, value, 1);
        } else {
            unsetenv(name_);
        }
    }
    const char* name_;
    bool had_{false};
    std::string old_{};
};

/// A temporary directory, removed with its contents (one level of subdirectories deep enough for these tests).
class TempDir final {
public:
    TempDir() {
        const char* const tmp{std::getenv("TMPDIR")};
        std::string pattern{std::string{(tmp != nullptr) ? tmp : "/tmp"} + "/bord-settings-XXXXXX"};
        if (mkdtemp(pattern.data()) != nullptr) {
            path_ = pattern;
        }
    }
    ~TempDir() {
        if (!path_.empty()) {
            remove_tree(path_);
        }
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
    TempDir(TempDir&&) = delete;
    TempDir& operator=(TempDir&&) = delete;
    [[nodiscard]] const std::string& path() const { return path_; }

private:
    /// Removes @p root and everything below it, without recursion: directories are collected, then removed last
    /// first.
    static void remove_tree(const std::string& root) {
        std::vector<std::string> dirs{root};
        for (std::size_t next{0U}; next < dirs.size() && next < 1000U; ++next) {
            const std::string dir{dirs[next]};
            DIR* const handle{opendir(dir.c_str())};
            if (handle != nullptr) {
                for (std::uint32_t i{0U}; i < 1000U; ++i) {
                    const dirent* const entry{readdir(handle)};
                    if (entry == nullptr) {
                        break;
                    }
                    const std::string name{entry->d_name};
                    if ((name != ".") && (name != "..")) {
                        std::string child{dir};
                        child += "/";
                        child += name;
                        struct stat info {};
                        if ((lstat(child.c_str(), &info) == 0) && S_ISDIR(info.st_mode)) {
                            dirs.push_back(child);
                        } else {
                            unlink(child.c_str());
                        }
                    }
                }
                closedir(handle);
            }
        }
        for (std::size_t i{dirs.size()}; i > 0U; --i) {
            rmdir(dirs[i - 1U].c_str());
        }
    }
    std::string path_{};
};

void write_text(const std::string& path, const std::string& text) {
    std::ofstream file{path, std::ios::binary};
    file << text;
}

std::string read_text(const std::string& path) {
    const std::ifstream file{path, std::ios::binary};
    std::ostringstream text;
    text << file.rdbuf();
    return text.str();
}

bool names_in(const std::string& dir, const std::string& needle) {
    bool found{false};
    DIR* const handle{opendir(dir.c_str())};
    if (handle != nullptr) {
        for (std::uint32_t i{0U}; i < 1000U; ++i) {
            const dirent* const entry{readdir(handle)};
            if (entry == nullptr) {
                break;
            }
            found = found || (std::string{entry->d_name}.find(needle) != std::string::npos);
        }
        closedir(handle);
    }
    return found;
}

}  // namespace

namespace {

/// A started App that keeps its files below @p dir.
struct Session final {
    bord::host::Registry registry{"Host", ""};
    bord::term::MemoryBackend backend{bord::term::Size{80U, 24U}};
    std::unique_ptr<App> app{};

    explicit Session(const std::string& dir) {
        AppOptions options{};
        options.config_dir = dir + "/config";
        options.state_dir = dir + "/state";
        options.log_panel = false;
        options.worker_threads = 1U;
        app = std::make_unique<App>(registry, backend, options);
        app->push(make_settings_scene());
        CHECK(app->start() == takt::Status::kOk);
        CHECK(app->step(std::chrono::milliseconds{33}) == takt::Status::kOk);
    }
    [[nodiscard]] bool shows(const std::string_view needle) const {
        const bord::term::CellBuffer& buffer{app->screen().back()};
        for (std::uint16_t y{0U}; y < buffer.rows(); ++y) {
            std::string text{};
            for (std::uint16_t x{0U}; x < buffer.columns(); ++x) {
                bord::term::append_utf8(buffer.cell(x, y)->ch, text);
            }
            if (text.find(needle) != std::string::npos) {
                return true;
            }
        }
        return false;
    }
};

}  // namespace

// A settings file kept elsewhere (dotfiles) and linked here: saving writes that file, and the link stays.
TEST_CASE(settings_through_a_link) {
    const auto is_link = [](const std::string& path) {
        struct stat info{};
        return (::lstat(path.c_str(), &info) == 0) && S_ISLNK(info.st_mode);
    };
    const TempDir dir{};
    REQUIRE(!dir.path().empty());
    REQUIRE(::mkdir((dir.path() + "/dotfiles").c_str(), 0700) == 0);
    const std::string link{dir.path() + "/settings.json"};
    const std::string file{dir.path() + "/dotfiles/settings.json"};
    REQUIRE(::symlink("dotfiles/settings.json", link.c_str()) == 0);

    // The file does not exist yet.
    bord::app::Settings known{};
    bord::app::Settings now{};
    now.theme = "amber";
    CHECK(bord::app::update_settings(link, now, known, nullptr) == takt::Status::kOk);
    CHECK(is_link(link));
    CHECK(!is_link(file));
    bord::app::Settings read{};
    CHECK(bord::app::load_settings(file, read, nullptr) == takt::Status::kOk);
    CHECK(read.theme == "amber");

    // It is replaced.
    now.theme = "neon";
    CHECK(bord::app::save_settings(link, now) == takt::Status::kOk);
    CHECK(is_link(link));
    CHECK(bord::app::load_settings(file, read, nullptr) == takt::Status::kOk);
    CHECK(read.theme == "neon");

    // One with a mistake is set aside where it is, not the link.
    {
        std::ofstream broken{file};
        broken << "{\"theme\": ";
    }
    now.theme = "mono";
    std::string aside{};
    CHECK(bord::app::update_settings(link, now, known, &aside) == takt::Status::kOk);
    CHECK(aside == file + ".bad");
    CHECK(is_link(link));
    CHECK(bord::app::load_settings(link, read, nullptr) == takt::Status::kOk);
    CHECK(read.theme == "mono");
}

// Two instances are open at a time: the one that is closed last keeps what the other has saved.
TEST_CASE(settings_of_two_instances_come_together) {
    const TempDir dir{};
    const std::string settings_path{dir.path() + "/config/settings.json"};
    const std::string state_path{dir.path() + "/state/state.json"};
    Settings start{};
    start.theme = "neon";
    start.bookmarks = {"/both", "/gone"};
    CHECK(save_settings(settings_path, start) == takt::Status::kOk);
    State runs{};
    runs.command_runs["scan"] = 5U;
    CHECK(save_state(state_path, runs) == takt::Status::kOk);
    {
        const Session one{dir.path()};
        const Session two{dir.path()};
        one.app->settings().bookmarks = {"/both", "/gone", "/one"};
        one.app->settings().show_hidden = true;
        one.app->record_command_run("scan", takt::Status::kOk);
        two.app->settings().bookmarks = {"/both", "/two"};
        two.app->settings().mouse = false;
        two.app->record_command_run("scan", takt::Status::kOk);
        two.app->record_command_run("clean", takt::Status::kOk);
        one.app->stop();
        two.app->stop();
    }
    Settings together{};
    CHECK(load_settings(settings_path, together) == takt::Status::kOk);
    CHECK(together.theme == "neon");
    CHECK(together.show_hidden);
    CHECK(!together.mouse);
    CHECK(together.bookmarks == (std::vector<std::string>{"/both", "/one", "/two"}));
    State state{};
    CHECK(load_state(state_path, state) == takt::Status::kOk);
    CHECK(state.command_runs["scan"] == 7U);
    CHECK(state.command_runs["clean"] == 1U);
}

namespace {

/// What a bordwerk does with its files from start to end: reads them, gets a bookmark and a run, and saves.
/// The number of steps that failed.
std::uint32_t run_bord(const std::string& settings_path, const std::string& state_path, const std::string& bookmark) {
    Settings known{};
    State known_state{};
    std::uint32_t failures{(load_settings(settings_path, known) == takt::Status::kOk) ? 0U : 1U};
    failures += (load_state(state_path, known_state) == takt::Status::kOk) ? 0U : 1U;
    Settings now{known};
    State now_state{known_state};
    now.bookmarks.push_back(bookmark);
    ++now_state.command_runs["scan"];
    failures += (update_settings(settings_path, now, known) == takt::Status::kOk) ? 0U : 1U;
    failures += (update_state(state_path, now_state, known_state) == takt::Status::kOk) ? 0U : 1U;
    return failures;
}

}  // namespace

// Closing a window with two instances in it ends both at the same moment: neither may miss what the other writes.
TEST_CASE(settings_of_two_instances_that_end_together_come_together) {
    const TempDir dir{};
    const std::string settings_path{dir.path() + "/config/settings.json"};
    const std::string state_path{dir.path() + "/state/state.json"};
    constexpr std::size_t kRounds{40U};
    std::atomic<std::uint32_t> failures{0U};
    for (std::size_t round{0U}; round < kRounds; ++round) {
        std::thread one{[&settings_path, &state_path, &failures, round]() {
            failures += run_bord(settings_path, state_path, "/one/" + std::to_string(round));
        }};
        failures += run_bord(settings_path, state_path, "/two/" + std::to_string(round));
        one.join();
    }
    CHECK(failures.load() == 0U);
    Settings together{};
    State runs{};
    CHECK(load_settings(settings_path, together) == takt::Status::kOk);
    CHECK(load_state(state_path, runs) == takt::Status::kOk);
    CHECK(together.bookmarks.size() == (kRounds * 2U));
    CHECK(runs.command_runs["scan"] == (kRounds * 2U));
}

TEST_CASE(settings_are_written_only_when_something_changed) {
    const TempDir dir{};
    const std::string path{dir.path() + "/config/settings.json"};
    CHECK(save_settings(path, Settings{}) == takt::Status::kOk);
    const std::string own{"{\"theme\": \"neon\", \"_note\": \"written by hand\"}\n"};
    write_text(path, own);
    {
        const Session session{dir.path()};
        CHECK(session.app->settings().theme == "neon");
        session.app->stop();
    }
    CHECK(read_text(path) == own);
    CHECK(!names_in(dir.path() + "/config", "bad"));
    CHECK(!names_in(dir.path(), "state"));  // a first run that did nothing leaves nothing
}

// A typing mistake costs nothing: the user is told where it is, and their file stays, under another name when bordwerk has
// something to save.
TEST_CASE(settings_that_cannot_be_read_are_kept) {
    const TempDir dir{};
    const std::string path{dir.path() + "/config/settings.json"};
    CHECK(save_settings(path, Settings{}) == takt::Status::kOk);
    const std::string broken{"{\n  \"theme\": \"neon\",\n  \"mouse\": false,,\n  \"bookmarks\": [\"/a\"]\n}\n"};
    write_text(path, broken);
    std::string problem{};
    Settings loaded{};
    CHECK(load_settings(path, loaded, &problem) == takt::Status::kInvalidArgument);
    CHECK(problem == "line 3 is not valid JSON");
    {
        const Session session{dir.path()};
        CHECK(session.shows("settings.json is not used: line 3 is not valid JSON"));
        session.app->stop();
    }
    CHECK(read_text(path) == broken);
    write_text(path + ".bad", "an older one");
    {
        const Session session{dir.path()};
        session.app->settings().show_hidden = true;
        session.app->stop();
        bool told{false};  // where it is now; standard error gets the same
        for (std::size_t i{0U}; i < session.app->log_store().size(); ++i) {
            told = told || (session.app->log_store().line(i).text.find("the old one is now " + path + ".bad2") !=
                            std::string::npos);
        }
        CHECK(told);
    }
    CHECK(read_text(path + ".bad") == "an older one");
    CHECK(read_text(path + ".bad2") == broken);
    CHECK(load_settings(path, loaded, &problem) == takt::Status::kOk);
    CHECK(loaded.show_hidden);
}

TEST_CASE(settings_say_why_a_file_cannot_be_read) {
    const TempDir dir{};
    const std::string path{dir.path() + "/config/settings.json"};
    CHECK(save_settings(path, Settings{}) == takt::Status::kOk);
    std::string problem{};
    Settings loaded{};
    write_text(path, std::string{"{\0\"\0t\0", 6U});  // as UTF-16 looks
    CHECK(load_settings(path, loaded, &problem) != takt::Status::kOk);
    CHECK(problem == "it is no text file in UTF-8");
    write_text(path, "{}" + std::string((std::size_t{4U} << 20U) + 1U, ' '));
    CHECK(load_settings(path, loaded, &problem) != takt::Status::kOk);
    CHECK(problem == "it is larger than 4 MiB");
}

#if defined(__linux__)
// The disk is full: the file keeps its name, or the next start would find none and say nothing.
TEST_CASE(settings_that_cannot_be_written_leave_the_file_where_it_is) {
    const TempDir dir{};
    const std::string path{dir.path() + "/config/settings.json"};
    CHECK(save_settings(path, Settings{}) == takt::Status::kOk);
    write_text(path, "{ no");
    const int code{with_refused_calls({{SYS_fsync, ENOSPC}, {SYS_fdatasync, ENOSPC}}, [&]() {
        Settings known{};
        Settings now{};
        now.show_hidden = true;
        std::string aside{"x"};
        if (update_settings(path, now, known, &aside) == takt::Status::kOk) {
            return 77;  // nothing that is refused here was called
        }
        return (aside.empty() && (known == Settings{}) && (read_text(path) == "{ no") &&
                !names_in(dir.path() + "/config", "bad"))
                   ? 0
                   : 1;
    })};
    if (code == 77) {
        std::printf("  (skipped: this system does not let a test make writing fail)\n");
        return;
    }
    CHECK(code == 0);
}
#endif

TEST_CASE(settings_merge_state) {
    State base{};
    base.command_runs["scan"] = 5U;
    base.milestone_best["most"] = 10.0;
    base.milestone_best["least"] = 10.0;
    base.unlocked = {"first"};
    base.last_directory = "/start";
    State now{base};
    now.command_runs["scan"] = 6U;
    now.milestone_best["most"] = 12.0;
    now.milestone_best["least"] = 8.0;
    now.milestone_best["new"] = 1.0;
    now.unlocked = {"first", "mine"};
    State saved{base};
    saved.command_runs["scan"] = 8U;
    saved.command_runs["other"] = 1U;
    saved.milestone_best["most"] = 15.0;
    saved.milestone_best["least"] = 3.0;
    saved.unlocked = {"first", "theirs"};
    saved.last_directory = "/theirs";
    const State result{merge_state(base, now, saved)};
    CHECK(result.command_runs.at("scan") == 9U);
    CHECK(result.command_runs.at("other") == 1U);
    CHECK(takt::approx_equal(result.milestone_best.at("most"), 15.0, 1e-9, 0.0));
    CHECK(takt::approx_equal(result.milestone_best.at("least"), 3.0, 1e-9, 0.0));
    CHECK(takt::approx_equal(result.milestone_best.at("new"), 1.0, 1e-9, 0.0));
    CHECK(result.unlocked == (std::vector<std::string>{"first", "theirs", "mine"}));
    CHECK(result.last_directory == "/theirs");
    CHECK(base == base);
    CHECK(!(base == now));
}

TEST_CASE(settings_data_directory_uses_xdg) {
    const EnvGuard config{"XDG_CONFIG_HOME", "/x/config"};
    const EnvGuard state{"XDG_STATE_HOME", "/x/state"};
    const EnvGuard home{"HOME", "/home/me"};
    std::string out{};
    CHECK(data_directory("bordwerk", "config", out) == takt::Status::kOk);
    CHECK(out == "/x/config/bordwerk/bordwerk");
    CHECK(data_directory("bordwerk", "state", out) == takt::Status::kOk);
    CHECK(out == "/x/state/bordwerk/bordwerk");
}

TEST_CASE(settings_data_directory_falls_back_to_home) {
    const EnvGuard config{"XDG_CONFIG_HOME", nullptr};
    const EnvGuard state{"XDG_STATE_HOME", ""};
    const EnvGuard home{"HOME", "/home/me"};
    std::string out{};
    CHECK(data_directory("a", "config", out) == takt::Status::kOk);
    CHECK(out == "/home/me/.config/bordwerk/a");
    CHECK(data_directory("a", "state", out) == takt::Status::kOk);
    CHECK(out == "/home/me/.local/state/bordwerk/a");
}

TEST_CASE(settings_data_directory_errors_and_sanitising) {
    const EnvGuard home{"HOME", "/h"};
    const EnvGuard config{"XDG_CONFIG_HOME", nullptr};
    std::string out{};
    CHECK(data_directory("Clean UX!", "config", out) == takt::Status::kOk);
    CHECK(out == "/h/.config/bordwerk/clean-ux-");
    CHECK(data_directory("My_App-2", "config", out) == takt::Status::kOk);
    CHECK(out == "/h/.config/bordwerk/my_app-2");
    CHECK(data_directory("a", "cache", out) == takt::Status::kInvalidArgument);
    const EnvGuard no_home{"HOME", nullptr};
    CHECK(data_directory("a", "config", out) == takt::Status::kNotFound);
}

TEST_CASE(settings_round_trip_every_field) {
    const TempDir dir{};
    CHECK(!dir.path().empty());
    const std::string path{dir.path() + "/a/b/settings.json"};
    Settings saved{};
    saved.theme = "high \"contrast\" \\ naïve ★ 日本語 😀";
    saved.animations = Animations::kOff;
    saved.badges = false;
    saved.show_title = false;
    saved.show_hidden = true;
    saved.mouse = false;
    saved.bookmarks = {"/home/me/a b", "/tmp/\"q\"", "/ünï/😀", "line\nbreak\ttab"};
    saved.dashboard = {"disk.free", "cpu"};
    CHECK(save_settings(path, saved) == takt::Status::kOk);

    Settings loaded{};
    CHECK(load_settings(path, loaded) == takt::Status::kOk);
    CHECK(loaded.theme == saved.theme);
    CHECK(loaded.animations == Animations::kOff);
    CHECK(!loaded.badges);
    CHECK(!loaded.show_title);
    CHECK(loaded.show_hidden);
    CHECK(!loaded.mouse);
    CHECK(loaded.bookmarks == saved.bookmarks);
    CHECK(loaded.dashboard == saved.dashboard);

    struct stat info {};
    CHECK(stat((dir.path() + "/a").c_str(), &info) == 0);
    CHECK((info.st_mode & 0777U) == 0700U);
    saved.animations = Animations::kReduced;
    CHECK(save_settings(path, saved) == takt::Status::kOk);
    CHECK(load_settings(path, loaded) == takt::Status::kOk);
    CHECK(loaded.animations == Animations::kReduced);
}

TEST_CASE(settings_atomic_write_leaves_no_temporary_file) {
    const TempDir dir{};
    const std::string path{dir.path() + "/settings.json"};
    CHECK(save_settings(path, Settings{}) == takt::Status::kOk);
    CHECK(save_settings(path, Settings{}) == takt::Status::kOk);
    CHECK(names_in(dir.path(), "settings.json"));
    CHECK(!names_in(dir.path(), ".tmp"));
}

TEST_CASE(settings_missing_file_gives_defaults) {
    const TempDir dir{};
    Settings loaded{};
    loaded.theme = "changed";
    CHECK(load_settings(dir.path() + "/none.json", loaded) == takt::Status::kOk);
    CHECK(loaded.theme == "classic");
    State state{};
    state.last_directory = "x";
    CHECK(load_state(dir.path() + "/none.json", state) == takt::Status::kOk);
    CHECK(state.last_directory.empty());
}

TEST_CASE(settings_malformed_json_is_invalid_with_defaults) {
    const TempDir dir{};
    const std::string path{dir.path() + "/bad.json"};
    Settings loaded{};
    loaded.theme = "changed";
    for (const char* const text : {"not json", R"({"theme": "x")", "[1, 2]", R"({"theme": "x"} extra)", ""}) {
        write_text(path, text);
        loaded.theme = "changed";
        CHECK(load_settings(path, loaded) == takt::Status::kInvalidArgument);
        CHECK(loaded.theme == "classic");
    }
    State state{};
    write_text(path, "{oops");
    CHECK(load_state(path, state) == takt::Status::kInvalidArgument);
}

TEST_CASE(settings_wrong_types_keep_defaults_and_unknown_keys_are_ignored) {
    const TempDir dir{};
    const std::string path{dir.path() + "/s.json"};
    write_text(path,
               "{\"theme\": 5, \"animations\": \"sideways\", \"badges\": \"yes\", \"show_title\": false,"
               " \"mouse\": null, \"bookmarks\": [\"/a\", 3, {\"x\": 1}, \"/b\"], \"dashboard\": \"cpu\","
               " \"future\": {\"nested\": [1, 2, {\"a\": null}]}, \"show_hidden\": true}");
    Settings loaded{};
    CHECK(load_settings(path, loaded) == takt::Status::kOk);
    CHECK(loaded.theme == "classic");
    CHECK(loaded.animations == Animations::kFull);
    CHECK(loaded.badges);
    CHECK(!loaded.show_title);
    CHECK(loaded.mouse);
    CHECK(loaded.show_hidden);
    CHECK(loaded.bookmarks.size() == 2U);
    CHECK(loaded.bookmarks[1] == "/b");
    CHECK(loaded.dashboard.empty());
}

TEST_CASE(settings_state_round_trip) {
    const TempDir dir{};
    const std::string path{dir.path() + "/state/state.json"};
    State saved{};
    saved.command_runs["clean \"all\""] = 12U;
    saved.command_runs["ünï"] = 18'446'744'073'709'551'615ULL;
    saved.milestone_best["disk.free"] = 12.5;
    saved.milestone_best["big"] = 1.0e15;
    saved.unlocked = {"first", "日本"};
    saved.last_directory = "/home/me/\"dir\" 😀";
    CHECK(save_state(path, saved) == takt::Status::kOk);
    State loaded{};
    CHECK(load_state(path, loaded) == takt::Status::kOk);
    CHECK(loaded.command_runs == saved.command_runs);
    CHECK(loaded.milestone_best.size() == 2U);
    CHECK(takt::approx_equal(loaded.milestone_best["disk.free"], 12.5, 1e-9, 1e-9));
    CHECK(takt::approx_equal(loaded.milestone_best["big"], 1.0e15, 1.0, 1e-9));
    CHECK(loaded.unlocked == saved.unlocked);
    CHECK(loaded.last_directory == saved.last_directory);
    CHECK(!read_text(path).empty());
}

TEST_CASE(settings_state_wrong_types) {
    const TempDir dir{};
    const std::string path{dir.path() + "/s.json"};
    write_text(path,
               R"({"command_runs": {"a": 3, "b": "x", "c": -1, "d": 1.5}, "milestone_best": [1],)"
               R"( "unlocked": 4, "last_directory": "/z"})");
    State loaded{};
    CHECK(load_state(path, loaded) == takt::Status::kOk);
    CHECK(loaded.command_runs.size() == 1U);
    CHECK(loaded.command_runs["a"] == 3U);
    CHECK(loaded.milestone_best.empty());
    CHECK(loaded.unlocked.empty());
    CHECK(loaded.last_directory == "/z");
}

// NOLINTEND(concurrency-mt-unsafe)
