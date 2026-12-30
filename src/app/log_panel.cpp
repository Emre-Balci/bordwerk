#include "log_panel.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "takt/containers/span.hpp"
#include "takt/core/status.hpp"
#include "bord/app/app.hpp"
#include "bord/app/clock.hpp"
#include "bord/app/workers.hpp"
#include "bord/log/export.hpp"
#include "bord/log/filter.hpp"
#include "bord/log/level.hpp"
#include "bord/log/store.hpp"
#include "bord/log/text.hpp"
#include "bord/term/cell.hpp"
#include "bord/term/event.hpp"
#include "bord/term/utf8.hpp"
#include "bord/ui/canvas.hpp"
#include "bord/ui/log_view.hpp"
#include "bord/ui/text.hpp"
#include "bord/ui/text_input.hpp"
#include "bord/ui/theme.hpp"

namespace bord::app {

namespace {

/// Narrower panels leave out each line's time of day.
constexpr std::uint16_t kTimeMinWidth{60U};
/// Marks drawn per line, at most.
constexpr std::size_t kMaxMarks{64U};
/// Cells of a search or filter text shown in the header.
constexpr std::uint16_t kChipTextWidth{16U};
constexpr std::uint16_t kOutTextWidth{24U};
constexpr std::string_view kMore{"\xE2\x86\x93 more"};
constexpr std::uint16_t kMoreWidth{6U};
constexpr std::array<char, log::kLevelCount> kLevelLetters{{'T', 'D', 'I', 'W', 'E', 'F'}};

/// Where a line's message starts in a panel of @p width cells: after its time of day and its level.
[[nodiscard]] std::uint16_t message_x(const std::uint16_t width) noexcept {
    const std::size_t time{(width >= kTimeMinWidth) ? (log::kTimeOfDayWidth + 1U) : 0U};
    return static_cast<std::uint16_t>(time + log::kLevelNameWidth + 1U);
}

/// The cells [begin, end) of a line's message.
struct Cells final {
    std::size_t begin{0U};
    std::size_t end{0U};
};

/// The cells of a message of @p length cells that a view of @p room cells from @p column on shows, without the ones
/// that a '…' stands in at either end (ui::slice_text()).
[[nodiscard]] Cells cells_in_view(const std::size_t length, const std::size_t column, const std::size_t room) noexcept {
    const std::size_t end{column + room};
    return Cells{column + ((column > 0U) ? 1U : 0U), (length > end) ? (end - 1U) : length};
}

[[nodiscard]] term::Style with_attrs(term::Style style, const std::uint8_t attrs) noexcept {
    style.attrs = static_cast<std::uint8_t>(style.attrs | attrs);
    return style;
}

/// The look of a level's name.
[[nodiscard]] term::Style level_style(const ui::Theme& theme, const log::Level level) noexcept {
    term::Style style{theme.text};
    switch (level) {
        case log::Level::kTrace:
            style = with_attrs(theme.muted, term::attr::kDim);
            break;
        case log::Level::kDebug:
            style = theme.muted;
            break;
        case log::Level::kInfo:
            style = theme.good;
            break;
        case log::Level::kWarn:
            style = theme.warn;
            break;
        case log::Level::kError:
            style = with_attrs(theme.bad, term::attr::kBold);
            break;
        case log::Level::kFatal:
            style = with_attrs(theme.bad, static_cast<std::uint8_t>(term::attr::kBold | term::attr::kReverse));
            break;
    }
    return style;
}

/// The look of a line's message: plain, but red for ERROR and FATAL and faint for TRACE.
[[nodiscard]] term::Style message_style(const ui::Theme& theme, const log::Level level) noexcept {
    term::Style style{theme.text};
    if (level == log::Level::kTrace) {
        style = theme.muted;
    } else if (level == log::Level::kError) {
        style = theme.bad;
    } else if (level == log::Level::kFatal) {
        style = with_attrs(theme.bad, term::attr::kBold);
    } else {
        // DEBUG, INFO and WARN messages are plain.
    }
    return style;
}

[[nodiscard]] bool plain_char(const term::Event& event) noexcept {
    return (event.type == term::EventType::kKey) && (event.key == term::Key::kChar) &&
           ((event.mods & (term::mod::kCtrl | term::mod::kAlt)) == 0U);
}

[[nodiscard]] bool is_key(const term::Event& event, const term::Key key) noexcept {
    return (event.type == term::EventType::kKey) && (event.key == key);
}

[[nodiscard]] bool has_ctrl_or_alt(const term::Event& event) noexcept {
    return (event.mods & (term::mod::kCtrl | term::mod::kAlt)) != 0U;
}

/// Writes @p text at (@p x, @p y) and returns the x after it.
std::uint16_t put(ui::Canvas& canvas, const std::uint16_t x, const std::uint16_t y, const std::string_view text,
                  const term::Style& style) noexcept {
    return static_cast<std::uint16_t>(x + canvas.text(x, y, text, style));
}

/// @p before, @p path and @p after in @p width cells: of a path that is too long the end stays, which names the file.
[[nodiscard]] std::string around_path(const std::string_view before, const std::string& path,
                                      const std::string_view after, const std::uint16_t width) noexcept {
    const std::size_t frame{term::text_width(before) + term::text_width(after)};
    const auto room{static_cast<std::uint16_t>((width > frame) ? (width - frame) : 1U)};
    std::string text{before};
    text += ui::fit_text_end(path, room);
    text += after;
    return text;
}

}  // namespace

LogPanel::LogPanel() noexcept {
    input_.set_max_bytes(4096U);
    filter_.levels = log::kPanelDefaultLevels;
    filters_changed();
}

std::size_t LogPanel::match_count() const noexcept {
    return log::used_text(search_).empty() ? 0U : matched_.size();
}

// --- State ------------------------------------------------------------------------------------------------------

void LogPanel::filters_changed() noexcept {
    match_filter_ = filter_;
    match_filter_.search = search_;
    filters_new_ = true;
}

bool LogPanel::scroll(const term::Event& event) noexcept {
    const std::size_t column{view_.column};
    const bool moved{ui::log_navigate(view_, event, shown_.size(), page_)};
    moved_by_search_ = moved_by_search_ && (view_.column == column);
    if (moved) {
        keep_top();
    }
    return moved;
}

void LogPanel::keep_top() noexcept {
    if (!view_.follow && (view_.offset < shown_.size())) {
        top_ = shown_.number(view_.offset);
        chosen_ = top_;
    }
}

void LogPanel::refresh(const log::LogStore& store) noexcept {
    shown_.update(store, filter_);
    if (!view_.follow && (shown_.size() > 0U)) {
        const std::size_t limit{(shown_.size() > page_) ? (shown_.size() - page_) : 0U};
        // In a larger view, or with fewer lines, the user's line may not be at the top: it is there again afterwards.
        const bool anew{filters_new_ || (placed_page_ != page_)};
        view_.offset = std::min(shown_.lower_bound(anew ? chosen_ : top_), limit);
        top_ = shown_.number(view_.offset);
        filters_new_ = false;
    }
    placed_page_ = page_;
    const std::string_view text{log::used_text(search_)};
    const bool changed{(text != std::string_view{searched_}) || (filter_.match_case != searched_case_)};
    if (changed) {
        searched_.assign(text);
        searched_case_ = filter_.match_case;
    }
    if (text.empty()) {
        if (moved_by_search_) {
            moved_by_search_ = false;
            view_.column = 0U;
        }
        cursor_.reset();
        matched_.reset();
        return;
    }
    matched_.update(store, match_filter_);
    if (cursor_.update(matched_, changed)) {
        scroll_to_match_ = true;
    }
}

void LogPanel::scroll_to_current(const log::LogStore& store, const std::uint16_t room) noexcept {
    if (!cursor_.has()) {
        return;
    }
    const std::size_t row{shown_.lower_bound(cursor_.number())};
    if ((row >= shown_.size()) || (shown_.number(row) != cursor_.number())) {
        return;
    }
    const std::size_t count{shown_.size()};
    const std::size_t page{page_};
    const std::size_t limit{(count > page) ? (count - page) : 0U};
    const std::size_t half{page / 2U};
    const std::size_t offset{std::min((row > half) ? (row - half) : 0U, limit)};
    view_.offset = offset;
    view_.follow = offset >= limit;
    keep_top();

    const std::string_view message{store.line(shown_.store_index(row, store)).text};
    const std::string_view search{log::used_text(search_)};
    const std::size_t at{log::find_text(message, search, filter_.match_case)};
    if (at == std::string_view::npos) {
        return;
    }
    const std::size_t length{term::text_width(message)};
    const std::size_t begin{term::text_width(message.substr(0U, at))};
    const std::size_t end{begin + term::text_width(message.substr(at, search.size()))};
    const auto in_sight{[length, begin, end, room](const std::size_t column) {
        const Cells cells{cells_in_view(length, column, room)};
        return (begin >= cells.begin) && (end <= cells.end);
    }};
    if (in_sight(view_.column)) {
        return;
    }
    // From the lines' start if it is in sight there, else with some of the text before it, up to the message's end.
    const std::size_t before{std::min<std::size_t>(begin, room / 4U)};
    view_.column = in_sight(0U) ? 0U : std::min(begin - before, std::max<std::size_t>(length, room) - room);
    moved_by_search_ = true;
}

void LogPanel::toggle_level(const std::size_t index) noexcept {
    if (index < log::kLevelCount) {
        filter_.levels[index] = !filter_.levels[index];  // NOLINT(cppcoreguidelines-pro-bounds-constant-array-index): checked above
        filters_changed();
    }
}

bool LogPanel::filtering() const noexcept {
    return (filter_.levels != log::kPanelDefaultLevels) || !log::used_text(filter_.text).empty() ||
           !filter_.out.empty() || filter_.match_case || !log::used_text(search_).empty();
}

void LogPanel::reset_filters(App& app) noexcept {
    if (!filtering()) {
        app.toast("No filters to reset", ToastKind::kInfo);
        return;
    }
    filter_ = log::LogFilter{};
    filter_.levels = log::kPanelDefaultLevels;
    search_.clear();
    filters_changed();
    view_.follow = true;
    view_.column = 0U;
    app.toast("Filters reset: INFO and above shown, no filter or search", ToastKind::kInfo);
}

void LogPanel::remove_last_filter_out(App& app) noexcept {
    if (filter_.out.empty()) {
        app.toast("No filter-out words", ToastKind::kInfo);
        return;
    }
    std::string text{"Showing “"};
    text += filter_.out.back().text;
    text += "” again";
    filter_.out.pop_back();
    filters_changed();
    app.toast(std::move(text), ToastKind::kInfo);
}

// --- Events -----------------------------------------------------------------------------------------------------

bool LogPanel::handle_event(App& app, const term::Event& event) noexcept {
    refresh(app.log_store());
    if (prompt_ != Prompt::kNone) {
        return handle_prompt(app, event);
    }
    return handle_list_key(app, event);
}

void LogPanel::open_prompt(const Prompt prompt, const std::string_view text) noexcept {
    prompt_ = prompt;
    input_.set_text(text);
}

bool LogPanel::handle_list_key(App& app, const term::Event& event) noexcept {
    if (!plain_char(event)) {
        return scroll(event);
    }
    bool used{true};
    const char32_t ch{event.ch};
    if (ch == U'/') {
        open_prompt(Prompt::kSearch, search_);
    } else if ((ch == U'n') || (ch == U'N')) {
        if (log::used_text(search_).empty()) {
            app.toast("Press / to search first", ToastKind::kInfo);
        } else if (cursor_.move(matched_, ch == U'n')) {
            scroll_to_match_ = true;
        } else {
            app.toast("No match", ToastKind::kWarn);
        }
    } else if (ch == U'f') {
        open_prompt(Prompt::kFilter, filter_.text);
    } else if (ch == U'x') {
        open_prompt(Prompt::kFilterOut, {});
    } else if (ch == U'X') {
        remove_last_filter_out(app);
    } else if (ch == U'c') {
        filter_.match_case = !filter_.match_case;
        filters_changed();
        app.toast(filter_.match_case ? "Match case: on" : "Match case: off", ToastKind::kInfo);
    } else if ((ch >= U'1') && (ch <= U'6')) {
        const std::size_t index{ch - U'1'};
        toggle_level(index);
    } else if (ch == U'0') {
        filter_.levels.fill(true);
        filters_changed();
    } else if (ch == U'r') {
        reset_filters(app);
    } else if (ch == U'e') {
        if (exporting_) {
            app.toast("An export is still being written", ToastKind::kWarn);
        } else {
            open_prompt(Prompt::kExport,
                        log::dated_export_name(wall_now_ms(), local_utc_offset_minutes(wall_now_ms()), export_format_));
        }
    } else {
        used = false;  // 'q', '?', ':' and the rest are the App's.
    }
    if (used) {
        refresh(app.log_store());
    }
    return used;
}

bool LogPanel::handle_prompt(App& app, const term::Event& event) noexcept {
    if (prompt_ == Prompt::kWriting) {
        // Keys wait for the export's answer (Ctrl chords, the App's keys and the mouse still work).
        return (event.type != term::EventType::kMouse) && !has_ctrl_or_alt(event);
    }
    if (prompt_ == Prompt::kOverwrite) {
        return handle_overwrite(app, event);
    }
    if (prompt_ == Prompt::kExport) {
        return handle_export_prompt(app, event);
    }
    if ((prompt_ == Prompt::kSearch) && (is_key(event, term::Key::kUp) || is_key(event, term::Key::kDown))) {
        if (cursor_.move(matched_, is_key(event, term::Key::kDown))) {
            scroll_to_match_ = true;
        }
        return true;
    }
    const ui::InputResult result{input_.handle(event)};
    apply_text_prompt(app, result);
    if ((result == ui::InputResult::kSubmitted) || (result == ui::InputResult::kCancelled)) {
        prompt_ = Prompt::kNone;
    }
    refresh(app.log_store());
    return result != ui::InputResult::kIgnored;
}

void LogPanel::apply_text_prompt(App& app, const ui::InputResult result) noexcept {
    const bool cancelled{result == ui::InputResult::kCancelled};
    if (prompt_ == Prompt::kSearch) {
        if ((result == ui::InputResult::kChanged) || cancelled) {
            search_ = cancelled ? std::string{} : input_.text();
            filters_changed();
        }
    } else if (prompt_ == Prompt::kFilter) {
        if ((result == ui::InputResult::kChanged) || cancelled) {
            filter_.text = cancelled ? std::string{} : input_.text();
            filters_changed();
        }
    } else if ((prompt_ == Prompt::kFilterOut) && (result == ui::InputResult::kSubmitted)) {
        const std::string_view word{log::used_text(input_.text())};
        if (word.empty()) {
            // Nothing to hide.
        } else if (filter_.out.size() >= log::kMaxFilterOuts) {
            app.toast("At most 64 filter-out words", ToastKind::kWarn);
        } else {
            filter_.out.push_back(log::FilterOut{std::string{word}, filter_.match_case});
            filters_changed();
        }
    } else {
        // A filter-out word being typed changes nothing until Enter.
    }
}

bool LogPanel::handle_export_prompt(App& app, const term::Event& event) noexcept {
    if (is_key(event, term::Key::kTab) && !has_ctrl_or_alt(event)) {
        const log::ExportFormat old_format{export_format_};
        export_format_ = (export_format_ == log::ExportFormat::kText) ? log::ExportFormat::kCsv
                                                                       : log::ExportFormat::kText;
        const std::string_view old_extension{log::export_extension(old_format)};
        std::string path{input_.text()};
        if ((path.size() >= old_extension.size()) &&
            (std::string_view{path}.substr(path.size() - old_extension.size()) == old_extension)) {
            path.resize(path.size() - old_extension.size());
            path += log::export_extension(export_format_);
            input_.set_text(path);
        }
        return true;
    }
    const ui::InputResult result{input_.handle(event)};
    if (result == ui::InputResult::kSubmitted) {
        if (input_.text().empty()) {
            app.toast("Type a file name to export to", ToastKind::kWarn);
        } else {
            export_path_ = input_.text();
            // A name ending in .csv or .txt chooses the format; another keeps Tab's choice.
            const std::string_view extension{log::export_extension(log::export_format_for_path(export_path_))};
            if ((export_path_.size() >= extension.size()) &&
                log::find_text(std::string_view{export_path_}.substr(export_path_.size() - extension.size()),
                               extension, false) == 0U) {
                export_format_ = log::export_format_for_path(export_path_);
            }
            prompt_ = Prompt::kNone;
            start_export(app, false);
        }
    } else if (result == ui::InputResult::kCancelled) {
        prompt_ = Prompt::kNone;
    } else {
        // Typing the path.
    }
    return result != ui::InputResult::kIgnored;
}

bool LogPanel::handle_overwrite(App& app, const term::Event& event) noexcept {
    if (event.type == term::EventType::kMouse) {
        return false;
    }
    if (has_ctrl_or_alt(event)) {
        return false;  // Ctrl+C still quits.
    }
    // Only an explicit 'y' overwrites; Enter is not an answer, so a stray Enter cannot overwrite a file.
    const bool yes{plain_char(event) && ((event.ch == U'y') || (event.ch == U'Y'))};
    const bool no{(plain_char(event) && ((event.ch == U'n') || (event.ch == U'N'))) ||
                  is_key(event, term::Key::kEscape)};
    if (yes) {
        prompt_ = Prompt::kNone;
        start_export(app, true);
    } else if (no) {
        prompt_ = Prompt::kNone;
        export_lines_.reset();
        app.toast("Export cancelled", ToastKind::kInfo);
    } else {
        // Every other key waits for the answer.
    }
    return true;
}

// --- Export -----------------------------------------------------------------------------------------------------

void LogPanel::start_export(App& app, const bool overwrite) noexcept {
    const log::LogStore& store{app.log_store()};
    if (!overwrite) {
        refresh(store);
        auto lines{std::make_shared<std::vector<log::StoredLine>>()};
        lines->reserve(shown_.size());
        for (std::size_t i{0U}; i < shown_.size(); ++i) {
            lines->push_back(store.line(shown_.store_index(i, store)));
        }
        export_lines_ = std::move(lines);
    }
    if (export_lines_ == nullptr) {
        return;
    }
    const std::shared_ptr<const std::vector<log::StoredLine>> lines{export_lines_};
    const std::string path{export_path_};
    const log::ExportFormat format{export_format_};
    const std::int32_t offset{local_utc_offset_minutes(wall_now_ms())};
    App* const target{&app};
    Workers* const workers{&app.workers()};
    exporting_ = true;
    prompt_ = Prompt::kWriting;
    const takt::Status submitted{workers->submit([lines, path, format, offset, overwrite, target, workers]() {
        const takt::Status status{log::export_lines(path.c_str(), format,
                                                      takt::Span<const log::StoredLine>{lines->data(), lines->size()},
                                                      offset, overwrite)};
        workers->post([target, status]() { target->log_panel().export_finished(*target, status); });
    })};
    if (submitted != takt::Status::kOk) {
        exporting_ = false;
        prompt_ = Prompt::kNone;
        export_lines_.reset();
        app.toast(std::string{"Export failed ("} + takt::to_string(submitted) + ")", ToastKind::kBad);
    }
}

void LogPanel::export_finished(App& app, const takt::Status status) noexcept {
    exporting_ = false;
    if (prompt_ == Prompt::kWriting) {
        prompt_ = Prompt::kNone;
    }
    const std::size_t count{(export_lines_ != nullptr) ? export_lines_->size() : 0U};
    if (status == takt::Status::kOk) {
        app.toast("Exported " + std::to_string(count) + ((count == 1U) ? " line to " : " lines to ") + export_path_,
                  ToastKind::kGood);
        export_lines_.reset();
    } else if ((status == takt::Status::kAlreadyExists) && (prompt_ == Prompt::kNone)) {
        // The question waits in the panel (whose keys waited for this answer); the focus is left where it is.
        prompt_ = Prompt::kOverwrite;
    } else {
        app.toast(std::string{"Export failed ("} + takt::to_string(status) + "): " + export_path_, ToastKind::kBad);
        export_lines_.reset();
    }
}

// --- Drawing ----------------------------------------------------------------------------------------------------

void LogPanel::draw(App& app, ui::Canvas& canvas, const bool focused) noexcept {
    const ui::Theme& theme{app.theme()};
    canvas.fill(theme.base);
    const std::uint16_t height{canvas.height()};
    if ((height == 0U) || (canvas.width() == 0U)) {
        return;
    }
    const bool prompt_open{prompt_ != Prompt::kNone};
    const bool prompt_row{prompt_open && (height >= 3U)};
    const auto rows{static_cast<std::uint16_t>(height - 1U - (prompt_row ? 1U : 0U))};
    page_ = (rows > 0U) ? rows : 1U;
    const log::LogStore& store{app.log_store()};
    refresh(store);
    if (scroll_to_match_) {
        const std::uint16_t x{message_x(canvas.width())};
        scroll_to_current(store, static_cast<std::uint16_t>((canvas.width() > x) ? (canvas.width() - x) : 1U));
        scroll_to_match_ = false;
    }
    draw_header(canvas, store, theme, focused);
    if (rows > 0U) {
        ui::Canvas lines{canvas.sub(ui::Rect{0U, 1U, canvas.width(), rows})};
        draw_lines(lines, store, theme, local_utc_offset_minutes(wall_now_ms()));
    }
    if (prompt_row) {
        draw_prompt(app, canvas, static_cast<std::uint16_t>(height - 1U), theme, focused);
    } else if (prompt_open) {
        draw_prompt(app, canvas, 0U, theme, focused);  // Too low for its own row: over the header.
    } else {
        // No prompt.
    }
}

void LogPanel::draw_header(ui::Canvas& canvas, const log::LogStore& store, const ui::Theme& theme,
                           const bool focused) noexcept {
    const term::Style rule{focused ? theme.border_focus : theme.border};
    const std::uint16_t width{canvas.width()};
    canvas.hline(0U, 0U, width, U'─', rule);
    const term::Style title{focused ? with_attrs(theme.border_focus, term::attr::kBold) : theme.title};
    std::uint16_t x{put(canvas, 1U, 0U, " Log ", title)};

    const bool all_levels{std::all_of(filter_.levels.begin(), filter_.levels.end(), [](const bool on) { return on; })};
    const bool filtering{!all_levels || !log::used_text(filter_.text).empty() || !filter_.out.empty()};
    std::string counts{filtering ? (std::to_string(shown_.size()) + "/" + std::to_string(store.size()))
                                 : std::to_string(store.size())};
    counts += (store.size() == 1U) ? " line " : " lines ";
    x = put(canvas, x, 0U, counts, theme.muted);
    x = put(canvas, x, 0U, "│", rule);
    x = put(canvas, x, 0U, " ", theme.text);
    for (std::size_t i{0U}; i < log::kLevelCount; ++i) {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-constant-array-index): i < kLevelCount, both arrays' size
        const bool on{filter_.levels[i]};
        const term::Style style{on ? level_style(theme, log::level_from_index(i))
                                   : with_attrs(theme.muted, term::attr::kDim)};
        // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-constant-array-index): as above
        x = put(canvas, x, 0U, std::string_view{&kLevelLetters[i], 1U}, style);
        x = put(canvas, x, 0U, " ", theme.text);
    }
    const std::string_view search{log::used_text(search_)};
    if (!search.empty()) {
        x = put(canvas, x, 0U, "│", rule);
        std::string chip{" /"};
        chip += ui::fit_text(search, kChipTextWidth);
        chip += ' ';
        const std::size_t count{matched_.size()};
        const bool found{count > 0U};
        x = put(canvas, x, 0U, chip, theme.accent);
        const std::string where{found ? (std::to_string(cursor_.position(matched_) + 1U) + "/" + std::to_string(count))
                                      : std::string{"no match"}};
        x = put(canvas, x, 0U, where + " ", found ? theme.muted : theme.warn);
    }
    if (!log::used_text(filter_.text).empty()) {
        x = put(canvas, x, 0U, "│", rule);
        x = put(canvas, x, 0U, " +" + ui::fit_text(log::used_text(filter_.text), kChipTextWidth) + " ", theme.accent);
    }
    if (!filter_.out.empty()) {
        std::string words{};
        for (std::size_t i{0U}; (i < filter_.out.size()) && (i < log::kMaxFilterOuts); ++i) {
            words += (i == 0U) ? "−" : " −";
            words += filter_.out[i].text;
        }
        x = put(canvas, x, 0U, "│", rule);
        x = put(canvas, x, 0U, " " + ui::fit_text(words, kOutTextWidth) + " ", theme.warn);
    }
    if (filter_.match_case) {
        x = put(canvas, x, 0U, "│", rule);
        x = put(canvas, x, 0U, " Aa ", theme.accent);
    }
    if (store.dropped() > 0U) {
        const std::string dropped{" " + std::to_string(store.dropped()) + " dropped "};
        const auto dropped_width{static_cast<std::uint16_t>(term::text_width(dropped))};
        if ((x + dropped_width + 2U) <= width) {
            // Ignored: what is outside is cut off.
            static_cast<void>(put(canvas, static_cast<std::uint16_t>(width - dropped_width - 1U), 0U, dropped,
                                  theme.warn));
        }
    }
}

