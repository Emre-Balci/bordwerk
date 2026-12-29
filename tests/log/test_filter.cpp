#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include "bord/log/filter.hpp"
#include "bord/log/level.hpp"
#include "bord/log/store.hpp"
#include "test_framework.hpp"

// Tests of bord/log/filter.hpp.

namespace {

constexpr std::int64_t kUnixMs{0};

[[nodiscard]] std::string_view shown_text(const bord::log::FilteredLines& shown, const bord::log::LogStore& store,
                                          const std::size_t i) noexcept {
    return store.line(shown.store_index(i, store)).text;
}

/// Checks that @p shown holds exactly the lines of @p store that pass @p filter, in store order.
void check_against_store(const bord::log::FilteredLines& shown, const bord::log::LogStore& store,
                         const bord::log::LogFilter& filter) {
    std::size_t expected{0U};
    for (std::size_t index{0U}; index < store.size(); ++index) {
        if (!bord::log::filter_matches(filter, store.line(index))) {
            continue;
        }
        CHECK(expected < shown.size());
        if (expected < shown.size()) {
            CHECK(shown.store_index(expected, store) == index);
            CHECK(shown_text(shown, store, expected) == std::string_view{store.line(index).text});
        }
        ++expected;
    }
    CHECK(shown.size() == expected);
}

}  // namespace
TEST_CASE(log_filter_default_filter_matches_every_level_and_empty_text) {
    const bord::log::LogFilter filter{};
    for (std::size_t index{0U}; index < bord::log::kLevelCount; ++index) {
        const bord::log::StoredLine line{bord::log::level_from_index(index), kUnixMs, "x"};
        CHECK(bord::log::filter_matches(filter, line));
    }
    CHECK(bord::log::filter_matches(filter, bord::log::StoredLine{bord::log::Level::kInfo, kUnixMs, ""}));
}

TEST_CASE(log_filter_filter_level_off) {
    bord::log::LogFilter filter{};
    filter.levels[bord::log::level_index(bord::log::Level::kTrace)] = false;
    CHECK(!bord::log::filter_matches(filter, bord::log::StoredLine{bord::log::Level::kTrace, kUnixMs, "x"}));
    CHECK(bord::log::filter_matches(filter, bord::log::StoredLine{bord::log::Level::kInfo, kUnixMs, "x"}));
}

TEST_CASE(log_filter_filter_text_and_match_case) {
    bord::log::LogFilter filter{};
    filter.text = "disk";
    CHECK(bord::log::filter_matches(filter, bord::log::StoredLine{bord::log::Level::kInfo, kUnixMs, "Disk full"}));
    filter.match_case = true;
    CHECK(!bord::log::filter_matches(filter, bord::log::StoredLine{bord::log::Level::kInfo, kUnixMs, "Disk full"}));
    CHECK(bord::log::filter_matches(filter, bord::log::StoredLine{bord::log::Level::kInfo, kUnixMs, "disk full"}));
    filter.match_case = false;
    CHECK(bord::log::filter_matches(filter, bord::log::StoredLine{bord::log::Level::kInfo, kUnixMs, "disk full"}));
    CHECK(!bord::log::filter_matches(filter, bord::log::StoredLine{bord::log::Level::kInfo, kUnixMs, "dis"}));
}

TEST_CASE(log_filter_filter_text_folds_only_ascii_letters) {
    bord::log::LogFilter filter{};
    filter.text = "\xc3\xa9";
    CHECK(bord::log::filter_matches(filter, bord::log::StoredLine{bord::log::Level::kInfo, kUnixMs, "caf\xc3\xa9"}));
    filter.text = "\xc3\x89";
    CHECK(!bord::log::filter_matches(filter, bord::log::StoredLine{bord::log::Level::kInfo, kUnixMs, "caf\xc3\xa9"}));
}

