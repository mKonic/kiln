// The screen of ScrollScreen.h in kiln++.
#include <kiln/kiln_platform.hpp>
#include <kiln/kilnpp.hpp>

#include <algorithm>
#include <cmath>
#include <string>

namespace {
    std::string whole(float v) { return std::to_string(int(std::lround(v))); }
    kiln_int_constraints exactly(int32_t w, int32_t h) { return { w, w, h, h }; }

    void arranged() {
        kpp::row().size(200, 10).arrange(kpp::Arrange::by([](int32_t, const int32_t* sizes, int32_t count, bool, int32_t* positions) {
            for (int32_t i = 0, at = 0; i < count; ++i) { positions[i] = at; at += sizes[i] + (i + 1) * 10; }
        })).content([] { for (int i = 0; i < 3; ++i) kpp::spacer(i).size(10, 10).test_tag("step " + std::to_string(i)); });
        kpp::platform::with_layout_direction(KILN_LAYOUT_DIRECTION_RTL).content([] {
            kpp::row().size(200, 10).arrange(kpp::Arrange::Start.absolute()).test_tag("from the right").content([] { kpp::spacer().size(10, 10).test_tag("left"); });
        });
    }

    void flung() {
        auto said = kpp::remember_state(std::string("not yet"));
        auto ends = kpp::remember_state(std::string("none"));
        kpp::local_overscroll_factory_provide(kpp::overscroll_factory_by([=]() -> kiln_overscroll_effect* {
            ends.set("made one");
            return kpp::stretch_overscroll();
        })).content([] { kpp::lazy_column([](kpp::LazyScope s) { s.item([] { kpp::spacer().size(10, 10); }); }).size(100, 10); });
        kpp::text(ends.get()).test_tag("ends");
        const auto list = kpp::remember_lazy_list_state();
        kpp::lazy_column([](kpp::LazyScope s) {
            s.content_type([](int32_t i) { return i % 2; });
            s.items(100, [](int32_t) { kpp::spacer().size(100, 20); });
        }).state(list).size(100, 100).test_tag("fling list").overscroll(nullptr)
            .fling_behavior(kpp::fling_by([=](kpp::FlingRun f) {
                if (f.elapsed_millis() < 100) return f.scroll_by(5) == 5;
                said.set(f.start_velocity() > 0 ? "went on, up" : "went on, down");
                return false;
            }));
        kpp::text(said.get()).test_tag("flung");
    }

    int composed = 0;
    void ready() {
        const auto list = kpp::remember_lazy_list_state();
        auto said = kpp::remember_state(std::string("?"));
        composed = 0;
        kpp::lazy_column([](kpp::LazyScope s) {
            s.items(10, [](int32_t i) { composed = std::max(composed, i); kpp::spacer().size(100, 20); });
        }).state(list).size(100, 40).cache_window(kpp::lazy_cache_window(80));
        kpp::text(said.get()).test_tag("ready").on_click([=] { said.set(composed > 3 ? "more than shown" : "up to " + std::to_string(composed)); });
        kpp::text("at " + std::to_string(list.first_visible_item_index()) + " " + std::to_string(list.first_visible_item_scroll_offset())).test_tag("jump")
            .on_click([=] { kpp::lazy_list_state_request_scroll_to_item(list, 7, 5); });
    }

    void pages() {
        const auto pager = kpp::remember_pager_state_at(0, 0.25f, [] { return 5; });
        kpp::horizontal_pager(pager, [](int32_t) { kpp::spacer().size(100, 20); }).size(100, 20).test_tag("pager")
            .fling(kpp::pager_fling_by(pager, [](int32_t, int32_t, float, int32_t, int32_t) { return 3; }));
        kpp::text(std::to_string(pager.current_page()) + " and " + whole(pager.current_page_offset_fraction() * 100) + ", 2 is "
                  + whole(kpp::pager_distance_to(pager, 2) * 100) + " away").test_tag("pages").on_click([=] { kpp::scroll_to_page_part(pager, 1, 0.5f); });
    }

