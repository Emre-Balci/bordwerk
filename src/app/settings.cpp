#include "bord/app/settings.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "takt/containers/span.hpp"
#include "takt/file/file.hpp"
#include "takt/file/whole_file.hpp"
#include "takt/json/json_reader.hpp"
#include "takt/json/json_writer.hpp"
#include "takt/time/clock.hpp"
#include "bord/fs/file_ops.hpp"

namespace bord::app {

namespace {

constexpr std::uint64_t kMaxFileSize{std::uint64_t{4U} * 1024U * 1024U};
constexpr std::size_t kMaxDocument{std::size_t{16U} * 1024U * 1024U};
constexpr std::uint32_t kDirectoryMode{0x1C0U};  // 0700
constexpr std::uint32_t kFileMode{0x180U};       // 0600
constexpr std::size_t kMaxAside{100U};
constexpr std::uint32_t kMaxReads{20U};
constexpr takt::Duration kLockWait{std::chrono::seconds{2}};  ///< for another bordwerk that is saving

bool is_name(const takt::Span<const char> name, const std::string_view expected) noexcept {
    return std::string_view{name.data(), name.size()} == expected;
}

/// Reads the string that comes next into @p out. A string that cannot be decoded (e.g. \u0000) leaves @p out as it is.
takt::Status read_owned(takt::JsonReader& reader, std::string& out) noexcept {
    takt::Span<const char> raw{};
    const takt::Status status{reader.read_string(raw)};
    if (takt::is_ok(status)) {
        std::string decoded(raw.size(), '\0');
        const takt::Span<char> target{decoded.data(), decoded.size()};
        const takt::Result<std::size_t> size{takt::unescape(raw, target)};
        if (size.has_value()) {
            decoded.resize(size.value());
            out = decoded;
        }
    }
    return status;
}

/// A string member of the right type; any other type is skipped.
takt::Status read_string_member(takt::JsonReader& reader, std::string& out) noexcept {
    return (reader.peek() == takt::JsonType::kString) ? read_owned(reader, out) : reader.skip_value();
}

takt::Status read_bool_member(takt::JsonReader& reader, bool& out) noexcept {
    return (reader.peek() == takt::JsonType::kBool) ? reader.read_bool(out) : reader.skip_value();
}

/// An array of strings; other element types are dropped, a value that is not an array is skipped.
takt::Status read_string_list(takt::JsonReader& reader, std::vector<std::string>& out) noexcept {
    takt::Status status{takt::Status::kOk};
    if (reader.peek() != takt::JsonType::kArray) {
        status = reader.skip_value();
    } else {
        std::vector<std::string> items{};
        status = takt::for_each_element(reader, [&](const std::size_t) noexcept {
            takt::Status element{takt::Status::kOk};
            if (reader.peek() == takt::JsonType::kString) {
                std::string item{};
                element = read_owned(reader, item);
                if (takt::is_ok(element)) {
                    items.push_back(std::move(item));
                }
            } else {
                element = reader.skip_value();
            }
            return element;
        });
        if (takt::is_ok(status)) {
            out = std::move(items);
        }
    }
    return status;
}

/// A number as a double; @p ok is false for a value that is not a number. @p integer gets the exact value of a
/// non-negative integer written with digits only.
takt::Status read_number_member(takt::JsonReader& reader, double& value, std::uint64_t& integer, bool& is_integer,
                                  bool& ok) noexcept {
    takt::Status status{takt::Status::kOk};
    ok = false;
    is_integer = false;
    if (reader.peek() != takt::JsonType::kNumber) {
        status = reader.skip_value();
    } else {
        takt::Span<const char> text{};
        status = reader.read_number(text);
        if (takt::is_ok(status)) {
            const std::string copy{text.data(), text.size()};
            value = std::strtod(copy.c_str(), nullptr);
            ok = std::isfinite(value);
            bool digits{!copy.empty()};
            for (const char c : copy) {
                digits = digits && (c >= '0') && (c <= '9');
            }
            if (digits) {
                integer = std::strtoull(copy.c_str(), nullptr, 10);
                is_integer = true;
            }
        }
    }
    return status;
}

/// An object of numbers: counts into @p runs (non-negative integers only) or values into @p best; other members are
/// skipped, and so is a value that is not an object.
takt::Status read_number_map(takt::JsonReader& reader, std::map<std::string, std::uint64_t>* const runs,
                               std::map<std::string, double>* const best) noexcept {
    takt::Status status{takt::Status::kOk};
    if (reader.peek() != takt::JsonType::kObject) {
        status = reader.skip_value();
    } else {
        status = takt::for_each_member(reader, [&](const takt::Span<const char> key) noexcept {
            std::string decoded(key.size(), '\0');
            const takt::Result<std::size_t> size{
                takt::unescape(key, takt::Span<char>{decoded.data(), decoded.size()})};
            double value{0.0};
            std::uint64_t integer{0U};
            bool is_integer{false};
            bool ok{false};
            const takt::Status entry{read_number_member(reader, value, integer, is_integer, ok)};
            if (takt::is_ok(entry) && ok && size.has_value()) {
                decoded.resize(size.value());
                if ((runs != nullptr) && is_integer) {
                    (*runs)[decoded] = integer;
                }
                if (best != nullptr) {
                    (*best)[decoded] = value;
                }
            }
            return entry;
        });
    }
    return status;
}

Animations animations_from(const std::string& text, const Animations fallback) noexcept {
    Animations result{fallback};
    if (text == "full") {
        result = Animations::kFull;
    } else if (text == "reduced") {
        result = Animations::kReduced;
    } else if (text == "off") {
        result = Animations::kOff;
    } else {
        // Unknown: keep the default.
    }
    return result;
}

const char* animations_name(const Animations animations) noexcept {
    const char* name{"full"};
    if (animations == Animations::kReduced) {
        name = "reduced";
    } else if (animations == Animations::kOff) {
        name = "off";
    } else {
        // Full.
    }
    return name;
}

/// The file's text, or kNotFound when it does not exist, kInvalidArgument when it holds a NUL, kResourceLimit when it
/// is larger than kMaxFileSize.
takt::Status read_document(const std::string& path, std::string& text) noexcept {
    text.clear();
    takt::Status status{takt::Status::kOutOfRange};
    // Another bordwerk may put a longer file in its place between the two calls: it is read again then.
    for (std::uint32_t attempt{0U}; (attempt < kMaxReads) && (status == takt::Status::kOutOfRange); ++attempt) {
        const takt::Result<std::uint64_t> size{takt::file_size(path.c_str())};
        status = size.status();
        if (takt::is_ok(status) && (size.value() > kMaxFileSize)) {
            status = takt::Status::kResourceLimit;
        }
        if (takt::is_ok(status)) {
            std::string buffer(static_cast<std::size_t>(size.value()) + 1U, '\0');
            const takt::Result<std::size_t> read{
                takt::read_text_file(path.c_str(), takt::Span<char>{buffer.data(), buffer.size()})};
            status = read.status();
            if (read.has_value()) {
                buffer.resize(read.value());
                text = std::move(buffer);
            }
        }
    }
    return status;
}

/// Parses @p text's top-level object, calling @p member for each key. @p line gets the line where it ended.
template <typename Member>
takt::Status parse_object(const std::string& text, const Member& member, std::size_t& line) noexcept {
    takt::JsonReader reader{takt::Span<const char>{text.data(), text.size()}};
    takt::Status status{takt::Status::kInvalidArgument};
    if (reader.peek() == takt::JsonType::kObject) {
        status = takt::for_each_member(reader, [&](const takt::Span<const char> name) noexcept {
            return member(reader, name);
        });
        if (takt::is_ok(status)) {
            status = reader.finish();
        }
    }
    const auto end{text.begin() + static_cast<std::ptrdiff_t>(std::min(reader.position(), text.size()))};
    line = static_cast<std::size_t>(std::count(text.begin(), end, '\n')) + 1U;
    return status;
}

/// A missing file is not an error: nothing is parsed and @p parse never runs. @p problem: see load_settings().
template <typename Parse>
takt::Status load(const std::string& path, const Parse& parse, std::string* const problem) noexcept {
    std::string text{};
    std::string what{};
    takt::Status status{read_document(path, text)};
    if (status == takt::Status::kNotFound) {
        status = takt::Status::kOk;
    } else if (takt::is_ok(status)) {
        std::size_t line{1U};
        if (!takt::is_ok(parse_object(text, parse, line))) {
            status = takt::Status::kInvalidArgument;
            what = "line " + std::to_string(line) + " is not valid JSON";
        }
    } else if (status == takt::Status::kInvalidArgument) {
        what = "it is no text file in UTF-8";
    } else if (status == takt::Status::kResourceLimit) {
        what = "it is larger than 4 MiB";
    } else {
        what = takt::to_string(status);  // Unreadable: reported as it is.
    }
    if ((problem != nullptr) && !takt::is_ok(status)) {
        *problem = what;
    }
    return status;
}

void write_list(takt::JsonWriter& writer, const char* const key, const std::vector<std::string>& list) noexcept {
    writer.key(key);
    writer.begin_array();
    for (const std::string& item : list) {
        writer.string(item);
    }
    writer.end_array();
}

double clamp_for_json(const double value) noexcept {
    constexpr double kLimit{9.0e18};
    double result{0.0};
    if (!std::isnan(value)) {
        result = std::fmax(-kLimit, std::fmin(kLimit, value));
    }
    return result;
}

/// mkdir -p of the directories above @p path. @return the one that holds it.
std::string make_parents(const std::string& path) noexcept {
    std::string dir{};
    for (std::size_t i{1U}; i < path.size(); ++i) {
        if (path[i] == '/') {
            dir.assign(path, 0U, i);
            // An existing directory answers kAlreadyExists; a real problem shows when the file is written.
            static_cast<void>(takt::create_directory(dir.c_str(), kDirectoryMode));
        }
    }
    return dir;
}

/// Writes a document into a buffer that grows until it fits.
template <typename Build>
takt::Status write_document(const std::string& path, const Build& build) noexcept {
    static_cast<void>(make_parents(path));  // a real problem shows when the file is written
    std::string file{};  // where a link points to: the rename at the end must not replace the link
    const takt::Status followed{fs::follow_links(path, file)};
    if (!takt::is_ok(followed)) {
        return followed;
    }
    std::vector<char> buffer(4096U);
    takt::Status status{takt::Status::kOutOfRange};
    std::size_t size{0U};
    // Bounded: the buffer grows fourfold each round, up to kMaxDocument.
    while ((status == takt::Status::kOutOfRange) && (buffer.size() <= kMaxDocument)) {
        takt::JsonWriter writer{takt::Span<char>{buffer.data(), buffer.size()}};
        build(writer);
        const takt::Result<std::size_t> result{writer.finish()};
        status = result.status();
        if (result.has_value()) {
            size = result.value();
        } else if (status == takt::Status::kOutOfRange) {
            buffer.resize(buffer.size() * 4U);
        } else {
            // A writer misuse: not possible with these documents.
        }
    }
    if (takt::is_ok(status)) {
        status = takt::write_file_atomically(
            file.c_str(), takt::Span<const std::uint8_t>{reinterpret_cast<const std::uint8_t*>(buffer.data()), size},
            kFileMode);
    }
    return status;
}

}  // namespace

namespace {

/// An environment variable's value; empty when unset.
std::string environment(const char* const name) noexcept {
    // bordwerk reads the environment on the UI thread before it starts workers.
    const char* const value{std::getenv(name)};  // NOLINT(concurrency-mt-unsafe): before the workers start
    return (value != nullptr) ? std::string{value} : std::string{};
}

std::string sanitised(const std::string& app_name) noexcept {
    std::string name{};
    for (const char c : app_name) {
        const bool lower{(c >= 'a') && (c <= 'z')};
        const bool upper{(c >= 'A') && (c <= 'Z')};
        const bool other{((c >= '0') && (c <= '9')) || (c == '-') || (c == '_')};
        if (upper) {
            name.push_back(static_cast<char>(c - 'A' + 'a'));
        } else if (lower || other) {
            name.push_back(c);
        } else {
            name.push_back('-');
        }
    }
    return name;
}

}  // namespace

takt::Status data_directory(const std::string& app_name, const char* const kind, std::string& out) noexcept {
    const std::string_view which{(kind != nullptr) ? kind : ""};
    const bool config{which == "config"};
    takt::Status status{(config || (which == "state")) ? takt::Status::kOk : takt::Status::kInvalidArgument};
    if (takt::is_ok(status)) {
        std::string base{environment(config ? "XDG_CONFIG_HOME" : "XDG_STATE_HOME")};
        if (base.empty()) {
            const std::string home{environment("HOME")};
            if (home.empty()) {
                status = takt::Status::kNotFound;
            } else {
                base = home + (config ? "/.config" : "/.local/state");
            }
        }
        if (takt::is_ok(status)) {
            out = base + "/bordwerk/" + sanitised(app_name);
        }
    }
    return status;
}

takt::Status load_settings(const std::string& path, Settings& out, std::string* const problem) noexcept {
    Settings fresh{};
    const auto read_member = [&](takt::JsonReader& reader, const takt::Span<const char> name) noexcept {
        takt::Status member{takt::Status::kOk};
        if (is_name(name, "theme")) {
            member = read_string_member(reader, fresh.theme);
        } else if (is_name(name, "animations")) {
            std::string text{};
            member = read_string_member(reader, text);
            fresh.animations = animations_from(text, fresh.animations);
        } else if (is_name(name, "badges")) {
            member = read_bool_member(reader, fresh.badges);
        } else if (is_name(name, "show_title")) {
            member = read_bool_member(reader, fresh.show_title);
        } else if (is_name(name, "show_hidden")) {
            member = read_bool_member(reader, fresh.show_hidden);
        } else if (is_name(name, "mouse")) {
            member = read_bool_member(reader, fresh.mouse);
        } else if (is_name(name, "log_panel")) {
            member = read_bool_member(reader, fresh.log_panel);
        } else if (is_name(name, "bookmarks")) {
            member = read_string_list(reader, fresh.bookmarks);
        } else if (is_name(name, "dashboard")) {
            member = read_string_list(reader, fresh.dashboard);
        } else {
            member = reader.skip_value();
        }
        return member;
    };
    const takt::Status status{load(path, read_member, problem)};
    out = takt::is_ok(status) ? std::move(fresh) : decltype(fresh){};
    return status;
}

takt::Status load_state(const std::string& path, State& out, std::string* const problem) noexcept {
    State fresh{};
    const auto read_member = [&](takt::JsonReader& reader, const takt::Span<const char> name) noexcept {
        takt::Status member{takt::Status::kOk};
        if (is_name(name, "last_directory")) {
            member = read_string_member(reader, fresh.last_directory);
        } else if (is_name(name, "unlocked")) {
            member = read_string_list(reader, fresh.unlocked);
        } else if (is_name(name, "command_runs")) {
            member = read_number_map(reader, &fresh.command_runs, nullptr);
        } else if (is_name(name, "milestone_best")) {
            member = read_number_map(reader, nullptr, &fresh.milestone_best);
        } else {
            member = reader.skip_value();
        }
        return member;
    };
    const takt::Status status{load(path, read_member, problem)};
    out = takt::is_ok(status) ? std::move(fresh) : decltype(fresh){};
    return status;
}

namespace {

/// The value to write: the one that was changed here, else the one in the file.
template <typename T>
[[nodiscard]] T merged(const T& base, const T& now, const T& saved) noexcept {
    return (now == base) ? saved : now;
}

[[nodiscard]] bool holds(const std::vector<std::string>& list, const std::string& item) noexcept {
    return std::find(list.begin(), list.end(), item) != list.end();
}

/// The list in the file, without what was taken away here, and with what was added here at its end.
[[nodiscard]] std::vector<std::string> merged_list(const std::vector<std::string>& base,
                                                   const std::vector<std::string>& now,
                                                   const std::vector<std::string>& saved) noexcept {
    if (saved == base) {
        return now;  // nobody else changed it: as it is here, in its order
    }
    std::vector<std::string> result{};
    for (const std::string& item : saved) {
        if (holds(now, item) || !holds(base, item)) {
            result.push_back(item);
        }
    }
    for (const std::string& item : now) {
        if (!holds(base, item) && !holds(result, item)) {
            result.push_back(item);
        }
    }
    return result;
}

}  // namespace

bool operator==(const Settings& a, const Settings& b) noexcept {
    return (a.theme == b.theme) && (a.animations == b.animations) && (a.badges == b.badges) &&
           (a.show_title == b.show_title) && (a.show_hidden == b.show_hidden) && (a.mouse == b.mouse) &&
           (a.log_panel == b.log_panel) && (a.bookmarks == b.bookmarks) && (a.dashboard == b.dashboard);
}

bool operator==(const State& a, const State& b) noexcept {
    const auto same_best = [](const auto& x, const auto& y) {
        return (x.first == y.first) && !(x.second < y.second) && !(y.second < x.second);
    };
    const auto& best_a{a.milestone_best};
    const auto& best_b{b.milestone_best};
    return (a.command_runs == b.command_runs) && (a.unlocked == b.unlocked) &&
           (a.last_directory == b.last_directory) &&
           std::equal(best_a.begin(), best_a.end(), best_b.begin(), best_b.end(), same_best);
}

Settings merge_settings(const Settings& base, const Settings& now, const Settings& saved) noexcept {
    Settings result{};
    result.theme = merged(base.theme, now.theme, saved.theme);
    result.animations = merged(base.animations, now.animations, saved.animations);
    result.badges = merged(base.badges, now.badges, saved.badges);
    result.show_title = merged(base.show_title, now.show_title, saved.show_title);
    result.show_hidden = merged(base.show_hidden, now.show_hidden, saved.show_hidden);
    result.mouse = merged(base.mouse, now.mouse, saved.mouse);
    result.log_panel = merged(base.log_panel, now.log_panel, saved.log_panel);
    result.bookmarks = merged_list(base.bookmarks, now.bookmarks, saved.bookmarks);
    result.dashboard = merged(base.dashboard, now.dashboard, saved.dashboard);  // an order: it is one choice
    return result;
}

State merge_state(const State& base, const State& now, const State& saved) noexcept {
    State result{saved};
    for (const auto& [name, runs] : now.command_runs) {
        const auto before{base.command_runs.find(name)};
        const std::uint64_t known{(before == base.command_runs.end()) ? 0U : before->second};
        result.command_runs[name] += (runs > known) ? (runs - known) : 0U;
    }
    for (const auto& [name, best] : now.milestone_best) {
        const auto before{base.milestone_best.find(name)};
        const auto other{result.milestone_best.find(name)};
        if (other == result.milestone_best.end()) {
            result.milestone_best[name] = best;
        } else if (before == base.milestone_best.end()) {
            other->second = best;
        } else if (best > before->second) {  // better is where it moved to: up or down, depending on the milestone
            other->second = std::max(best, other->second);
        } else if (best < before->second) {
            other->second = std::min(best, other->second);
        } else {
            // Not changed here: what the file says stays.
        }
    }
    result.unlocked = merged_list(base.unlocked, now.unlocked, saved.unlocked);
    result.last_directory = merged(base.last_directory, now.last_directory, saved.last_directory);
    return result;
}

takt::Status set_aside(const std::string& path, std::string& name) noexcept {
    takt::Status status{takt::Status::kAlreadyExists};
    for (std::size_t i{1U}; (i <= kMaxAside) && (status == takt::Status::kAlreadyExists); ++i) {
        name = path + ".bad" + ((i == 1U) ? std::string{} : std::to_string(i));
        status = fs::rename_entry(path, name);
    }
    return status;
}

namespace {

/// update_settings() and update_state().
template <typename Data, typename Load, typename Merge, typename Save>
[[nodiscard]] takt::Status update(const std::string& link, const Data& now, Data& known, std::string* const aside,
                                    const Load& load, const Merge& merge, const Save& save) noexcept {
    if (aside != nullptr) {
        aside->clear();
    }
    if (now == known) {
        return takt::Status::kOk;
    }
    // Closing a window with two instances in it ends both at once: the second must see what the first has written. Where
    // there are no locks, or somebody holds it for too long, saving goes first.
    static_cast<void>(make_parents(link));
    std::string path{};  // the file itself: it is read, set aside and written, and a link to it stays
    const takt::Status followed{fs::follow_links(link, path)};
    if (!takt::is_ok(followed)) {
        return followed;
    }
    const fs::DirectoryLock lock{make_parents(path), kLockWait};
    Data document{now};
    std::string other_name{};
    const takt::Result<bool> exists{takt::file_exists(path.c_str())};
    if (exists.has_value() && exists.value()) {
        Data saved{};
        if (load(path, saved, nullptr) == takt::Status::kOk) {
            document = merge(known, now, saved);
        } else {
            const takt::Status moved{set_aside(path, other_name)};
            if (moved != takt::Status::kOk) {
                return moved;
            }
        }
    }
    const takt::Status status{save(path, document)};
    if (status == takt::Status::kOk) {
        known = now;
        if (aside != nullptr) {
            *aside = other_name;
        }
    } else if (!other_name.empty()) {
        // Ignored: it keeps the other name then, and the first problem is told.
        static_cast<void>(fs::rename_entry(other_name, path));
    } else {
        // Nothing has changed.
    }
    return status;
}

}  // namespace

takt::Status update_settings(const std::string& path, const Settings& now, Settings& known,
                               std::string* const aside) noexcept {
    return update(path, now, known, aside, load_settings, merge_settings, save_settings);
}

takt::Status update_state(const std::string& path, const State& now, State& known,
                            std::string* const aside) noexcept {
    return update(path, now, known, aside, load_state, merge_state, save_state);
}

takt::Status save_settings(const std::string& path, const Settings& settings) noexcept {
    return write_document(path, [&](takt::JsonWriter& writer) noexcept {
        writer.begin_object();
        writer.key("theme");
        writer.string(settings.theme);
        writer.key("animations");
        writer.string(animations_name(settings.animations));
        writer.key("badges");
        writer.boolean(settings.badges);
        writer.key("show_title");
        writer.boolean(settings.show_title);
        writer.key("show_hidden");
        writer.boolean(settings.show_hidden);
        writer.key("mouse");
        writer.boolean(settings.mouse);
        writer.key("log_panel");
        writer.boolean(settings.log_panel);
        write_list(writer, "bookmarks", settings.bookmarks);
        write_list(writer, "dashboard", settings.dashboard);
        writer.end_object();
    });
}

takt::Status save_state(const std::string& path, const State& state) noexcept {
    return write_document(path, [&](takt::JsonWriter& writer) noexcept {
        writer.begin_object();
        writer.key("command_runs");
        writer.begin_object();
        for (const auto& entry : state.command_runs) {
            writer.key(entry.first);
            writer.unsigned_number(entry.second);
        }
        writer.end_object();
        writer.key("milestone_best");
        writer.begin_object();
        for (const auto& entry : state.milestone_best) {
            writer.key(entry.first);
            const double value{clamp_for_json(entry.second)};
            writer.number(value, (std::fabs(value) < 9.0e12) ? 6U : 0U);
        }
        writer.end_object();
        write_list(writer, "unlocked", state.unlocked);
        writer.key("last_directory");
        writer.string(state.last_directory);
        writer.end_object();
    });
}

}  // namespace bord::app
