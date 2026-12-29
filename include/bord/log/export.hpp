/// @file export.hpp
/// @brief Writing log lines to a file, as text or CSV.
///
/// Writing a file blocks: bordwerk calls export_lines() on a worker thread, with a copy of the lines (the store belongs
/// to the UI thread).

#ifndef BORD_LOG_EXPORT_HPP
#define BORD_LOG_EXPORT_HPP

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include "bord/log/store.hpp"
#include "takt/containers/span.hpp"
#include "takt/core/status.hpp"

namespace bord::log {

enum class ExportFormat : std::uint8_t { kText, kCsv };

/// The first line of a CSV export (after kUtf8Bom).
inline constexpr std::string_view kCsvHeader{"time,level,message\r\n"};
/// A CSV export starts with it, so that spreadsheets read the file as UTF-8.
inline constexpr std::string_view kUtf8Bom{"\xEF\xBB\xBF"};
/// export_lines() writes in pieces of about this many bytes, so its memory stays bounded.
inline constexpr std::size_t kExportChunkBytes{65536U};

/// Appends what comes before the lines: nothing for text; kUtf8Bom and kCsvHeader for CSV.
void begin_export(ExportFormat format, std::string& out) noexcept;

/// Appends @p line, its time shown with format_date_time(line.unix_ms, @p utc_offset_minutes) (text.hpp):
/// - text: "<date time> <LEVEL padded to kLevelNameWidth> <text>\n", e.g. "2026-12-14 10:00:00.000 WARN  disk low\n";
/// - CSV: "<date time>,<LEVEL>,<"text">\r\n" (RFC 4180): the text in double quotes with each '"' doubled, and a '\''
///   put before it when it starts with '=', '+', '-' or '@' (so that a spreadsheet does not run it as a formula).
void append_export_line(ExportFormat format, const StoredLine& line, std::int32_t utc_offset_minutes,
                        std::string& out) noexcept;

/// kCsv when @p path ends in ".csv" (ASCII case ignored), else kText.
[[nodiscard]] ExportFormat export_format_for_path(std::string_view path) noexcept;

/// ".txt" or ".csv".
[[nodiscard]] std::string_view export_extension(ExportFormat format) noexcept;

/// A file name for an export made at @p unix_ms (local time by @p utc_offset_minutes):
/// "bordwerk-log-YYYY-MM-DD-HHMMSS" and export_extension(@p format), e.g. "bordwerk-log-2026-12-14-153012.csv".
[[nodiscard]] std::string dated_export_name(std::int64_t unix_ms, std::int32_t utc_offset_minutes,
                                            ExportFormat format) noexcept;

/// Writes begin_export() and then each of @p lines with append_export_line() to the file @p path, in pieces of about
/// kExportChunkBytes. Blocking: not for the UI thread.
/// - @p overwrite false: the file is created and must not exist (takt::FileCreation::kCreateNew); an existing file
///   is left untouched and kAlreadyExists returned, so the caller can ask before overwriting it.
/// - @p overwrite true: an existing file is truncated and rewritten.
/// @return kOk; kInvalidArgument for a null or empty path; kAlreadyExists as above; otherwise takt::File's errors
///         (kNotFound for a missing folder, kPermissionDenied, kResourceLimit, …). After an error past the opening,
///         the file may be partly written.
[[nodiscard]] takt::Status export_lines(const char* path, ExportFormat format, takt::Span<const StoredLine> lines,
                                        std::int32_t utc_offset_minutes, bool overwrite) noexcept;

}  // namespace bord::log

#endif  // BORD_LOG_EXPORT_HPP
