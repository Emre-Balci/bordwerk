#include "bord/log/export.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include "bord/log/level.hpp"
#include "bord/log/store.hpp"
#include "bord/log/text.hpp"
#include "takt/containers/span.hpp"
#include "takt/core/status.hpp"
#include "takt/file/file.hpp"

namespace bord::log {
namespace {

[[nodiscard]] takt::Span<const std::uint8_t> bytes_of(const std::string& text) noexcept {
    // Deviation (MISRA C++:2023 Rule 8.2.5): char to unsigned char storage is the file API's byte view.
    return takt::Span<const std::uint8_t>{reinterpret_cast<const std::uint8_t*>(text.data()), text.size()};
}

void append_csv_text(const std::string_view text, std::string& out) noexcept {
    out.push_back('"');
    if (!text.empty()) {
        const char first{text[0U]};
        if ((first == '=') || (first == '+') || (first == '-') || (first == '@')) {
            out.push_back('\'');
        }
    }
    for (const char character : text) {
        if (character == '"') {
            out.push_back('"');
        }
        out.push_back(character);
    }
    out.push_back('"');
}

/// Writes everything gathered in @p chunk and empties it.
[[nodiscard]] takt::Status write_chunk(takt::File& file, std::string& chunk) noexcept {
    const takt::Status status{file.write_all(bytes_of(chunk))};
    if (takt::is_ok(status)) {
        chunk.clear();
    }
    return status;
}

[[nodiscard]] char ascii_lower(const char character) noexcept {
    return ((character >= 'A') && (character <= 'Z')) ? static_cast<char>(character - 'A' + 'a') : character;
}

}  // namespace

void begin_export(const ExportFormat format, std::string& out) noexcept {
    if (format == ExportFormat::kCsv) {
        out.append(kUtf8Bom);
        out.append(kCsvHeader);
    }
}

void append_export_line(const ExportFormat format, const StoredLine& line, const std::int32_t utc_offset_minutes,
                        std::string& out) noexcept {
    if ((format != ExportFormat::kText) && (format != ExportFormat::kCsv)) {
        return;
    }
    const DateTimeText date{format_date_time(line.unix_ms, utc_offset_minutes)};
    const std::string_view level{to_string(line.level)};
    if (format == ExportFormat::kText) {
        out.append(date.data(), date.size());
        out.push_back(' ');
        out.append(level);
        out.append((level.size() < kLevelNameWidth) ? (kLevelNameWidth - level.size()) : 0U, ' ');
        out.push_back(' ');
        out.append(line.text);
        out.push_back('\n');
    } else {
        out.append(date.data(), date.size());
        out.push_back(',');
        out.append(level);
        out.push_back(',');
        append_csv_text(line.text, out);
        out.append("\r\n");
    }
}

ExportFormat export_format_for_path(const std::string_view path) noexcept {
    constexpr std::string_view kCsvSuffix{".csv"};
    if (path.size() < kCsvSuffix.size()) {
        return ExportFormat::kText;
    }
    const std::string_view tail{path.substr(path.size() - kCsvSuffix.size())};
    for (std::size_t i{0U}; i < kCsvSuffix.size(); ++i) {
        if (ascii_lower(tail[i]) != kCsvSuffix[i]) {
            return ExportFormat::kText;
        }
    }
    return ExportFormat::kCsv;
}

std::string_view export_extension(const ExportFormat format) noexcept {
    return (format == ExportFormat::kCsv) ? std::string_view{".csv"} : std::string_view{".txt"};
}

std::string dated_export_name(const std::int64_t unix_ms, const std::int32_t utc_offset_minutes,
                              const ExportFormat format) noexcept {
    const DateTimeText now{format_date_time(unix_ms, utc_offset_minutes)};
    std::string name{"bordwerk-log-"};
    name.append(now.data(), 10U);  // YYYY-MM-DD
    name.push_back('-');
    name.append(now.data() + 11U, 2U);  // HH
    name.append(now.data() + 14U, 2U);  // MM
    name.append(now.data() + 17U, 2U);  // SS
    name.append(export_extension(format));
    return name;
}

takt::Status export_lines(const char* const path, const ExportFormat format, const takt::Span<const StoredLine> lines,
                          const std::int32_t utc_offset_minutes, const bool overwrite) noexcept {
    if ((path == nullptr) || (path[0] == '\0')) {
        return takt::Status::kInvalidArgument;
    }
    takt::File file{};
    const takt::FileCreation creation{overwrite ? takt::FileCreation::kCreateOrTruncate
                                                : takt::FileCreation::kCreateNew};
    takt::Status status{file.open(path, takt::FileOptions{takt::FileAccess::kWriteOnly, creation})};
    if (!takt::is_ok(status)) {
        return status;
    }

    std::string chunk{};
    chunk.reserve(kExportChunkBytes);
    begin_export(format, chunk);
    for (std::size_t i{0U}; i < lines.size(); ++i) {
        append_export_line(format, lines[i], utc_offset_minutes, chunk);
        if (chunk.size() >= kExportChunkBytes) {
            status = write_chunk(file, chunk);
            if (!takt::is_ok(status)) {
                return status;
            }
        }
    }
    if (!chunk.empty()) {
        status = write_chunk(file, chunk);
    }
    const takt::Status close_status{file.close()};
    return takt::is_ok(status) ? close_status : status;
}

}  // namespace bord::log
