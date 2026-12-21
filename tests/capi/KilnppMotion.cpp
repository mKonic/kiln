// The screen of MotionScreen.h in kiln++.
#include <kiln/kilnpp.hpp>

#include <cmath>
#include <string>

namespace {
    std::string Whole(float v) { return std::to_string(int(std::lround(v))); }
    kpp::AnimSpec Straight(int32_t millis) { return kpp::tween(millis, 0, KILN_EASING_LINEAR); }
}

void kpp_motion_screen() {
    kpp::column().size(400, 800).content([] {
        kpp::spacer().size(10, 1).test_tag("ten");
        kpp::text(Whole(kpp::anim_value_at(Straight(100), 50, 0, 10)) + " of 10, "
                  + std::to_string(kpp::anim_duration_millis(kpp::anim_eased(200, kpp::easing_of(KILN_EASING_CURVE_EASE_OUT_BOUNCE), 50), 0, 1)) + " ms, back "
                  + Whole(kpp::anim_value_at(kpp::anim_repeated(0, Straight(100), true), 150, 0, 10))).test_tag("curves");

        auto page = kpp::remember_state(0);
        const auto t = kpp::remember_transition(page.get());
        kpp::text(std::to_string(t.current_state()) + " to " + std::to_string(t.target_state()) + (t.is_running() ? ", moving" : "")).test_tag("state");
        const float width = kpp::transition_dp(t, [](int64_t s) { return s ? 60.f : 20.f; }, [](int64_t, int64_t) {
            return kpp::anim_keyframes(300, { kpp::AnimKeyframe().at_millis(150).x(100) });
        });
        kpp::spacer().size(width, 5).test_tag("wide");
        kpp::transition_visibility(t, [](int64_t s) { return s == 1; }).content([] { kpp::spacer().size(5, 5).test_tag("only one"); });
        kpp::transition_content(t).content([](int64_t s) { kpp::text("Page " + std::to_string(s)); })
            .transition_spec([](auto*) { return kpp::together_with(kpp::fade_in(Straight(300)), kpp::fade_out(Straight(300))); });
        kpp::transition_content(t).width(100).content([](int64_t s) { kpp::spacer().size(100, 5).test_tag(s ? "slid" : "from"); })
            .transition_spec([](kpp::AnimatedContentTransitionScope s) {
                const auto to = s.target_state().value == 1 ? KILN_ANIMATED_CONTENT_TRANSITION_SCOPE_SLIDE_DIRECTION_LEFT : KILN_ANIMATED_CONTENT_TRANSITION_SCOPE_SLIDE_DIRECTION_RIGHT;
                return kpp::together_with(s.slide_into_container(to, Straight(160), {}), s.slide_out_of_container(to, Straight(160), {}));
            });
        kpp::transition_crossfade(t).content([](int64_t s) { kpp::text("Faded " + std::to_string(s)); });
        kpp::shared_transition_area().content([=](kpp::SharedArea area) {
            kpp::transition_content(t).content([=](int64_t s) {
                kpp::spacer().shared_element(area, "box", kpp::SharedElementOptions().bounds_transform([](kiln_rect, kiln_rect) { return Straight(200); }))
                    .size(s ? 40 : 10, 10).test_tag("shared");
            });
        });
        kpp::text("Go").test_tag("go").on_click([=] { page.set(1); });

        const auto states = kpp::remember_seekable_states(0);
        const auto sought = kpp::remember_seekable_transition(states);
        const float at = kpp::transition_float(sought, [](int64_t s) { return s ? 100.f : 0.f; }, [](int64_t, int64_t) { return Straight(200); });
        kpp::text(Whole(at) + " at " + Whole(states.fraction() * 100)).test_tag("sought");
        kpp::text("Half").test_tag("half").on_click([=] { states.seek_to(0.5f, 1); });
        kpp::text("Rest").test_tag("rest").on_click([=] { states.animate_to(1); });

        const auto run = kpp::remember_float_animatable(0);
        auto how = kpp::remember_state("");
        kpp::text(Whole(run.value()) + how.get()).test_tag("ran");
        kpp::text("Run").test_tag("run").on_click([=] {
            run.set_bounds({}, { true, 30 });
            run.fling(100, 400, Straight(100), [=](kiln_animation_end e) { how.set(e == KILN_ANIMATION_END_BOUND_REACHED ? ", reached its bound" : ", ended"); });
        });

        const auto later = kpp::remember_deferred_states(0);
        const auto waiting = kpp::remember_deferred_transition(later);
        const kiln_opt_i64 next = later.pending_target_state();
        kpp::text(std::to_string(later.target_state()) + (next.set ? ", then " + std::to_string(next.value) : "")).test_tag("pending");
        kpp::deferred_transition_content(waiting).content([](int64_t s) { kpp::text("Later " + std::to_string(s)); })
            .leaving(kpp::TransformByHand().block([](kpp::TransformScope s, kiln_int_size) { s.set_alpha(0.5f); }));
        kpp::text("Defer").test_tag("defer").on_click([=] { later.defer(1); });
        kpp::text("Release").test_tag("release").on_click([=] { later.animate_to(1); });

        auto spins = kpp::remember_state(false);
        kpp::text("Spin").test_tag("spin").on_click([=] { spins.set(true); });
        if (spins.get()) {
            const auto endless = kpp::remember_infinite_transition();
            kpp::text(Whole(endless.number(0, 1000, kpp::anim_repeated(0, Straight(1000))))).test_tag("turned");
        }
    });
}
