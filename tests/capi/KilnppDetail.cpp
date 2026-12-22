// The screen of DetailScreen.h in kiln++.
#include <kiln/kilnpp.hpp>

#include <cmath>
#include <cstdio>
#include <memory>
#include <string>

namespace {
    std::string whole(float v) { return std::to_string(int(std::lround(v)) + 0); }
    std::string hex(kiln_color c) { char b[9]; std::snprintf(b, sizeof b, "%08x", unsigned(c)); return b; }
    std::string yes(bool v) { return v ? "true" : "false"; }
    std::string at(kiln_text_range r) { return std::to_string(r.start) + "-" + std::to_string(r.end); }

    void colours() {
        const auto p3 = kpp::color_profile_of(KILN_NAMED_COLOR_SPACE_DISPLAY_P3);
        const auto red = p3.parts(KILN_ARGB(0xFFFF0000));
        kpp::text(p3.name() + ": " + whole(red.first * 1000) + " " + whole(red.second * 1000) + " " + whole(red.third * 1000) + ", back " + hex(p3.color(red))).test_tag("p3");
        const auto roots = kpp::rgb_color_profile("roots", kpp::RgbProfile().encode([](double v) { return std::sqrt(v); }).decode([](double v) { return v * v; }));
        const auto grey = roots.parts(KILN_ARGB(0xFF808080));
        kpp::text(whole(grey.first * 1000) + " " + whole(grey.second * 1000) + " " + whole(grey.third * 1000)).test_tag("roots");
        const auto lab = kpp::color_profile_of(KILN_NAMED_COLOR_SPACE_CIE_LAB);
        kpp::text(whole(lab.parts(KILN_ARGB(0xFFFFFFFF)).first) + ", " + whole(lab.min_value(0)) + " to " + whole(lab.max_value(0))).test_tag("lab");
        kpp::text(hex(kpp::color_mix(KILN_ARGB(0xFF000000), KILN_ARGB(0xFFFFFFFF), 0.5f))).test_tag("half");
    }

    void words() {
        const std::string all = "Hello wide world";
        const auto layout = kpp::text_measurer_measure(kpp::remember_text_measurer(), all);
        const auto word = kpp::text_layout_result_word_at(layout, 7);
        kpp::text(all.substr(size_t(word.start), size_t(word.end - word.start)) + ", " + std::to_string(word.start) + " to " + std::to_string(word.end)).test_tag("word");
        kpp::Path outline;
        kpp::path_add_text(layout, word, outline);
        const auto lines = kpp::text_layout_result_line_boxes(layout, word);
        const auto drawn = outline.bounds();
        kpp::text(std::to_string(lines.size()) + " line, " + std::to_string(kpp::text_layout_result_character_boxes(layout, word).size()) + " letters, "
                  + std::to_string(kpp::text_layout_result_selection_rects(layout, word).size()) + " selected, outline as wide: "
                  + yes(std::abs((drawn.right - drawn.left) - (lines[0].right - lines[0].left)) < 1.5f)).test_tag("boxes");
        const auto held = kpp::text_layout_result_range_in(layout, { 0, 0, 1000, 1000 });
        kpp::text(std::to_string(held.start) + " to " + std::to_string(held.end) + ", right to left: " + yes(kpp::text_layout_result_is_rtl_at(layout, 2)) + " "
                  + yes(kpp::text_layout_result_is_paragraph_rtl(layout, 2))).test_tag("held");

        const auto styled = kpp::TextBuilder().text("On ").annotated("user", "7", [](kpp::TextBuilder& b) {
            b.styled(kpp::TextStyle().bold(), [](kpp::TextBuilder& c) { c.text("someone"); });
        }).text(" go ").link("https://a.example", "this").build();
        const auto found = std::make_shared<std::string>();
        const auto add = [found](const std::string& s) { *found += (found->empty() ? "" : "; ") + s; };
        const auto note = [add](const char* tag, const char* value, kiln_text_range r) { add(std::string(tag) + "=" + value + " at " + at(r)); };
        kpp::annotated_string_each_note(styled, note);
        kpp::annotated_string_each_link(styled, [add](const char* target, bool, kiln_text_range r) { add(std::string(target) + " at " + at(r)); });
        kpp::annotated_string_each_style(styled, [add](const kiln_text_style*, bool, kiln_text_range r) { add("bold at " + at(r)); });
        kpp::text(*found).test_tag("notes");
        found->clear();
        const auto part = kpp::annotated_string_part(styled, { 3, 10 });
        kpp::annotated_string_each_note(part, note);
        kpp::text(std::string(part.text()) + ": " + *found).test_tag("part");

        auto said = kpp::remember_state(std::string("?"));
        const auto tried = std::make_shared<std::pair<int, float>>();
        kpp::text("As large as fits").width(60).max_lines(1).auto_size(kpp::text_auto_size_by(
            [tried](kpp::TextAutoSizeLayout scope, kiln_int_constraints within, const kiln_annotated_string* text) {
                float size = 40;
                for (*tried = { 1, size }; size > 5 && scope.perform(within, text, kiln_text_unit{ size, KILN_TEXT_UNIT_SP }).has_visual_overflow(); size /= 2) ++tried->first;
                tried->second = size;
                return kiln_text_unit{ size, KILN_TEXT_UNIT_SP };
            }));
        kpp::text(said.get()).test_tag("chosen").on_click([=] { said.set("smaller than 40: " + yes(tried->second < 40) + ", tried more than one: " + yes(tried->first > 1)); });
    }

