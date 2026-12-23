// The screen of InputScreen.h in kiln++.
#include "kiln/kiln_m3.hpp"
#include <kiln/kilnpp.hpp>

#include <algorithm>
#include <cmath>
#include <string>

namespace {
    std::string whole(float v) { return std::to_string(int(std::lround(v))); }

    void scrolling() {
        const auto taken = kpp::remember_state(0.0f);
        const auto said = kpp::remember_state(std::string());
        const auto scroller = kpp::remember_nested_scroller();
        kpp::stack().nested_scroll(kpp::NestedScrolling().on_pre_scroll([=](kiln_offset available, kiln_nested_scroll_source) {
            const float y = std::max(available.y, float(-30 - taken.get()));
            taken.set(taken.get() + y);
            return kiln_offset{ 0, y };
        })).content([=] {
            kpp::text("Scroll").test_tag("scroll").nested_scroll_by_scroller(kpp::NestedScrolling(), scroller).on_click([=] {
                const auto first = scroller.pre_scroll({ 0, -20 });
                const auto second = scroller.pre_scroll({ 0, -20 });
                scroller.post_scroll(second, { 0, -20 - second.y });
                said.set("parent " + whole(-first.y - second.y) + ", took " + whole(second.y));
            });
        });
        kpp::text(said.get()).test_tag("scrolled");
    }

    void appearing() {
        const auto on = kpp::remember_state(false);
        const auto said = kpp::remember_state(std::string());
        const auto add = [=](const std::string& more) { said.set(said.get() + (said.get().empty() ? "" : " ") + more); };
        if (on.get()) {
            kpp::text("First").test_tag("go first").on_click([=] { add("first"); });
            kpp::text("Second").test_tag("go second").on_click([=] { add("second"); });
        }
        kpp::text("Go").test_tag("go").on_click([=] { add("go"); on.set(!on.get()); });
        kpp::text(said.get()).test_tag("went where");
    }

    void receiving() {
        const auto said = kpp::remember_state(std::string());
        const auto add = [=](const std::string& more) { said.set(said.get() + (said.get().empty() ? "" : " ") + more); };
        kpp::stack().receive_content(kpp::ContentReceiving().on_receive([=](kpp::ReceivedContent c) {
            add("outer " + std::to_string(c.count()) + " " + c.text(0).value_or("nothing"));
        })).content([=] {
            kpp::spacer().size(60, 20).test_tag("receiver").receive_content(kpp::ContentReceiving()
                .on_drag_start([=] { add("start"); }).on_drag_enter([=] { add("enter"); }).on_drag_end([=] { add("end"); })
                .on_receive([=](kpp::ReceivedContent c) {
                    add("inner " + std::to_string(c.count()));
                    for (int32_t i = 0; i < c.count(); ++i)
                        if (const auto uri = c.uri(i)) { add(*uri); c.take(i); }
                }));
        });
        kpp::text(said.get()).test_tag("received");
    }

    void interacting() {
        const auto source = kpp::remember_interaction_source();
        const auto press = kpp::remember_state(int64_t(0));
        const auto drawn = kpp::remember_state(std::string());
        const auto heard = kpp::remember_state(std::string());
        kpp::on_interactions(source, [=](kiln_interaction_kind, kiln_interaction_phase phase, kiln_offset at) {
            heard.set(phase == KILN_INTERACTION_PHASE_START ? "start " + whole(at.x) : heard.get() + " end");
        });
        kpp::spacer().size(20, 20).indication(source, kpp::indication_of([=](kpp::Draw d, const kiln_indication_state* s) {
            d.draw_content();
            if (s->pressed) drawn.set("pressed at " + whole(s->position.x));
        }));
        kpp::text("Press").test_tag("press").on_click([=] {
            if (press.get()) {
                kpp::interaction_source_end(source, KILN_INTERACTION_KIND_PRESS, uint64_t(press.get()));
                press.set(0);
            } else {
                press.set(int64_t(kpp::interaction_source_start(source, KILN_INTERACTION_KIND_PRESS, { 3, 4 })));
            }
        });
        kpp::text(kpp::interaction_source_has(source, KILN_INTERACTION_KIND_PRESS) ? "down" : "up").test_tag("pressed");
        kpp::text(drawn.get()).test_tag("drawn");
        kpp::text(heard.get()).test_tag("heard");
    }

    void turns() {
        const auto turn = kpp::remember_turn();
        const auto said = kpp::remember_state(std::string());
        kpp::text("Turns").test_tag("turns").on_click([=] {
            turn.begin(KILN_MUTATE_PRIORITY_DEFAULT, [=] { said.set("interrupted"); });
            const auto touch = turn.begin(KILN_MUTATE_PRIORITY_USER_INPUT, [] {});
            if (turn.begin(KILN_MUTATE_PRIORITY_DEFAULT, [] {}) == 0 && turn.has(touch)) said.set(said.get() + ", refused");
            turn.end(touch);
            if (!turn.is_taken()) said.set(said.get() + ", free");
        });
        kpp::text(said.get()).test_tag("turn");
    }

    void pad() {
        const auto focus = kpp::remember_focus_requester();
        const auto events = kpp::remember_state(0);
        const auto said = kpp::remember_state(std::string());
        kpp::spacer().size(20, 20).focus_requester(focus)
            .on_indirect_pointer_events([=](kiln_indirect_pointer_event_type, const kiln_pointer_sample_list* pad) {
                if (pad->items[0].pad_axis == KILN_TOUCH_PAD_AXIS_Y) events.set(events.get() + 1);
                return false;
            })
            .detect_indirect_drags(kpp::IndirectDragGestures()
                .on_drag_start([=](kiln_offset) { said.set("start"); })
                .on_drag_end([=](kiln_offset) { said.set(said.get() + " end"); }))
            .focusable();
        kpp::text("Focus").test_tag("focus").on_click([=] { focus.request(); });
        kpp::text(said.get() + ", events " + std::to_string(events.get())).test_tag("padded");
    }