TEST_CASE(log_filter_filter_level_off_wins_over_text) {
    bord::log::LogFilter filter{};
    filter.levels[bord::log::level_index(bord::log::Level::kTrace)] = false;
    filter.text = "x";
    CHECK(!bord::log::filter_matches(filter, bord::log::StoredLine{bord::log::Level::kTrace, kUnixMs, "x"}));
}
TEST_CASE(log_filter_filtered_lines_updates_incrementally_and_rebuilds) {
    bord::log::LogStore store{};
    REQUIRE(store.init(bord::log::StoreConfig{4U, 64U}) == takt::Status::kOk);
    bord::log::FilteredLines shown{};
    bord::log::LogFilter filter{};

    CHECK(shown.size() == 0U);
    shown.update(store, filter);
    CHECK(shown.size() == 0U);
    CHECK(shown.examined() == 0U);

    store.add(bord::log::Level::kInfo, kUnixMs, "a");
    store.add(bord::log::Level::kWarn, kUnixMs, "b");
    store.add(bord::log::Level::kInfo, kUnixMs, "c");
    shown.update(store, filter);
    CHECK(shown.examined() == 3U);
    CHECK(shown.size() == 3U);
    CHECK(shown.store_index(0U, store) == 0U);
    CHECK(shown.store_index(1U, store) == 1U);
    CHECK(shown.store_index(2U, store) == 2U);

    store.add(bord::log::Level::kInfo, kUnixMs, "d");
    shown.update(store, filter);
    CHECK(shown.examined() == 1U);
    CHECK(shown.size() == 4U);

    store.add(bord::log::Level::kWarn, kUnixMs, "e");
    shown.update(store, filter);
    CHECK(shown.examined() == 1U);
    CHECK(shown.size() == 4U);
    CHECK(shown_text(shown, store, 0U) == std::string_view{"b"});
    CHECK(shown_text(shown, store, 1U) == std::string_view{"c"});
    CHECK(shown_text(shown, store, 2U) == std::string_view{"d"});
    CHECK(shown_text(shown, store, 3U) == std::string_view{"e"});

    filter.levels.fill(false);
    filter.levels[bord::log::level_index(bord::log::Level::kWarn)] = true;
    shown.update(store, filter);
    CHECK(shown.examined() == 4U);
    CHECK(shown.size() == 2U);
    CHECK(shown_text(shown, store, 0U) == std::string_view{"b"});
    CHECK(shown_text(shown, store, 1U) == std::string_view{"e"});

    store.add(bord::log::Level::kInfo, kUnixMs, "f");
    store.add(bord::log::Level::kInfo, kUnixMs, "g");
    shown.update(store, filter);
    CHECK(shown.examined() == 2U);
    CHECK(shown.size() == 1U);
    CHECK(shown_text(shown, store, 0U) == std::string_view{"e"});

    store.add(bord::log::Level::kWarn, kUnixMs, "h");
    store.add(bord::log::Level::kWarn, kUnixMs, "i");
    store.add(bord::log::Level::kWarn, kUnixMs, "j");
    store.add(bord::log::Level::kWarn, kUnixMs, "k");
    store.add(bord::log::Level::kWarn, kUnixMs, "l");
    shown.update(store, filter);
    CHECK(shown.examined() == 4U);
    CHECK(shown.size() == 4U);
    CHECK(shown_text(shown, store, 0U) == std::string_view{"i"});
    CHECK(shown_text(shown, store, 1U) == std::string_view{"j"});
    CHECK(shown_text(shown, store, 2U) == std::string_view{"k"});
    CHECK(shown_text(shown, store, 3U) == std::string_view{"l"});

    store.clear();
    store.add(bord::log::Level::kWarn, kUnixMs, "m");
    shown.update(store, filter);
    CHECK(shown.examined() == 1U);
    CHECK(shown.size() == 1U);
    CHECK(shown_text(shown, store, 0U) == std::string_view{"m"});

    shown.update(store, filter);
    CHECK(shown.examined() == 0U);
    CHECK(shown.size() == 1U);

    filter.text = "zz";
    shown.update(store, filter);
    CHECK(shown.examined() == 1U);
    CHECK(shown.size() == 0U);

    shown.reset();
    filter = bord::log::LogFilter{};
    shown.update(store, filter);
    CHECK(shown.examined() == 1U);
    CHECK(shown.size() == 1U);
}

TEST_CASE(log_filter_filter_text_change_past_the_limit_does_not_rebuild) {
    bord::log::LogStore store{};
    REQUIRE(store.init(bord::log::StoreConfig{4U, 64U}) == takt::Status::kOk);
    store.add(bord::log::Level::kWarn, kUnixMs, "m");
    bord::log::FilteredLines shown{};
    bord::log::LogFilter filter{};
    filter.text = std::string(300U, 'a');
    shown.update(store, filter);
    CHECK(shown.examined() == 1U);
    filter.text = std::string(256U, 'a') + "zz";
    shown.update(store, filter);
    CHECK(shown.examined() == 0U);
}

