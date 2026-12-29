#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

#include <unistd.h>

#include "takt/containers/span.hpp"
#include "takt/core/status.hpp"
#include "takt/file/whole_file.hpp"
#include "bord/log/export.hpp"
#include "bord/log/level.hpp"
#include "bord/log/store.hpp"
#include "test_framework.hpp"

// Tests of bord/log/export.hpp.

namespace {

using bord::log::ExportFormat;
using bord::log::Level;
using bord::log::StoredLine;

StoredLine stored_line(const Level level, const std::int64_t unix_ms, const std::string_view text) {
    return StoredLine{level, unix_ms, std::string{text}};
}

std::string exported_line(const ExportFormat format, const StoredLine& line, const std::int32_t utc_offset_minutes) {
    std::string out{};
    bord::log::append_export_line(format, line, utc_offset_minutes, out);
    return out;
}

void check_line(const ExportFormat format, const StoredLine& line, const std::string_view expected) {
    CHECK(exported_line(format, line, 0) == std::string{expected});
}

/// A private directory made with mkdtemp(), removed (with the files named in track()) by the destructor.
class TempDir final {
public:
    TempDir() {
        const char* const base{std::getenv("TMPDIR")};  // NOLINT(concurrency-mt-unsafe): read before any thread starts
        std::string pattern{((base != nullptr) && (base[0] != '\0')) ? std::string{base} : std::string{"/tmp"}};
        pattern.append("/bord_log_export_XXXXXX");
        const char* const created{::mkdtemp(pattern.data())};
        path_ = (created != nullptr) ? std::string{created} : std::string{};
    }
    ~TempDir() {
        for (const std::string& name : files_) {
            static_cast<void>(::unlink(entry(name).c_str()));
        }
        if (!path_.empty()) {
            static_cast<void>(::rmdir(path_.c_str()));
        }
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
    TempDir(TempDir&&) = delete;
    TempDir& operator=(TempDir&&) = delete;

    [[nodiscard]] bool valid() const noexcept { return !path_.empty(); }
    [[nodiscard]] std::string entry(const std::string& name) const { return path_ + "/" + name; }
    /// Remembers that the test may create the file @p name, so that the destructor removes it.
    [[nodiscard]] std::string track(const std::string& name) {
        files_.push_back(name);
        return entry(name);
    }

private:
    std::string path_{};
    std::vector<std::string> files_{};
};

void check_file(const std::string& path, const std::string_view expected) {
    std::vector<std::uint8_t> buffer(expected.size() + 1U);
    const takt::Result<std::size_t> count{
        takt::read_file(path.c_str(), takt::Span<std::uint8_t>{buffer.data(), buffer.size()})};
    REQUIRE(count.has_value());
    CHECK(count.value() == expected.size());
    CHECK((std::string{reinterpret_cast<const char*>(buffer.data()), count.value()} == std::string{expected}));
}

bool write_bytes(const std::string& path, const std::string& text) {
    return takt::is_ok(takt::write_file(
        path.c_str(),
        takt::Span<const std::uint8_t>{reinterpret_cast<const std::uint8_t*>(text.data()), text.size()}, 0x1A4U));
}

std::vector<StoredLine> sample_lines() {
    return std::vector<StoredLine>{stored_line(Level::kInfo, 0, "a"), stored_line(Level::kWarn, 1000, "b \"q\""),
                                   stored_line(Level::kError, 2000, "c")};
}

takt::Span<const StoredLine> span_of(const std::vector<StoredLine>& lines) {
    return takt::Span<const StoredLine>{lines.data(), lines.size()};
}

}  // namespace

TEST_CASE(log_export_begin_text_appends_nothing) {
    std::string out{"prefix"};
    bord::log::begin_export(ExportFormat::kText, out);
    CHECK(out == std::string{"prefix"});
}

TEST_CASE(log_export_begin_csv_appends_the_bom_and_header) {
    std::string out{};
    bord::log::begin_export(ExportFormat::kCsv, out);
    CHECK(out == std::string{"\xEF\xBB\xBF" "time,level,message\r\n"});
}

TEST_CASE(log_export_text_line) {
    check_line(ExportFormat::kText, stored_line(Level::kWarn, 0, "disk low"),
               "1970-01-01 00:00:00.000 WARN  disk low\n");
}

TEST_CASE(log_export_text_line_level_padding) {
    check_line(ExportFormat::kText, stored_line(Level::kError, 0, "x"), "1970-01-01 00:00:00.000 ERROR x\n");
    check_line(ExportFormat::kText, stored_line(Level::kInfo, 0, ""), "1970-01-01 00:00:00.000 INFO  \n");
}

TEST_CASE(log_export_text_line_uses_the_offset) {
    CHECK(exported_line(ExportFormat::kText, stored_line(Level::kInfo, 0, "x"), 180) ==
          std::string{"1970-01-01 03:00:00.000 INFO  x\n"});
}

TEST_CASE(log_export_csv_line_quotes_and_doubles_quotes) {
    check_line(ExportFormat::kCsv, stored_line(Level::kInfo, 0, "say \"hi\", then go"),
               "1970-01-01 00:00:00.000,INFO,\"say \"\"hi\"\", then go\"\r\n");
}

TEST_CASE(log_export_csv_line_prefixes_formulas_with_a_quote) {
    check_line(ExportFormat::kCsv, stored_line(Level::kWarn, 0, "=SUM(A1)"),
               "1970-01-01 00:00:00.000,WARN,\"'=SUM(A1)\"\r\n");
    check_line(ExportFormat::kCsv, stored_line(Level::kWarn, 0, "-5 degrees"),
               "1970-01-01 00:00:00.000,WARN,\"'-5 degrees\"\r\n");
    check_line(ExportFormat::kCsv, stored_line(Level::kWarn, 0, "+1"), "1970-01-01 00:00:00.000,WARN,\"'+1\"\r\n");
    check_line(ExportFormat::kCsv, stored_line(Level::kWarn, 0, "@me"), "1970-01-01 00:00:00.000,WARN,\"'@me\"\r\n");
    check_line(ExportFormat::kCsv, stored_line(Level::kWarn, 0, "a=b"), "1970-01-01 00:00:00.000,WARN,\"a=b\"\r\n");
}

TEST_CASE(log_export_csv_line_with_empty_text) {
    check_line(ExportFormat::kCsv, stored_line(Level::kFatal, 0, ""), "1970-01-01 00:00:00.000,FATAL,\"\"\r\n");
}

TEST_CASE(log_export_csv_line_with_utf8_text) {
    check_line(ExportFormat::kCsv, stored_line(Level::kInfo, 0, "caf\xc3\xa9"),
               "1970-01-01 00:00:00.000,INFO,\"caf\xc3\xa9\"\r\n");
}

TEST_CASE(log_export_unknown_format_appends_nothing) {
    const StoredLine line{stored_line(Level::kInfo, 0, "x")};
    std::string out{"kept"};
    bord::log::begin_export(static_cast<ExportFormat>(7), out);
    bord::log::append_export_line(static_cast<ExportFormat>(7), line, 0, out);
    CHECK(out == std::string{"kept"});
}

TEST_CASE(log_export_append_keeps_the_previous_line) {
    std::string out{};
    bord::log::append_export_line(ExportFormat::kText, stored_line(Level::kInfo, 0, "a"), 0, out);
    bord::log::append_export_line(ExportFormat::kText, stored_line(Level::kError, 1000, "b"), 0, out);
    CHECK(out == std::string{"1970-01-01 00:00:00.000 INFO  a\n"
                             "1970-01-01 00:00:01.000 ERROR b\n"});
}

TEST_CASE(log_export_format_for_path) {
    CHECK(bord::log::export_format_for_path("log.csv") == ExportFormat::kCsv);
    CHECK(bord::log::export_format_for_path("/a/b/LOG.CSV") == ExportFormat::kCsv);
    CHECK(bord::log::export_format_for_path("x.CsV") == ExportFormat::kCsv);
    CHECK(bord::log::export_format_for_path(".csv") == ExportFormat::kCsv);
    CHECK(bord::log::export_format_for_path("log.txt") == ExportFormat::kText);
    CHECK(bord::log::export_format_for_path("log") == ExportFormat::kText);
    CHECK(bord::log::export_format_for_path("csv") == ExportFormat::kText);
    CHECK(bord::log::export_format_for_path("log.csv.bak") == ExportFormat::kText);
    CHECK(bord::log::export_format_for_path("") == ExportFormat::kText);
}

TEST_CASE(log_export_extension) {
    CHECK(bord::log::export_extension(ExportFormat::kText) == std::string_view{".txt"});
    CHECK(bord::log::export_extension(ExportFormat::kCsv) == std::string_view{".csv"});
}

TEST_CASE(log_export_dated_name) {
    // 2024-11-24 10:00:01.234 UTC.
    CHECK(bord::log::dated_export_name(1732442401234, 0, ExportFormat::kCsv) ==
          std::string{"bordwerk-log-2024-11-24-100001.csv"});
    CHECK(bord::log::dated_export_name(1732442401234, 180, ExportFormat::kText) ==
          std::string{"bordwerk-log-2024-11-24-130001.txt"});
    CHECK(bord::log::dated_export_name(0, 0, ExportFormat::kText) == std::string{"bordwerk-log-1970-01-01-000000.txt"});
    CHECK(bord::log::dated_export_name(-1, 0, ExportFormat::kCsv) == std::string{"bordwerk-log-1969-12-31-235959.csv"});
}

TEST_CASE(log_export_lines_text_writes_the_exact_bytes) {
    TempDir directory{};
    REQUIRE(directory.valid());
    const std::vector<StoredLine> lines{sample_lines()};
    const std::string path{directory.track("all.txt")};
    REQUIRE(takt::is_ok(bord::log::export_lines(path.c_str(), ExportFormat::kText, span_of(lines), 0, false)));
    check_file(path, "1970-01-01 00:00:00.000 INFO  a\n"
                     "1970-01-01 00:00:01.000 WARN  b \"q\"\n"
                     "1970-01-01 00:00:02.000 ERROR c\n");
}

TEST_CASE(log_export_lines_csv_writes_the_exact_bytes) {
    TempDir directory{};
    REQUIRE(directory.valid());
    const std::vector<StoredLine> lines{sample_lines()};
    const std::string path{directory.track("all.csv")};
    REQUIRE(takt::is_ok(bord::log::export_lines(path.c_str(), ExportFormat::kCsv, span_of(lines), 0, false)));
    check_file(path, "\xEF\xBB\xBF" "time,level,message\r\n"
                     "1970-01-01 00:00:00.000,INFO,\"a\"\r\n"
                     "1970-01-01 00:00:01.000,WARN,\"b \"\"q\"\"\"\r\n"
                     "1970-01-01 00:00:02.000,ERROR,\"c\"\r\n");
}

TEST_CASE(log_export_lines_writes_only_the_header_without_lines) {
    TempDir directory{};
    REQUIRE(directory.valid());
    const std::vector<StoredLine> lines{};
    const std::string csv_path{directory.track("none.csv")};
    REQUIRE(takt::is_ok(bord::log::export_lines(csv_path.c_str(), ExportFormat::kCsv, span_of(lines), 0, false)));
    check_file(csv_path, "\xEF\xBB\xBF" "time,level,message\r\n");
    const std::string text_path{directory.track("none.txt")};
    REQUIRE(takt::is_ok(bord::log::export_lines(text_path.c_str(), ExportFormat::kText, span_of(lines), 0, false)));
    check_file(text_path, "");
}

TEST_CASE(log_export_lines_writes_many_lines_in_chunks) {
    TempDir directory{};
    REQUIRE(directory.valid());
    std::vector<StoredLine> lines{};
    for (std::int32_t i{0}; i < 5000; ++i) {
        lines.push_back(stored_line(Level::kInfo, static_cast<std::int64_t>(i),
                                    "line " + std::to_string(i) + std::string(100U, 'x')));
    }
    std::string expected{};
    bord::log::begin_export(ExportFormat::kText, expected);
    for (const StoredLine& line : lines) {
        bord::log::append_export_line(ExportFormat::kText, line, 0, expected);
    }
    CHECK(expected.size() > bord::log::kExportChunkBytes);

    const std::string path{directory.track("large.txt")};
    REQUIRE(takt::is_ok(bord::log::export_lines(path.c_str(), ExportFormat::kText, span_of(lines), 0, false)));
    check_file(path, expected);
}

TEST_CASE(log_export_lines_refuses_an_existing_file) {
    TempDir directory{};
    REQUIRE(directory.valid());
    const std::string path{directory.track("exists.txt")};
    REQUIRE(write_bytes(path, "keep me"));
    const std::vector<StoredLine> lines{sample_lines()};
    CHECK(bord::log::export_lines(path.c_str(), ExportFormat::kText, span_of(lines), 0, false) ==
          takt::Status::kAlreadyExists);
    check_file(path, "keep me");
}

TEST_CASE(log_export_lines_overwrites_when_asked) {
    TempDir directory{};
    REQUIRE(directory.valid());
    const std::string path{directory.track("over.txt")};
    REQUIRE(write_bytes(path, std::string(10000U, 'x')));
    const std::vector<StoredLine> lines{stored_line(Level::kInfo, 0, "only")};
    REQUIRE(takt::is_ok(bord::log::export_lines(path.c_str(), ExportFormat::kText, span_of(lines), 0, true)));
    check_file(path, "1970-01-01 00:00:00.000 INFO  only\n");
}

TEST_CASE(log_export_lines_overwrite_creates_a_missing_file) {
    TempDir directory{};
    REQUIRE(directory.valid());
    const std::string path{directory.track("new.txt")};
    const std::vector<StoredLine> lines{stored_line(Level::kInfo, 0, "only")};
    REQUIRE(takt::is_ok(bord::log::export_lines(path.c_str(), ExportFormat::kText, span_of(lines), 0, true)));
    check_file(path, "1970-01-01 00:00:00.000 INFO  only\n");
}

TEST_CASE(log_export_lines_reports_a_missing_directory) {
    const TempDir directory{};
    REQUIRE(directory.valid());
    const std::vector<StoredLine> lines{sample_lines()};
    const std::string path{directory.entry("no/such/dir/out.txt")};
    CHECK(bord::log::export_lines(path.c_str(), ExportFormat::kText, span_of(lines), 0, false) ==
          takt::Status::kNotFound);
    CHECK(bord::log::export_lines(path.c_str(), ExportFormat::kText, span_of(lines), 0, true) ==
          takt::Status::kNotFound);
}

TEST_CASE(log_export_lines_rejects_a_null_or_empty_path) {
    const std::vector<StoredLine> lines{sample_lines()};
    CHECK(bord::log::export_lines(nullptr, ExportFormat::kText, span_of(lines), 0, false) ==
          takt::Status::kInvalidArgument);
    CHECK(bord::log::export_lines("", ExportFormat::kCsv, span_of(lines), 0, true) ==
          takt::Status::kInvalidArgument);
}
