/// @file animation.hpp
/// @brief Easing and tweens driven by the frame's elapsed time.

#ifndef BORD_UI_ANIMATION_HPP
#define BORD_UI_ANIMATION_HPP

#include <cstdint>

#include "takt/time/clock.hpp"

namespace bord::ui {

enum class Ease : std::uint8_t { kLinear, kInQuad, kOutQuad, kInOutQuad, kOutCubic, kOutBack, kOutBounce };

/// @p t clamped to [0, 1], eased. ease(e, 0) == 0 and ease(e, 1) == 1 for every curve; kOutBack overshoots
/// above 1 in between.
[[nodiscard]] float ease(Ease curve, float t) noexcept;

/// A value moving from one number to another over a duration.
class Tween final {
public:
    /// Not `= default`: chrono types are not noexcept in the C++ library of GCC 9, which would then delete it.
    Tween() noexcept {}  // NOLINT(modernize-use-equals-default,hicpp-use-equals-default): above
    /// A finished tween at @p value.
    explicit Tween(float value) noexcept : from_{value}, to_{value} {}

    /// Starts moving from the current value to @p to over @p duration (<= 0: jumps there).
    void start(float to, takt::Duration duration, Ease curve = Ease::kOutCubic) noexcept;
    /// Starts from @p from.
    void start(float from, float to, takt::Duration duration, Ease curve = Ease::kOutCubic) noexcept;
    /// Advances by @p dt (negative counts as 0).
    void update(takt::Duration dt) noexcept;
    /// Jumps to the end.
    void finish() noexcept;

    [[nodiscard]] float value() const noexcept;
    [[nodiscard]] float target() const noexcept { return to_; }
    [[nodiscard]] bool done() const noexcept { return elapsed_ >= duration_; }

private:
    float from_{0.0F};
    float to_{0.0F};
    takt::Duration duration_{0};
    takt::Duration elapsed_{0};
    Ease curve_{Ease::kLinear};
};

/// Counts frames and elapsed time; gives a phase in [0, 1) for looping effects (blink, glint, spin).
class FrameClock final {
public:
    /// Not `= default`: chrono types are not noexcept in the C++ library of GCC 9, which would then delete it.
    FrameClock() noexcept {}  // NOLINT(modernize-use-equals-default,hicpp-use-equals-default): above
    void update(takt::Duration dt) noexcept;
    [[nodiscard]] takt::Duration elapsed() const noexcept { return elapsed_; }
    [[nodiscard]] std::uint64_t frames() const noexcept { return frames_; }
    /// (elapsed mod @p period) / period; 0 when @p period <= 0.
    [[nodiscard]] float phase(takt::Duration period) const noexcept;

private:
    takt::Duration elapsed_{0};
    std::uint64_t frames_{0U};
};

}  // namespace bord::ui

#endif  // BORD_UI_ANIMATION_HPP