TEST_CASE(log_filter_filtered_lines_matches_brute_force) {
    bord::log::LogStore store{};
    REQUIRE(store.init(bord::log::StoreConfig{1000U, 64U}) == takt::Status::kOk);
    bord::log::FilteredLines shown{};
    bord::log::LogFilter filter{};
    filter.levels.fill(false);
    filter.levels[bord::log::level_index(bord::log::Level::kError)] = true;
    filter.text = "7";

    for (std::size_t added{0U}; added < 3000U; ++added) {
        const bord::log::Level level{bord::log::level_from_index(added % bord::log::kLevelCount)};
        store.add(level, kUnixMs, "line " + std::to_string(added));
        if (((added + 1U) % 100U) == 0U) {
            shown.update(store, filter);
            check_against_store(shown, store, filter);
        }
    }

    filter.levels.fill(false);
    filter.levels[bord::log::level_index(bord::log::Level::kTrace)] = true;
    filter.levels[bord::log::level_index(bord::log::Level::kDebug)] = true;
    filter.text.clear();
    shown.update(store, filter);
    CHECK(shown.examined() == store.size());
    check_against_store(shown, store, filter);
}
TEST_CASE(log_filter_find_text_positions) {
    constexpr std::size_t kNone{std::string_view::npos};
    CHECK(bord::log::find_text("Disk FULL, disk full", "full", false) == 5U);
    CHECK(bord::log::find_text("Disk FULL, disk full", "full", false, 6U) == 16U);
    CHECK(bord::log::find_text("Disk FULL, disk full", "full", true) == 16U);
    CHECK(bord::log::find_text("Disk FULL, disk full", "full", true, 17U) == kNone);
    CHECK(bord::log::find_text("abc", "", false) == kNone);       // Nothing to find.
    CHECK(bord::log::find_text("abc", "abcd", false) == kNone);   // Longer than the text.
    CHECK(bord::log::find_text("abc", "c", false, 2U) == 2U);     // The last byte.
    CHECK(bord::log::find_text("abc", "c", false, 3U) == kNone);  // At the end.
    CHECK(bord::log::find_text("abc", "c", false, 9U) == kNone);  // Past the end.
    CHECK(bord::log::find_text("\xC3\x89t\xC3\xA9", "\xC3\xA9", false) == 3U);  // Only ASCII letters fold.
}
TEST_CASE(log_filter_filtered_lines_number_and_lower_bound) {
    bord::log::LogStore store{};
    REQUIRE(store.init(bord::log::StoreConfig{4U, 64U}) == takt::Status::kOk);
    bord::log::LogFilter filter{};
    filter.text = "hit";
    bord::log::FilteredLines shown{};
    store.add(bord::log::Level::kInfo, kUnixMs, "hit 0");   // number 0
    store.add(bord::log::Level::kInfo, kUnixMs, "miss 1");  // 1
    store.add(bord::log::Level::kInfo, kUnixMs, "hit 2");   // 2
    store.add(bord::log::Level::kInfo, kUnixMs, "hit 3");   // 3
    shown.update(store, filter);
    REQUIRE(shown.size() == 3U);
    CHECK(shown.number(0U) == 0U);
    CHECK(shown.number(1U) == 2U);
    CHECK(shown.number(2U) == 3U);
    CHECK(shown.lower_bound(0U) == 0U);
    CHECK(shown.lower_bound(1U) == 1U);  // The first at 1 or after: number 2.
    CHECK(shown.lower_bound(2U) == 1U);
    CHECK(shown.lower_bound(4U) == 3U);  // None: size().
    // Line 0 leaves (the history holds 4): the numbers stay, the positions move.
    store.add(bord::log::Level::kInfo, kUnixMs, "hit 4");
    shown.update(store, filter);
    REQUIRE(shown.size() == 3U);
    CHECK(shown.number(0U) == 2U);
    CHECK(shown.lower_bound(0U) == 0U);
    CHECK(shown.lower_bound(4U) == 2U);
    CHECK(shown_text(shown, store, shown.lower_bound(3U)) == "hit 3");
}

