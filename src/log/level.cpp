#include "bord/log/level.hpp"

#include <array>
#include <cstddef>
#include <string>
#include <string_view>

#include "bord/log/text.hpp"

namespace bord::log {
namespace {

struct LevelName final {
    std::string_view name;
    Level level;
};

constexpr std::array<LevelName, 16U> kLevelNames{{
    {"trace", Level::kTrace},
    {"trc", Level::kTrace},
    {"debug", Level::kDebug},
    {"dbg", Level::kDebug},
    {"info", Level::kInfo},
    {"information", Level::kInfo},
    {"inf", Level::kInfo},
    {"warn", Level::kWarn},
    {"warning", Level::kWarn},
    {"wrn", Level::kWarn},
    {"error", Level::kError},
    {"err", Level::kError},
    {"fatal", Level::kFatal},
    {"critical", Level::kFatal},
    {"crit", Level::kFatal},
    {"ftl", Level::kFatal},
}};

struct LetterLevel final {
    char letter;
    Level level;
};

constexpr std::array<LetterLevel, 6U> kLetterLevels{{
    {'t', Level::kTrace},
    {'d', Level::kDebug},
    {'i', Level::kInfo},
    {'w', Level::kWarn},
    {'e', Level::kError},
    {'f', Level::kFatal},
}};

[[nodiscard]] constexpr char ascii_lower(const char character) noexcept {
    return ((character >= 'A') && (character <= 'Z')) ? static_cast<char>(character - 'A' + 'a') : character;
}

[[nodiscard]] constexpr bool is_ascii_letter(const char character) noexcept {
    return ((character >= 'A') && (character <= 'Z')) || ((character >= 'a') && (character <= 'z'));
}

[[nodiscard]] bool equals_ignore_ascii_case(const std::string_view left, const std::string_view right) noexcept {
    if (left.size() != right.size()) {
        return false;
    }
    for (std::size_t i{0U}; i < left.size(); ++i) {
        if (ascii_lower(left[i]) != ascii_lower(right[i])) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] bool level_of_letter(const char letter, Level& level) noexcept {
    const char lower{ascii_lower(letter)};
    for (const LetterLevel& entry : kLetterLevels) {
        if (lower == entry.letter) {
            level = entry.level;
            return true;
        }
    }
    return false;
}

}  // namespace

Level from_common(const takt::LogLevel level) noexcept {
    Level result{Level::kError};
    switch (level) {
        case takt::LogLevel::kDebug:
            result = Level::kDebug;
            break;
        case takt::LogLevel::kInfo:
            result = Level::kInfo;
            break;
        case takt::LogLevel::kWarning:
            result = Level::kWarn;
            break;
        case takt::LogLevel::kError:
        default:
            break;
    }
    return result;
}

takt::Status parse_level(const std::string_view text, Level& level) noexcept {
    for (const LevelName& entry : kLevelNames) {
        if (equals_ignore_ascii_case(text, entry.name)) {
            level = entry.level;
            return takt::Status::kOk;
        }
    }
    return takt::Status::kInvalidArgument;
}

namespace {

/// detect_level() of a line without escape sequences.
[[nodiscard]] Level detect_plain(const std::string_view line, const Level fallback) noexcept {
    const std::size_t size{line.size() < kDetectWindow ? line.size() : kDetectWindow};
    std::size_t position{0U};
    // Bounded by size: every round either advances past a word or leaves the loop.
    while (position < size) {
        while ((position < size) && !is_ascii_letter(line[position])) {
            ++position;
        }
        const std::size_t start{position};
        while ((position < size) && is_ascii_letter(line[position])) {
            ++position;
        }
        const std::size_t length{position - start};
        // A word the window cuts (a letter follows it in the line) is not the word the line holds: "errata" cut
        // to "err" decides nothing. It is the window's last word, so nothing else can decide.
        const bool cut{(position == size) && (size < line.size()) && is_ascii_letter(line[size])};
        if ((length == 0U) || cut) {
            break;
        }
        Level level{fallback};
        if (length >= 3U) {
            if (takt::is_ok(parse_level(line.substr(start, length), level))) {
                return level;
            }
        } else if ((length == 1U) && (start > 0U) && (position < size) && (line[start - 1U] == '[') &&
                   (line[position] == ']')) {
            if (level_of_letter(line[start], level)) {
                return level;
            }
        }
    }
    return fallback;
}

}  // namespace

Level detect_level(const std::string_view line, const Level fallback) noexcept {
    constexpr std::size_t kLook{kDetectWindow + 1U};  // the byte after the window tells whether it cuts a word
    if (line.substr(0U, kLook).find('\x1b') == std::string_view::npos) {
        return detect_plain(line, fallback);
    }
    std::string plain{};
    sanitize(line, plain, kLook);
    return detect_plain(plain, fallback);
}

}  // namespace bord::log
