/// @file files.cpp
/// @brief The two-pane file manager scene. Every file system call runs on a worker (listing, preview, operations);
/// the state lives in a Session held by shared_ptr, so a job that ends after the scene is gone is harmless.

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "app/scenes/run_state.hpp"
#include "takt/containers/span.hpp"
#include "takt/core/status.hpp"
#include "takt/time/clock.hpp"
#include "bord/app/app.hpp"
#include "bord/app/clock.hpp"
#include "bord/app/scenes.hpp"
#include "bord/fs/file_ops.hpp"
#include "bord/host/registry.hpp"
#include "bord/term/event.hpp"
#include "bord/ui/canvas.hpp"
#include "bord/ui/chart.hpp"
#include "bord/ui/chrome.hpp"
#include "bord/ui/layout.hpp"
#include "bord/ui/list.hpp"
#include "bord/ui/sprite.hpp"
#include "bord/ui/table.hpp"
#include "bord/ui/text.hpp"
#include "bord/ui/text_input.hpp"

namespace bord::app {

static_assert(std::atomic<std::uint32_t>::is_always_lock_free);
namespace {

using namespace std::chrono_literals;

constexpr std::size_t kPreviewBytes{65536U};
constexpr std::size_t kMaxPreviewLines{400U};
constexpr std::size_t kMaxListedPaths{500U};  ///< named by a confirmation, which scrolls; more are counted
constexpr std::size_t kMaxPreviewColumns{100U};
/// How long the cursor rests on a picture before it is decoded for the preview.
constexpr takt::Duration kPreviewRest{150ms};
constexpr std::size_t kMinFilterWidth{8U};  ///< cells the filter's text keeps next to the number of marks
/// How long the rows of the directory shown before stay in sight while another one is read.
constexpr takt::Duration kOldRowsTime{150ms};
constexpr std::string_view kLogPrefix{"[files] "};
constexpr std::string_view kReadOnlyText{"Read-only file manager: copy, move, rename, new folder and delete are off"};
constexpr std::string_view kParent{".."};

[[nodiscard]] std::uint16_t clamp16(const std::size_t value) noexcept {
    return static_cast<std::uint16_t>(std::min<std::size_t>(value, 65535U));
}

[[nodiscard]] std::string lower_ascii(std::string_view text) noexcept {
    std::string out{text};
    for (char& c : out) {
        if ((c >= 'A') && (c <= 'Z')) {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return out;
}

[[nodiscard]] std::string base_name(const std::string& path) noexcept {
    const std::size_t slash{path.find_last_of('/')};
    return (slash == std::string::npos) ? path : path.substr(slash + 1U);
}

[[nodiscard]] bool is_image_path(const std::string& path) noexcept {
    const std::size_t dot{path.find_last_of('.')};
    if (dot == std::string::npos) {
        return false;
    }
    const std::string ext{lower_ascii(path.substr(dot))};
    const std::array<std::string_view, 7> extensions{".png", ".jpg", ".jpeg", ".gif", ".bmp", ".ppm", ".pgm"};
    if (ext == ".pnm") {
        return true;
    }
    return std::find(extensions.begin(), extensions.end(), std::string_view{ext}) != extensions.end();
}

[[nodiscard]] bool is_directory_like(const fs::Entry& entry) noexcept {
    return (entry.type == fs::EntryType::kDirectory) || ((entry.type == fs::EntryType::kSymlink) && entry.link_to_directory);
}

// --- A pane --------------------------------------------------------------------------------------------------------

struct Pane final {
    std::string directory{};
    std::vector<fs::Entry> entries{};  ///< with ".." first (except at "/")
    std::vector<std::size_t> view{};   ///< indices of the visible entries
    std::vector<std::vector<std::string>> rows{};
    std::set<std::string> marks{};
    std::string filter{};
    std::string error{};
    std::string select_name{};  ///< where the cursor goes when the listing arrives; empty: it stays where the user is
    ui::ListState list{};
    ui::Rect list_view{};  ///< the rows of the table, in screen coordinates
    ui::Rect area{};       ///< the whole panel, in screen coordinates
    fs::SortKey sort{fs::SortKey::kName};
    bool descending{false};
    bool loading{false};
    std::atomic<std::uint32_t> generation{0U};  ///< of the listing that is wanted; an older one is not read any more
    /// The rows of the directory shown before, to look at only: reading another one mostly takes less than a frame, and
    /// a pane that is empty in between flickers. No key acts on them.
    std::vector<std::vector<std::string>> old_rows{};
    ui::ListState old_list{};
    takt::TimePoint old_rows_until{};

    /// Whether old_rows are drawn instead of rows.
    [[nodiscard]] bool shows_old_rows() const noexcept {
        return loading && !old_rows.empty() && (takt::MonotonicClock::now() < old_rows_until);
    }

    [[nodiscard]] const fs::Entry* selected() const noexcept {
        return (list.selected < view.size()) ? &entries[view[list.selected]] : nullptr;
    }

    /// Rebuilds the visible entries and their table rows. The cursor stays on its entry.
    void rebuild() noexcept { rebuild((selected() != nullptr) ? std::string{selected()->name} : std::string{}); }

    /// The same, but the cursor goes to the entry @p name. When that is not there it stays on its row.
    void rebuild(const std::string& name) noexcept {
        const std::string needle{lower_ascii(filter)};
        view.clear();
        rows.clear();
        for (std::size_t i{0U}; i < entries.size(); ++i) {
            const fs::Entry& e{entries[i]};
            if ((e.name != kParent) && !needle.empty() && (lower_ascii(e.name).find(needle) == std::string::npos)) {
                continue;
            }
            view.push_back(i);
            rows.push_back(make_row(e));
        }
        for (std::size_t i{0U}; (i < view.size()) && !name.empty(); ++i) {
            if (entries[view[i]].name == name) {
                list.selected = i;
                break;
            }
        }
        list.clamp(view.size(), std::max<std::uint16_t>(list_view.height, 1U));
    }

    /// Shows @p fresh in place of the entries. The name to keep the cursor on is read from the old rows before they go:
    /// their indices mean nothing in the new entries. Marks on files that are not among them any more (gone, or hidden
    /// now) go too: they would still be counted, but not be acted on.
    void replace_entries(std::vector<fs::Entry> fresh) noexcept {
        std::string name{std::move(select_name)};
        select_name.clear();
        if (name.empty() && (selected() != nullptr)) {
            name = selected()->name;
        }
        std::set<std::string> listed{};
        for (const fs::Entry& e : fresh) {
            if (marks.count(e.name) != 0U) {
                listed.insert(e.name);
            }
        }
        marks = std::move(listed);
        view.clear();
        old_rows.clear();
        entries = std::move(fresh);
        rebuild(name);
    }

    /// Takes the entries away while another directory is read: no key may act on them under the new directory's path.
    void clear_entries() noexcept {
        if (!rows.empty()) {
            old_rows = std::move(rows);
            old_list = list;
            old_rows_until = takt::MonotonicClock::now() + kOldRowsTime;
        }
        entries.clear();
        view.clear();
        rows.clear();
        list = ui::ListState{};
    }

    [[nodiscard]] std::vector<std::string> make_row(const fs::Entry& e) const noexcept {
        std::string name{marks.count(e.name) != 0U ? "\xE2\x9C\x93" : " "};
        name += e.name;
        if (e.type == fs::EntryType::kDirectory) {
            name += '/';
        } else if (e.type == fs::EntryType::kSymlink) {
            name += '@';
        } else if (e.executable) {
            name += '*';
        }
        const bool dir{is_directory_like(e)};
        std::string size{dir ? "<dir>" : fs::format_size(e.size)};
        std::string modified{(e.name == kParent) ? std::string{} : format_local_time(e.modified)};
        return std::vector<std::string>{std::move(name), std::move(size), std::move(modified)};
    }
};

struct Listing final {
    std::vector<fs::Entry> entries{};
    takt::Status status{takt::Status::kOk};
};

void request_listing(App& app, const std::shared_ptr<Pane>& pane) noexcept {
    const std::uint32_t generation{pane->generation.load() + 1U};
    pane->generation.store(generation);
    pane->loading = true;
    pane->error.clear();
    const std::string directory{pane->directory};
    const bool hidden{app.settings().show_hidden};
    const fs::SortKey key{pane->sort};
    const bool descending{pane->descending};
    Workers* const workers{&app.workers()};
    const takt::Status submitted{workers->submit([workers, pane, generation, directory, hidden, key, descending]() {
        if (pane->generation.load() != generation) {
            return;  // it waited for a worker, and another one is wanted by now
        }
        auto result{std::make_shared<Listing>()};
        result->status = fs::list_directory(directory, hidden, result->entries);
        if ((result->status == takt::Status::kOk) || (result->status == takt::Status::kResourceLimit)) {
            fs::sort_entries(result->entries, key, descending);
        }
        workers->post([pane, generation, result]() {
            if (pane->generation.load() != generation) {
                return;
            }
            pane->loading = false;
            std::vector<fs::Entry> fresh{};
            fresh.reserve(result->entries.size() + 1U);
            if (pane->directory != "/") {
                fs::Entry up{};
                up.name = std::string{kParent};
                up.type = fs::EntryType::kDirectory;
                fresh.push_back(std::move(up));
            }
            if (result->status == takt::Status::kOk) {
                pane->error.clear();
            } else if (result->status == takt::Status::kResourceLimit) {
                pane->error = "Too many entries: showing the first ones";
            } else {
                pane->error = std::string{"Cannot read: "} + takt::to_string(result->status);
                result->entries.clear();
            }
            for (fs::Entry& e : result->entries) {
                fresh.push_back(std::move(e));
            }
            pane->replace_entries(std::move(fresh));
        });
    })};
    if (submitted != takt::Status::kOk) {
        pane->loading = false;
        pane->error = std::string{"Cannot list: "} + takt::to_string(submitted);
    }
}

// --- Preview -------------------------------------------------------------------------------------------------------

struct Preview final {
    std::string path{};
    std::string next_path{};       ///< what the cursor is on, while a picture waits for it to rest there
    takt::TimePoint next_since{};
    std::atomic<std::uint32_t> generation{0U};  ///< of the preview that is wanted; an older one is not made any more
    bool loading{false};
    bool binary{false};
    bool directory{false};
    bool image{false};
    std::uint64_t size{0U};
    std::vector<std::string> lines{};
    std::string error{};
    ui::Sprite sprite{};
    std::uint16_t columns{40U};  ///< the room for it, at the last draw
    std::uint16_t rows{20U};
    std::uint16_t made_columns{0U};  ///< the room it was made for
    std::uint16_t made_rows{0U};
};

struct PreviewResult final {
    std::vector<std::string> lines{};
    std::string error{};
    bool binary{false};
    bool image{false};
    ui::Sprite sprite{};
};

void split_preview_lines(const std::string& text, std::vector<std::string>& lines) noexcept {
    std::string current{};
    for (const char c : text) {
        if (lines.size() >= kMaxPreviewLines) {
            return;
        }
        if (c == '\n') {
            lines.push_back(current);
            current.clear();
        } else if (c == '\t') {
            current += "    ";
        } else if (c == '\r') {
            continue;
        } else if ((static_cast<unsigned char>(c) < 0x20U) || (c == 0x7F)) {
            current += '.';
        } else {
            current += c;
        }
    }
    if (!current.empty() && (lines.size() < kMaxPreviewLines)) {
        lines.push_back(current);
    }
}

void request_preview(App& app, const std::shared_ptr<Preview>& preview, const fs::Entry* entry,
                     const std::string& path) noexcept {
    preview->path = path;
    preview->made_columns = preview->columns;
    preview->made_rows = preview->rows;
    const std::uint32_t generation{preview->generation.load() + 1U};
    preview->generation.store(generation);
    preview->lines.clear();
    preview->error.clear();
    preview->sprite.clear();
    preview->binary = false;
    preview->image = false;
    preview->directory = false;
    preview->loading = false;
    if ((entry == nullptr) || path.empty()) {
        return;
    }
    preview->size = entry->size;
    if (is_directory_like(*entry)) {
        preview->directory = true;
        return;
    }
    preview->loading = true;
    ui::ImageFit fit{};
    fit.columns = preview->columns;
    fit.rows = preview->rows;
    fit.first_frame_only = true;
    const bool image{is_image_path(path)};
    Workers* const workers{&app.workers()};
    const takt::Status submitted{workers->submit([workers, preview, generation, path, fit, image]() {
        if (preview->generation.load() != generation) {
            return;  // it waited for a worker, and the cursor is somewhere else by now
        }
        auto result{std::make_shared<PreviewResult>()};
        if (image) {
            const takt::Status st{ui::sprite_from_image(path.c_str(), fit, result->sprite)};
            if (st == takt::Status::kOk) {
                result->image = true;
            } else {
                result->error = std::string{"Cannot read picture: "} + takt::to_string(st);
            }
        } else {
            std::string head{};
            bool binary{false};
            const takt::Status st{fs::read_head(path, kPreviewBytes, head, binary)};
            if (st != takt::Status::kOk) {
                result->error = std::string{"Cannot read: "} + takt::to_string(st);
            } else if (binary) {
                result->binary = true;
            } else {
                split_preview_lines(head, result->lines);
            }
        }
        workers->post([preview, generation, result]() {
            if (preview->generation.load() != generation) {
                return;
            }
            preview->loading = false;
            preview->binary = result->binary;
            preview->image = result->image;
            preview->error = result->error;
            preview->lines = std::move(result->lines);
            preview->sprite = std::move(result->sprite);
        });
    })};
    if (submitted != takt::Status::kOk) {
        preview->loading = false;
        preview->error = std::string{"Cannot preview: "} + takt::to_string(submitted);
    }
}

// --- Operations ----------------------------------------------------------------------------------------------------

enum class Op : std::uint8_t { kCopy, kMove, kTrash, kDelete, kMkdir, kRename };

struct Job final {
    Op op{Op::kCopy};
    std::vector<std::string> paths{};
    std::string dest{};    ///< copy and move: the target directory; rename: the new path
};

/// What the worker found; written by the worker only, read on the UI thread after the job's done post.
struct Outcome final {
    std::size_t ok{0U};
    std::size_t failed{0U};
    std::size_t left_out{0U};  ///< entries that a copy or a delete went past: mount points, FIFOs, links on FAT
    bool lost{false};          ///< the new files lack something of the old ones, more than permissions
    std::string first_error{};
    std::vector<std::string> unsupported{};
};

[[nodiscard]] const char* verb_past(const Op op) noexcept {
    switch (op) {
        case Op::kCopy:
            return "Copied";
        case Op::kMove:
            return "Moved";
        case Op::kTrash:
            return "Trashed";
        case Op::kDelete:
            return "Deleted";
        case Op::kMkdir:
            return "Created";
        case Op::kRename:
            return "Renamed";
    }
    return "Done";
}

[[nodiscard]] takt::Status run_one(const Job& job, const std::string& path, const fs::OpContext& context,
                                     Outcome& outcome) noexcept {
    switch (job.op) {
        case Op::kCopy:
            return fs::copy_entry(path, fs::join(job.dest, base_name(path)), context);
        case Op::kMove:
            return fs::move_entry(path, fs::join(job.dest, base_name(path)), context);
        case Op::kTrash: {
            std::string trashed{};
            const takt::Status st{fs::move_to_trash(path, trashed)};
            if (st == takt::Status::kNotSupported) {
                outcome.unsupported.push_back(path);
            }
            return st;
        }
        case Op::kDelete:
            return fs::remove_entry(path, context);
        case Op::kMkdir:
            return fs::make_directory(path);
        case Op::kRename:
            return fs::rename_entry(path, job.dest);
    }
    return takt::Status::kInvalidArgument;
}

/// Why @p op failed for @p path with @p status, for the user. @p kept: a move left part of it where it was.
[[nodiscard]] std::string failure_text(const Op op, const std::string& path, const takt::Status status,
                                       const bool kept) noexcept {
    if (kept && (status == takt::Status::kPermissionDenied)) {
        return "not all of it could be moved (see the log)";
    }
    const bool takes_away{(op == Op::kMove) || (op == Op::kTrash) || (op == Op::kDelete)};
    if (takes_away && (status == takt::Status::kPermissionDenied) && fs::is_mount_point(path)) {
        return "a mounted file system, left alone";
    }
    return takt::to_string(status);
}

/// On a worker: the paths one after the other. @p cancel (the dialog's Cancel, or bordwerk is quitting: D-16) stops the one
/// at work too.
[[nodiscard]] takt::Status execute_job(const Job& job, Outcome& outcome, host::Output& out,
                                         const host::CancelToken& cancel) noexcept {
    bool kept{false};
    fs::OpContext context{};
    context.cancel = &cancel.flag();
    context.progress = [&](std::uint64_t /*done*/, std::uint64_t /*total*/, std::string_view current) {
        constexpr std::string_view kNotKept{"not kept: "};
        const bool stays{current.substr(0U, 5U) == "kept:"};
        const bool skipped{current.substr(0U, 8U) == "skipped:"};
        const bool lacks{current.substr(0U, kNotKept.size()) == kNotKept};
        kept = kept || stays;
        outcome.left_out += skipped ? 1U : 0U;
        // Many file systems have no permissions of their own; that is worth a line in the log, not a message.
        outcome.lost = outcome.lost || (lacks && (current.substr(kNotKept.size(), 12U) != "permissions:"));
        if (stays || lacks || skipped) {
            out.line("warning: " + std::string{current});  // names a level, so the log shows it (D-13)
        }
    };
    const std::size_t total{job.paths.size()};
    takt::Status result{takt::Status::kOk};
    for (std::size_t i{0U}; i < total; ++i) {
        if (cancel.cancelled()) {
            result = takt::Status::kInterrupted;
            break;
        }
        kept = false;
        const std::string& path{job.paths[i]};
        out.progress(static_cast<float>(i) / static_cast<float>(total), base_name(path));
        const takt::Status st{run_one(job, path, context, outcome)};
        if (st == takt::Status::kOk) {
            ++outcome.ok;
            out.line(std::string{verb_past(job.op)} + ": " + path);
        } else if ((job.op == Op::kTrash) && (st == takt::Status::kNotSupported)) {
            out.line("cannot trash (other file system): " + path);
        } else if (st == takt::Status::kInterrupted) {
            result = st;
            break;
        } else {
            ++outcome.failed;
            const std::string reason{failure_text(job.op, path, st, kept)};
            if (outcome.first_error.empty()) {
                outcome.first_error = base_name(path) + ": " + reason;
            }
            std::string line{"failed: " + path + ": "};
            line += reason;
            out.line(line);
        }
    }
    out.progress(1.0F, {});
    return result;
}

[[nodiscard]] std::string list_paths(const std::vector<std::string>& paths) noexcept {
    std::string text{};
    for (std::size_t i{0U}; (i < paths.size()) && (i < kMaxListedPaths); ++i) {
        text += "  " + paths[i] + "\n";
    }
    if (paths.size() > kMaxListedPaths) {
        text += "  and " + std::to_string(paths.size() - kMaxListedPaths) + " more\n";
    }
    return text;
}

struct Target final {
    std::string name{};
    std::string path{};
    bool directory{false};
};

[[nodiscard]] std::vector<Target> collect_targets(const Pane& pane) noexcept {
    std::vector<Target> targets{};
    for (const fs::Entry& e : pane.entries) {
        if ((e.name != kParent) && (pane.marks.count(e.name) != 0U)) {
            targets.push_back(Target{e.name, fs::join(pane.directory, e.name), is_directory_like(e)});
        }
    }
    if (targets.empty()) {
        const fs::Entry* const e{pane.selected()};
        if ((e != nullptr) && (e->name != kParent)) {
            targets.push_back(Target{e->name, fs::join(pane.directory, e->name), is_directory_like(*e)});
        }
    }
    return targets;
}

// --- The session ---------------------------------------------------------------------------------------------------

enum class Modal : std::uint8_t { kNone, kConfirm, kInput, kProgress, kBookmarks, kActions };
enum class Confirm : std::uint8_t { kRun, kPermanent, kAction };
enum class SortCycle : std::uint8_t { kName, kSize, kModified, kExtension };

[[nodiscard]] fs::SortKey next_key(const fs::SortKey key) noexcept {
    switch (key) {
        case fs::SortKey::kName:
            return fs::SortKey::kSize;
        case fs::SortKey::kSize:
            return fs::SortKey::kModified;
        case fs::SortKey::kModified:
            return fs::SortKey::kExtension;
        case fs::SortKey::kExtension:
            break;
    }
    return fs::SortKey::kName;
}

[[nodiscard]] const char* key_name(const fs::SortKey key) noexcept {
    switch (key) {
        case fs::SortKey::kName:
            return "name";
        case fs::SortKey::kSize:
            return "size";
        case fs::SortKey::kModified:
            return "modified";
        case fs::SortKey::kExtension:
            return "extension";
    }
    return "name";
}

[[nodiscard]] std::uint32_t plain_char(const term::Event& event) noexcept {
    if ((event.type == term::EventType::kKey) && (event.key == term::Key::kChar) &&
        ((event.mods & (term::mod::kCtrl | term::mod::kAlt)) == 0U)) {
        return static_cast<std::uint32_t>(event.ch);
    }
    return 0U;
}

class Session final : public std::enable_shared_from_this<Session> {
public:
    explicit Session(std::string directory) noexcept : start_{std::move(directory)} {
        panes_[0] = std::make_shared<Pane>();
        panes_[1] = std::make_shared<Pane>();
        preview_ = std::make_shared<Preview>();
    }

    void enter(App& app) noexcept {
        read_only_ = app.options().files_read_only;
        opens_title_.clear();
        for (const host::FileActionSpec& spec : app.registry().file_actions()) {
            if (spec.opens) {
                opens_title_ = spec.title;  // what Enter does on a file, for the key bar (D-17)
            }
        }
        if (!initialized_) {
            initialized_ = true;
            std::string dir{start_};
            if (dir.empty()) {
                dir = app.state().last_directory;
            }
            if (dir.empty()) {
                dir = fs::current_directory();
            }
            panes_[0]->directory = fs::normalize(dir, fs::current_directory());
            panes_[1]->directory = fs::normalize(fs::home_directory(), fs::current_directory());
        }
        refresh_all(app);
    }

    void leave(App& app) noexcept { app.state().last_directory = panes_[active_]->directory; }
    void close() noexcept { closed_ = true; }

    /// A dialog (a confirmation naming the paths, a prompt, progress, a list) is open.
    [[nodiscard]] bool modal() const noexcept { return modal_ != Modal::kNone; }

    [[nodiscard]] bool on_event(App& app, const term::Event& event) noexcept {
        if ((event.type == term::EventType::kKey) && ((event.mods & term::mod::kCtrl) != 0U) &&
            (event.key == term::Key::kChar) && (event.ch == U'c')) {
            return false;
        }
        if (modal_ != Modal::kNone) {
            return modal_event(app, event);
        }
        if (filtering_) {
            return filter_event(app, event);
        }
        if (event.type == term::EventType::kMouse) {
            return mouse_event(event);
        }
        if (event.type != term::EventType::kKey) {
            return false;
        }
        return key_event(app, event);
    }

    void update(App& app) noexcept {
        if (!preview_on_) {
            return;
        }
        const Pane& pane{*panes_[active_]};
        const fs::Entry* const entry{pane.selected()};
        std::string path{};
        if ((entry != nullptr) && (entry->name != kParent)) {
            path = fs::join(pane.directory, entry->name);
        }
        const bool picture{is_image_path(path)};
        const bool fits{(preview_->columns == preview_->made_columns) && (preview_->rows == preview_->made_rows)};
        if ((path == preview_->path) && (fits || !picture)) {
            preview_->next_path.clear();
            return;
        }
        if (path != preview_->next_path) {
            preview_->next_path = path;
            preview_->next_since = takt::MonotonicClock::now();
        }
        // Decoding a picture takes a worker for a while: not for each one the cursor passes, nor for each size that a
        // window has while it is dragged.
        if (picture && ((takt::MonotonicClock::now() - preview_->next_since) < kPreviewRest)) {
            app.keep_animating(kPreviewRest);  // for the frame in which it is due
        } else {
            request_preview(app, preview_, entry, path);
        }
    }

    void draw(App& app, ui::Canvas& canvas) noexcept {
        const ui::Theme& theme{app.theme()};
        std::array<ui::Rect, 2> rects{};
        const std::array<ui::Constraint, 2> constraints{ui::Constraint::flex(), ui::Constraint::flex()};
        ui::split_columns(canvas.bounds(), takt::Span<const ui::Constraint>{constraints},
                          takt::Span<ui::Rect>{rects});
        for (std::size_t i{0U}; i < 2U; ++i) {
            if ((i != active_) && preview_on_) {
                draw_preview(canvas, rects[i], theme);
            } else {
                draw_pane(canvas, rects[i], *panes_[i], theme, i == active_, app);
            }
        }
        draw_modal(app, canvas);
    }

    void hints(std::vector<KeyHint>& out) const noexcept {
        out.push_back({"Tab", "Pane"});
        out.push_back({"Enter", opens_title_.empty() ? std::string{"Open"} : ("Open / " + opens_title_)});
        out.push_back({"Space", "Mark"});
        if (!read_only_) {
            out.push_back({"c", "Copy"});
            out.push_back({"m", "Move"});
            out.push_back({"d", "Delete"});
        }
        out.push_back({"a", "Actions"});
        out.push_back({"/", "Filter"});
        out.push_back({"p", "Preview"});
    }

    void all_keys(std::vector<KeyHint>& out) const noexcept {
        out.push_back({"Tab", "Other pane"});
        out.push_back({"Enter/Right", opens_title_.empty() ? std::string{"Open the folder"}
                                                           : ("Open the folder, or on a file: " + opens_title_)});
        out.push_back({"Left/Backspace", "Folder above"});
        out.push_back({"~", "Home folder"});
        out.push_back({"Space", "Mark or unmark"});
        out.push_back({"*", "Turn the marks around"});
        if (!read_only_) {
            out.push_back({"c/F5", "Copy to the other pane"});
            out.push_back({"m/F6", "Move to the other pane"});
            out.push_back({"d/F8/Del", "Delete (to the trash)"});
            out.push_back({"n/F7", "New folder"});
            out.push_back({"R/F2", "Rename"});
        }
        out.push_back({"a", "File actions"});
        out.push_back({"/", "Filter (Esc ends it)"});
        out.push_back({"s", "Sort by the next column"});
        out.push_back({"S", "Turn the order around"});
        out.push_back({".", "Show or hide hidden files"});
        out.push_back({"r", "Read the folders again"});
        out.push_back({"b", "Bookmark this folder"});
        out.push_back({"B", "Bookmarks"});
        out.push_back({"p", "Preview"});
    }

private:
    // --- Navigation ---

    [[nodiscard]] Pane& active() noexcept { return *panes_[active_]; }
    [[nodiscard]] Pane& other() noexcept { return *panes_[1U - active_]; }

    void refresh_all(App& app) noexcept {
        for (const std::shared_ptr<Pane>& pane : panes_) {
            request_listing(app, pane);
        }
        preview_->path = "\x01";  // forces a new preview request
    }

    static void go_to(App& app, const std::shared_ptr<Pane>& pane, const std::string& directory, std::string select) noexcept {
        pane->directory = fs::normalize(directory, pane->directory);
        pane->marks.clear();
        pane->filter.clear();
        pane->clear_entries();
        pane->select_name = std::move(select);
        request_listing(app, pane);
    }

    void go_parent(App& app) noexcept {
        const std::shared_ptr<Pane>& pane{panes_[active_]};
        if (pane->directory == "/") {
            return;
        }
        go_to(app, pane, fs::parent(pane->directory), base_name(pane->directory));
    }

    void open_selected(App& app) noexcept {
        const std::shared_ptr<Pane>& pane{panes_[active_]};
        const fs::Entry* const entry{pane->selected()};
        if (entry == nullptr) {
            return;
        }
        if (entry->name == kParent) {
            go_parent(app);
        } else if (is_directory_like(*entry)) {
            go_to(app, pane, fs::join(pane->directory, entry->name), std::string{});
        } else {
            open_file(app, fs::join(pane->directory, entry->name));
        }
    }

    /// Enter on a file: the host's file action that opens files, if it has one (D-17), on that file alone.
    void open_file(App& app, const std::string& path) noexcept {
        const takt::Span<const host::FileActionSpec> specs{app.registry().file_actions()};
        for (std::size_t i{0U}; i < specs.size(); ++i) {
            if (specs[i].opens) {
                pending_paths_ = {path};
                choose_action(app, i);
                return;
            }
        }
    }

    static void toggle_mark(Pane& pane) noexcept {
        const fs::Entry* const entry{pane.selected()};
        if ((entry == nullptr) || (entry->name == kParent)) {
            return;
        }
        const std::string name{entry->name};
        if (pane.marks.erase(name) == 0U) {
            pane.marks.insert(name);
        }
        pane.rebuild();
        if ((pane.list.selected + 1U) < pane.view.size()) {
            ++pane.list.selected;
            pane.list.clamp(pane.view.size(), std::max<std::uint16_t>(pane.list_view.height, 1U));
        }
    }

    /// Turns around the marks of what the pane shows. What the filter hides keeps its own: it must not be copied, moved
    /// or deleted along with the rest unseen.
    static void invert_marks(Pane& pane) noexcept {
        for (const std::size_t index : pane.view) {
            const fs::Entry& e{pane.entries[index]};
            if ((e.name != kParent) && (pane.marks.erase(e.name) == 0U)) {
                pane.marks.insert(e.name);
            }
        }
        pane.rebuild();
    }

    // --- Events ---

    [[nodiscard]] bool mouse_event(const term::Event& event) noexcept {
        for (std::size_t i{0U}; i < 2U; ++i) {
            Pane& pane{*panes_[i]};
            if (!pane.area.contains(event.x, event.y)) {
                continue;
            }
            if ((event.mouse_action == term::MouseAction::kPress) && (event.mouse_button == term::MouseButton::kLeft)) {
                active_ = i;
            }
            if (i == active_) {
                return ui::list_navigate(pane.list, event, pane.view.size(), pane.list_view);
            }
            return true;
        }
        return false;
    }

    [[nodiscard]] bool key_event(App& app, const term::Event& event) noexcept {
        Pane& pane{active()};
        const term::Key key{event.key};
        if (key == term::Key::kTab) {
            active_ = 1U - active_;
        } else if ((key == term::Key::kEnter) || (key == term::Key::kRight)) {
            open_selected(app);
        } else if ((key == term::Key::kLeft) || (key == term::Key::kBackspace)) {
            go_parent(app);
        } else if (key == term::Key::kF5) {
            begin_operation(app, Op::kCopy);
        } else if (key == term::Key::kF6) {
            begin_operation(app, Op::kMove);
        } else if (key == term::Key::kF7) {
            begin_operation(app, Op::kMkdir);
        } else if ((key == term::Key::kF8) || (key == term::Key::kDelete)) {
            begin_operation(app, Op::kTrash);
        } else if (key == term::Key::kF2) {
            begin_operation(app, Op::kRename);
        } else if (key == term::Key::kEscape) {
            if (pane.filter.empty()) {
                return false;
            }
            pane.filter.clear();
            pane.rebuild();
        } else if ((key == term::Key::kChar) && char_event(app, event)) {
            return true;
        } else {
            return ui::list_navigate(pane.list, event, pane.view.size(), pane.list_view);
        }
        return true;
    }

    [[nodiscard]] bool char_event(App& app, const term::Event& event) noexcept {
        const std::uint32_t ch{plain_char(event)};
        if (ch == 0U) {
            return false;
        }
        Pane& pane{active()};
        switch (ch) {
            case U' ':
                toggle_mark(pane);
                return true;
            case U'*':
                invert_marks(pane);
                return true;
            case U'.':
                app.settings().show_hidden = !app.settings().show_hidden;
                refresh_all(app);
                return true;
            case U's':
            case U'S': {
                if (ch == U's') {
                    pane.sort = next_key(pane.sort);
                } else {
                    pane.descending = !pane.descending;
                }
                request_listing(app, panes_[active_]);
                return true;
            }
            case U'/':
                filtering_ = true;
                filter_input_.set_text(pane.filter);
                return true;
            case U'r':
                refresh_all(app);
                return true;
            case U'b':
                add_bookmark(app);
                return true;
            case U'B':
                modal_ = Modal::kBookmarks;
                bookmark_list_ = ui::ListState{};
                return true;
            case U'~':
                go_to(app, panes_[active_], fs::home_directory(), std::string{});
                return true;
            case U'p':
                preview_on_ = !preview_on_;
                preview_->path = "\x01";
                return true;
            case U'a':
                begin_actions(app);
                return true;
            case U'c':
                begin_operation(app, Op::kCopy);
                return true;
            case U'm':
                begin_operation(app, Op::kMove);
                return true;
            case U'd':
                begin_operation(app, Op::kTrash);
                return true;
            case U'n':
                begin_operation(app, Op::kMkdir);
                return true;
            case U'R':
                begin_operation(app, Op::kRename);
                return true;
            default:
                return false;
        }
    }

    [[nodiscard]] bool filter_event(App& /*app*/, const term::Event& event) noexcept {
        Pane& pane{active()};
        const ui::InputResult result{filter_input_.handle(event)};
        switch (result) {
            case ui::InputResult::kChanged:
                pane.filter = filter_input_.text();
                pane.list.selected = 0U;
                pane.rebuild();
                break;
            case ui::InputResult::kSubmitted:
                filtering_ = false;
                break;
            case ui::InputResult::kCancelled:
                pane.filter.clear();
                pane.rebuild();
                filtering_ = false;
                break;
            case ui::InputResult::kIgnored:
                if ((event.type == term::EventType::kKey) &&
                    ((event.key == term::Key::kUp) || (event.key == term::Key::kDown) ||
                     (event.key == term::Key::kPageUp) || (event.key == term::Key::kPageDown))) {
                    // Ignored: the last one asked.
                    static_cast<void>(ui::list_navigate(pane.list, event, pane.view.size(), pane.list_view));
                }
                break;
            case ui::InputResult::kHandled:
                break;
        }
        return true;
    }

    // --- Bookmarks ---

    void add_bookmark(App& app) noexcept {
        std::vector<std::string>& marks{app.settings().bookmarks};
        const std::string& dir{active().directory};
        if (std::find(marks.begin(), marks.end(), dir) != marks.end()) {
            app.toast("Already bookmarked: " + dir, ToastKind::kInfo);
            return;
        }
        marks.push_back(dir);
        app.toast("Bookmarked " + dir, ToastKind::kGood);
    }

    // --- Modals ---

    [[nodiscard]] bool modal_event(App& app, const term::Event& event) noexcept {
        switch (modal_) {
            case Modal::kConfirm:
                confirm_event(app, event);
                break;
            case Modal::kInput:
                input_event(app, event);
                break;
            case Modal::kProgress:
                progress_event(app, event);
                break;
            case Modal::kBookmarks:
                bookmark_event(app, event);
                break;
            case Modal::kActions:
                actions_event(app, event);
                break;
            case Modal::kNone:
                break;
        }
        return true;
    }

    /// @p selected: the button that Enter chooses until the user picks another.
    void open_confirm(Confirm kind, std::string title, std::string message, std::vector<std::string> buttons,
                      const std::size_t selected = 0U) noexcept {
        confirm_kind_ = kind;
        confirm_title_ = std::move(title);
        confirm_message_ = std::move(message);
        confirm_buttons_ = std::move(buttons);
        dialog_ = ui::DialogState{selected};
        modal_ = Modal::kConfirm;
    }

    void confirm_event(App& app, const term::Event& event) noexcept {
        const int choice{ui::dialog_navigate(dialog_, event, confirm_buttons_.size())};
        if (choice < 0) {
            return;
        }
        modal_ = Modal::kNone;
        const bool yes{choice == 0};
        switch (confirm_kind_) {
            case Confirm::kRun:
                if (yes) {
                    start_flow(app, pending_);
                }
                break;
            case Confirm::kPermanent:
                if (yes) {
                    permanent_.push_back(asking_path_);
                } else {
                    ++skipped_;
                }
                ask_next(app);
                break;
            case Confirm::kAction:
                if (yes) {
                    run_action(app, pending_action_, pending_paths_);
                }
                break;
        }
    }

    void input_event(App& app, const term::Event& event) noexcept {
        const ui::InputResult result{input_.handle(event)};
        if (result == ui::InputResult::kCancelled) {
            modal_ = Modal::kNone;
        } else if ((result == ui::InputResult::kSubmitted) && input_shown_) {
            accept_input(app);
        } else {
            // Typing, or a window too small to show what was typed.
        }
    }

    void progress_event(App& app, const term::Event& event) noexcept {
        if (event.type != term::EventType::kKey) {
            return;
        }
        ui::DialogState state{};
        if ((ui::dialog_navigate(state, event, 1U) >= 0) && state_ && state_->running) {
            const std::shared_ptr<detail::RunState> run{state_};  // its end may start another one
            detail::cancel_run(app, *run);
        }
    }

    void bookmark_event(App& app, const term::Event& event) noexcept {
        std::vector<std::string>& marks{app.settings().bookmarks};
        if (event.type == term::EventType::kKey) {
            if (event.key == term::Key::kEscape) {
                modal_ = Modal::kNone;
                return;
            }
            if ((event.key == term::Key::kEnter) && (bookmark_list_.selected < marks.size())) {
                const std::string dir{marks[bookmark_list_.selected]};
                modal_ = Modal::kNone;
                go_to(app, panes_[active_], dir, std::string{});
                return;
            }
            if ((plain_char(event) == U'd') && (bookmark_list_.selected < marks.size())) {
                marks.erase(marks.begin() + static_cast<std::ptrdiff_t>(bookmark_list_.selected));
                bookmark_list_.clamp(marks.size(), 8U);
                return;
            }
        }
        static_cast<void>(ui::list_navigate(bookmark_list_, event, marks.size(), bookmark_view_));  // the last one asked
    }

    void actions_event(App& app, const term::Event& event) noexcept {
        if (event.type == term::EventType::kKey) {
            if (event.key == term::Key::kEscape) {
                modal_ = Modal::kNone;
                return;
            }
            if ((event.key == term::Key::kEnter) && (action_list_.selected < action_indices_.size())) {
                const std::size_t index{action_indices_[action_list_.selected]};
                modal_ = Modal::kNone;
                choose_action(app, index);
                return;
            }
        }
        // Ignored: the last one asked.
        static_cast<void>(ui::list_navigate(action_list_, event, action_indices_.size(), action_view_));
    }

    // --- Starting operations ---

    void begin_operation(App& app, const Op op) noexcept {
        if (read_only_) {
            app.toast(std::string{kReadOnlyText}, ToastKind::kWarn);
            return;
        }
        const Pane& pane{active()};
        if (op == Op::kMkdir) {
            input_.set_text("");
            input_op_ = Op::kMkdir;
            input_path_.clear();
            modal_ = Modal::kInput;
            return;
        }
        const std::vector<Target> targets{collect_targets(pane)};
        if (targets.empty()) {
            app.toast("Nothing selected", ToastKind::kWarn);
            return;
        }
        Job job{};
        job.op = op;
        for (const Target& t : targets) {
            job.paths.push_back(t.path);
        }
        if (op == Op::kRename) {
            const fs::Entry* const entry{pane.selected()};
            if ((entry == nullptr) || (entry->name == kParent)) {
                return;
            }
            input_.set_text(entry->name);
            input_op_ = Op::kRename;
            input_path_ = fs::join(pane.directory, entry->name);
            modal_ = Modal::kInput;
            return;
        }
        if ((op == Op::kCopy) || (op == Op::kMove)) {
            if (other().directory == pane.directory) {
                app.toast("Both panes show the same folder", ToastKind::kWarn);
                return;
            }
            job.dest = other().directory;
            pending_ = job;
            const bool copy{op == Op::kCopy};
            open_confirm(Confirm::kRun, copy ? "Copy" : "Move",
                         std::string{copy ? "Copy to " : "Move to "} + job.dest + ":\n" + list_paths(job.paths),
                         {copy ? "Copy" : "Move", "Cancel"});
            return;
        }
        pending_ = job;
        open_confirm(Confirm::kRun, "Delete", "Move to the trash:\n" + list_paths(job.paths), {"Trash", "Cancel"});
    }

    void accept_input(App& app) noexcept {
        const std::string name{input_.text()};
        if (name.empty() || (name.find('/') != std::string::npos) || (name == ".") || (name == "..")) {
            app.toast("Invalid name (empty, '.', '..' or containing '/')", ToastKind::kWarn);
            return;
        }
        modal_ = Modal::kNone;
        Job job{};
        job.op = input_op_;
        if (input_op_ == Op::kMkdir) {
            job.paths.push_back(fs::join(active().directory, name));
            select_after_ = name;
        } else {
            if (name == base_name(input_path_)) {
                return;
            }
            job.paths.push_back(input_path_);
            job.dest = fs::join(fs::parent(input_path_), name);
            select_after_ = name;
        }
        start_flow(app, job);
    }

    void start_flow(App& app, const Job& job) noexcept {
        flow_op_ = job.op;
        sum_ok_ = 0U;
        sum_failed_ = 0U;
        left_out_ = 0U;
        lost_ = false;
        skipped_ = 0U;
        first_error_.clear();
        permanent_.clear();
        ask_queue_.clear();
        run_job(app, job);
    }

    void run_job(App& app, const Job& job) noexcept {
        // The one path to the fs:: functions that change files: refused here too, whatever led to it.
        if (read_only_) {
            app.toast(std::string{kReadOnlyText}, ToastKind::kWarn);
            return;
        }
        state_ = std::make_shared<detail::RunState>();
        const auto outcome{std::make_shared<Outcome>()};
        const std::shared_ptr<Session> self{shared_from_this()};
        const Op op{job.op};
        const detail::RunWork work{[job, outcome](host::Output& out, const host::CancelToken& cancel) {
            return execute_job(job, *outcome, out, cancel);
        }};
        const detail::RunDone done{[self, op, outcome](App& a, const detail::RunState& st) {
            self->finished(a, op, st, *outcome);
        }};
        dialog_ = ui::DialogState{};
        modal_ = Modal::kProgress;
        progress_title_ = verb_past(op);
        if (detail::start_run(app, state_, work, done, std::string{kLogPrefix}, Lane::kQuick) !=
            takt::Status::kOk) {
            modal_ = Modal::kNone;
            app.toast("Cannot start the operation", ToastKind::kBad);
        }
    }

    void finished(App& app, const Op op, const detail::RunState& st, const Outcome& outcome) noexcept {
        modal_ = Modal::kNone;
        sum_ok_ += outcome.ok;
        sum_failed_ += outcome.failed;
        left_out_ += outcome.left_out;
        lost_ = lost_ || outcome.lost;
        if (first_error_.empty()) {
            first_error_ = outcome.first_error;
        }
        if ((op == Op::kTrash) && !outcome.unsupported.empty() && (st.status != takt::Status::kInterrupted)) {
            ask_queue_ = outcome.unsupported;
            ask_index_ = 0U;
            permanent_.clear();
            ask_next(app);
            return;
        }
        conclude(app, st.status);
    }

    void ask_next(App& app) noexcept {
        if (ask_index_ < ask_queue_.size()) {
            asking_path_ = ask_queue_[ask_index_];
            ++ask_index_;
            // This question comes by itself and its answer cannot be undone: a stray Enter skips.
            open_confirm(Confirm::kPermanent, "Cannot trash",
                         "Delete it permanently? The trash is on another file system:\n  " + asking_path_,
                         {"Delete permanently", "Skip"}, 1U);
            return;
        }
        ask_queue_.clear();
        if (!permanent_.empty()) {
            Job job{};
            job.op = Op::kDelete;
            job.paths = permanent_;
            permanent_.clear();
            run_job(app, job);
            return;
        }
        conclude(app, takt::Status::kOk);
    }

    void conclude(App& app, const takt::Status status) noexcept {
        std::string text{std::string{verb_past(flow_op_)} + " " + std::to_string(sum_ok_)};
        const bool lost{lost_ && (flow_op_ == Op::kMove)};  // a copy leaves the original as it was
        const std::string_view lacks{lost ? " (not all about them could be kept, see the log)" : ""};
        ToastKind kind{lost ? ToastKind::kWarn : ToastKind::kGood};
        if (status == takt::Status::kInterrupted) {
            text += lacks;
            text += " before cancelling";
            kind = ToastKind::kWarn;
        } else if (sum_failed_ > 0U) {
            text += lacks;
            text += ", " + std::to_string(sum_failed_) + " failed: " + first_error_;
            kind = ToastKind::kBad;
        } else {
            text += " item(s)";
            text += lacks;
            if (skipped_ > 0U) {
                text += ", " + std::to_string(skipped_) + " skipped";
            }
            if ((left_out_ > 0U) && (flow_op_ == Op::kCopy)) {  // the others do not succeed then
                text += ", " + std::to_string(left_out_) + ((left_out_ == 1U) ? " entry" : " entries");
                text += " left out (see the log)";
                kind = ToastKind::kWarn;
            }
        }
        app.toast(text, kind);
        finish_refresh(app);
    }

    void finish_refresh(App& app) noexcept {
        if (closed_) {
            return;
        }
        for (const std::shared_ptr<Pane>& pane : panes_) {
            pane->marks.clear();
        }
        if (!select_after_.empty() && (sum_ok_ > 0U)) {
            // Not when it failed: what has that name then is another file, and the next key would mean that one.
            panes_[active_]->select_name = select_after_;
        }
        for (const std::shared_ptr<Pane>& pane : panes_) {
            request_listing(app, pane);
        }
        select_after_.clear();
        preview_->path = "\x01";
    }

    // --- Host file actions ---

    void begin_actions(App& app) noexcept {
        const std::vector<Target> targets{collect_targets(active())};
        if (targets.empty()) {
            app.toast("Nothing selected", ToastKind::kWarn);
            return;
        }
        std::size_t files{0U};
        std::size_t dirs{0U};
        for (const Target& t : targets) {
            ((t.directory) ? dirs : files) += 1U;
        }
        action_indices_.clear();
        const takt::Span<const host::FileActionSpec> specs{app.registry().file_actions()};
        for (std::size_t i{0U}; i < specs.size(); ++i) {
            const host::FileActionSpec& spec{specs[i]};
            const bool fits{(spec.applies == host::Applies::kBoth) ||
                            ((spec.applies == host::Applies::kFiles) && (dirs == 0U)) ||
                            ((spec.applies == host::Applies::kDirectories) && (files == 0U))};
            if (fits && (spec.multiple || (targets.size() == 1U))) {
                action_indices_.push_back(i);
            }
        }
        if (action_indices_.empty()) {
            app.toast("No file action applies here", ToastKind::kInfo);
            return;
        }
        pending_paths_.clear();
        for (const Target& t : targets) {
            pending_paths_.push_back(t.path);
        }
        action_list_ = ui::ListState{};
        modal_ = Modal::kActions;
    }

    void choose_action(App& app, const std::size_t index) noexcept {
        const takt::Span<const host::FileActionSpec> specs{app.registry().file_actions()};
        const host::FileActionSpec& spec{specs[index]};
        pending_action_ = index;
        if (spec.confirm) {
            open_confirm(Confirm::kAction, spec.title, "Run \"" + spec.title + "\" on:\n" + list_paths(pending_paths_),
                         {"Run", "Cancel"});
        } else {
            run_action(app, index, pending_paths_);
        }
    }

    void run_action(App& app, const std::size_t index, const std::vector<std::string>& paths) noexcept {
        const takt::Span<const host::FileActionSpec> specs{app.registry().file_actions()};
        const host::FileActionSpec& spec{specs[index]};
        state_ = std::make_shared<detail::RunState>();
        const std::shared_ptr<Session> self{shared_from_this()};
        const host::FileActionFunction fn{spec.run};
        const std::string title{spec.title};
        const detail::RunWork work{[fn, copy = paths](host::Output& out, const host::CancelToken& /*cancel*/) {
            return fn(takt::Span<const std::string>{copy.data(), copy.size()}, out);
        }};
        const detail::RunDone done{[self, title](App& a, const detail::RunState& st) {
            self->modal_ = Modal::kNone;
            if (st.status == takt::Status::kOk) {
                a.toast(title + ": done", ToastKind::kGood);
            } else {
                a.toast(title + " failed: " + takt::to_string(st.status), ToastKind::kBad);
            }
            self->flow_op_ = Op::kRename;
            self->finish_refresh(a);
        }};
        dialog_ = ui::DialogState{};
        modal_ = Modal::kProgress;
        progress_title_ = title;
        if (detail::start_run(app, state_, work, done, "[" + spec.name + "] ") !=
            takt::Status::kOk) {
            modal_ = Modal::kNone;
            app.toast("Cannot start the action", ToastKind::kBad);
        }
    }

    // --- Drawing ---

    [[nodiscard]] static std::string footer_text(const Pane& pane, const bool read_only) noexcept {
        std::size_t items{pane.shows_old_rows() ? pane.old_rows.size() : pane.view.size()};
        if ((pane.directory != "/") && (items > 0U)) {
            --items;
        }
        std::string footer{std::to_string(items) + " items"};
        if (!pane.marks.empty()) {
            footer += ", " + std::to_string(pane.marks.size()) + " marked";
        }
        footer += std::string{"  sort: "} + key_name(pane.sort) + (pane.descending ? " desc" : "");
        if (read_only) {
            footer += "  read-only";
        }
        return footer;
    }

    static void draw_rows(ui::Canvas& table, const Pane& pane, const ui::Theme& theme, const bool focused) noexcept {
        const bool old{pane.shows_old_rows()};
        if (pane.loading && pane.entries.empty() && !old) {
            static_cast<void>(table.text(1U, 1U, "Loading\xE2\x80\xA6", theme.muted));  // what is outside is cut off
        } else {
            const std::array<ui::TableColumn, 3> columns{
                ui::TableColumn{"Name", ui::Constraint::flex(), ui::Align::kLeft},
                ui::TableColumn{"Size", ui::Constraint::fixed(9U), ui::Align::kRight},
                ui::TableColumn{"Modified", ui::Constraint::fixed(16U), ui::Align::kRight}};
            ui::TableSort sort{};
            sort.descending = pane.descending;
            if (pane.sort == fs::SortKey::kName) {
                sort.column = 0;
            } else if (pane.sort == fs::SortKey::kSize) {
                sort.column = 1;
            } else if (pane.sort == fs::SortKey::kModified) {
                sort.column = 2;
            }
            const std::vector<std::vector<std::string>>& rows{old ? pane.old_rows : pane.rows};
            ui::draw_table(table, old ? pane.old_list : pane.list, takt::Span<const ui::TableColumn>{columns},
                           takt::Span<const std::vector<std::string>>{rows}, theme, focused, sort);
            if (!pane.error.empty()) {
                // Ignored: what is outside is cut off.
                static_cast<void>(table.text(1U, 2U, ui::fit_text(pane.error, clamp16(table.width() - 2U)), theme.bad));
            }
        }
    }

    void draw_pane(ui::Canvas& canvas, const ui::Rect& rect, Pane& pane, const ui::Theme& theme, const bool focused,
                   App& app) noexcept {
        pane.area = ui::Rect{static_cast<std::uint16_t>(canvas.area().x + rect.x),
                             static_cast<std::uint16_t>(canvas.area().y + rect.y), rect.width, rect.height};
        const std::string title{ui::fit_text(pane.directory, clamp16(rect.width > 6U ? rect.width - 6U : 1U))};
        ui::Canvas inner{ui::draw_panel(canvas, rect, title, theme, focused)};
        if ((inner.height() < 3U) || (inner.width() < 8U)) {
            return;
        }
        const std::uint16_t table_height{static_cast<std::uint16_t>(inner.height() - 1U)};
        ui::Canvas table{inner.sub(ui::Rect{0U, 0U, inner.width(), table_height})};
        pane.list_view = ui::Rect{inner.area().x, static_cast<std::uint16_t>(inner.area().y + 1U), inner.width(),
                                  static_cast<std::uint16_t>(table_height - 1U)};
        pane.list.clamp(pane.view.size(), std::max<std::uint16_t>(pane.list_view.height, 1U));
        draw_rows(table, pane, theme, focused);
        const std::uint16_t bottom{static_cast<std::uint16_t>(inner.height() - 1U)};
        const bool show_filter{focused && (filtering_ || !pane.filter.empty())};
        if (show_filter) {
            static_cast<void>(inner.text(0U, bottom, "/", theme.accent));  // what is outside is cut off
            auto field_width{static_cast<std::uint16_t>(inner.width() - 1U)};
            const std::string marked{" " + std::to_string(pane.marks.size()) + " marked"};
            if (!pane.marks.empty() && ((marked.size() + kMinFilterWidth) <= field_width)) {
                // Marks the filter hides count too, so their number stays in sight.
                field_width = static_cast<std::uint16_t>(field_width - marked.size());
                const auto marked_x{static_cast<std::uint16_t>(1U + field_width)};
                static_cast<void>(inner.text(marked_x, bottom, marked, theme.muted));  // what is outside is cut off
            }
            ui::Canvas field{inner.sub(ui::Rect{1U, bottom, field_width, 1U})};
            if (filtering_) {
                const std::uint16_t cx{filter_input_.draw(field, theme, "filter")};
                app.show_cursor(static_cast<std::uint16_t>(field.area().x + cx), field.area().y);
            } else {
                static_cast<void>(field.text(0U, 0U, pane.filter, theme.text));  // what is outside is cut off
            }
        } else {
            inner.text_aligned(bottom, footer_text(pane, read_only_), theme.muted, ui::Align::kLeft);
        }
    }

    void draw_preview(ui::Canvas& canvas, const ui::Rect& rect, const ui::Theme& theme) noexcept {
        const std::string name{base_name(preview_->path)};
        ui::Canvas inner{ui::draw_panel(canvas, rect, "Preview: " + ui::fit_text(name, 30U), theme, false)};
        if ((inner.width() == 0U) || (inner.height() == 0U)) {
            return;
        }
        preview_->columns = clamp16(std::min<std::size_t>(inner.width(), kMaxPreviewColumns));
        preview_->rows = inner.height();
        if (preview_->path.empty() || (preview_->path == "\x01")) {
            inner.text_aligned(0U, "Nothing to preview", theme.muted, ui::Align::kLeft);
        } else if (preview_->loading) {
            inner.text_aligned(0U, "Loading\xE2\x80\xA6", theme.muted, ui::Align::kLeft);
        } else if (!preview_->error.empty()) {
            inner.text_aligned(0U, preview_->error, theme.bad, ui::Align::kLeft);
        } else if (preview_->directory) {
            inner.text_aligned(0U, "<directory>", theme.muted, ui::Align::kLeft);
        } else if (preview_->binary) {
            inner.text_aligned(0U, "binary file, " + std::to_string(preview_->size) + " bytes", theme.muted,
                               ui::Align::kLeft);
        } else if (preview_->image && (preview_->sprite.frame_count() > 0U)) {
            const std::uint16_t sw{preview_->sprite.width()};
            const std::uint16_t sh{preview_->sprite.height()};
            const std::uint16_t x{static_cast<std::uint16_t>(inner.width() > sw ? (inner.width() - sw) / 2U : 0U)};
            const std::uint16_t y{static_cast<std::uint16_t>(inner.height() > sh ? (inner.height() - sh) / 2U : 0U)};
            preview_->sprite.draw(inner, x, y, 0U);
        } else {
            for (std::size_t i{0U}; (i < preview_->lines.size()) && (i < inner.height()); ++i) {
                // Ignored: what is outside is cut off.
                static_cast<void>(inner.text(0U, clamp16(i), preview_->lines[i], theme.text));
            }
        }
    }

    void draw_modal(App& app, ui::Canvas& canvas) noexcept {
        const ui::Theme& theme{app.theme()};
        switch (modal_) {
            case Modal::kConfirm: {
                std::vector<std::string_view> buttons{};
                buttons.reserve(confirm_buttons_.size());
                for (const std::string& b : confirm_buttons_) {
                    buttons.emplace_back(b);
                }
                // Ignored: what it returns is for scrolling and for the mouse.
                static_cast<void>(ui::draw_dialog(canvas, confirm_title_, confirm_message_,
                                                  takt::Span<const std::string_view>{buttons}, dialog_, theme));
                break;
            }
            case Modal::kInput:
                draw_input(app, canvas);
                break;
            case Modal::kProgress:
                draw_progress(canvas, theme);
                break;
            case Modal::kBookmarks:
                draw_bookmarks(app, canvas);
                break;
            case Modal::kActions:
                draw_actions(app, canvas);
                break;
            case Modal::kNone:
                break;
        }
    }

    void draw_input(App& app, ui::Canvas& canvas) noexcept {
        const ui::Theme& theme{app.theme()};
        const std::array<std::string_view, 2> buttons{"OK", "Cancel"};
        const std::string prompt{(input_op_ == Op::kMkdir)
                                     ? "New folder name:"
                                     : ("New name for " + ui::fit_text(base_name(input_path_), 26U) + ":")};
        ui::DialogState ok{};  // what Enter does here; the buttons cannot be chosen
        const takt::Span<const std::string_view> labels{buttons.data(), buttons.size()};
        const ui::Rect box{ui::draw_dialog(canvas, (input_op_ == Op::kMkdir) ? "New folder" : "Rename",
                                           prompt + "\n" + std::string(40U, 'x'), labels, ok, theme)};
        input_shown_ = box.height >= 5U;
        if (!input_shown_) {
            return;
        }
        ui::Canvas field{canvas.sub(ui::Rect{static_cast<std::uint16_t>(box.x + 2U), static_cast<std::uint16_t>(box.y + 2U),
                                             static_cast<std::uint16_t>(box.width - 4U), 1U})};
        field.fill(theme.panel);
        const std::uint16_t cx{input_.draw(field, theme)};
        app.show_cursor(static_cast<std::uint16_t>(field.area().x + cx), field.area().y);
    }

    void draw_progress(ui::Canvas& canvas, const ui::Theme& theme) noexcept {
        const std::array<std::string_view, 1> buttons{"Cancel"};
        std::string label{};
        if (state_) {
            label = state_->waiting() ? std::string{detail::kWaitingText} : ui::fit_text(state_->label, 56U);
        }
        const ui::Rect box{ui::draw_dialog(canvas, progress_title_, label + "\n" + std::string(40U, 'x'),
                                           takt::Span<const std::string_view>{buttons.data(), buttons.size()}, dialog_, theme)};
        if (box.height < 5U) {
            return;
        }
        ui::Canvas bar{canvas.sub(ui::Rect{static_cast<std::uint16_t>(box.x + 2U), static_cast<std::uint16_t>(box.y + 2U),
                                           static_cast<std::uint16_t>(box.width - 4U), 1U})};
        const float ratio{(state_ && (state_->progress >= 0.0F)) ? state_->progress : 0.0F};
        ui::draw_gauge(bar, 0U, ratio, {}, theme.accent, theme.muted);
    }

    static void draw_list_box(ui::Canvas& canvas, const ui::Theme& theme, const std::string& title,
                       const std::vector<ui::ListItem>& items, ui::ListState& state, ui::Rect& view_out) noexcept {
        const std::uint16_t width{clamp16(std::min<std::size_t>(canvas.width(), 64U))};
        const std::uint16_t height{clamp16(std::min<std::size_t>(canvas.height(), items.size() + 4U))};
        const ui::Rect box{ui::centered(canvas.bounds(), width, height)};
        term::Style dim{theme.muted};
        dim.attrs = static_cast<std::uint8_t>(dim.attrs | term::attr::kDim);
        canvas.restyle(canvas.bounds(), dim);
        canvas.fill_rect(box, theme.panel);
        canvas.box(box, theme.box, theme.border_focus, title);
        const ui::Canvas inner{canvas.sub(box.inset(1U))};
        view_out = ui::Rect{inner.area().x, inner.area().y, inner.width(),
                            static_cast<std::uint16_t>(inner.height() > 1U ? inner.height() - 1U : 0U)};
        ui::Canvas body{inner.sub(ui::Rect{0U, 0U, inner.width(), view_out.height})};
        state.clamp(items.size(), std::max<std::uint16_t>(view_out.height, 1U));
        ui::draw_list(body, state, takt::Span<const ui::ListItem>{items}, theme, true);
    }

    void draw_bookmarks(App& app, ui::Canvas& canvas) noexcept {
        std::vector<ui::ListItem> items{};
        for (const std::string& b : app.settings().bookmarks) {
            items.push_back(ui::ListItem{b});
        }
        if (items.empty()) {
            items.push_back(ui::ListItem{"(no bookmarks: press b to add the folder)"});
        }
        draw_list_box(canvas, app.theme(), "Bookmarks  Enter go, d remove", items, bookmark_list_, bookmark_view_);
    }

    void draw_actions(App& app, ui::Canvas& canvas) noexcept {
        std::vector<ui::ListItem> items{};
        items.reserve(action_indices_.size());
        const takt::Span<const host::FileActionSpec> specs{app.registry().file_actions()};
        for (const std::size_t index : action_indices_) {
            items.push_back(ui::ListItem{specs[index].title});
        }
        draw_list_box(canvas, app.theme(), "File actions", items, action_list_, action_view_);
    }

    std::string start_{};
    bool initialized_{false};
    bool closed_{false};
    std::array<std::shared_ptr<Pane>, 2> panes_{};
    std::size_t active_{0U};
    std::shared_ptr<Preview> preview_{};
    bool preview_on_{false};

    bool filtering_{false};
    ui::TextInput filter_input_{};

    Modal modal_{Modal::kNone};
    ui::DialogState dialog_{};
    Confirm confirm_kind_{Confirm::kRun};
    std::string confirm_title_{};
    std::string confirm_message_{};
    std::vector<std::string> confirm_buttons_{};
    Job pending_{};
    ui::TextInput input_{};
    bool input_shown_{true};  ///< the last draw had room for it
    Op input_op_{Op::kMkdir};
    std::string input_path_{};
    std::string select_after_{};
    std::shared_ptr<detail::RunState> state_{};
    std::string progress_title_{};
    ui::ListState bookmark_list_{};
    ui::Rect bookmark_view_{};
    ui::ListState action_list_{};
    ui::Rect action_view_{};
    std::vector<std::size_t> action_indices_{};
    std::vector<std::string> pending_paths_{};
    std::size_t pending_action_{0U};

    Op flow_op_{Op::kCopy};
    std::size_t sum_ok_{0U};
    std::size_t sum_failed_{0U};
    std::size_t left_out_{0U};
    bool lost_{false};
    std::size_t skipped_{0U};
    std::string first_error_{};
    std::vector<std::string> ask_queue_{};
    std::size_t ask_index_{0U};
    std::string asking_path_{};
    std::vector<std::string> permanent_{};
    bool read_only_{true};  ///< AppOptions::files_read_only, read on enter; read-only until then (fails closed)
    std::string opens_title_{};  ///< the title of the host's action that Enter runs on a file; empty: none
};

class FilesScene final : public Scene {
public:
    explicit FilesScene(std::string directory) noexcept : session_{std::make_shared<Session>(std::move(directory))} {}
    ~FilesScene() override { session_->close(); }
    FilesScene(const FilesScene&) = delete;
    FilesScene& operator=(const FilesScene&) = delete;
    FilesScene(FilesScene&&) = delete;
    FilesScene& operator=(FilesScene&&) = delete;

    [[nodiscard]] std::string_view title() const noexcept override { return "Files"; }
    /// While a dialog is open the scene takes the whole height, so a confirmation shows every path it names.
    [[nodiscard]] bool hides_log_panel() const noexcept override { return session_->modal(); }
    void on_enter(App& app) noexcept override { session_->enter(app); }
    void on_exit(App& app) noexcept override { session_->leave(app); }
    bool on_event(App& app, const term::Event& event) noexcept override { return session_->on_event(app, event); }
    void update(App& app, takt::Duration /*dt*/) noexcept override { session_->update(app); }
    void draw(App& app, ui::Canvas& canvas) noexcept override {
        canvas.fill(app.theme().base);
        session_->draw(app, canvas);
    }
    void key_hints(std::vector<KeyHint>& out) const noexcept override { session_->hints(out); }
    void help_keys(std::vector<KeyHint>& out) const noexcept override { session_->all_keys(out); }

private:
    std::shared_ptr<Session> session_;
};

}  // namespace

std::unique_ptr<Scene> make_files_scene(std::string directory) noexcept {
    return std::make_unique<FilesScene>(std::move(directory));
}

}  // namespace bord::app
