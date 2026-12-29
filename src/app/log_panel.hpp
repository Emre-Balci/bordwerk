/// @file log_panel.hpp
/// @brief The log panel: the session's log with search, filter, filter-out words, level toggles and export. Drawn in
///        the lower half of the screen by the App, and full size by the Log scene. Private to src/app.

#ifndef BORD_SRC_APP_LOG_PANEL_HPP
#define BORD_SRC_APP_LOG_PANEL_HPP

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "takt/core/status.hpp"
#include "bord/app/scene.hpp"
#include "bord/log/export.hpp"
#include "bord/log/filter.hpp"
#include "bord/log/store.hpp"
#include "bord/term/event.hpp"
#include "bord/ui/canvas.hpp"
#include "bord/ui/log_view.hpp"
#include "bord/ui/text_input.hpp"
#include "bord/ui/theme.hpp"

namespace bord::app {

class App;

/// The log's view: which lines are shown (levels, a filter text, filter-out words), the search and its current
/// match, the scroll position, the prompt being typed, and the export on its way. One per App (App::log_panel()).
/// UI thread only.
///
/// Keys (while it has the focus, no prompt open): '/' search, 'n'/'N' next newer/older match, 'f' filter, 'x' add a
/// filter-out word, 'X' remove the last one, 'c' match case, '1'-'6' toggle TRACE…FATAL, '0' all levels, 'r' reset
/// every filter and the search (the default levels again: INFO and above, log::kPanelDefaultLevels), 'e' export the
/// lines shown, Up/Down/PageUp/PageDown/Home/End and the wheel scroll (End follows new lines), Left/Right move along
/// long lines. The panel starts with INFO and above: TRACE and DEBUG lines are kept and counted, and shown once their
/// level is on. In the search and filter prompts the lines change as you type; Enter keeps the text, Escape clears it.
/// The search marks its matches and never hides lines; the filter and the filter-out words hide them. An export never
/// overwrites a file without an explicit 'y' to a question that names it, asked while the panel's keys wait for the
/// export's answer.
///
/// Once the user has scrolled, the line at the top of the view stays there, by its number: while new lines arrive, old
/// ones leave the full log, and filters and levels change (when they hide it, the next line shown is at the top, and it
/// comes back with them).
class LogPanel final {
public:
    LogPanel() noexcept;

    /// Draws the panel on the whole of @p canvas: a header row (counts, levels, the active search and filters), the
    /// lines, and a prompt row while one is open. @p focused: the header in the focus colour, and the prompt's
    /// cursor.
    void draw(App& app, ui::Canvas& canvas, bool focused) noexcept;

    /// A key, paste or mouse event for the panel. @return true when used; false for what it leaves to the App
    /// (Escape, 'q' and Tab with no prompt open, Ctrl chords, F-keys…).
    bool handle_event(App& app, const term::Event& event) noexcept;

    /// The panel's keys (the open prompt's while one is open), most important first: for the bottom bar, or @p all of
    /// them for the help.
    void key_hints(std::vector<KeyHint>& out, bool all = false) const noexcept;

    /// The worker's answer to an export (posted to the UI thread): a toast, or the overwrite question when the file
    /// exists.
    void export_finished(App& app, takt::Status status) noexcept;

    [[nodiscard]] bool prompting() const noexcept {
        return prompt_ != Prompt::kNone;
    }
    [[nodiscard]] bool exporting() const noexcept {
        return exporting_;
    }
    [[nodiscard]] const log::LogFilter& filter() const noexcept {
        return filter_;
    }
    [[nodiscard]] const std::string& search() const noexcept {
        return search_;
    }
    /// Lines shown and search matches, as of the last draw or event.
    [[nodiscard]] std::size_t shown_count() const noexcept {
        return shown_.size();
    }
    [[nodiscard]] std::size_t match_count() const noexcept;
    [[nodiscard]] const ui::LogState& view() const noexcept {
        return view_;
    }

private:
    /// kWriting: an export is on its way; the panel's keys wait for its answer, so no key typed meanwhile can answer
    /// the overwrite question that may follow.
    enum class Prompt : std::uint8_t { kNone, kSearch, kFilter, kFilterOut, kExport, kWriting, kOverwrite };