TEST_CASE(log_filter_used_text_cuts_to_the_limit_without_splitting_utf8) {
    CHECK(bord::log::used_text(std::string(300U, 'a')).size() == 256U);
    CHECK(bord::log::used_text(std::string(255U, 'a') + "\xc3\xa9").size() == 255U);
    CHECK(bord::log::used_text("abc") == std::string_view{"abc"});
    CHECK(bord::log::used_text("").empty());
}

TEST_CASE(log_filter_same_filter_compares_levels_case_texts_and_words) {
    bord::log::LogFilter a{};
    bord::log::LogFilter b{};
    CHECK(bord::log::same_filter(a, b));
    b.levels[bord::log::level_index(bord::log::Level::kFatal)] = false;
    CHECK(!bord::log::same_filter(a, b));
    b = bord::log::LogFilter{};
    b.match_case = true;
    CHECK(!bord::log::same_filter(a, b));
    b = bord::log::LogFilter{};
    a.text = "a";
    b.text = "b";
    CHECK(!bord::log::same_filter(a, b));
    a.text = std::string(300U, 'a');
    b.text = std::string(256U, 'a') + "zz";
    CHECK(bord::log::same_filter(a, b));
    // The search counts too, and is cut like the text.
    a.search = "x";
    CHECK(!bord::log::same_filter(a, b));
    b.search = "x";
    CHECK(bord::log::same_filter(a, b));
    a.search = std::string(300U, 'q');
    b.search = std::string(256U, 'q') + "!";
    CHECK(bord::log::same_filter(a, b));
    b.search = "q";
    CHECK(!bord::log::same_filter(a, b));
}

namespace {

bord::log::FilterOut out_rule(const std::string& text, const bool match_case = false) {
    bord::log::FilterOut out{};
    out.text = text;
    out.match_case = match_case;
    return out;
}

}  // namespace

// "Filter out": a word hides the lines that contain it.
TEST_CASE(log_filter_filter_out_hides_lines_with_the_word) {
    bord::log::LogStore store{};
    REQUIRE(store.init(bord::log::StoreConfig{10U, 64U}) == takt::Status::kOk);
    store.add(bord::log::Level::kInfo, 0, "heartbeat ok");
    const bord::log::StoredLine& line{store.line(0U)};

    CHECK(bord::log::filter_out_matches(out_rule("HEARTBEAT"), line));  // Without regard to case by default.
    CHECK(!bord::log::filter_out_matches(out_rule("HEARTBEAT", true), line));
    CHECK(bord::log::filter_out_matches(out_rule("beat", true), line));
    CHECK(!bord::log::filter_out_matches(out_rule("motor"), line));
    CHECK(!bord::log::filter_out_matches(out_rule(""), line));  // An empty word hides nothing.

    bord::log::LogFilter filter{};
    CHECK(bord::log::filter_matches(filter, line));
    filter.out.push_back(out_rule("nothing here"));
    CHECK(bord::log::filter_matches(filter, line));
    filter.out.push_back(out_rule("ok"));
    CHECK(!bord::log::filter_matches(filter, line));
    // The filter text cannot bring back a line that a word hides.
    filter.text = "heartbeat";
    CHECK(!bord::log::filter_matches(filter, line));
}

TEST_CASE(log_filter_filter_out_changes_rebuild_the_list) {
    bord::log::LogStore store{};
    REQUIRE(store.init(bord::log::StoreConfig{100U, 64U}) == takt::Status::kOk);
    for (std::uint32_t i{0U}; i < 30U; ++i) {
        store.add(bord::log::Level::kInfo, 0, ((i % 3U) == 0U) ? "heartbeat" : ("job " + std::to_string(i)));
    }
    bord::log::LogFilter filter{};
    bord::log::FilteredLines shown{};
    shown.update(store, filter);
    CHECK(shown.size() == 30U);

    filter.out.push_back(out_rule("heartbeat"));
    CHECK(!bord::log::same_filter(filter, bord::log::LogFilter{}));
    shown.update(store, filter);
    CHECK(shown.examined() == 30U);  // Rebuilt.
    CHECK(shown.size() == 20U);
    check_against_store(shown, store, filter);

    // New lines are examined with the words too.
    store.add(bord::log::Level::kInfo, 0, "heartbeat");
    store.add(bord::log::Level::kInfo, 0, "job 99");
    shown.update(store, filter);
    CHECK(shown.examined() == 2U);
    CHECK(shown.size() == 21U);

    bord::log::LogFilter other{filter};
    CHECK(bord::log::same_filter(filter, other));
    other.out[0U].match_case = true;
    CHECK(!bord::log::same_filter(filter, other));
    other = filter;
    other.out[0U].text = "heartbeats";
    CHECK(!bord::log::same_filter(filter, other));

    // Removing the word shows the lines again.
    filter.out.clear();
    shown.update(store, filter);
    CHECK(shown.size() == 32U);
}