    void focus_requester_capture() {
        const auto group = kpp::remember_focus_requester(), first = kpp::remember_focus_requester(), second = kpp::remember_focus_requester(), other = kpp::remember_focus_requester();
        auto held = kpp::remember_state(std::string("hold")), back = kpp::remember_state(std::string("give back"));
        auto has = kpp::remember_state(false);
        kpp::row().focus_requester(group).focus_group().content([=] {
            kpp::spacer().size(10, 10).focus_requester(first).focusable();
            kpp::spacer().size(10, 10).focus_requester(second).on_focus_changed([=](bool f) { has.set(f); }).focusable();
        });
        kpp::spacer().size(10, 10).focus_requester(other).focusable();
        kpp::text(held.get()).test_tag("hold").on_click([=] {
            first.request();
            const bool h = kpp::focus_requester_capture(first), o = other.request(), f = kpp::focus_requester_let_go(first), then = other.request();
            held.set("held " + yes(h) + ", other " + yes(o) + ", freed " + yes(f) + ", other " + yes(then));
        });
        kpp::text(back.get()).test_tag("give back").on_click([=] {
            second.request();
            const bool s = kpp::focus_requester_save_child(group), m = other.request(), b = kpp::focus_requester_restore_child(group);
            back.set("saved " + yes(s) + ", moved " + yes(m) + ", back " + yes(b) + ", second has it: " + yes(has.get()));
        });
    }

    void pixels() {
        const uint32_t argb[] = { 0xFFFF0000, 0xFF00FF00, 0xFF0000FF, 0xFFFFFFFF };
        const auto picture = kpp::images::from_pixels(2, 2, argb);
        const auto top = kpp::image_bitmap_pixels(picture, 0, 0, 2, 1), left = kpp::image_bitmap_pixels(picture, 0, 1, 1, 1);
        const auto larger = kpp::images::size(kpp::image_bitmap_scaled(picture, 4, 6));
        kpp::text(hex(top[0]) + " " + hex(top[1]) + " | " + hex(left[0]) + " | " + std::to_string(larger.width) + " x " + std::to_string(larger.height)).test_tag("pixels");
    }

    void dragged() {
        const auto sheet = kpp::remember_anchored_drag_state(0, [](int32_t to) { return to != 2; });
        sheet.set_anchors({ kpp::DragAnchor().value(0).position(0), kpp::DragAnchor().value(1).position(40), kpp::DragAnchor().value(2).position(80) });
        kpp::text("at " + std::to_string(sheet.settled_value()) + " of " + whole(sheet.min_position()) + " to " + whole(sheet.max_position()) + ", near 30: "
                  + std::to_string(sheet.closest_to(30)) + ", half: " + whole(sheet.position_of(2) / sheet.max_position() * 50)).test_tag("sheet");
        kpp::stack().size(40, 40).test_tag("dragged").anchored_draggable(sheet, KILN_ORIENTATION_VERTICAL, kpp::AnchoredDragOptions().positional_threshold([](float d) { return d / 4; }));
    }

    void input() {
        auto said = kpp::remember_state(std::string("?"));
        kpp::stack().size(40, 20).test_tag("pad").on_pointer_events([=](kiln_pointer_event_type type, const kiln_pointer_sample_list* pointers) {
            if (type != KILN_POINTER_EVENT_TYPE_MOVE) return false;
            const auto& p = pointers->items[0];
            std::string s;
            for (size_t i = 0; i < p.history_count; ++i) s += whole(p.history[i].position.x) + " then ";
            said.set(s + whole(p.position.x));
            return true;
        });
        kpp::text(said.get()).test_tag("history");
        const auto devices = kpp::remember_attached_devices();
        std::string s = std::to_string(devices.count());
        for (int32_t i = 0; i < devices.count(); ++i) s += (devices.is_keyboard(i) ? ": keyboard " : ": other ") + std::to_string(devices.id(i));
        kpp::text(s).test_tag("devices");
    }
}

void kpp_detail_screen() {
    kpp::column().content([] {
        colours();
        words();
        focus_requester_capture();
        pixels();
        dragged();
        input();
    });
}