void LogPanel::draw_lines(ui::Canvas& canvas, const log::LogStore& store, const ui::Theme& theme,
                          const std::int32_t utc_offset_minutes) noexcept {
    view_.beyond = 0U;
    const std::uint16_t width{canvas.width()};
    const std::uint16_t rows{canvas.height()};
    const std::size_t count{shown_.size()};
    if (count == 0U) {
        const std::string_view message{(store.size() == 0U) ? "The log is empty." : "No lines match."};
        canvas.text_aligned(static_cast<std::uint16_t>(rows / 2U), message, theme.muted, ui::Align::kCenter);
        return;
    }
    const std::size_t page{rows};
    const std::size_t limit{(count > page) ? (count - page) : 0U};
    const std::size_t first{view_.follow ? limit : std::min(view_.offset, limit)};
    const std::string_view search{log::used_text(search_)};
    for (std::size_t row{0U}; (row < page) && ((first + row) < count); ++row) {
        const std::size_t index{first + row};
        const log::StoredLine& line{store.line(shown_.store_index(index, store))};
        const std::uint64_t number{shown_.number(index)};
        const auto y{static_cast<std::uint16_t>(row)};
        std::uint16_t x{0U};
        if (width >= kTimeMinWidth) {
            const log::TimeOfDayText time{log::format_time_of_day(line.unix_ms, utc_offset_minutes)};
            x = put(canvas, x, y, std::string_view{time.data(), time.size()}, theme.muted);
            ++x;
        }
        const std::string_view name{log::to_string(line.level)};
        static_cast<void>(put(canvas, x, y, name, level_style(theme, line.level)));  // what is outside is cut off
        x = message_x(width);
        if (x >= width) {
            continue;
        }
        const ui::Rect area{x, y, static_cast<std::uint16_t>(width - x), 1U};
        const std::size_t end{view_.column + area.width};
        view_.beyond = std::max(view_.beyond, std::max(term::text_width(line.text), end) - end);
        // Ignored: what is outside is cut off.
        static_cast<void>(put(canvas, x, y, ui::slice_text(line.text, view_.column, area.width),
                              message_style(theme, line.level)));
        if (search.empty() || !matched_.contains(number)) {
            continue;
        }
        const bool current{cursor_.has() && (cursor_.number() == number)};
        if (current) {
            canvas.restyle(ui::Rect{0U, y, width, 1U}, theme.selection);
        }
        mark_matches(canvas, line.text, area, current, theme);
    }
    if (!view_.follow && ((first + page) < count) && (width >= kMoreWidth)) {
        // Ignored: what is outside is cut off.
        static_cast<void>(put(canvas, static_cast<std::uint16_t>(width - kMoreWidth),
                              static_cast<std::uint16_t>(rows - 1U), kMore, theme.accent));
    }
}

