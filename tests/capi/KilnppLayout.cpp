// The screen of LayoutScreen.h in kiln++.
#include <kiln/kilnpp.hpp>

#include <cmath>
#include <climits>
#include <optional>
#include <string>
#include <vector>

namespace {
    kiln_int_constraints exactly(int32_t w, int32_t h) { return { w, w, h, h }; }
    kiln_int_constraints up_to(int32_t w, int32_t h) { return { 0, w, 0, h }; }

    // Children side by side, as wide as their share of what there is; its line is 30 px down.
    void shares(const kiln_alignment_line* line) {
        kpp::layout_with().align_by(line).width_intrinsic(KILN_INTRINSIC_SIZE_MAX).test_tag("rules")
            .rules(kpp::LayoutRules()
                .max_intrinsic_width([](kpp::Measurables, int32_t) { return 300; })
                .measure([=](kpp::MeasureScope s, kpp::Measurables children, kiln_int_constraints c) {
                    float all = 0;
                    for (int32_t i = 0; i < children.count(); ++i) all += children.at(i).layout_number("share", 1);
                    std::vector<kpp::Placeable> placed;
                    for (int32_t i = 0; i < children.count(); ++i)
                        placed.push_back(children.at(i).measure(exactly(int32_t(std::lround(float(c.max_width) * children.at(i).layout_number("share", 1) / all)), 40)));
                    return s.layout(c.max_width, 40, [=](kpp::PlacementScope p) {
                        int32_t x = 0;
                        for (const auto& child : placed) { p.place(child, x, 0); x += child.width(); }
                    }).line(line, 30);
                }))
            .content([] {
                kpp::spacer().layout_number("share", 1).test_tag("one");
                kpp::spacer().layout_number("share", 2).test_tag("two");
            });
    }

    void rulers() {
        const auto* edge = kpp::vertical_ruler("edge");
        const auto* end = kpp::vertical_ruler("end");
        kpp::layout([=](kpp::MeasureScope s, kiln_measurable* const* children, size_t, kiln_int_constraints) {
            const kpp::Placeable all = kpp::Measurable(children[0]).measure(exactly(300, 60));
            return s.layout(300, 60, [=](kpp::PlacementScope p) { p.place(all, 0, 0); }).ruler(edge, 70).ruler(end, 150);
        }).test_tag("rulers").content([=] {
            kpp::column().content([=] {
                kpp::layout([=](kpp::MeasureScope s, kiln_measurable* const* children, size_t, kiln_int_constraints) {
                    const kpp::Placeable dot = kpp::Measurable(children[0]).measure(exactly(10, 10));
                    return s.layout(300, 10, [=](kpp::PlacementScope p) { p.place_at(dot, int32_t(p.ruler(edge, 0)), 0, 1); });
                }).content([] { kpp::spacer().test_tag("ruled"); });
                kpp::stack().measured_by([=](kpp::MeasureScope s, kpp::Measurable m, kiln_int_constraints) {
                    const auto wide = m.measure(exactly(300, 10));
                    return s.layout(300, 10, [=](kpp::PlacementScope p) { p.place(wide, 0, 0); });
                }).fit_inside(edge, nullptr, end, nullptr).test_tag("inside");
                const auto said = kpp::remember_state(std::string("?"));
                kpp::text(said.get()).test_tag("fallback").measured_by([=](kpp::MeasureScope s, kpp::Measurable m, kiln_int_constraints c) {
                    const auto words = m.measure(c);
                    return s.layout(words.width(), words.height(), [=](kpp::PlacementScope p) {
                        said.set(std::to_string(int(p.ruler(kpp::vertical_ruler("nobody has it"), -1))));
                        p.place(words, 0, 0);
                    });
                });
            });
        });
    }