TEST_CASE(log_filter_filter_out_uses_the_first_words_only) {
    bord::log::LogFilter filter{};
    for (std::size_t i{0U}; i < bord::log::kMaxFilterOuts; ++i) {
        filter.out.push_back(out_rule("word" + std::to_string(i)));
    }
    filter.out.push_back(out_rule("late"));
    CHECK(bord::log::filter_matches(filter, bord::log::StoredLine{bord::log::Level::kInfo, kUnixMs, "too late"}));
    CHECK(!bord::log::filter_matches(filter, bord::log::StoredLine{bord::log::Level::kInfo, kUnixMs, "word7"}));
    bord::log::LogFilter other{filter};
    other.out.push_back(out_rule("later"));
    CHECK(bord::log::same_filter(filter, other));
}

TEST_CASE(log_filter_a_line_must_contain_both_text_and_search) {
    bord::log::LogFilter filter{};
    filter.text = "disk";
    filter.search = "full";
    CHECK(bord::log::filter_matches(filter, bord::log::StoredLine{bord::log::Level::kInfo, kUnixMs, "Disk is FULL"}));
    CHECK(!bord::log::filter_matches(filter, bord::log::StoredLine{bord::log::Level::kInfo, kUnixMs, "disk ok"}));
    CHECK(!bord::log::filter_matches(filter, bord::log::StoredLine{bord::log::Level::kInfo, kUnixMs, "tank full"}));
    filter.match_case = true;
    CHECK(!bord::log::filter_matches(filter, bord::log::StoredLine{bord::log::Level::kInfo, kUnixMs, "disk FULL"}));
    CHECK(bord::log::filter_matches(filter, bord::log::StoredLine{bord::log::Level::kInfo, kUnixMs, "disk full"}));
    filter.text.clear();
    CHECK(bord::log::filter_matches(filter, bord::log::StoredLine{bord::log::Level::kInfo, kUnixMs, "tank full"}));
}

TEST_CASE(log_filter_search_change_rebuilds_and_same_filter_does_not) {
    bord::log::LogStore store{};
    REQUIRE(store.init(bord::log::StoreConfig{10U, 64U}) == takt::Status::kOk);
    store.add(bord::log::Level::kInfo, kUnixMs, "alpha");
    store.add(bord::log::Level::kInfo, kUnixMs, "beta");
    bord::log::FilteredLines shown{};
    bord::log::LogFilter filter{};
    shown.update(store, filter);
    CHECK(shown.size() == 2U);
    filter.search = "alp";
    shown.update(store, filter);
    CHECK(shown.examined() == 2U);
    CHECK(shown.size() == 1U);
    shown.update(store, filter);
    CHECK(shown.examined() == 0U);
    CHECK(shown.size() == 1U);
}

TEST_CASE(log_filter_contains_tells_whether_a_number_passes) {
    bord::log::LogStore store{};
    REQUIRE(store.init(bord::log::StoreConfig{4U, 64U}) == takt::Status::kOk);
    bord::log::LogFilter filter{};
    filter.text = "hit";
    bord::log::FilteredLines shown{};
    store.add(bord::log::Level::kInfo, kUnixMs, "hit 0");
    store.add(bord::log::Level::kInfo, kUnixMs, "miss 1");
    store.add(bord::log::Level::kInfo, kUnixMs, "hit 2");
    shown.update(store, filter);
    CHECK(shown.contains(0U));
    CHECK(!shown.contains(1U));
    CHECK(shown.contains(2U));
    CHECK(!shown.contains(3U));
    shown.reset();
    CHECK(!shown.contains(0U));
}

namespace {

/// A store, the search "hit", its matches and the cursor, driven like a panel frame.
struct SearchFixture final {
    bord::log::LogStore store{};
    bord::log::LogFilter filter{};
    bord::log::FilteredLines matches{};
    bord::log::MatchCursor cursor{};

