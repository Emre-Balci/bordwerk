#include "bord/cli/manifest.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <limits>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "takt/containers/span.hpp"
#include "takt/file/whole_file.hpp"
#include "takt/json/json_reader.hpp"
#include "takt/numeric/float.hpp"
#include "takt/numeric/number_text.hpp"
#include "bord/cli/process.hpp"
#include "bord/host/command.hpp"
#include "bord/host/registry.hpp"

namespace bord::cli {

namespace {

using takt::JsonReader;
using takt::JsonType;
using takt::Status;

constexpr std::size_t kMaxManifestBytes{1U << 20U};
constexpr std::size_t kMaxMetricOutput{1U << 20U};
constexpr std::chrono::milliseconds kMinMetricTime{100};  ///< also with a period of 0, which means as often as possible

// ---------------------------------------------------------------------------------------------------------------
// Running the program

[[nodiscard]] Status run_reporting(const std::string& program, const std::vector<std::string>& args,
                                   const std::vector<std::string>& extra, const host::CancelToken& cancel,
                                   host::Output& out) noexcept {
    std::vector<std::string> argv{};
    argv.reserve(args.size() + extra.size() + 1U);
    argv.push_back(program);
    argv.insert(argv.end(), args.begin(), args.end());
    argv.insert(argv.end(), extra.begin(), extra.end());
    out.progress(-1.0F);
    const LineSink sink{[&out](const std::string_view line) noexcept { out.line(line); }};
    ProcessOptions options{};
    options.cancel = &cancel.flag();
    // All of it: what waits for the screen is bounded, and the last lines say how the command ended.
    options.max_output = std::numeric_limits<std::size_t>::max();
    options.on_refused = [&out]() {
        out.line("warning: bordwerk may not stop this command, which runs as another user: waiting for it to end");
    };
    ProcessResult result{};
    Status status{run_process(argv, options, sink, result)};
    if (status == Status::kNotFound) {
        out.line("cannot run \"" + program + "\": not found");
    } else if (status == Status::kOk) {
        if (result.signal != 0) {
            out.line("stopped by signal " + std::to_string(result.signal));
            status = Status::kSystemError;
        } else if (result.exit_code != 0) {
            out.line("exit status " + std::to_string(result.exit_code));
            status = Status::kSystemError;
        } else {
            // kOk.
        }
    } else {
        // kInterrupted, or a spawn failure.
    }
    return status;
}

// ---------------------------------------------------------------------------------------------------------------
// Reading numbers and JSON values out of program output

[[nodiscard]] bool is_digit(const char c) noexcept {
    return (c >= '0') && (c <= '9');
}

[[nodiscard]] std::string_view trimmed(const std::string_view text) noexcept {
    std::size_t first{0U};
    std::size_t last{text.size()};
    while ((first < last) && ((text[first] == ' ') || (text[first] == '\t') || (text[first] == '\r'))) {
        ++first;
    }
    while ((last > first) && ((text[last - 1U] == ' ') || (text[last - 1U] == '\t') || (text[last - 1U] == '\r'))) {
        --last;
    }
    return text.substr(first, last - first);
}

[[nodiscard]] std::string_view first_line(const std::string_view text) noexcept {
    const std::size_t end{text.find('\n')};
    return trimmed(text.substr(0U, end));
}

/// Reads the number that starts at @p start (a sign, digits, a fraction), if any; @p end is where it stopped.
[[nodiscard]] bool number_at(const std::string_view text, const std::size_t start, std::size_t& end,
                             double& out) noexcept {
    const bool signed_start{((text[start] == '-') || (text[start] == '+')) && ((start + 1U) < text.size())};
    const std::size_t begin{signed_start ? (start + 1U) : start};
    const bool leading_point{(text[begin] == '.') && ((begin + 1U) < text.size()) && is_digit(text[begin + 1U])};
    end = begin;
    bool ok{false};
    if (is_digit(text[begin]) || leading_point) {
        while ((end < text.size()) && is_digit(text[end])) {
            ++end;
        }
        if (((end + 1U) < text.size()) && (text[end] == '.') && is_digit(text[end + 1U])) {
            ++end;
            while ((end < text.size()) && is_digit(text[end])) {
                ++end;
            }
        }
        std::string token{};
        if (text[start] == '-') {
            token.push_back('-');
        }
        token.append(text.substr(begin, end - begin));
        double value{0.0};
        ok = takt::is_ok(takt::parse_number(takt::Span<const char>{token.data(), token.size()}, value));
        out = ok ? value : out;
    }
    return ok;
}

/// In the object that comes next, moves to the value of member @p segment. @return kNotFound if there is none.
[[nodiscard]] Status find_member(JsonReader& reader, const std::string_view segment) noexcept {
    Status status{reader.expect('{')};
    bool found{false};
    bool more{takt::is_ok(status) && (!reader.consume_if('}'))};
    for (std::size_t round{0U}; more && (round < reader.size()); ++round) {
        takt::Span<const char> name{};
        status = reader.read_string(name);
        if (takt::is_ok(status)) {
            status = reader.expect(':');
        }
        if (!takt::is_ok(status)) {
            more = false;
        } else if (std::string_view{name.data(), name.size()} == segment) {
            found = true;
            more = false;
        } else {
            status = reader.skip_value();
            more = takt::is_ok(status) && reader.consume_if(',');
        }
    }
    return (takt::is_ok(status) && (!found)) ? Status::kNotFound : status;
}

/// Reads the number or string that comes next, as text.
[[nodiscard]] Status read_leaf(JsonReader& reader, std::string& value, bool& is_number) noexcept {
    Status status{Status::kInvalidArgument};
    takt::Span<const char> raw{};
    const JsonType type{reader.peek()};
    if (type == JsonType::kNumber) {
        status = reader.read_number(raw);
        is_number = true;
        value.assign(raw.data(), raw.size());
    } else if (type == JsonType::kString) {
        status = reader.read_string(raw);
        is_number = false;
        std::string decoded(raw.size(), '\0');
        const takt::Result<std::size_t> size{
            takt::unescape(raw, takt::Span<char>{decoded.data(), decoded.size()})};
        if (takt::is_ok(status)) {
            status = size.status();
        }
        if (takt::is_ok(status)) {
            decoded.resize(size.value());
            value = std::move(decoded);
        }
    } else {
        // Not a leaf.
    }
    return status;
}

/// The value at the dotted @p key of the JSON object @p text: a number (is_number) or a string, as text.
[[nodiscard]] Status json_lookup(const std::string_view text, const std::string_view key, std::string& value,
                                 bool& is_number) noexcept {
    JsonReader reader{takt::Span<const char>{text.data(), text.size()}};
    Status status{Status::kOk};
    std::size_t begin{0U};
    bool last{false};
    for (std::size_t level{0U}; (level <= key.size()) && (!last) && takt::is_ok(status); ++level) {
        const std::size_t dot{key.find('.', begin)};
        last = (dot == std::string_view::npos);
        const std::size_t length{last ? (key.size() - begin) : (dot - begin)};
        status = find_member(reader, key.substr(begin, length));
        begin = last ? begin : (dot + 1U);
    }
    if (takt::is_ok(status)) {
        status = read_leaf(reader, value, is_number);
    }
    return status;
}

enum class ParseMode : std::uint8_t { kNumber, kJson, kText };

[[nodiscard]] Status sample_from(const std::string_view output, const ParseMode mode, const std::string& key,
                                 host::MetricSample& sample) noexcept {
    Status status{Status::kOk};
    double number{0.0};
    if (mode == ParseMode::kNumber) {
        status = first_number(output, number) ? Status::kOk : Status::kInvalidArgument;
        sample.value = number;
    } else if (mode == ParseMode::kText) {
        sample.text.assign(first_line(output));
        if (first_number(sample.text, number)) {
            sample.value = number;
        }
    } else {
        std::string value{};
        bool is_number{false};
        status = json_lookup(output, key, value, is_number);
        if (takt::is_ok(status)) {
            if (is_number) {
                status = takt::parse_number(takt::Span<const char>{value.data(), value.size()}, number);
                sample.value = number;
            } else {
                sample.text = value;
                if (first_number(value, number)) {
                    sample.value = number;
                }
            }
        }
    }
    return status;
}

// ---------------------------------------------------------------------------------------------------------------
// Parsing the manifest

struct ParsedCommand final {
    host::CommandSpec spec{};
    std::vector<std::string> args{};
};

struct ParsedMetric final {
    host::MetricSpec spec{};
    std::vector<std::string> args{};
    ParseMode mode{ParseMode::kNumber};
    std::string key{};
};

struct ParsedAction final {
    host::FileActionSpec spec{};
    std::vector<std::string> args{};
};

struct Parser final {
    JsonReader reader;
    std::string* error{nullptr};
};

[[nodiscard]] Status fail(Parser& parser, const std::string& where, const std::string& message) noexcept {
    *parser.error = where.empty() ? message : (where + ": " + message);
    return Status::kInvalidArgument;
}

[[nodiscard]] bool named(const takt::Span<const char> name, const std::string_view expected) noexcept {
    return std::string_view{name.data(), name.size()} == expected;
}

[[nodiscard]] std::string index_name(const std::string_view list, const std::size_t index) {
    return std::string{list} + "[" + std::to_string(index) + "]";
}

[[nodiscard]] Status read_str(Parser& parser, std::string& out) noexcept {
    takt::Span<const char> raw{};
    Status status{parser.reader.read_string(raw)};
    if (takt::is_ok(status)) {
        std::string decoded(raw.size(), '\0');
        const takt::Result<std::size_t> size{takt::unescape(raw, takt::Span<char>{decoded.data(), decoded.size()})};
        status = size.status();
        if (size.has_value()) {
            decoded.resize(size.value());
            out = std::move(decoded);
        }
    }
    return status;
}

/// A string, number or boolean, as the text a parameter carries.
[[nodiscard]] Status read_scalar(Parser& parser, std::string& out) noexcept {
    Status status{Status::kOk};
    const JsonType type{parser.reader.peek()};
    if (type == JsonType::kString) {
        status = read_str(parser, out);
    } else if (type == JsonType::kNumber) {
        takt::Span<const char> raw{};
        status = parser.reader.read_number(raw);
        out.assign(raw.data(), raw.size());
    } else if (type == JsonType::kBool) {
        bool value{false};
        status = parser.reader.read_bool(value);
        out = value ? "true" : "false";
    } else {
        status = parser.reader.skip_value();
        out.clear();
    }
    return status;
}

[[nodiscard]] Status read_double_value(Parser& parser, double& out) noexcept {
    return takt::read_double(parser.reader, out);
}

[[nodiscard]] Status read_strings(Parser& parser, std::vector<std::string>& out) noexcept {
    out.clear();
    return takt::for_each_element(parser.reader, [&parser, &out](const std::size_t) noexcept {
        std::string item{};
        const Status status{read_str(parser, item)};
        if (takt::is_ok(status)) {
            out.push_back(std::move(item));
        }
        return status;
    });
}

/// The first character of @p text as a code point (0 for none or a bad sequence).
[[nodiscard]] char32_t first_glyph(const std::string& text) noexcept {
    char32_t glyph{0U};
    if (!text.empty()) {
        const auto byte = [&text](const std::size_t i) noexcept {
            return static_cast<std::uint32_t>(static_cast<unsigned char>(text[i]));
        };
        const std::uint32_t lead{byte(0U)};
        std::size_t length{1U};
        std::uint32_t value{lead};
        if (lead >= 0xF0U) {
            length = 4U;
            value = lead & 0x07U;
        } else if (lead >= 0xE0U) {
            length = 3U;
            value = lead & 0x0FU;
        } else if (lead >= 0xC0U) {
            length = 2U;
            value = lead & 0x1FU;
        } else {
            // ASCII (or a stray continuation byte, taken as is).
        }
        if (text.size() >= length) {
            for (std::size_t i{1U}; i < length; ++i) {
                value = (value << 6U) | (byte(i) & 0x3FU);
            }
            glyph = static_cast<char32_t>(value);
        }
    }
    return glyph;
}

[[nodiscard]] Status read_glyph(Parser& parser, char32_t& out) noexcept {
    std::string text{};
    const Status status{read_str(parser, text)};
    out = first_glyph(text);
    return status;
}

[[nodiscard]] bool param_kind_from(const std::string& text, host::ParamKind& kind) noexcept {
    bool known{true};
    if (text.empty() || (text == "text")) {
        kind = host::ParamKind::kText;
    } else if (text == "flag") {
        kind = host::ParamKind::kFlag;
    } else if (text == "integer") {
        kind = host::ParamKind::kInteger;
    } else if (text == "number") {
        kind = host::ParamKind::kNumber;
    } else if (text == "path") {
        kind = host::ParamKind::kPath;
    } else if (text == "choice") {
        kind = host::ParamKind::kChoice;
    } else {
        known = false;
    }
    return known;
}

/// "min" and "max" of a parameter as written, until its kind is known. Infinite: not given.
struct ParamRange final {
    double min{-std::numeric_limits<double>::infinity()};
    double max{std::numeric_limits<double>::infinity()};
};

/// Gives @p param, whose kind is known, its range. @return what is wrong with it; empty when nothing is.
[[nodiscard]] std::string apply_range(const ParamRange& range, host::ParamSpec& param) noexcept {
    const bool has_min{std::isfinite(range.min)};
    const bool has_max{std::isfinite(range.max)};
    const bool equal{!(range.min < range.max) && !(range.max < range.min)};
    if ((!has_min && !has_max) || equal) {
        return {};  // none was given, or as in a ParamSpec
    }
    if (range.min > range.max) {
        return R"("min" must be below "max")";
    }
    if (param.kind == host::ParamKind::kNumber) {
        param.number_min = range.min;
        param.number_max = range.max;
    } else if (param.kind == host::ParamKind::kInteger) {
        if ((has_min && (std::floor(range.min) < range.min)) || (has_max && (std::floor(range.max) < range.max))) {
            return R"("min" and "max" of kind "integer" must be whole numbers)";
        }
        param.min = takt::saturating_cast<std::int64_t>(range.min);
        param.max = takt::saturating_cast<std::int64_t>(range.max);
    } else {
        // The other kinds have no range.
    }
    return {};
}

[[nodiscard]] Status read_param_member(Parser& parser, const takt::Span<const char> name, host::ParamSpec& param,
                                       std::string& kind, ParamRange& range) noexcept {
    Status member{Status::kOk};
    if (named(name, "name")) {
        member = read_str(parser, param.name);
    } else if (named(name, "title")) {
        member = read_str(parser, param.title);
    } else if (named(name, "help")) {
        member = read_str(parser, param.help);
    } else if (named(name, "kind")) {
        member = read_str(parser, kind);
    } else if (named(name, "default")) {
        member = read_scalar(parser, param.default_value);
    } else if (named(name, "min")) {
        member = read_double_value(parser, range.min);
    } else if (named(name, "max")) {
        member = read_double_value(parser, range.max);
    } else if (named(name, "choices")) {
        member = read_strings(parser, param.choices);
    } else if (named(name, "required")) {
        member = parser.reader.read_bool(param.required);
    } else {
        member = parser.reader.skip_value();
    }
    return member;
}

[[nodiscard]] Status parse_param(Parser& parser, const std::string& where, host::ParamSpec& param) noexcept {
    std::string kind{};
    ParamRange range{};
    Status status{takt::for_each_member(parser.reader, [&](const takt::Span<const char> name) noexcept {
        return read_param_member(parser, name, param, kind, range);
    })};
    if (takt::is_ok(status) && param.name.empty()) {
        status = fail(parser, where, "missing \"name\"");
    }
    if (takt::is_ok(status) && (!param_kind_from(kind, param.kind))) {
        status = fail(parser, where, "unknown kind \"" + kind + "\"");
    }
    const std::string wrong_range{takt::is_ok(status) ? apply_range(range, param) : std::string{}};
    if (!wrong_range.empty()) {
        status = fail(parser, where, wrong_range);
    }
    if (takt::is_ok(status) && param.title.empty()) {
        param.title = param.name;
    }
    if (takt::is_ok(status) && (param.kind == host::ParamKind::kChoice) && param.default_value.empty() &&
        (!param.choices.empty())) {
        param.default_value = param.choices.front();  // The registry wants a default that is one of the choices.
    }
    return status;
}

[[nodiscard]] Status parse_command(Parser& parser, const std::string& where, ParsedCommand& command) noexcept {
    bool has_name{false};
    Status status{takt::for_each_member(parser.reader, [&](const takt::Span<const char> name) noexcept {
        Status member{Status::kOk};
        if (named(name, "name")) {
            has_name = true;
            member = read_str(parser, command.spec.name);
        } else if (named(name, "title")) {
            member = read_str(parser, command.spec.title);
        } else if (named(name, "summary")) {
            member = read_str(parser, command.spec.summary);
        } else if (named(name, "group")) {
            member = read_str(parser, command.spec.group);
        } else if (named(name, "icon")) {
            member = read_glyph(parser, command.spec.icon);
        } else if (named(name, "confirm")) {
            member = parser.reader.read_bool(command.spec.confirm);
        } else if (named(name, "args")) {
            member = read_strings(parser, command.args);
        } else if (named(name, "params")) {
            member = takt::for_each_element(parser.reader, [&](const std::size_t index) noexcept {
                host::ParamSpec param{};
                const Status read{parse_param(parser, where + "." + index_name("params", index), param)};
                if (takt::is_ok(read)) {
                    command.spec.params.push_back(std::move(param));
                }
                return read;
            });
        } else {
            member = parser.reader.skip_value();
        }
        return member;
    })};
    if (takt::is_ok(status) && ((!has_name) || command.spec.name.empty())) {
        status = fail(parser, where, "missing \"name\"");
    }
    if (takt::is_ok(status) && command.spec.title.empty()) {
        command.spec.title = command.spec.name;
    }
    return status;
}

[[nodiscard]] Status read_metric_member(Parser& parser, const takt::Span<const char> name, ParsedMetric& metric,
                                        std::string& kind, std::string& parse) noexcept {
    Status member{Status::kOk};
    host::MetricSpec& spec{metric.spec};
    if (named(name, "name")) {
        member = read_str(parser, spec.name);
    } else if (named(name, "title")) {
        member = read_str(parser, spec.title);
    } else if (named(name, "unit")) {
        member = read_str(parser, spec.unit);
    } else if (named(name, "kind")) {
        member = read_str(parser, kind);
    } else if (named(name, "min")) {
        member = read_double_value(parser, spec.min);
    } else if (named(name, "max")) {
        member = read_double_value(parser, spec.max);
    } else if (named(name, "warn_at")) {
        member = read_double_value(parser, spec.warn_at);
    } else if (named(name, "bad_at")) {
        member = read_double_value(parser, spec.bad_at);
    } else if (named(name, "lower_is_worse")) {
        member = parser.reader.read_bool(spec.lower_is_worse);
    } else if (named(name, "period_ms")) {
        double period{0.0};
        member = read_double_value(parser, period);
        spec.period_ms = takt::saturating_cast<std::uint32_t>(period);
    } else if (named(name, "args")) {
        member = read_strings(parser, metric.args);
    } else if (named(name, "parse")) {
        member = read_str(parser, parse);
    } else {
        member = parser.reader.skip_value();
    }
    return member;
}

[[nodiscard]] bool metric_kind_from(const std::string& text, host::MetricKind& kind) noexcept {
    bool known{true};
    if (text.empty() || (text == "value")) {
        kind = host::MetricKind::kValue;
    } else if (text == "gauge") {
        kind = host::MetricKind::kGauge;
    } else if (text == "counter") {
        kind = host::MetricKind::kCounter;
    } else if (text == "text") {
        kind = host::MetricKind::kText;
    } else {
        known = false;
    }
    return known;
}

[[nodiscard]] bool parse_mode_from(const std::string& text, ParsedMetric& metric) noexcept {
    constexpr std::string_view kJsonPrefix{"json:"};
    bool known{true};
    if (text.empty()) {
        metric.mode = (metric.spec.kind == host::MetricKind::kText) ? ParseMode::kText : ParseMode::kNumber;
    } else if (text == "number") {
        metric.mode = ParseMode::kNumber;
    } else if (text == "text") {
        metric.mode = ParseMode::kText;
    } else if ((text.compare(0U, kJsonPrefix.size(), kJsonPrefix) == 0) && (text.size() > kJsonPrefix.size())) {
        metric.mode = ParseMode::kJson;
        metric.key = text.substr(kJsonPrefix.size());
    } else {
        known = false;
    }
    return known;
}

[[nodiscard]] Status parse_metric(Parser& parser, const std::string& where, ParsedMetric& metric) noexcept {
    std::string kind{};
    std::string parse{};
    Status status{takt::for_each_member(parser.reader, [&](const takt::Span<const char> name) noexcept {
        return read_metric_member(parser, name, metric, kind, parse);
    })};
    if (takt::is_ok(status) && metric.spec.name.empty()) {
        status = fail(parser, where, "missing \"name\"");
    }
    if (takt::is_ok(status) && (!metric_kind_from(kind, metric.spec.kind))) {
        status = fail(parser, where, "unknown kind \"" + kind + "\"");
    }
    if (takt::is_ok(status) && (!parse_mode_from(parse, metric))) {
        status = fail(parser, where, "unknown parse \"" + parse + "\"");
    }
    if (takt::is_ok(status) && metric.spec.title.empty()) {
        metric.spec.title = metric.spec.name;
    }
    return status;
}

[[nodiscard]] Status parse_action(Parser& parser, const std::string& where, ParsedAction& action) noexcept {
    bool has_name{false};
    std::string applies{};
    Status status{takt::for_each_member(parser.reader, [&](const takt::Span<const char> name) noexcept {
        Status member{Status::kOk};
        host::FileActionSpec& spec{action.spec};
        if (named(name, "name")) {
            has_name = true;
            member = read_str(parser, spec.name);
        } else if (named(name, "title")) {
            member = read_str(parser, spec.title);
        } else if (named(name, "applies")) {
            member = read_str(parser, applies);
        } else if (named(name, "multiple")) {
            member = parser.reader.read_bool(spec.multiple);
        } else if (named(name, "confirm")) {
            member = parser.reader.read_bool(spec.confirm);
        } else if (named(name, "opens")) {
            member = parser.reader.read_bool(spec.opens);
        } else if (named(name, "args")) {
            member = read_strings(parser, action.args);
        } else {
            member = parser.reader.skip_value();
        }
        return member;
    })};
    if (takt::is_ok(status) && ((!has_name) || action.spec.name.empty())) {
        status = fail(parser, where, "missing \"name\"");
    }
    if (takt::is_ok(status)) {
        if (applies.empty() || (applies == "both")) {
            action.spec.applies = host::Applies::kBoth;
        } else if (applies == "files") {
            action.spec.applies = host::Applies::kFiles;
        } else if (applies == "directories") {
            action.spec.applies = host::Applies::kDirectories;
        } else {
            status = fail(parser, where, "unknown applies \"" + applies + "\"");
        }
    }
    if (takt::is_ok(status) && action.spec.title.empty()) {
        action.spec.title = action.spec.name;
    }
    return status;
}

[[nodiscard]] Status parse_milestone(Parser& parser, const std::string& where, host::MilestoneSpec& spec) noexcept {
    bool has_name{false};
    std::string kind{};
    Status status{takt::for_each_member(parser.reader, [&](const takt::Span<const char> name) noexcept {
        Status member{Status::kOk};
        if (named(name, "name")) {
            has_name = true;
            member = read_str(parser, spec.name);
        } else if (named(name, "title")) {
            member = read_str(parser, spec.title);
        } else if (named(name, "description")) {
            member = read_str(parser, spec.description);
        } else if (named(name, "badge")) {
            member = read_glyph(parser, spec.badge);
        } else if (named(name, "kind")) {
            member = read_str(parser, kind);
        } else if (named(name, "target")) {
            member = read_str(parser, spec.target);
        } else if (named(name, "threshold")) {
            member = read_double_value(parser, spec.threshold);
        } else {
            member = parser.reader.skip_value();
        }
        return member;
    })};
    if (takt::is_ok(status) && ((!has_name) || spec.name.empty())) {
        status = fail(parser, where, "missing \"name\"");
    }
    if (takt::is_ok(status)) {
        if (kind.empty() || (kind == "command_runs")) {
            spec.kind = host::MilestoneSpec::Kind::kCommandRuns;
        } else if (kind == "metric_at_least") {
            spec.kind = host::MilestoneSpec::Kind::kMetricAtLeast;
        } else if (kind == "metric_at_most") {
            spec.kind = host::MilestoneSpec::Kind::kMetricAtMost;
        } else {
            status = fail(parser, where, "unknown kind \"" + kind + "\"");
        }
    }
    if (takt::is_ok(status) && spec.title.empty()) {
        spec.title = spec.name;
    }
    return status;
}

struct Manifest final {
    std::string name{};
    std::string tagline{};
    std::string program{};
    std::vector<ParsedCommand> commands{};
    std::vector<ParsedMetric> metrics{};
    std::vector<ParsedAction> actions{};
    std::vector<host::MilestoneSpec> milestones{};
};

template <typename Item, typename ParseItem>
[[nodiscard]] Status read_list(Parser& parser, const std::string_view list, std::vector<Item>& items,
                               ParseItem parse_item) noexcept {
    return takt::for_each_element(parser.reader, [&](const std::size_t index) noexcept {
        Item item{};
        const Status status{parse_item(parser, index_name(list, index), item)};
        if (takt::is_ok(status)) {
            items.push_back(std::move(item));
        }
        return status;
    });
}

[[nodiscard]] Status parse_document(Parser& parser, Manifest& manifest) noexcept {
    Status status{takt::for_each_member(parser.reader, [&](const takt::Span<const char> name) noexcept {
        Status member{Status::kOk};
        if (named(name, "name")) {
            member = read_str(parser, manifest.name);
        } else if (named(name, "tagline")) {
            member = read_str(parser, manifest.tagline);
        } else if (named(name, "program")) {
            member = read_str(parser, manifest.program);
        } else if (named(name, "commands")) {
            member = read_list(parser, "commands", manifest.commands, parse_command);
        } else if (named(name, "metrics")) {
            member = read_list(parser, "metrics", manifest.metrics, parse_metric);
        } else if (named(name, "file_actions")) {
            member = read_list(parser, "file_actions", manifest.actions, parse_action);
        } else if (named(name, "milestones")) {
            member = read_list(parser, "milestones", manifest.milestones, parse_milestone);
        } else {
            member = parser.reader.skip_value();
        }
        return member;
    })};
    if (takt::is_ok(status)) {
        status = parser.reader.finish();
    }
    if (takt::is_ok(status) && manifest.name.empty()) {
        status = fail(parser, "", "missing \"name\"");
    }
    if (takt::is_ok(status) && manifest.program.empty()) {
        status = fail(parser, "", "missing \"program\"");
    }
    return status;
}

/// Puts @p where before what the registry said in @p error, when it refused something.
[[nodiscard]] Status refused(const Status status, const std::string& where, std::string& error) noexcept {
    if (!takt::is_ok(status)) {
        error = where + ": " + error;
    }
    return status;
}

[[nodiscard]] Status build(Manifest& manifest, std::unique_ptr<host::Registry>& out, std::string& error) noexcept {
    auto registry{std::make_unique<host::Registry>(manifest.name, manifest.tagline)};
    Status status{Status::kOk};
    const std::string& program{manifest.program};
    for (std::size_t i{0U}; (i < manifest.commands.size()) && takt::is_ok(status); ++i) {
        ParsedCommand& command{manifest.commands[i]};
        command.spec.run = [program, args = command.args](const host::Invocation& invocation,
                                                          host::Output& output) noexcept {
            std::vector<std::string> extra{};
            invocation.to_arguments(extra);
            return run_reporting(program, args, extra, invocation.cancel(), output);
        };
        status = refused(registry->add_command(std::move(command.spec), &error), index_name("commands", i), error);
    }
    for (std::size_t i{0U}; (i < manifest.metrics.size()) && takt::is_ok(status); ++i) {
        ParsedMetric& metric{manifest.metrics[i]};
        std::vector<std::string> argv{program};
        argv.insert(argv.end(), metric.args.begin(), metric.args.end());
        const std::uint32_t period{metric.spec.period_ms};
        const ParseMode mode{metric.mode};
        metric.spec.sample = [argv, period, mode, key = metric.key](host::MetricSample& sample) noexcept {
            ProcessOptions options{};
            options.cancel = (sample.cancel != nullptr) ? &sample.cancel->flag() : nullptr;
            options.timeout = std::max(std::chrono::milliseconds{period}, kMinMetricTime);
            options.max_output = kMaxMetricOutput;
            options.drop_errors = true;  // a warning must not become the value
            std::string output{};
            ProcessResult result{};
            Status sampled{capture_process(argv, options, output, result)};
            if (takt::is_ok(sampled) && ((result.signal != 0) || (result.exit_code != 0))) {
                sampled = Status::kSystemError;
            }
            if (takt::is_ok(sampled)) {
                sampled = sample_from(output, mode, key, sample);
            }
            return sampled;
        };
        status = refused(registry->add_metric(std::move(metric.spec), &error), index_name("metrics", i), error);
    }
    for (std::size_t i{0U}; (i < manifest.actions.size()) && takt::is_ok(status); ++i) {
        ParsedAction& action{manifest.actions[i]};
        action.spec.run = [program, args = action.args](const takt::Span<const std::string> paths,
                                                        host::Output& output) noexcept {
            const std::vector<std::string> extra{paths.begin(), paths.end()};
            const host::CancelToken never{};
            const host::CancelToken* const cancel{output.cancel()};
            return run_reporting(program, args, extra, (cancel != nullptr) ? *cancel : never, output);
        };
        status = refused(registry->add_file_action(std::move(action.spec), &error), index_name("file_actions", i),
                         error);
    }
    for (std::size_t i{0U}; (i < manifest.milestones.size()) && takt::is_ok(status); ++i) {
        status = refused(registry->add_milestone(std::move(manifest.milestones[i]), &error),
                         index_name("milestones", i), error);
    }
    if (takt::is_ok(status)) {
        out = std::move(registry);
    }
    return status;
}

}  // namespace

takt::Status parse_manifest(const std::string_view json, std::unique_ptr<host::Registry>& out,
                              std::string& error) noexcept {
    error.clear();
    Manifest manifest{};
    Parser parser{JsonReader{takt::Span<const char>{json.data(), json.size()}}, &error};
    Status status{parse_document(parser, manifest)};
    if ((!takt::is_ok(status)) && error.empty()) {
        error = "invalid JSON near offset " + std::to_string(parser.reader.position());
    }
    if (takt::is_ok(status)) {
        status = build(manifest, out, error);
    }
    return status;
}

takt::Status load_manifest(const std::string& path, std::unique_ptr<host::Registry>& out,
                             std::string& error) noexcept {
    error.clear();
    std::vector<char> buffer(kMaxManifestBytes + 1U, '\0');
    const takt::Result<std::size_t> size{takt::read_text_file(path.c_str(), takt::Span<char>{buffer})};
    Status status{size.status()};
    if (takt::is_ok(status)) {
        status = parse_manifest(std::string_view{buffer.data(), size.value()}, out, error);
    } else {
        error = "cannot read \"" + path + "\": " + takt::to_string(status);
    }
    return status;
}

bool first_number(const std::string_view text, double& out) noexcept {
    bool found{false};
    for (std::size_t i{0U}; (i < text.size()) && (!found); ++i) {
        std::size_t end{i};
        found = number_at(text, i, end, out);
        i = found ? i : std::max(i, end);  // Skip what was read, whether it parsed or not.
    }
    return found;
}

}  // namespace bord::cli