    void slots() {
        const auto state = kpp::remember_slot_state(1);
        kpp::launched_effect({ 1 }, [=](kpp::Task) { state.prepare("extra", [] { kpp::spacer().size(1, 1).test_tag("prepared"); }); });
        kpp::subcompose_layout_with_state(state, [](kpp::MeasureScope s, kpp::SlotScope slots, kiln_int_constraints c) {
            const auto title = slots.compose("title", [] { kpp::text("A title").test_tag("title"); }).at(0).measure(up_to(c.max_width, c.max_height));
            const auto line = slots.compose("line", [] { kpp::spacer().test_tag("underline"); }).at(0).measure(exactly(title.width(), 4));
            const auto extra = slots.compose("extra", [] { kpp::spacer().size(1, 1).test_tag("prepared"); }).at(0).measure(up_to(9, 9));
            return s.layout(title.width(), title.height() + 4, [=](kpp::PlacementScope p) {
                p.place(title, 0, 0);
                p.place(line, 0, title.height());
                p.place(extra, 0, 0);
            });
        });
    }

    void lazy() {
        const auto first = kpp::remember_state(0);
        const auto extras = kpp::remember_lazy_extras();
        kpp::lazy_layout_with_extras(extras, [=](kpp::MeasureScope s, kpp::LazyMeasure items, kiln_int_constraints) {
            std::vector<kpp::Placeable> shown;
            for (int32_t i = first.get(); i < 50 && int32_t(shown.size()) * 40 < 100; ++i) shown.push_back(items.compose(i).at(0).measure(exactly(200, 40)));
            for (int32_t i = 0; i < extras.pinned_count(); ++i) items.compose(extras.pinned_index(i)).at(0).measure(exactly(200, 40));
            return s.layout(200, 100, [=](kpp::PlacementScope p) {
                p.scrolled([=] { for (size_t i = 0; i < shown.size(); ++i) p.place(shown[i], 0, int32_t(i) * 40); });
            });
        }).items(kpp::LazyLayoutItems().count(50).item_key([](int32_t i) -> kiln_key { return kpp::Key(i + 1000); })
                     .item([](int32_t i) { kpp::spacer().test_tag("item " + std::to_string(i)); }));
        kpp::text("Further").test_tag("further").on_click([=] {
            extras.prefetch(20);
            extras.prefetch_measured(21, exactly(200, 40));
            extras.cancel_prefetch(20);
            first.set(20);
        });
    }

    void on_the_way() {
        const auto away = kpp::remember_state(false);
        const auto where = kpp::remember_state(std::string());
        const auto place = kpp::remember_moving_target();
        kpp::lookahead_layout().content([=](kpp::LookaheadArea area) {
            const int32_t x = away.get() ? 200 : 0;
            const auto at = [x](kpp::MeasureScope s, kpp::Measurable m, kiln_int_constraints) {
                const auto it = m.measure(exactly(50, 20));
                return s.layout(300, 20, [=](kpp::PlacementScope p) { p.place(it, x, 0); });
            };
            // By hand: placed by how far it still is from where it will be.
            const auto now = [=](kiln_offset target) { return place.position(target, kpp::tween(100, 0, KILN_EASING_LINEAR)); };
            kpp::spacer().measured_by(at)
                .approach_layout(area, kpp::Approach()
                    .is_placing([=](kiln_offset target) { now(target); return !place.is_idle(); })
                    .measure([=](kpp::MeasureScope s, kpp::Measurable m, kiln_int_constraints c, kiln_int_constraints, kiln_int_size) {
                        const auto it = m.measure(c);
                        return s.layout(it.width(), it.height(), [=](kpp::PlacementScope p) {
                            const auto target = area.target_position(p), current = area.current_position(p);
                            if (!target || !current) return p.place(it, 0, 0);
                            p.place(it, int32_t(std::lround(now(*target).x - current->x)), 0);
                        });
                    }))
                .on_rect_changed([=](kpp::RectOnScreen r) {
                    const auto w = r.in_window();
                    const auto whole = [](float v) { return std::to_string(int(std::lround(v))); };
                    where.set(whole(w.right - w.left) + " x " + whole(w.bottom - w.top) + " at " + whole(w.left) + ", seen " + whole(r.visible_fraction()));
                })
                .test_tag("moving");
            // The same, ready made.
            kpp::spacer().measured_by(at)
                .animate_bounds_in_lookahead(area, nullptr, [](kiln_rect, kiln_rect) { return kpp::tween(100, 0, KILN_EASING_LINEAR); })
                .test_tag("sliding");
        });
        kpp::text("Move").test_tag("move").on_click([=] { away.set(!away.get()); });
        kpp::text(where.get()).test_tag("where");
    }