void LogPanel::mark_matches(ui::Canvas& canvas, const std::string_view message, const ui::Rect& area,
                            const bool current, const ui::Theme& theme) const noexcept {
    const std::string_view search{log::used_text(search_)};
    const Cells view{cells_in_view(term::text_width(message), view_.column, area.width)};
    const term::Style mark{with_attrs(theme.accent, term::attr::kReverse)};
    const term::Style found{current ? with_attrs(mark, term::attr::kBold) : mark};
    std::size_t from{0U};   // bytes of the message that are looked through
    std::size_t begin{0U};  // the cells they take
    std::size_t marks{0U};
    for (std::size_t round{0U}; (round < message.size()) && (marks < kMaxMarks); ++round) {
        const std::size_t at{log::find_text(message, search, filter_.match_case, from)};
        if (at == std::string_view::npos) {
            break;
        }
        begin += term::text_width(message.substr(from, at - from));
        if (begin >= view.end) {
            break;
        }
        const std::size_t end{begin + term::text_width(message.substr(at, search.size()))};
        const Cells shown{std::max(begin, view.begin), std::min(end, view.end)};
        if (shown.begin < shown.end) {
            canvas.restyle(ui::Rect{static_cast<std::uint16_t>(area.x + (shown.begin - view_.column)), area.y,
                                    static_cast<std::uint16_t>(shown.end - shown.begin), 1U},
                           found);
            ++marks;
        }
        begin = end;
        from = at + search.size();
    }
}

