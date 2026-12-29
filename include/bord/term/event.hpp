/// @file event.hpp
/// @brief Input events: keys, mouse, paste, resize, focus.

#ifndef BORD_TERM_EVENT_HPP
#define BORD_TERM_EVENT_HPP

#include <cstdint>
#include <string>

namespace bord::term {

enum class Key : std::uint8_t {
    kNone,
    kChar,  ///< A printable code point, in Event::ch (Ctrl+letter is kChar with mod::kCtrl and the lowercase letter).
    kEnter, kTab, kBackspace, kEscape,
    kUp, kDown, kLeft, kRight,
    kHome, kEnd, kPageUp, kPageDown, kInsert, kDelete,
    kF1, kF2, kF3, kF4, kF5, kF6, kF7, kF8, kF9, kF10, kF11, kF12,
};

/// Modifiers, combined as bit flags in Event::mods. Shift+Tab is kTab with kShift.
namespace mod {
constexpr std::uint8_t kNone{0x00U};
constexpr std::uint8_t kShift{0x01U};
constexpr std::uint8_t kAlt{0x02U};
constexpr std::uint8_t kCtrl{0x04U};
}  // namespace mod

enum class MouseAction : std::uint8_t { kPress, kRelease, kDrag, kMove, kWheelUp, kWheelDown };
enum class MouseButton : std::uint8_t { kNone, kLeft, kMiddle, kRight };

enum class EventType : std::uint8_t {
    kNone,
    kKey,     ///< key, ch, mods
    kMouse,   ///< mouse_action, mouse_button, x, y (0-based cells), mods
    kPaste,   ///< text: the pasted bytes (bracketed paste), at most kMaxPasteBytes
    kResize,  ///< x = columns, y = rows
    kFocus,   ///< focused
};

constexpr std::uint32_t kMaxPasteBytes{1U << 20U};

struct Event final {
    EventType type{EventType::kNone};
    Key key{Key::kNone};
    char32_t ch{0U};
    std::uint8_t mods{mod::kNone};
    MouseAction mouse_action{MouseAction::kPress};
    MouseButton mouse_button{MouseButton::kNone};
    std::uint16_t x{0U};
    std::uint16_t y{0U};
    bool focused{false};
    std::string text{};

    [[nodiscard]] static Event key_event(const Key k, const std::uint8_t m = mod::kNone) noexcept {
        Event e{};
        e.type = EventType::kKey;
        e.key = k;
        e.mods = m;
        return e;
    }
    [[nodiscard]] static Event char_event(const char32_t c, const std::uint8_t m = mod::kNone) noexcept {
        Event e{key_event(Key::kChar, m)};
        e.ch = c;
        return e;
    }
    [[nodiscard]] static Event resize_event(const std::uint16_t columns, const std::uint16_t rows) noexcept {
        Event e{};
        e.type = EventType::kResize;
        e.x = columns;
        e.y = rows;
        return e;
    }
};

}  // namespace bord::term

#endif  // BORD_TERM_EVENT_HPP
