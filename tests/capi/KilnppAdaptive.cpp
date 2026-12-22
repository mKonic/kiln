// The screens of AdaptiveScreen.h in kiln++.
#include <kiln/kiln_adaptive.hpp>

#include <string>

namespace adaptive = kpp::adaptive;

namespace {
    void label(const std::string& s, const char* tag) { kpp::text(s, tag).test_tag(tag); }
    void button(const char* tag, std::function<void()> click) { kpp::text(tag, tag).test_tag(tag).on_click(std::move(click)); }
    const char* yes(bool v, const char* a, const char* b) { return v ? a : b; }

    void suite() {
        const auto state = adaptive::remember_suite_state();
        const auto tab = kpp::remember_state(std::string("home"));
        adaptive::suite_scaffold().state(state).items([=] {
            for (const char* name : { "home", "saved" })
                adaptive::suite_item(tab.get() == name, name).test_tag(name).label([=] { kpp::text(name); }).on_click([=] { tab.set(name); });
            adaptive::suite_item(false).test_tag("off").enabled(false).selected_icon_color(KILN_ARGB(0xff112233)).label([] { kpp::text("off"); }).on_click([=] { tab.set("off"); });
        }).action([] { label("new", "action"); }).content([=] {
            kpp::column().content([=] {
                const auto w = adaptive::current_window();
                label(std::string(w.width == KILN_ADAPTIVE_SIZE_CLASS_EXPANDED ? "wide" : "narrow") + ", " + yes(w.height == KILN_ADAPTIVE_SIZE_CLASS_MEDIUM, "medium", "?") + " high, " +
                      yes(adaptive::current_suite_type() == KILN_ADAPTIVE_SUITE_TYPE_RAIL, "rail", "bar") + ", " + std::to_string(w.hinges) + " hinges", "window");
                adaptive::with_hinge().hinge(adaptive::Hinge().bounds({ 0, 390, 400, 410 }).is_half_open(true).is_separating(true)).content([] {
                    const auto folded = adaptive::current_window();
                    const auto s = kpp::remember_state(std::string());
                    adaptive::each_hinge([=](const kiln_adaptive_hinge* h) {
                        s.set(std::string(h->is_vertical ? "down" : "across") + " at " + std::to_string(int(h->bounds.top)) + (h->is_half_open ? ", half open" : "") + (h->is_separating ? ", separating" : ""));
                    });
                    label(std::string(yes(folded.is_tabletop, "on a table", "flat")) + ", " + std::to_string(folded.hinges) + " hinges, " + s.get(), "folded");
                });
                label(tab.get() + ", " + yes(state.is_shown(), "shown", "hidden"), "chosen");
                button("hide", [=] { state.toggle(); });
            });
        });
    }

    void panes() {
        const auto p = adaptive::remember_list_panes(adaptive::PanesOptions().extra(adaptive::Adapt().kind(KILN_ADAPTIVE_NO_ROOM_LEVITATE).alignment(kpp::Alignment::Center))
            .anchors({ adaptive::Anchor().at(0.25f), adaptive::Anchor().at(0.5f) }));
        const auto said = kpp::remember_state(std::string());
        const auto state = [=](kiln_adaptive_pane pane) {
            const char* const names[] = { "expanded", "hidden", "reflowed", "levitated" };
            return std::string(names[p.state(pane)]);
        };
        kpp::column().content([=] {
            const char* const at[] = { "main", "side", "extra" };
            label(std::to_string(p.columns()) + " columns, at " + at[p.current()] + ", main " + state(KILN_ADAPTIVE_PANE_MAIN) + ", side " + state(KILN_ADAPTIVE_PANE_SIDE) + ", extra " +
                  state(KILN_ADAPTIVE_PANE_EXTRA) + ", anchor " + std::to_string(p.current_anchor()), "now");
            button("open 7", [=] { p.go(KILN_ADAPTIVE_PANE_MAIN, "7"); });
            button("half", [=] { p.move_to_anchor(1); });
            button("more", [=] { p.go(KILN_ADAPTIVE_PANE_EXTRA); });
            button("back", [=] { said.set(p.go_back() ? "went back" : "nowhere to go"); });
            label(said.get(), "said");
            adaptive::panes_layout(p).side_look(adaptive::PaneLook().width(300)).handle([] { kpp::stack().size(4, 40).test_tag("line"); })
                .side([] { kpp::text("list").fill_width().test_tag("list"); })
                .main([=] { const auto id = p.content(KILN_ADAPTIVE_PANE_MAIN); label(id ? "note " + *id : "no note", "note"); })
                .extra([] { label("extra", "extra"); });
        });
    }

