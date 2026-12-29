#include "bord/ui/animation.hpp"

#include <cmath>
#include <limits>

namespace bord::ui {

namespace {

float out_bounce(const float t) noexcept {
    constexpr float kN1{7.5625F};
    constexpr float kD1{2.75F};
    float result{0.0F};
    if (t < (1.0F / kD1)) {
        result = kN1 * t * t;
    } else if (t < (2.0F / kD1)) {
        const float u{t - (1.5F / kD1)};
        result = (kN1 * u * u) + 0.75F;
    } else if (t < (2.5F / kD1)) {
        const float u{t - (2.25F / kD1)};
        result = (kN1 * u * u) + 0.9375F;
    } else {
        const float u{t - (2.625F / kD1)};
        result = (kN1 * u * u) + 0.984375F;
    }
    return result;
}

}  // namespace

float ease(const Ease curve, const float t_in) noexcept {
    const float t{t_in};
    if (std::isnan(t) || (t <= 0.0F)) {
        return 0.0F;
    }
    if (t >= 1.0F) {
        return 1.0F;
    }
    float result{t};
    switch (curve) {
        case Ease::kInQuad:
            result = t * t;
            break;
        case Ease::kOutQuad:
            result = t * (2.0F - t);
            break;
        case Ease::kInOutQuad:
            if (t < 0.5F) {
                result = 2.0F * t * t;
            } else {
                const float u{(-2.0F * t) + 2.0F};
                result = 1.0F - ((u * u) / 2.0F);
            }
            break;
        case Ease::kOutCubic: {
            const float u{1.0F - t};
            result = 1.0F - (u * u * u);
            break;
        }
        case Ease::kOutBack: {
            constexpr float kC1{1.70158F};
            constexpr float kC3{kC1 + 1.0F};
            const float u{t - 1.0F};
            result = 1.0F + (kC3 * u * u * u) + (kC1 * u * u);
            break;
        }
        case Ease::kOutBounce:
            result = out_bounce(t);
            break;
        case Ease::kLinear:
        default:
            break;
    }
    return result;
}

void Tween::start(const float to, const takt::Duration duration, const Ease curve) noexcept {
    start(value(), to, duration, curve);
}

void Tween::start(const float from, const float to, const takt::Duration duration, const Ease curve) noexcept {
    from_ = from;
    to_ = to;
    duration_ = (duration > takt::Duration{0}) ? duration : takt::Duration{0};
    elapsed_ = takt::Duration{0};
    curve_ = curve;
}

void Tween::update(const takt::Duration dt) noexcept {
    if ((dt > takt::Duration{0}) && (elapsed_ < duration_)) {
        // Compare before adding, so a huge dt cannot overflow.
        if (dt >= (duration_ - elapsed_)) {
            elapsed_ = duration_;
        } else {
            elapsed_ += dt;
        }
    }
}

void Tween::finish() noexcept {
    elapsed_ = duration_;
}

float Tween::value() const noexcept {
    float result{to_};
    if (elapsed_ < duration_) {
        const double t{static_cast<double>(elapsed_.count()) / static_cast<double>(duration_.count())};
        result = from_ + ((to_ - from_) * ease(curve_, static_cast<float>(t)));
    }
    return result;
}

void FrameClock::update(const takt::Duration dt) noexcept {
    const takt::Duration step{(dt > takt::Duration{0}) ? dt : takt::Duration{0}};
    if (step >= (takt::Duration::max() - elapsed_)) {
        elapsed_ = takt::Duration::max();
    } else {
        elapsed_ += step;
    }
    if (frames_ < std::numeric_limits<std::uint64_t>::max()) {
        ++frames_;
    }
}

float FrameClock::phase(const takt::Duration period) const noexcept {
    float result{0.0F};
    if (period > takt::Duration{0}) {
        const std::int64_t rem{elapsed_.count() % period.count()};
        result = static_cast<float>(static_cast<double>(rem) / static_cast<double>(period.count()));
        if (result >= 1.0F) {
            result = 0.0F;
        }
    }
    return result;
}

}  // namespace bord::ui
