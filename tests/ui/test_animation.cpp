#include "test_framework.hpp"

// Tests of bord/ui/animation.hpp.
#include <array>
#include <chrono>

#include "bord/ui/animation.hpp"
#include "takt/numeric/float.hpp"

using bord::ui::Ease;
using bord::ui::FrameClock;
using bord::ui::Tween;

namespace {

bool near(const float a, const float b) noexcept {
    return takt::approx_equal(a, b, 1.0e-4F, 1.0e-4F);
}

takt::Duration ms(const std::int64_t n) noexcept {
    return std::chrono::duration_cast<takt::Duration>(std::chrono::milliseconds{n});
}

constexpr std::array<Ease, 7> kAll{Ease::kLinear,   Ease::kInQuad,  Ease::kOutQuad,  Ease::kInOutQuad,
                                   Ease::kOutCubic, Ease::kOutBack, Ease::kOutBounce};

}  // namespace

TEST_CASE(ease_endpoints_exact_for_every_curve) {
    for (const Ease e : kAll) {
        CHECK(bord::ui::ease(e, 0.0F) <= 0.0F);
        CHECK(bord::ui::ease(e, 0.0F) >= 0.0F);
        CHECK(bord::ui::ease(e, 1.0F) <= 1.0F);
        CHECK(bord::ui::ease(e, 1.0F) >= 1.0F);
        // out of range is clamped
        CHECK(bord::ui::ease(e, -3.0F) <= 0.0F);
        CHECK(bord::ui::ease(e, 7.0F) >= 1.0F);
    }
}

TEST_CASE(ease_known_values) {
    CHECK(near(bord::ui::ease(Ease::kLinear, 0.25F), 0.25F));
    CHECK(near(bord::ui::ease(Ease::kInQuad, 0.5F), 0.25F));
    CHECK(near(bord::ui::ease(Ease::kOutQuad, 0.5F), 0.75F));
    CHECK(near(bord::ui::ease(Ease::kInOutQuad, 0.25F), 0.125F));
    CHECK(near(bord::ui::ease(Ease::kInOutQuad, 0.5F), 0.5F));
    CHECK(near(bord::ui::ease(Ease::kInOutQuad, 0.75F), 0.875F));
    CHECK(near(bord::ui::ease(Ease::kOutCubic, 0.5F), 0.875F));
    CHECK(near(bord::ui::ease(Ease::kOutBounce, 0.5F), 0.765625F));
}

TEST_CASE(ease_linear_is_monotonic_and_back_overshoots) {
    float prev{0.0F};
    for (std::uint32_t i{1U}; i <= 100U; ++i) {
        const float v{bord::ui::ease(Ease::kLinear, static_cast<float>(i) / 100.0F)};
        CHECK(v > prev);
        prev = v;
    }
    float peak{0.0F};
    for (std::uint32_t i{0U}; i <= 100U; ++i) {
        const float v{bord::ui::ease(Ease::kOutBack, static_cast<float>(i) / 100.0F)};
        peak = (v > peak) ? v : peak;
    }
    CHECK(peak > 1.05F);
    CHECK(peak < 1.2F);
    CHECK(bord::ui::ease(Ease::kOutBack, std::nanf("")) <= 0.0F);
}

TEST_CASE(tween_start_update_finish_done) {
    Tween t{2.0F};
    CHECK(t.done());
    CHECK(near(t.value(), 2.0F));
    t.start(10.0F, ms(100), Ease::kLinear);
    CHECK(!t.done());
    CHECK(near(t.value(), 2.0F));
    CHECK(near(t.target(), 10.0F));
    t.update(ms(50));
    CHECK(near(t.value(), 6.0F));
    CHECK(!t.done());
    t.update(ms(10000));
    CHECK(t.done());
    CHECK(near(t.value(), 10.0F));
    // restart from the current value
    t.start(0.0F, ms(100), Ease::kLinear);
    t.update(ms(25));
    CHECK(near(t.value(), 7.5F));
    t.finish();
    CHECK(t.done());
    CHECK(near(t.value(), 0.0F));
    // explicit from
    t.start(1.0F, 3.0F, ms(10), Ease::kLinear);
    CHECK(near(t.value(), 1.0F));
    t.update(takt::Duration::max());
    CHECK(near(t.value(), 3.0F));
}

TEST_CASE(tween_zero_duration_and_negative_dt) {
    Tween t;
    t.start(5.0F, ms(0));
    CHECK(t.done());
    CHECK(near(t.value(), 5.0F));
    t.start(9.0F, ms(-20));
    CHECK(t.done());
    CHECK(near(t.value(), 9.0F));
    t.start(0.0F, 4.0F, ms(100), Ease::kLinear);
    t.update(ms(-50));
    CHECK(near(t.value(), 0.0F));
    CHECK(!t.done());
    t.update(ms(50));
    t.update(ms(-50));
    CHECK(near(t.value(), 2.0F));
}

TEST_CASE(frame_clock_counts_and_phase) {
    FrameClock c;
    CHECK(c.frames() == 0U);
    CHECK(near(c.phase(ms(100)), 0.0F));
    c.update(ms(30));
    c.update(ms(-5));
    c.update(ms(95));
    CHECK(c.frames() == 3U);
    CHECK(c.elapsed() == ms(125));
    CHECK(near(c.phase(ms(100)), 0.25F));
    CHECK(near(c.phase(ms(250)), 0.5F));
    CHECK(near(c.phase(ms(0)), 0.0F));
    CHECK(near(c.phase(ms(-10)), 0.0F));
    c.update(ms(75));
    CHECK(near(c.phase(ms(100)), 0.0F));
    CHECK(c.phase(ms(100)) < 1.0F);
}