void LogPanel::draw_prompt(App& app, ui::Canvas& canvas, const std::uint16_t y, const ui::Theme& theme,
                           const bool focused) noexcept {
    const std::uint16_t width{canvas.width()};
    canvas.fill_rect(ui::Rect{0U, y, width, 1U}, theme.panel);
    if ((prompt_ == Prompt::kOverwrite) || (prompt_ == Prompt::kWriting)) {
        const auto room{static_cast<std::uint16_t>(width - 1U)};
        const bool asks{prompt_ == Prompt::kOverwrite};
        const std::string text{asks ? around_path("Overwrite ", export_path_, "? y/n", room)
                                    : around_path("Writing ", export_path_, "…", room)};
        static_cast<void>(put(canvas, 1U, y, text, asks ? theme.warn : theme.muted));  // what is outside is cut off
        return;
    }
    std::string label{};
    std::string_view placeholder{};
    if (prompt_ == Prompt::kSearch) {
        label = "Search: ";
        placeholder = "type to mark matching lines";
    } else if (prompt_ == Prompt::kFilter) {
        label = "Filter: ";
        placeholder = "type to show only matching lines";
    } else if (prompt_ == Prompt::kFilterOut) {
        label = "Filter out: ";
        placeholder = "a word whose lines to hide";
    } else {
        label = "Export " + std::to_string(shown_.size()) +
                ((export_format_ == log::ExportFormat::kCsv) ? " lines as CSV to: " : " lines as text to: ");
        placeholder = "file name";
    }
    const std::uint16_t label_end{put(canvas, 1U, y, label, theme.accent)};
    if (label_end >= width) {
        return;
    }
    ui::Canvas field{canvas.sub(ui::Rect{label_end, y, static_cast<std::uint16_t>(width - label_end), 1U})};
    const std::uint16_t cursor{input_.draw(field, theme, placeholder)};
    if (focused) {
        app.show_cursor(static_cast<std::uint16_t>(canvas.area().x + label_end + cursor),
                        static_cast<std::uint16_t>(canvas.area().y + y));
    }
}