    void screens() {
        const auto stack = adaptive::remember_back_stack({ "home" });
        const auto picked = kpp::remember_state(std::string("nothing"));
        const auto gone = kpp::remember_state(std::string());
        const auto ended = kpp::remember_state(false);
        adaptive::on_result(stack, "colour", [=](const char* v) { picked.set(v); });
        kpp::column().content([=] {
            std::string s;
            for (const auto& k : stack.keys()) s += k + " ";
            label(s + "(" + std::to_string(stack.count()) + ")" + (ended.get() ? ", at its end" : ""), "stack");
            label(gone.get(), "gone");
            button("several", [=] { stack.set({ "home", "a", "b" }); });
            button("replace", [=] { stack.replace_top("c"); });
            button("to home", [=] { stack.pop_to("home"); ended.set(!stack.pop() && stack.top() == "home" && stack.has("home")); });
            adaptive::display(stack, [=](adaptive::Screen screen) {
                const std::string key = screen.key();
                if (key == "home") screen.content([=] {
                    kpp::column().content([=] {
                        label(std::string("in a frame: home, ") + picked.get() + " picked", "home");
                        button("to note", [=] { stack.push("note/7"); });
                        button("ask", [=] { stack.push("ask"); });
                    });
                });
                else if (key == "ask") { screen.dialog(); screen.content([] { label("sure?", "sure"); }); }
                else if (key.rfind("note/", 0) == 0) {
                    screen.transition(kpp::fade_in(), kpp::fade_out());
                    screen.content([=] {
                        kpp::column().content([=] {
                            label("note " + key.substr(5), "screen");
                            button("pick", [=] { stack.send_result("colour", "red"); stack.pop(); });
                        });
                    });
                } else screen.content([=] { kpp::text(key).test_tag("screen " + key); });
            }).on_removed([=](const char* id) { gone.set(id); })
                .around([](adaptive::Inner inner) { kpp::stack().content([=] { inner.show(); }); })
                .together([](int32_t count, const char*) { return count == 3 ? 2 : 1; })
                .arrange([](adaptive::Together all) {
                    kpp::column().content([=] {
                        label(std::to_string(all.count()) + " together: " + all.key(0) + " and " + all.key(1), "together");
                        for (int i = 0; i < all.count(); ++i) all.show(i);
                    });
                });
        });
    }

    void screens_as_panes() {
        const auto stack = adaptive::remember_back_stack({ "notes" });
        adaptive::display(stack, [=](adaptive::Screen screen) {
            if (screen.key() == "notes") {
                screen.list_pane("", [] { label("pick one", "placeholder"); });
                screen.pane_size(280);
                screen.content([=] { kpp::text("notes").fill_width().test_tag("list").on_click([=] { stack.push("note/3"); }); });
            } else {
                screen.detail_pane();
                screen.content([] { label("note 3", "note"); });
            }
        }).list_panes(true).drag_handle(false);
    }

    void supporting() {
        const auto stack = adaptive::remember_back_stack({ "video" });
        const auto p = adaptive::remember_supporting_panes(adaptive::PanesOptions().columns(1).rows(2));
        kpp::column().content([=] {
            label(std::string("1000 wide: main ") + yes(p.is_shown(KILN_ADAPTIVE_PANE_MAIN), "expanded", "?") + ", side " +
                  yes(p.state(KILN_ADAPTIVE_PANE_SIDE) == KILN_ADAPTIVE_PANE_STATE_REFLOWED, "reflowed", "?"), "sides");
            adaptive::display(stack, [=](adaptive::Screen screen) {
                if (screen.key() == "video") { screen.main_pane(); screen.content([=] { button("video", [=] { stack.push("related"); }); }); }
                else { screen.supporting_pane(); screen.content([] { label("related", "related"); }); }
            }).supporting_panes(true).shared_screens(true).panes(adaptive::PanesOptions().column_gap(8));
        });
    }

    void links() {
        const std::vector<std::string> patterns = { "https://example.com/note/new", "https://example.com/note/{id}?tab={tab}" };
        const auto a = adaptive::match_link("https://example.com/note/7?tab=a&tab=b", patterns);
        std::string tabs;
        for (const auto& t : a.arguments("tab")) tabs += " " + t;
        kpp::column().content([=] {
            label(std::to_string(a.index()) + " id " + a.argument("id").value_or("?") + ", tabs" + tabs, "link");
            label(std::to_string(adaptive::match_link("https://example.com/note/new", patterns).index()), "exact");
            const auto none = adaptive::match_link("https://example.org", patterns);
            label(std::to_string(none.index()) + ", " + none.argument("id").value_or("nothing"), "none");
        });
    }
}

void kpp_adaptive_screens(int part) {
    switch (part) {
        case 0: return suite();
        case 1: return panes();
        case 2: return screens();
        case 3: return screens_as_panes();
        case 5: return supporting();
        default: return links();
    }
}