    // What a list, a grid and a pager have on the screen.
    std::string listed(const kpp::ShownItems& s) {
        std::string out;
        for (int32_t i = 0; i < s.count(); ++i) {
            const auto at = s.position(i);
            const auto size = s.size_of(i);
            out += std::to_string(s.index(i)) + " at " + std::to_string(at.x) + " " + std::to_string(at.y) + " of " + std::to_string(size.width) + "x"
                + std::to_string(size.height) + ", ";
        }
        return out + "of " + std::to_string(s.total());
    }
    void shown(kpp::PagerState pages) {
        const auto list = kpp::remember_lazy_list_state();
        const auto grid = kpp::remember_lazy_grid_state();
        kpp::lazy_column([](kpp::LazyScope s) { s.items(30, [](int32_t) { kpp::spacer().size(10, 20); }); }).state(list).size(100, 50);
        kpp::lazy_grid(kpp::Cells::fixed(2), [](kpp::LazyGridScope s) { s.items(7, [](int32_t) { kpp::spacer().size(10, 20); }); }).state(grid).size(100, 30);
        kpp::text(listed(kpp::shown_in_list(list))).test_tag("in the list").on_click([=] { list.scroll_to_item(5, 10); });
        const auto cells = kpp::shown_in_grid(grid);
        kpp::text(std::to_string(cells.count()) + " cells, last in " + std::to_string(cells.row(cells.count() - 1)) + " " + std::to_string(cells.column(cells.count() - 1))).test_tag("in the grid");
        const auto paged = kpp::shown_in_pager(pages);
        kpp::text(std::to_string(paged.size_of(0).width) + " wide, of " + std::to_string(paged.total())).test_tag("in the pager");
    }
}

void kpp_layout_screen() {
    kpp::column().fill().content([] {
        const auto* middle = kpp::horizontal_line("middle");
        kpp::row().content([=] {
            shares(middle);
            kpp::layout([=](kpp::MeasureScope s, kiln_measurable* const*, size_t, kiln_int_constraints) {
                return s.layout(20, 20, [](kpp::PlacementScope) {}).line(middle, 10);
            }).align_by(middle).test_tag("beside");
        });
        kpp::layout([](kpp::MeasureScope s, kiln_measurable* const* children, size_t, kiln_int_constraints) {
            const kpp::Placeable it = kpp::Measurable(children[0]).measure(exactly(20, 10));
            return s.layout(100, 10, [=](kpp::PlacementScope p) {
                p.place_with_layer(it, 5, 0, [](kiln_graphics_layer_params* l) { l->translation_x = 7; });
            });
        }).test_tag("layers").content([] { kpp::spacer().test_tag("layered"); });
        rulers();
        slots();
        lazy();
        on_the_way();
        const auto pages = kpp::remember_pager_state(0, [] { return 3; });
        kpp::horizontal_pager(pages, [](int32_t page) { kpp::spacer().fill_width().height(8).test_tag("page " + std::to_string(page)); })
            .page_size([](int32_t available, int32_t) { return available / 3; }).snap(0, 0.3f).snap_position(1).align_pages(-1)
            .page_key([](int32_t page) { return page + 5; }).measured_by([](kpp::MeasureScope s, kpp::Measurable m, kiln_int_constraints) {
                const auto it = m.measure(exactly(300, 10));
                return s.layout(300, 10, [=](kpp::PlacementScope p) { p.place(it, 0, 0); });
            }).test_tag("pager");
        shown(pages);
    });
}