    explicit SearchFixture(const std::size_t history) {
        REQUIRE(store.init(bord::log::StoreConfig{history, 64U}) == takt::Status::kOk);
        filter.search = "hit";
    }

    void add(const std::string& text, const bord::log::Level level = bord::log::Level::kInfo) {
        store.add(level, kUnixMs, text);
    }

    /// Updates the matches and the cursor like a panel frame; returns what the cursor asked.
    bool frame(const bool changed) {
        matches.update(store, filter);
        return cursor.update(matches, changed);
    }
};

}  // namespace

TEST_CASE(log_filter_match_cursor_starts_without_a_match) {
    SearchFixture f{10U};
    CHECK(!f.cursor.has());
    CHECK(f.cursor.position(f.matches) == f.matches.size());
    CHECK(!f.cursor.move(f.matches, true));
    CHECK(!f.cursor.move(f.matches, false));
    CHECK(!f.cursor.has());
}

TEST_CASE(log_filter_match_cursor_new_search_goes_to_the_newest) {
    SearchFixture f{10U};
    f.add("hit a");  // 0
    f.add("miss");   // 1
    f.add("hit b");  // 2
    f.add("miss");   // 3
    CHECK(f.frame(true));  // Asks the view to scroll.
    REQUIRE(f.cursor.has());
    CHECK(f.cursor.number() == 2U);
    CHECK(f.cursor.position(f.matches) == 1U);

    // Another new search starts at the newest again, wherever the cursor was.
    CHECK(f.cursor.move(f.matches, false));
    CHECK(f.cursor.number() == 0U);
    CHECK(f.frame(true));
    CHECK(f.cursor.number() == 2U);
}

TEST_CASE(log_filter_match_cursor_new_search_without_matches_has_none) {
    SearchFixture f{10U};
    f.add("miss");
    CHECK(!f.frame(true));
    CHECK(!f.cursor.has());
    CHECK(f.cursor.position(f.matches) == 0U);  // None: matches.size().
    CHECK(!f.cursor.move(f.matches, true));
}

TEST_CASE(log_filter_match_cursor_unchanged_search_keeps_the_current_by_number) {
    SearchFixture f{10U};
    f.add("hit 0");
    f.add("hit 1");
    f.add("hit 2");
    CHECK(f.frame(true));
    CHECK(f.cursor.number() == 2U);
    CHECK(f.cursor.move(f.matches, false));
    CHECK(f.cursor.number() == 1U);
    // New lines arrive: the current match stays.
    f.add("hit 3");
    f.add("miss");
    CHECK(!f.frame(false));
    CHECK(f.cursor.has());
    CHECK(f.cursor.number() == 1U);
    CHECK(f.cursor.position(f.matches) == 1U);
}

TEST_CASE(log_filter_match_cursor_follows_the_number_while_old_lines_leave) {
    SearchFixture f{4U};
    for (std::size_t i{0U}; i < 4U; ++i) {
        f.add("hit " + std::to_string(i));
    }
    CHECK(f.frame(true));
    CHECK(f.cursor.number() == 3U);
    f.add("hit 4");  // Line 0 leaves.
    f.add("hit 5");  // Line 1 leaves.
    CHECK(!f.frame(false));
    CHECK(f.cursor.number() == 3U);
    CHECK(f.cursor.position(f.matches) == 1U);  // Held: 2, 3, 4, 5.
}

TEST_CASE(log_filter_match_cursor_current_left_goes_to_the_next_newer) {
    SearchFixture f{3U};
    f.add("hit 0");
    f.add("hit 1");
    f.add("hit 2");
    CHECK(f.frame(true));
    CHECK(f.cursor.move(f.matches, false));
    CHECK(f.cursor.move(f.matches, false));
    CHECK(f.cursor.number() == 0U);
    f.add("hit 3");  // Line 0 leaves the history.
    CHECK(!f.frame(false));
    REQUIRE(f.cursor.has());
    CHECK(f.cursor.number() == 1U);  // The next newer match.

    // The current match leaves because its level is turned off: the next newer one is current.
    f.add("hit 4", bord::log::Level::kWarn);  // Held: 2, 3, 4 (line 1 left).
    CHECK(!f.frame(false));
    CHECK(f.cursor.number() == 2U);
    f.filter.levels[bord::log::level_index(bord::log::Level::kInfo)] = false;
    CHECK(!f.frame(false));
    CHECK(f.cursor.number() == 4U);  // Only line 4 passes.
}

