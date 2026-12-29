#include "bord/host/command.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "takt/containers/span.hpp"
#include "takt/core/status.hpp"
#include "takt/numeric/number_text.hpp"

namespace bord::host {

const CancelToken Invocation::kNeverCancelled{};

namespace {

constexpr std::uint32_t kNumberDecimals{12U};

[[nodiscard]] char lower(const char c) noexcept {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

[[nodiscard]] bool equals_nocase(const std::string_view a, const char* const b) noexcept {
    std::size_t i{0U};
    for (; i < a.size(); ++i) {
        if (b[i] == '\0' || lower(a[i]) != b[i]) {
            return false;
        }
    }
    return b[i] == '\0';
}

/// 1 for true spellings, 0 for false ones, -1 otherwise.
[[nodiscard]] std::int32_t parse_flag(const std::string_view text) noexcept {
    static constexpr std::array<const char*, 4U> kTrue{"true", "1", "yes", "on"};
    static constexpr std::array<const char*, 4U> kFalse{"false", "0", "no", "off"};
    for (const char* const word : kTrue) {
        if (equals_nocase(text, word)) {
            return 1;
        }
    }
    for (const char* const word : kFalse) {
        if (equals_nocase(text, word)) {
            return 0;
        }
    }
    return -1;
}

[[nodiscard]] bool is_digit(const char c) noexcept {
    return c >= '0' && c <= '9';
}

/// An optionally signed run of digits that fits an int64_t.
[[nodiscard]] bool parse_int64(const std::string_view text, std::int64_t& value) noexcept {
    std::size_t i{0U};
    bool negative{false};
    if (i < text.size() && (text[i] == '-' || text[i] == '+')) {
        negative = text[i] == '-';
        ++i;
    }
    if (i >= text.size()) {
        return false;
    }
    const std::uint64_t limit{negative ? std::uint64_t{1U} << 63U
                                       : static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())};
    std::uint64_t magnitude{0U};
    for (; i < text.size(); ++i) {
        if (!is_digit(text[i])) {
            return false;
        }
        const std::uint64_t digit{static_cast<std::uint64_t>(text[i] - '0')};
        if (magnitude > (limit - digit) / 10U) {
            return false;
        }
        magnitude = (magnitude * 10U) + digit;
    }
    value = negative ? static_cast<std::int64_t>(0U - magnitude) : static_cast<std::int64_t>(magnitude);
    return true;
}

/// A decimal: optional sign, digits, optionally a point and more digits (at least one digit overall).
[[nodiscard]] bool parse_decimal(const std::string_view text, double& value) noexcept {
    std::size_t i{0U};
    if (i < text.size() && (text[i] == '-' || text[i] == '+')) {
        ++i;
    }
    std::uint32_t digits{0U};
    bool point{false};
    for (std::size_t k{i}; k < text.size(); ++k) {
        if (is_digit(text[k])) {
            ++digits;
        } else if (text[k] == '.' && !point) {
            point = true;
        } else {
            return false;
        }
    }
    if (digits == 0U) {
        return false;
    }
    const std::string_view body{text[0] == '+' ? text.substr(1U) : text};
    return takt::parse_number(takt::Span<const char>{body.data(), body.size()}, value) == takt::Status::kOk;
}

/// "between 1 and 64", or with one side empty "at least 1", "at most 64".
[[nodiscard]] std::string range_text(const std::string& low, const std::string& high) {
    if (low.empty() || high.empty()) {
        return high.empty() ? ("at least " + low) : ("at most " + high);
    }
    return "between " + low + " and " + high;
}

[[nodiscard]] std::string number_text(const double value) {
    takt::NumberText text{};
    if (takt::format_fixed(value, kNumberDecimals, text)) {
        return std::string{text.view()};
    }
    return std::isfinite(value) ? std::to_string(value) : std::string{};
}

[[nodiscard]] bool check_flag(const ParamSpec& spec, const std::string& value, std::string& out,
                              std::string& error) noexcept {
    const std::int32_t flag{value.empty() ? 0 : parse_flag(value)};
    if (flag < 0) {
        error = spec.title + " must be true or false.";
        return false;
    }
    out = flag == 1 ? "true" : "false";
    return true;
}

[[nodiscard]] bool check_integer(const ParamSpec& spec, const std::string& value, std::string& out,
                                 std::string& error) noexcept {
    std::int64_t number{0};
    if (!parse_int64(value, number)) {
        error = spec.title + " must be a whole number.";
        return false;
    }
    if (spec.min < spec.max && (number < spec.min || number > spec.max)) {
        using Limits = std::numeric_limits<std::int64_t>;
        error = spec.title + " must be " +
                range_text((spec.min == Limits::min()) ? std::string{} : std::to_string(spec.min),
                           (spec.max == Limits::max()) ? std::string{} : std::to_string(spec.max)) +
                ".";
        return false;
    }
    out = value;
    return true;
}

[[nodiscard]] bool check_number(const ParamSpec& spec, const std::string& value, std::string& out,
                                std::string& error) noexcept {
    double number{0.0};
    if (!parse_decimal(value, number)) {
        error = spec.title + " must be a number.";
        return false;
    }
    double low{spec.number_min};
    double high{spec.number_max};
    if (!std::isfinite(low) && !std::isfinite(high) && (spec.min < spec.max)) {
        using Limits = std::numeric_limits<std::int64_t>;
        low = (spec.min == Limits::min()) ? low : static_cast<double>(spec.min);
        high = (spec.max == Limits::max()) ? high : static_cast<double>(spec.max);
    }
    if ((number < low) || (number > high)) {
        error = spec.title + " must be " + range_text(number_text(low), number_text(high)) + ".";
        return false;
    }
    out = value;
    return true;
}

[[nodiscard]] bool check_choice(const ParamSpec& spec, const std::string& value, std::string& out,
                                std::string& error) noexcept {
    if (std::find(spec.choices.begin(), spec.choices.end(), value) != spec.choices.end()) {
        out = value;
        return true;
    }
    error = spec.title + " must be one of: ";
    for (std::size_t i{0U}; i < spec.choices.size(); ++i) {
        if (i > 0U) {
            error += ", ";
        }
        error += spec.choices[i];
    }
    error += ".";
    return false;
}

[[nodiscard]] bool check_text(const ParamSpec& spec, const std::string& value, std::string& out,
                              std::string& error) noexcept {
    if (spec.required && value.empty()) {
        error = spec.title + " must not be empty.";
        return false;
    }
    out = value;
    return true;
}

/// Validates @p value for @p spec; writes the normalised value to @p out, or a sentence to @p error.
[[nodiscard]] bool check_value(const ParamSpec& spec, const std::string& value, std::string& out,
                               std::string& error) noexcept {
    switch (spec.kind) {
        case ParamKind::kFlag:
            return check_flag(spec, value, out, error);
        case ParamKind::kInteger:
            return check_integer(spec, value, out, error);
        case ParamKind::kNumber:
            return check_number(spec, value, out, error);
        case ParamKind::kChoice:
            return check_choice(spec, value, out, error);
        case ParamKind::kText:
        case ParamKind::kPath:
            return check_text(spec, value, out, error);
    }
    return false;
}

[[nodiscard]] ParamSpec make_spec(std::string name, std::string title, const ParamKind kind,
                                  std::string default_value) noexcept {
    ParamSpec spec{};
    spec.name = std::move(name);
    spec.title = std::move(title);
    spec.kind = kind;
    spec.default_value = std::move(default_value);
    return spec;
}

[[nodiscard]] const std::string* find_value(const std::vector<std::pair<std::string, std::string>>& values,
                                            const std::string_view name) noexcept {
    for (const auto& entry : values) {
        if (entry.first == name) {
            return &entry.second;
        }
    }
    return nullptr;
}

}  // namespace

bool is_flag_on(const std::string_view text) noexcept {
    return parse_flag(text) == 1;
}

ParamSpec ParamSpec::flag(std::string name, std::string title, const bool default_on) noexcept {
    return make_spec(std::move(name), std::move(title), ParamKind::kFlag, default_on ? "true" : "false");
}

ParamSpec ParamSpec::integer(std::string name, std::string title, const std::int64_t default_value,
                             const std::int64_t min, const std::int64_t max) noexcept {
    ParamSpec spec{make_spec(std::move(name), std::move(title), ParamKind::kInteger, std::to_string(default_value))};
    spec.min = min;
    spec.max = max;
    return spec;
}

ParamSpec ParamSpec::number(std::string name, std::string title, const double default_value) noexcept {
    takt::NumberText text{};
    std::string formatted{"0"};
    if (takt::format_fixed(default_value, kNumberDecimals, text)) {
        formatted.assign(text.view());
    }
    return make_spec(std::move(name), std::move(title), ParamKind::kNumber, std::move(formatted));
}

ParamSpec ParamSpec::text(std::string name, std::string title, std::string default_value) noexcept {
    return make_spec(std::move(name), std::move(title), ParamKind::kText, std::move(default_value));
}

ParamSpec ParamSpec::path(std::string name, std::string title, std::string default_value) noexcept {
    return make_spec(std::move(name), std::move(title), ParamKind::kPath, std::move(default_value));
}

ParamSpec ParamSpec::choice(std::string name, std::string title, std::vector<std::string> choices,
                            std::string default_value) noexcept {
    if (default_value.empty() && !choices.empty()) {
        default_value = choices.front();
    }
    ParamSpec spec{make_spec(std::move(name), std::move(title), ParamKind::kChoice, std::move(default_value))};
    spec.choices = std::move(choices);
    return spec;
}

std::string_view Invocation::text(const std::string_view name) const noexcept {
    const std::string* const value{find_value(values_, name)};
    return value == nullptr ? std::string_view{} : std::string_view{*value};
}

bool Invocation::flag(const std::string_view name) const noexcept {
    return parse_flag(text(name)) == 1;
}

std::int64_t Invocation::integer(const std::string_view name) const noexcept {
    std::int64_t value{0};
    return parse_int64(text(name), value) ? value : 0;
}

double Invocation::number(const std::string_view name) const noexcept {
    double value{0.0};
    return parse_decimal(text(name), value) ? value : 0.0;
}

void Invocation::to_arguments(std::vector<std::string>& out) const noexcept {
    for (std::size_t i{0U}; i < values_.size(); ++i) {
        const auto& entry{values_[i]};
        const bool is_flag{(i < kinds_.size()) && (kinds_[i] == ParamKind::kFlag)};
        if (is_flag && (entry.second == "true")) {
            out.push_back("--" + entry.first);
        } else if (!is_flag) {
            out.push_back("--" + entry.first + "=" + entry.second);
        }
    }
}

takt::Status make_invocation(const CommandSpec& spec, takt::Span<const std::pair<std::string, std::string>> values,
                             const CancelToken& cancel, Invocation& out, std::string& error) noexcept {
    error.clear();
    for (const auto& given : values) {
        bool known{false};
        for (const ParamSpec& param : spec.params) {
            if (param.name == given.first) {
                known = true;
                break;
            }
        }
        if (!known) {
            error = "Unknown parameter: " + given.first + ".";
            return takt::Status::kNotFound;
        }
    }
    std::vector<std::pair<std::string, std::string>> result{};
    result.reserve(spec.params.size());
    std::vector<ParamKind> kinds{};
    kinds.reserve(spec.params.size());
    for (const ParamSpec& param : spec.params) {
        const std::string* given{nullptr};
        for (const auto& entry : values) {
            if (entry.first == param.name) {
                given = &entry.second;  // the last one wins
            }
        }
        std::string normalised{};
        if (!check_value(param, given == nullptr ? param.default_value : *given, normalised, error)) {
            return takt::Status::kInvalidArgument;
        }
        result.emplace_back(param.name, std::move(normalised));
        kinds.push_back(param.kind);
    }
    InvocationBuilder::set(out, std::move(result), cancel, std::move(kinds));
    return takt::Status::kOk;
}

void InvocationBuilder::set(Invocation& invocation, std::vector<std::pair<std::string, std::string>> values,
                            const CancelToken& cancel, std::vector<ParamKind> kinds) noexcept {
    invocation.values_ = std::move(values);
    invocation.kinds_ = std::move(kinds);
    invocation.cancel_ = &cancel;
}

}  // namespace bord::host