    // a goes right to c and not down, b is skipped, and what d is in lets the focus go back only to the left.
    void focus_goes() {
        const auto a = kpp::remember_focus_requester(), c = kpp::remember_focus_requester(), d = kpp::remember_focus_requester();
        const auto at = kpp::remember_state(std::string());
        const auto came = kpp::remember_state(0);
        const auto item = [=](const char* name) { return kpp::Modifier().size(10, 10).on_focus_changed([=](bool has) { if (has) at.set(name); }); };
        kpp::row().content([=] {
            kpp::spacer().modifier(item("a")).focus_requester(a).focus_properties([=](kiln_focus_properties* p) {
                kpp::focus_properties_go(p, KILN_FOCUS_DIRECTION_RIGHT, c);
                kpp::focus_properties_go(p, KILN_FOCUS_DIRECTION_DOWN, nullptr);
            }).focusable();
            kpp::spacer().modifier(item("b")).focus_properties([](kiln_focus_properties* p) { kpp::focus_properties_can_focus(p, false); }).focusable();
            kpp::spacer().modifier(item("c")).focus_requester(c).focus_properties([=](kiln_focus_properties* p) { kpp::focus_properties_go_start(p, d); }).focusable();
        });
        kpp::row().focus_properties([=](kiln_focus_properties* p) {
            kpp::focus_properties_on_enter(p, [=](kiln_focus_direction) { came.set(came.get() + 1); return came.get() < 2; });
            kpp::focus_properties_on_exit(p, [](kiln_focus_direction to) { return to == KILN_FOCUS_DIRECTION_LEFT; });
        }).focus_group().content([=] {
            kpp::spacer().modifier(item("d")).focus_requester(d).focus_properties([=](kiln_focus_properties* p) { kpp::focus_properties_go_end(p, c); kpp::focus_properties_go(p, KILN_FOCUS_DIRECTION_LEFT, a); }).focusable();
        });
        kpp::text("To a").test_tag("to a").on_click([=] { a.request(); });
        kpp::text(at.get()).test_tag("focus at");
    }

    void dragging() {
        const auto went = kpp::remember_state(0.0f);
        const auto state = kpp::remember_draggable_state([=](float by) { went.set(went.get() + by); });
        kpp::text("Drag").test_tag("drag").on_click([=] { state.drag([](kiln_task* t) { kiln_task_drag_by(t, 5); }); });
        kpp::text(whole(went.get())).test_tag("dragged by");
    }

    void material() {
        const auto host = kpp::m3::remember_snackbar_host_state();
        kpp::text("Notify").test_tag("notify").on_click([=] {
            kiln_m3_snackbar_visuals v;
            kiln_m3_snackbar_visuals_init(&v);
            v.message = "Deleted";
            v.action_label = "Undo";
            v.duration = KILN_M3_SNACKBAR_DURATION_LONG;
            host.show_visuals(&v);
        });
        const auto data = host.data();
        const auto shown = data ? std::optional(data.visuals()) : std::nullopt;
        kpp::text(shown ? std::string(shown->message) + ", " + shown->action_label + (shown->duration == KILN_M3_SNACKBAR_DURATION_LONG ? ", long" : "") : "nothing").test_tag("notified");
        kpp::text(kpp::m3::date_picker_date_formatter(nullptr, nullptr, nullptr).date(int64_t(1710460800000), "en-US", false).value_or("")).test_tag("day");
        kpp::text("page " + std::to_string(kpp::PagerState(kpp::m3::remember_carousel_state(1, [] { return 3; }).pager()).current_page())).test_tag("page");
    }

    void by_an_amount() {
        const auto scroll = kpp::remember_scroll_state();
        const auto animator = kpp::remember_scroll_animator();
        const auto went = kpp::remember_state(std::string());
        kpp::column().size(40, 40).background(0x1FFCCCCCCull, kpp::shapes::cut_absolute(4, 0, 0, 4)).vertical_scroll(scroll).content([] { kpp::spacer().size(40, 100); });
        kpp::text("By").test_tag("by").on_click([=] { animator.scroll_by(kpp::Scrollable(scroll), 40, kpp::tween(100), [=](float moved) { went.set(whole(moved)); }); });
        kpp::text(went.get()).test_tag("went");
    }

    void about() {
        const auto said = kpp::remember_state(std::string());
        kpp::spacer().size(20, 20).semantics(kpp::SemanticsProperties()
            .test_tag("about")
            .progress(kpp::ProgressRange().current(3).start(0).end(9))
            .collection(kpp::ListSize().rows(4).columns(2))
            .collection_item(kpp::ListPlace().row(1).column(1))
            .vertical_scroll(kpp::ScrollRange().value([] { return 12.0f; }).max([] { return 50.0f; }))
            .content_types({ "username", "emailAddress" })
            .password(true).is_dialog(true).max_text_length(20).text_selection({ 1, 3 })
            .values({ kpp::NamedValue().name("mood").value("calm") })
            .on_set_progress([=](float v) { said.set(whole(v)); return true; })
            .on_set_text([=](const char* t) { said.set(said.get() + " " + t); return true; }));
        kpp::text(said.get()).test_tag("acted");
    }
}

void kpp_input_screen() {
    kpp::column().content([] {
        scrolling();
        appearing();
        receiving();
        interacting();
        turns();
        pad();
        focus_goes();
        dragging();
        material();
        by_an_amount();
        about();
    });
}
