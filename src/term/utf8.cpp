#include "bord/term/utf8.hpp"

#include <algorithm>
#include <array>
#include <utility>

#include "term/width_table.hpp"

namespace bord::term {

namespace {

constexpr char32_t kReplacement{0xFFFDU};

bool is_continuation(const unsigned char byte) noexcept { return (byte & 0xC0U) == 0x80U; }

}  // namespace

Utf8Step decode_utf8(const std::string_view text) noexcept {
    Utf8Step step{};
    if (text.empty()) {
        return step;
    }
    const auto lead{static_cast<unsigned char>(text[0])};
    std::size_t need{0U};
    char32_t value{0U};
    unsigned char second_min{0x80U};
    unsigned char second_max{0xBFU};
    if (lead < 0x80U) {
        step.ch = static_cast<char32_t>(lead);
        step.length = 1U;
        return step;
    }
    if ((lead >= 0xC2U) && (lead <= 0xDFU)) {
        need = 2U;
        value = static_cast<char32_t>(lead & 0x1FU);
    } else if ((lead >= 0xE0U) && (lead <= 0xEFU)) {
        need = 3U;
        value = static_cast<char32_t>(lead & 0x0FU);
        if (lead == 0xE0U) {
            second_min = 0xA0U;  // Below: overlong.
        } else if (lead == 0xEDU) {
            second_max = 0x9FU;  // Above: surrogates.
        } else {
            // Any continuation byte.
        }
    } else if ((lead >= 0xF0U) && (lead <= 0xF4U)) {
        need = 4U;
        value = static_cast<char32_t>(lead & 0x07U);
        if (lead == 0xF0U) {
            second_min = 0x90U;  // Below: overlong.
        } else if (lead == 0xF4U) {
            second_max = 0x8FU;  // Above: U+10FFFF.
        } else {
            // Any continuation byte.
        }
    } else {
        step.ch = kReplacement;
        step.length = 1U;
        return step;
    }
    const std::size_t available{(text.size() < need) ? text.size() : need};
    for (std::size_t i{1U}; i < available; ++i) {
        const auto byte{static_cast<unsigned char>(text[i])};
        const bool in_range{(i == 1U) ? ((byte >= second_min) && (byte <= second_max)) : is_continuation(byte)};
        if (!in_range) {
            step.ch = kReplacement;
            step.length = 1U;
            return step;
        }
        value = static_cast<char32_t>((value << 6U) | static_cast<char32_t>(byte & 0x3FU));
    }
    if (available < need) {
        return step;  // A valid prefix cut short: length 0.
    }
    step.ch = value;
    step.length = static_cast<std::uint8_t>(need);
    return step;
}

void append_utf8(const char32_t ch_in, std::string& out) noexcept {
    char32_t ch{ch_in};
    if ((ch > 0x10FFFFU) || ((ch >= 0xD800U) && (ch <= 0xDFFFU))) {
        ch = kReplacement;
    }
    if (ch < 0x80U) {
        out.push_back(static_cast<char>(ch));
    } else if (ch < 0x800U) {
        out.push_back(static_cast<char>(0xC0U | (ch >> 6U)));
        out.push_back(static_cast<char>(0x80U | (ch & 0x3FU)));
    } else if (ch < 0x10000U) {
        out.push_back(static_cast<char>(0xE0U | (ch >> 12U)));
        out.push_back(static_cast<char>(0x80U | ((ch >> 6U) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | (ch & 0x3FU)));
    } else {
        out.push_back(static_cast<char>(0xF0U | (ch >> 18U)));
        out.push_back(static_cast<char>(0x80U | ((ch >> 12U) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | ((ch >> 6U) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | (ch & 0x3FU)));
    }
}

std::uint8_t codepoint_width(const char32_t ch) noexcept {
    if ((ch >= U' ') && (ch < char32_t{0x7FU})) {
        return 1U;  // most of all text
    }
    std::size_t low{0U};
    std::size_t high{detail::kWidthRanges.size()};
    // Binary search; every step halves what is left, so 16 are more than enough.
    for (std::uint8_t guard{0U}; (low < high) && (guard < 16U); ++guard) {
        const std::size_t mid{low + ((high - low) / 2U)};
        const detail::WidthRange& range{detail::kWidthRanges[mid]};
        if (ch < range.first) {
            high = mid;
        } else if (ch > range.last) {
            low = mid + 1U;
        } else {
            return range.width;
        }
    }
    return 1U;
}

bool is_mark(const char32_t ch) noexcept {
    // Format characters and variation selectors, from the Unicode data (categories Cf, Zl and Zp, and the selectors).
    constexpr std::array<std::pair<char32_t, char32_t>, 20> kOthers{{{0x0600U, 0x0605U},
                                                                     {0x061CU, 0x061CU},
                                                                     {0x06DDU, 0x06DDU},
                                                                     {0x070FU, 0x070FU},
                                                                     {0x0890U, 0x0891U},
                                                                     {0x08E2U, 0x08E2U},
                                                                     {0x180BU, 0x180FU},
                                                                     {0x200BU, 0x200FU},
                                                                     {0x2028U, 0x202EU},
                                                                     {0x2060U, 0x206FU},
                                                                     {0xFE00U, 0xFE0FU},
                                                                     {0xFEFFU, 0xFEFFU},
                                                                     {0xFFF9U, 0xFFFBU},
                                                                     {0x110BDU, 0x110BDU},
                                                                     {0x110CDU, 0x110CDU},
                                                                     {0x13430U, 0x1343FU},
                                                                     {0x1BCA0U, 0x1BCA3U},
                                                                     {0x1D173U, 0x1D17AU},
                                                                     {0xE0000U, 0xE0FFFU},
                                                                     {0x0U, 0x02FFU}}};
    return (codepoint_width(ch) == 0U) &&
           std::none_of(kOthers.begin(), kOthers.end(),
                        [ch](const auto& range) { return (ch >= range.first) && (ch <= range.second); });
}

bool width_varies(const char32_t ch) noexcept {
    return (ch == char32_t{0xB0U}) || (ch == char32_t{0xB7U}) ||           // '°' and '·'
           ((ch >= char32_t{0x2010U}) && (ch < char32_t{0x2028U})) ||    // dashes, quotation marks, '…'
           ((ch >= char32_t{0x2190U}) && (ch < char32_t{0x2200U})) ||    // arrows
           ((ch >= char32_t{0x2300U}) && (ch < char32_t{0x2400U})) ||    // technical symbols, among them clocks
           ((ch >= char32_t{0x25A0U}) && (ch < char32_t{0x2800U})) ||    // shapes, symbols, dingbats
           ((ch >= char32_t{0x2900U}) && (ch < char32_t{0x2C00U})) ||    // more arrows and symbols
           ((ch >= char32_t{0xE000U}) && (ch < char32_t{0xF900U})) ||    // private use: the icons of some fonts
           ((ch >= char32_t{0x1F000U}) && (ch < char32_t{0x20000U}));    // pictures
}

std::size_t text_width(const std::string_view text) noexcept {
    std::size_t total{0U};
    std::size_t pos{0U};
    for (std::size_t guard{0U}; (pos < text.size()) && (guard < text.size()); ++guard) {
        const Utf8Step step{decode_utf8(text.substr(pos))};
        if (step.length == 0U) {
            break;
        }
        total += codepoint_width(step.ch);
        pos += step.length;
    }
    return total;
}

}  // namespace bord::term