TEST_CASE(log_filter_match_cursor_current_left_with_none_newer_goes_to_the_newest) {
    SearchFixture f{10U};
    f.add("hit 0", bord::log::Level::kWarn);
    f.add("hit 1", bord::log::Level::kWarn);
    f.add("hit 2");
    CHECK(f.frame(true));
    CHECK(f.cursor.number() == 2U);
    f.filter.levels[bord::log::level_index(bord::log::Level::kInfo)] = false;
    // Line 2 is off now; nothing is newer than it, so the newest match (line 1) is current.
    CHECK(!f.frame(false));
    CHECK(f.cursor.number() == 1U);
}

TEST_CASE(log_filter_match_cursor_clear_and_first_match_later) {
    SearchFixture f{10U};
    f.add("hit 0");
    f.add("hit 1");
    CHECK(f.frame(true));
    CHECK(f.cursor.has());
    f.store.clear();
    CHECK(!f.frame(false));
    CHECK(!f.cursor.has());
    // The first match of the search comes later: it is current, and the view is not asked to scroll.
    f.add("miss");
    CHECK(!f.frame(false));
    CHECK(!f.cursor.has());
    f.add("hit again");
    CHECK(!f.frame(false));
    REQUIRE(f.cursor.has());
    CHECK(f.cursor.number() == 1U);
    f.add("hit more");
    CHECK(!f.frame(false));
    CHECK(f.cursor.number() == 1U);  // Stays.
}

TEST_CASE(log_filter_match_cursor_wraps_around_in_both_directions) {
    SearchFixture f{10U};
    f.add("hit 0");
    f.add("miss");
    f.add("hit 2");
    f.add("hit 3");
    CHECK(f.frame(true));
    CHECK(f.cursor.number() == 3U);
    // After the newest comes the oldest.
    CHECK(f.cursor.move(f.matches, true));
    CHECK(f.cursor.number() == 0U);
    CHECK(f.cursor.move(f.matches, true));
    CHECK(f.cursor.number() == 2U);
    CHECK(f.cursor.move(f.matches, true));
    CHECK(f.cursor.number() == 3U);
    // Before the oldest comes the newest.
    CHECK(f.cursor.move(f.matches, false));
    CHECK(f.cursor.number() == 2U);
    CHECK(f.cursor.move(f.matches, false));
    CHECK(f.cursor.number() == 0U);
    CHECK(f.cursor.move(f.matches, false));
    CHECK(f.cursor.number() == 3U);
    CHECK(f.cursor.position(f.matches) == 2U);
}

TEST_CASE(log_filter_match_cursor_with_one_match_stays_on_it) {
    SearchFixture f{10U};
    f.add("miss");
    f.add("hit");
    CHECK(f.frame(true));
    CHECK(f.cursor.move(f.matches, true));
    CHECK(f.cursor.number() == 1U);
    CHECK(f.cursor.move(f.matches, false));
    CHECK(f.cursor.number() == 1U);
}

TEST_CASE(log_filter_match_cursor_move_when_the_matches_vanish) {
    SearchFixture f{10U};
    f.add("hit");
    CHECK(f.frame(true));
    f.store.clear();
    f.matches.update(f.store, f.filter);  // The cursor has not seen the change yet.
    CHECK(!f.cursor.move(f.matches, true));
    CHECK(!f.frame(false));
    CHECK(!f.cursor.has());
}

TEST_CASE(log_filter_match_cursor_reset_forgets_the_match) {
    SearchFixture f{10U};
    f.add("hit");
    CHECK(f.frame(true));
    f.cursor.reset();
    CHECK(!f.cursor.has());
    CHECK(f.cursor.position(f.matches) == f.matches.size());
}

TEST_CASE(log_filter_a_level_past_fatal_is_treated_as_fatal) {
    bord::log::StoredLine line{};
    line.level = static_cast<bord::log::Level>(9U);
    line.text = "odd";
    bord::log::LogFilter filter{};
    CHECK(bord::log::filter_matches(filter, line));
    filter.levels[bord::log::level_index(bord::log::Level::kFatal)] = false;
    CHECK(!bord::log::filter_matches(filter, line));
}