void LogPanel::key_hints(std::vector<KeyHint>& out, const bool all) const noexcept {
    switch (prompt_) {
        case Prompt::kSearch:
            out.push_back({"Enter", "Keep"});
            out.push_back({"↑↓", "Match"});
            out.push_back({"Esc", "Clear"});
            break;
        case Prompt::kFilter:
            out.push_back({"Enter", "Keep"});
            out.push_back({"Esc", "Clear"});
            break;
        case Prompt::kFilterOut:
            out.push_back({"Enter", "Hide word"});
            out.push_back({"Esc", "Cancel"});
            break;
        case Prompt::kExport:
            out.push_back({"Enter", "Export"});
            out.push_back({"Tab", "Text/CSV"});
            out.push_back({"Esc", "Cancel"});
            break;
        case Prompt::kWriting:
            out.push_back({"…", "Writing the file"});
            break;
        case Prompt::kOverwrite:
            out.push_back({"y", "Overwrite"});
            out.push_back({"n/Esc", "Cancel"});
            break;
        case Prompt::kNone:
            list_hints(out, all);
            break;
    }
}

void LogPanel::list_hints(std::vector<KeyHint>& out, const bool all) const noexcept {
    if (all) {
        out.push_back({"/", "Search (marks lines)"});
        out.push_back({"n/N", "Next newer/older match"});
        out.push_back({"f", "Filter (hides the others)"});
        out.push_back({"x", "Hide lines with a word"});
        out.push_back({"X", "Take the last word back"});
        out.push_back({"1-6", "Levels TRACE to FATAL"});
        out.push_back({"0", "All levels"});
        out.push_back({"c", "Match case"});
        out.push_back({"r", "Reset filters and search"});
        out.push_back({"e", "Export the lines shown"});
        out.push_back({"↑/↓/PgUp/PgDn", "Scroll"});
        out.push_back({"Home/End", "Start / follow the end"});
        out.push_back({"←/→", "Move along long lines"});
        return;
    }
    // Short enough for an 80-column bar with the App's own keys, so one place is for what is of use now: 'r' when there
    // is something to reset, the arrows when a line is longer than the view, else 'c' (the header shows "Aa" while
    // match case is on). The help has them all.
    out.push_back({"/ n N", "Search"});
    out.push_back({"f", "Filter"});
    out.push_back({"x", "Hide"});
    out.push_back({"1-6", "Levels"});
    if (filtering()) {
        out.push_back({"r", "Reset"});
    } else if (view_.cuts_lines()) {
        out.push_back({"←→", "Move"});
    } else {
        out.push_back({"c", "Case"});
    }
    out.push_back({"e", "Export"});
}

}  // namespace bord::app