    void popped() {
        kpp::stack().size(50, 10).test_tag("anchor").content([] {
            kpp::popup_at(kpp::popup_position_by([](kiln_rect anchor, kiln_int_size, kiln_int_size, bool) {
                return kiln_int_offset{ int32_t(anchor.right) + 5, int32_t(anchor.bottom) + 3 };
            })).content([] { kpp::spacer().size(10, 10).test_tag("popped"); });
        });
    }

    void seen() {
        const auto frame = kpp::remember_viewport();
        const auto scroll = kpp::remember_scroll_state();
        auto visible = kpp::remember_state(false);
        kpp::column().size(100, 30).stands_for(frame).vertical_scroll(scroll).content([=] {
            kpp::spacer().size(100, 40);
            kpp::spacer().size(100, 20).on_visible_within(frame, [=](bool v) { visible.set(v); }, 0, 0.5f);
        });
        kpp::text(visible.get() ? "visible" : "hidden").test_tag("seen").on_click([=] { scroll.scroll_to(30); });
        const kiln_rect* at = frame.in_window();
        kpp::text(at ? whole(at->right - at->left) + " x " + whole(at->bottom - at->top) : "nowhere").test_tag("frame");

        const auto asks = kpp::remember_bring_into_view_requester();
        auto brought = kpp::remember_state(std::string("nothing"));
        kpp::column().size(100, 30).brings_into_view([=](kiln_rect r) { brought.set(whole(r.top) + " to " + whole(r.bottom)); }).content([=] {
            kpp::spacer().offset(0, 60).size(10, 10).bring_into_view_requester(asks);
        });
        kpp::text(brought.get()).test_tag("brought");
        kpp::text("Show it").test_tag("show it").on_click([=] { asks.bring_into_view(); });

        auto place = kpp::remember_state(std::string("?"));
        kpp::column().size(200, 10).content([=] {
            kpp::spacer().size(10, 10).on_globally_positioned([=](const kiln_layout_coordinates* c) {
                const auto there = kpp::local_to_window(c, { 5, 0 });
                place.set(whole(there.x - kiln_layout_coordinates_position_in_window(c).x) + " further, back " + whole(kpp::window_to_local(c, there).x - 5) + ", in "
                          + std::to_string(kpp::parent_size_of(c).width));
            });
        });
        kpp::text(place.get()).test_tag("place");
    }

    void grown() {
        auto big = kpp::remember_state(false);
        const auto t = kpp::remember_transition(big.get());
        const auto width = kpp::remember_transition_value(t);
        kpp::spacer().measured_by([=](kpp::MeasureScope s, kpp::Measurable m, kiln_int_constraints c) {
            const float room = float(c.max_width);
            const float w = width.number([=](int64_t state) { return state ? std::min(room, 250.f) : 50.f; }, [](int64_t, int64_t) { return kpp::tween(200, 0, KILN_EASING_LINEAR); });
            const auto it = m.measure(exactly(int32_t(std::lround(w)), 5));
            return s.layout(it.width(), 5, [=](kpp::PlacementScope p) { p.place(it, 0, 0); });
        }).test_tag("grown");
        const auto one = kpp::remember_shared_content();
        kpp::shared_transition_area().content([=](kpp::SharedArea area) {
            kpp::transition_content(t).content([=](int64_t s) {
                auto options = kpp::SharedElementOptions().placeholder_size([](kiln_int_size, kiln_int_size animated) { return animated; });
                if (!s) options.content(one);
                kpp::spacer().shared_element(area, "one", options).size(s ? 40 : 10, 10);
            });
            kpp::text(one.is_match_found() ? "a match" : "one alone").test_tag("match");
        });
        kpp::text("Grow").test_tag("grow").on_click([=] { one.start_with_velocity({ 10, 0 }); big.set(true); });
    }

    void stretch() {
        const auto edge = kpp::remember_edge_effect();
        edge.set_size(100, 100);
        const float used = edge.on_pull_distance(0.2f, 0.5f, 0);
        edge.on_release(0);
        int64_t now = 0;
        while (edge.update(now) && now < 5000) now += 16;
        kpp::text("pulled " + whole(used * 100) + (edge.is_finished() ? ", then rests" : ", still moving")).test_tag("stretch");
    }
}

void kpp_scroll_screen() {
    kpp::column().fill().content([] {
        arranged();
        flung();
        ready();
        pages();
        popped();
        seen();
        grown();
        stretch();
    });
}