    /// Brings shown_, matched_, cursor_ and the top of the view up to date with @p store.
    void refresh(const log::LogStore& store) noexcept;
    /// After filter_ or search_ changed: match_filter_ follows.
    void filters_changed() noexcept;
    /// Moves the view for a key or the wheel (ui::log_navigate()).
    bool scroll(const term::Event& event) noexcept;
    /// After the user moved the view: the line at its top is the one that stays there.
    void keep_top() noexcept;
    void open_prompt(Prompt prompt, std::string_view text) noexcept;
    bool handle_prompt(App& app, const term::Event& event) noexcept;
    /// What @p result of the search, filter or filter-out prompt's input changes.
    void apply_text_prompt(App& app, ui::InputResult result) noexcept;
    bool handle_overwrite(App& app, const term::Event& event) noexcept;
    bool handle_export_prompt(App& app, const term::Event& event) noexcept;
    bool handle_list_key(App& app, const term::Event& event) noexcept;
    void toggle_level(std::size_t index) noexcept;
    /// true when the levels differ from log::kPanelDefaultLevels, or a filter text, a filter-out word, match case or a
    /// search is set: what 'r' resets.
    [[nodiscard]] bool filtering() const noexcept;
    /// The default levels, no filter text, no filter-out words, match case off, no search; the view follows the end.
    void reset_filters(App& app) noexcept;
    void remove_last_filter_out(App& app) noexcept;
    /// key_hints() while no prompt is open.
    void list_hints(std::vector<KeyHint>& out, bool all) const noexcept;
    /// Copies the lines shown (unless @p overwrite, which writes the copy kept from the first try) and writes them
    /// to export_path_ on a worker.
    void start_export(App& app, bool overwrite) noexcept;
    /// Scrolls so that the current match is in the middle of the lines' rows, and along the lines so that it is in
    /// sight, of which the view shows @p room cells: from their start when it is in sight there.
    void scroll_to_current(const log::LogStore& store, std::uint16_t room) noexcept;
    void draw_header(ui::Canvas& canvas, const log::LogStore& store, const ui::Theme& theme, bool focused) noexcept;
    /// Notes view_.beyond.
    void draw_lines(ui::Canvas& canvas, const log::LogStore& store, const ui::Theme& theme,
                    std::int32_t utc_offset_minutes) noexcept;
    /// Marks the search's occurrences in @p message, whose cells from view_.column on are drawn on @p area (one row).
    void mark_matches(ui::Canvas& canvas, std::string_view message, const ui::Rect& area, bool current,
                      const ui::Theme& theme) const noexcept;
    void draw_prompt(App& app, ui::Canvas& canvas, std::uint16_t y, const ui::Theme& theme, bool focused) noexcept;

    log::LogFilter filter_{};        ///< what is shown (its search is always empty)
    log::LogFilter match_filter_{};  ///< filter_ with the search: what is marked
    std::string search_{};
    log::FilteredLines shown_{};
    log::FilteredLines matched_{};
    log::MatchCursor cursor_{};
    std::string searched_{};  ///< the search's used text at the last refresh, to see it change
    bool searched_case_{false};
    bool scroll_to_match_{false};
    ui::LogState view_{};
    std::uint64_t top_{0U};     ///< the number of the line at the top of the view, while it does not follow the end
    std::uint64_t chosen_{0U};  ///< the number of the line the user had at the top, which a filter may hide
    bool filters_new_{false};   ///< the filters have changed since the last refresh
    std::uint16_t placed_page_{0U};  ///< page_ at the last refresh
    bool moved_by_search_{false};    ///< view_.column is where a match is, not where the user went
    std::uint16_t page_{1U};  ///< rows of lines at the last draw
    Prompt prompt_{Prompt::kNone};
    ui::TextInput input_{};
    log::ExportFormat export_format_{log::ExportFormat::kText};
    std::string export_path_{};
    std::shared_ptr<const std::vector<log::StoredLine>> export_lines_{};
    bool exporting_{false};
};

}  // namespace bord::app

#endif  // BORD_SRC_APP_LOG_PANEL_HPP
