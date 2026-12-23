#include <optional>
#include "Check.h"

#include "kiln/net/Http.h"

#include "kiln/ui/AppDirectories.h"
#include <unistd.h>
#include <kiln/Function.h>
#include "FakeText.h"

#include <kiln/kiln_m3.hpp>
#include <kiln/kiln_camera.hpp>
#include <kiln/kiln_platform.hpp>
#include <kiln/kiln_player.hpp>

#include "kiln/foundation/Compose.h"
#include "kiln/ui/InteropView.h"
#include "kiln/material3/MaterialTheme.h"
#include "kiln/ui/ActivityIntent.h"
#include "kiln/ui/Back.h"
#include "kiln/ui/DragAndDrop.h"
#include "kiln/ui/Semantics.h"
#include "kiln/ui/Volition.h"
#include "kiln/media/Camera.h"
#include "kiln/media/CameraSessionQuery.h"
#include "kiln/media/MediaSession.h"
#include "kiln/media/Player.h"
#include "kiln/media/stream/DrmInitData.h"
#include "kiln/ui/FileProvider.h"
#include "kiln/speech/SpeechRecognizer.h"
#include "kiln/speech/TextToSpeech.h"

#include <chrono>
#include <thread>
#include <map>
#include <string>

using namespace kiln;

extern "C" {
    extern int capi_glass_tab, capi_glass_backs, capi_glass_icons;
    extern bool capi_glass_dark;
    extern float capi_glass_edge;
    void capi_glass(void*);
    extern int capi_media_next;
    extern char capi_media_log[128];
    extern char capi_camera_log[256];
    void capi_camera(void*);
    void capi_media(void* user);
    extern kiln_player_state capi_playlist_state;
    extern char capi_playlist_tracks[64];
    void capi_playlist(void* user);
    void capi_speech(void* user);
    extern char capi_speech_log[256];
    extern kiln_text_to_speech* capi_tts;
    extern kiln_speech_recognizer* capi_recognizer;
    extern int capi_live_callbacks, capi_effect_starts, capi_effect_disposals, capi_task_frames, capi_items_composed;
    extern kiln_state_i64* capi_count;
    void capi_counter(void* user);
    void capi_list(void* user);
    void capi_reversed_grid(void* user);
    void capi_staggered_grid(void* user);
    int capi_handles_ok(void);
    void capi_annotated(void* user);
    extern kiln_color capi_m3_primary, capi_m3_expected;
    void capi_m3(void* user);
    extern int capi_snack_result;
    extern kiln_color capi_provided_color;
    void capi_m3_snackbar(void* user);
    void capi_m3_show_snackbar(void);
    void capi_m3_dismiss_snackbar(void);
    int capi_m3_snackbar_showing(void);
    void capi_m3_app_bar(void* user);
    float capi_bar_height_offset(void);
    extern int capi_volition_dropped;
    kiln_volition_registration* capi_volition_register(void);
    extern char capi_base_log[512];
    extern bool capi_base_popup;
    extern int64_t capi_base_page;
    extern kiln_anchored_drag_state* capi_base_sheet;
    void capi_base(void*);
}

extern int kpp_effect_runs, kpp_disposals;
extern std::string kpp_field_text;
void kpp_content();
void kpp_glass_content();
void kpp_settings_content();
extern std::string kpp_base_log;
extern int kpp_base_page;
void kpp_base_content();

namespace {
    struct WithFakeText { test::FakeText text; };
    struct Harness : WithFakeText {
        ui::Owner owner;
        rt::Composition composition{ owner.Root(), rt::Dispatcher::Main() };
        std::int64_t frameNanos = 0;
        Harness() { owner.SetDensity({ 1, 1 }); owner.SetText(&text); }
        ~Harness() { composition.SetContent([] {}); Pump(); }
        // The C content as the app's content (what kiln_app_set_content does with it).
        void Run(void (*content)(void*)) {
            composition.SetContent([content] { content(nullptr); });
            Pump();
        }
        void Pump() {
            for (int i = 0; i < 3; ++i) {
                rt::Dispatcher::Main().RunPending();
                rt::Composition::RecomposeAll();
                owner.MeasureAndLayout({ 200, 400 });
            }
        }
        void Frames(int n) {
            for (int i = 0; i < n; ++i) {
                auto& d = rt::Dispatcher::Main();
                d.AdvanceTimeBy(std::chrono::milliseconds(16));
                frameNanos += 16'000'000;
                d.RunPending();
                d.RunFrame(frameNanos);
                Pump();
            }
        }
        // Tags are found on the layout nodes (a tag alone makes no accessibility node).
        const ui::LayoutNode* Find(const ui::LayoutNode& n, const std::string& tag, ui::SemanticsConfiguration* out = nullptr) {
            if (!n.IsPlaced() && n.Parent()) return nullptr;
            ui::SemanticsConfiguration c;
            if (ui::CalculateSemanticsConfiguration(const_cast<ui::LayoutNode&>(n), c) && c.testTag == tag) {
                if (out) *out = c;
                return &n;
            }
            for (const auto* child : n.Children())
                if (const auto* r = Find(*child, tag, out)) return r;
            return nullptr;
        }
        bool Has(const std::string& tag) { return Find(owner.Root(), tag) != nullptr; }
        std::string Text(const std::string& tag) {
            ui::SemanticsConfiguration c;
            return Find(owner.Root(), tag, &c) && !c.text.empty() ? c.text.front() : std::string();
        }
        // The text under a tagged node (a button's label).
        std::string SubtreeText(const std::string& tag) {
            const ui::LayoutNode* n = Find(owner.Root(), tag);
            std::string out;
            kiln::Function<void(const ui::LayoutNode&)> walk = [&](const ui::LayoutNode& l) {
                ui::SemanticsConfiguration c;
                if (ui::CalculateSemanticsConfiguration(const_cast<ui::LayoutNode&>(l), c))
                    for (const auto& t : c.text) out += t;
                for (const auto* child : l.Children()) walk(*child);
            };
            if (n) walk(*n);
            return out;
        }
        std::optional<int> Toggle(const std::string& tag) {
            ui::SemanticsConfiguration c;
            return Find(owner.Root(), tag, &c) ? c.toggleableState : std::nullopt;
        }
        void Drag(float x, float y0, float y1, int steps) {
            std::int64_t t = 1000;
            auto send = [&](ui::PointerEventType type, float y, bool down) {
                ui::RawPointerEvent e;
                e.type = type;
                e.uptimeMillis = t;
                e.pointers.push_back({ 1, { x, y }, down, ui::PointerType::Touch, {} });
                owner.ProcessPointer(e);
                Pump();
            };
            send(ui::PointerEventType::Press, y0, true);
            for (int i = 1; i <= steps; ++i) { t += 16; send(ui::PointerEventType::Move, y0 + (y1 - y0) * float(i) / float(steps), true); }
            t += 16;
            send(ui::PointerEventType::Release, y1, false);
        }
        // A press and release in the middle of a tagged node.
        void Tap(const std::string& tag, int heldFrames = 1) {
            const ui::LayoutNode* n = Find(owner.Root(), tag);
            CHECK(n != nullptr);
            if (!n) return;
            const ui::Offset at{ n->PositionInRoot().x + float(n->Size().width) / 2, n->PositionInRoot().y + float(n->Size().height) / 2 };
            for (const bool down : { true, false }) {
                ui::RawPointerEvent e;
                e.type = down ? ui::PointerEventType::Press : ui::PointerEventType::Release;
                e.uptimeMillis = frameNanos / 1'000'000;
                e.pointers.push_back({ 1, at, down, ui::PointerType::Touch, {} });
                owner.ProcessPointer(e);
                Pump();
                if (down) Frames(heldFrames);
            }
        }
        bool Click(const std::string& tag) {
            ui::SemanticsConfiguration c;
            return Find(owner.Root(), tag, &c) && c.onClick && c.onClick();
        }
    };
}

TEST(CApiContentRecomposesOnStateAndDropsCallbacks) {
    capi_live_callbacks = capi_effect_starts = capi_effect_disposals = capi_task_frames = 0;
    {
        Harness h;
        h.Run(capi_counter);
        CHECK_EQ(h.Text("label"), std::string("Count 0"));
        CHECK(!h.Has("extra"));
        CHECK(h.Click("button"));
        h.Pump();
        CHECK_EQ(h.Text("label"), std::string("Count 1"));
        // The conditional group entered: its effect started once, its box is there.
        CHECK(h.Has("extra"));
        CHECK_EQ(capi_effect_starts, 1);
        CHECK(h.Click("button"));
        h.Pump();
        CHECK_EQ(h.Text("label"), std::string("Count 2"));
        CHECK(!h.Has("extra"));
        CHECK_EQ(capi_effect_disposals, 1);
        // Setting the state from outside content recomposes the same way.
        kiln_state_i64_set(capi_count, 41);
        h.Pump();
        CHECK_EQ(h.Text("label"), std::string("Count 41"));
        // The launched task ran three frames and ended.
        h.Frames(6);
        CHECK_EQ(capi_task_frames, 3);
    }
    // Every callback handed to kiln was dropped once the content left.
    CHECK_EQ(capi_live_callbacks, 0);
}

TEST(CApiSettingsLastAsLongAsTheContentThatMadeThem) {
    static int live, outerRuns;
    static kiln_state_i64 *outer, *inner;
    live = outerRuns = 0;
    {
        Harness h;
        h.Run([](void*) {
            outer = kiln_remember_state_i64(KILN_HERE, 0);
            inner = kiln_remember_state_i64(KILN_HERE, 0);
            kiln_column(KILN_HERE, NULL, NULL, KILN_FN([](void*) {
                kiln_state_i64_value(outer);
                ++outerRuns;
                ++live;
                kiln_modifier* styled = kiln_mod_clickable(kiln_mod_test_tag(NULL, "styled"), true, kiln_fn{ [](void*) {}, nullptr, [](void*) { --live; } });
                kiln_row(KILN_HERE, NULL, NULL, KILN_FN([](void* m) {
                    if (kiln_state_i64_value(inner)) kiln_basic_text(KILN_HERE, "Later", static_cast<kiln_modifier*>(m), NULL, NULL);
                }, styled));
            }, NULL));
        });
        CHECK(!h.Has("styled"));
        kiln_state_i64_set(inner, 1);   // the row runs alone, long after the column returned
        h.Pump();
        CHECK(h.Has("styled"));
        CHECK_EQ(outerRuns, 1);
        // The ones of earlier runs go.
        for (int i = 1; i <= 10; ++i) {
            kiln_state_i64_set(outer, i);
            h.Pump();
        }
        CHECK_EQ(outerRuns, 11);
        CHECK(h.Has("styled"));
        CHECK(live <= 2);
    }
    CHECK_EQ(live, 0);
}

TEST(CApiLazyColumnComposesOnlyVisibleItems) {
    capi_items_composed = 0;
    Harness h;
    h.Run(capi_list);
    CHECK(h.Has("item 0"));
    CHECK(h.Has("item 19"));
    CHECK(!h.Has("item 999"));
    CHECK(capi_items_composed < 40);
}

TEST(CApiReversedGridDefaultsToTheBottom) {
    Harness h;
    h.Run(capi_reversed_grid);
    const ui::LayoutNode* cell = h.Find(h.owner.Root(), "cell 0");
    CHECK(cell != nullptr);
    if (cell) CHECK_EQ(cell->PositionInRoot().y, 380.0f);   // 400 dp grid, 20 dp cells, reversed
}

TEST(CApiStaggeredGridPlacesItemsInTheShortestLane) {
    Harness h;
    h.Run(capi_staggered_grid);
    auto at = [&](const char* tag) { const ui::LayoutNode* n = h.Find(h.owner.Root(), tag); return n ? std::optional{ n->PositionInRoot() } : std::nullopt; };
    const auto a = at("stag 0"), b = at("stag 1"), c = at("stag 2"), d = at("stag 3");
    CHECK(a && b && c && d);
    if (!(a && b && c && d)) return;
    CHECK_EQ(a->x, 0.0f);
    CHECK_EQ(a->y, 0.0f);
    CHECK_EQ(b->x, 100.0f);   // 200 dp wide: two 100 dp lanes
    CHECK_EQ(b->y, 0.0f);
    CHECK_EQ(c->x, 100.0f);   // the shorter lane, below item 1 and the 2 dp spacing
    CHECK_EQ(c->y, 12.0f);
    CHECK_EQ(d->x, 0.0f);     // full line, below both lanes (30 dp + 2 dp spacing)
    CHECK_EQ(d->y, 32.0f);
}

TEST(CApiHandlesAndOptions) {
    CHECK(capi_handles_ok());
}

TEST(CApiMaterialElevationsAcceptOneChangedFieldIncludingZero) {
    Harness h;
    h.Run([](void*) {
        // The same value comes back through the output pointer in C and by value in kiln++.
        kiln_m3_button_elevation button;
        kiln_m3_button_elevation_init(&button);
        kiln_m3_elevated_button_elevation(KILN_HERE, &button);
        const auto defaults = kpp::m3::elevated_button_elevation();
        button.disabled_elevation = 9;
        CHECK_EQ(kiln_m3_button_elevation_shadow(KILN_HERE, &button, false, nullptr), 9.0f);
        CHECK_EQ(kiln_m3_button_elevation_shadow(KILN_HERE, &button, true, nullptr), defaults.default_elevation);
        auto card = kpp::m3::elevated_card_elevation();
        CHECK(card.default_elevation > 0);
        card.default_elevation = 0;
        CHECK_EQ(kiln_m3_card_elevation_shadow(KILN_HERE, &card, true, nullptr), 0.0f);
    });
}

TEST(CApiTextFieldDecoratorsComposeTheInnerFieldAndOwnTheContainer) {
    int containerDrops = 0;
    Harness h;
    h.composition.SetContent([&] {
        kpp::column().content([&] {
            auto* state = kiln_remember_text_field_state(KILN_HERE, "");
            for (bool outlined : { false, true }) {
                auto factory = outlined ? kiln_m3_outlined_text_field_decorator : kiln_m3_text_field_decorator;
                kiln_fn container{
                    [](void*) { kiln_basic_text(KILN_HERE, "Container", nullptr, nullptr, nullptr); },
                    &containerDrops,
                    [](void* p) { ++*static_cast<int*>(p); },
                };
                auto decorator = factory(KILN_HERE, state, nullptr, nullptr, container);
                CHECK(decorator.call && decorator.drop);
                if (decorator.call) {
                    decorator.call(decorator.user, KILN_FN([](void* p) {
                        const bool isOutlined = p != nullptr;
                        kiln_basic_text(KILN_HERE, "Inner", kiln_mod_test_tag(nullptr, isOutlined ? "outlined" : "filled"), nullptr, nullptr);
                    }, outlined ? &containerDrops : nullptr));
                }
                if (decorator.drop) decorator.drop(decorator.user);
            }
        });
    });
    h.Pump();
    CHECK_EQ(h.Text("filled"), std::string("Inner"));
    CHECK_EQ(h.Text("outlined"), std::string("Inner"));
    h.composition.SetContent([] {});
    h.Pump();
    CHECK_EQ(containerDrops, 2);
}

TEST(CApiModalWideNavigationRailDefaultsAreTheExpandedWindowDefaults) {
    kiln_m3_modal_wide_rail_properties properties;
    kiln_m3_modal_wide_rail_properties_init(&properties);
    properties.secure_policy = KILN_SECURE_FLAG_POLICY_SECURE_ON;
    properties.should_dismiss_on_back_press = false;
    kiln_m3_wide_rail_modal_expanded_properties(KILN_HERE, &properties);
    CHECK_EQ(properties.secure_policy, KILN_SECURE_FLAG_POLICY_INHERIT);
    CHECK(properties.should_dismiss_on_back_press);
}

TEST(CApiSliderDragKeepsItsScopeAcrossStepsAndDropsAnInterruptedStep) {
    kiln_m3_slider_state* state = nullptr;
    int oldDone = 0, cancelledDrops = 0, newDone = 0;
    bool cancelledStepRan = false;
    struct Pending { bool* ran; int* drops; } pending{ &cancelledStepRan, &cancelledDrops };
    Harness h;
    h.composition.SetContent([&] { state = kiln_m3_remember_slider_state(KILN_HERE, 0, 0, nullptr); });
    h.Pump();
    CHECK(state != nullptr);
    if (!state) return;
    kiln_m3_slider_state_update_dimensions(state, 100, 44, 0, 0);
    kiln_m3_slider_state_drag(state, kpp::fn<kiln_fn_task>([&](kiln_task* t) {
        kiln_task_drag_by(t, 20);
        kiln_task_delay(t, 1000, {
            [](void* u, kiln_task*) { *static_cast<Pending*>(u)->ran = true; }, &pending,
            [](void* u) { ++*static_cast<Pending*>(u)->drops; },
        });
    }), kpp::fn<kiln_fn>([&] { ++oldDone; }));
    CHECK_EQ(kiln_m3_slider_state_value(state), 0.2f);
    CHECK(kiln_m3_slider_state_is_dragging(state));

    kpp::m3::SliderState(state).drag_priority([](kiln_task* t) {
        kpp::Task task(t);
        task.drag_by(30);
        task.next_frame([](kpp::Task next, int64_t) { next.drag_by(25); });
    }, KILN_MUTATE_PRIORITY_PREVENT_USER_INPUT, [&] { ++newDone; });
    CHECK_EQ(oldDone, 1);
    CHECK_EQ(cancelledDrops, 1);
    CHECK_EQ(kiln_m3_slider_state_value(state), 0.5f);
    CHECK(kiln_m3_slider_state_is_dragging(state));
    h.Frames(2);
    CHECK_EQ(kiln_m3_slider_state_value(state), 0.75f);
    CHECK_EQ(newDone, 1);
    CHECK(!kiln_m3_slider_state_is_dragging(state));
    CHECK(!cancelledStepRan);
}

TEST(CApiCarouselScrollStaysProtectedUntilItsFrameStepCompletes) {
    kiln_m3_carousel_state* state = nullptr;
    float consumed = 0;
    int done = 0, rejectedDone = 0;
    bool rejectedRan = false;
    Harness h;
    h.composition.SetContent([&] {
        state = kiln_m3_remember_carousel_state(KILN_HERE, 0, { [](void*) -> int32_t { return 5; }, nullptr, nullptr });
        kiln_m3_horizontal_uncontained_carousel(KILN_HERE, state, 100, nullptr, {
            [](void*, kiln_m3_carousel_item*, int32_t) { kiln_box(KILN_HERE, kiln_mod_size(nullptr, 100, 100), nullptr, {}); },
            nullptr, nullptr,
        }, nullptr);
    });
    h.Pump();
    CHECK(state != nullptr);
    if (!state) return;
    kpp::m3::CarouselState(state).scroll([&](kiln_task* t) {
        CHECK_EQ(kiln_task_scroll_by(t, 20), 20.0f);
        kpp::Task(t).next_frame([&](kpp::Task next, int64_t) { consumed += next.scroll_by(10); });
    }, KILN_MUTATE_PRIORITY_PREVENT_USER_INPUT, [&] { ++done; });
    CHECK(kiln_m3_carousel_state_is_scrolling(state));
    kiln_m3_carousel_state_scroll(state, kpp::fn<kiln_fn_task>([&](kiln_task*) { rejectedRan = true; }),
                                  KILN_MUTATE_PRIORITY_DEFAULT, kpp::fn<kiln_fn>([&] { ++rejectedDone; }));
    CHECK(!rejectedRan);
    CHECK_EQ(rejectedDone, 1);
    CHECK_EQ(done, 0);
    h.Frames(2);
    CHECK_EQ(consumed, 10.0f);
    CHECK_EQ(done, 1);
    CHECK(!kiln_m3_carousel_state_is_scrolling(state));
}

// A NULL animation spec is the default movement, whatever is animated.
TEST(CApiAnimationsWithoutASpecMoveByTheDefault) {
    kiln_float_animatable *number = nullptr, *flung = nullptr;
    kiln_offset_animatable* place = nullptr;
    kiln_color_animatable* tint = nullptr;
    kiln_anchored_drag_state* drag = nullptr;
    kiln_seekable_states* seek = nullptr;
    kiln_transformable_state* zooming = nullptr;
    kiln_scroll_state* scroll = nullptr;
    kiln_scroll_animator* scroller = nullptr;
    kiln_infinite_transition* endless = nullptr;
    float zoom = 1, lowest = 1, highest = 0;
    int ends = 0;
    Harness h;
    h.composition.SetContent([&] {
        number = kiln_remember_float_animatable(KILN_HERE, 0);
        flung = kiln_remember_float_animatable(KILN_HERE, 0);
        place = kiln_remember_offset_animatable(KILN_HERE, { 0, 0 });
        tint = kiln_remember_color_animatable(KILN_HERE, KILN_ARGB(0xFF000000));
        drag = kiln_remember_anchored_drag_state(KILN_HERE, 0, {});
        const kiln_drag_anchor anchors[] = { { 0, 0 }, { 1, 80 } };
        kiln_anchored_drag_state_set_anchors(drag, anchors, 2);
        seek = kiln_remember_seekable_states(KILN_HERE, 0);
        kiln_remember_seekable_transition(KILN_HERE, seek);
        zooming = kiln_remember_transformable_state(KILN_HERE, kpp::fn<kiln_fn_transform_gesture>([&](const kiln_transform_gesture* g) { zoom *= g->zoom; }));
        endless = kiln_remember_infinite_transition(KILN_HERE);
        const float v = kiln_infinite_transition_float(endless, 0, 1, nullptr);
        kiln_infinite_transition_tint(endless, KILN_ARGB(0xFF000000), KILN_ARGB(0xFFFFFFFF), nullptr);
        lowest = std::min(lowest, v);
        highest = std::max(highest, v);
        scroll = kiln_remember_scroll_state(KILN_HERE, 0);
        scroller = kiln_remember_scroll_animator(KILN_HERE);
        kiln_box(KILN_HERE, kiln_mod_vertical_scroll(kiln_mod_size(nullptr, 100, 100), scroll, true), nullptr,
                 { [](void*) { kiln_box(KILN_HERE, kiln_mod_size(nullptr, 100, 500), nullptr, {}); }, nullptr, nullptr });
    });
    h.Pump();
    const auto end = [&] { return kpp::fn<kiln_fn_animation_end>([&](kiln_animation_end) { ++ends; }); };
    const auto done = [&] { return kpp::fn<kiln_fn>([&] { ++ends; }); };
    kiln_float_animatable_animate_to(number, 10, nullptr, end());
    kiln_float_animatable_fling(flung, 10, 100, nullptr, end());
    kiln_offset_animatable_animate_to(place, { 10, 20 }, nullptr, end());
    kiln_color_animatable_animate_to(tint, KILN_ARGB(0xFFFFFFFF), nullptr, end());
    kiln_anchored_drag_state_animate_to(drag, 1, nullptr, done());
    kiln_seekable_states_animate_to(seek, 1, nullptr, done());
    kiln_transformable_state_animate_by(zooming, 2, { 0, 0 }, 0, nullptr, nullptr, nullptr, { NAN, NAN }, done());
    kiln_scroll_animator_scroll_by(scroller, kiln_scroll_state_scrollable(scroll), 50, nullptr, kpp::fn<kiln_fn_float>([&](float) { ++ends; }));
    h.Frames(120);
    CHECK_EQ(ends, 8);
    CHECK_EQ(kiln_float_animatable_value(number), 10.0f);
    CHECK_EQ(kiln_float_animatable_value(flung), 10.0f);
    CHECK_EQ(kiln_offset_animatable_value(place).y, 20.0f);
    CHECK_EQ(kiln_color_animatable_value(tint), KILN_ARGB(0xFFFFFFFF));
    CHECK_EQ(kiln_anchored_drag_state_current_value(drag), 1);
    CHECK_EQ(kiln_seekable_states_current_state(seek), std::int64_t(1));
    CHECK(std::abs(zoom - 2) < 0.01f);
    CHECK_EQ(kiln_scroll_state_value(scroll), 50);
    CHECK(lowest < 0.1f && highest > 0.9f);
}

TEST(CApiSheetDrawerAndCarouselMoveWithoutASpec) {
    kiln_m3_sheet_state* sheet = nullptr;
    kiln_m3_drawer_state* drawer = nullptr;
    kiln_m3_carousel_state* carousel = nullptr;
    int ends = 0;
    Harness h;
    h.composition.SetContent([&] {
        drawer = kiln_m3_remember_drawer_state(KILN_HERE, KILN_M3_DRAWER_VALUE_CLOSED, {});
        kiln_m3_modal_navigation_drawer_options drawerOptions;
        kiln_m3_modal_navigation_drawer_options_init(&drawerOptions);
        drawerOptions.drawer_state = drawer;
        kiln_m3_modal_navigation_drawer(KILN_HERE, { [](void*) { kiln_box(KILN_HERE, kiln_mod_size(nullptr, 100, 300), nullptr, {}); }, nullptr, nullptr },
                                        nullptr, &drawerOptions, kpp::fn<kiln_fn>([&] {
            sheet = kiln_m3_remember_standard_bottom_sheet_state(KILN_HERE, KILN_M3_SHEET_VALUE_PARTIALLY_EXPANDED, {}, false);
            kiln_m3_bottom_sheet_scaffold_options options;
            kiln_m3_bottom_sheet_scaffold_options_init(&options);
            options.scaffold_state = kiln_m3_remember_bottom_sheet_scaffold_state(KILN_HERE, sheet, nullptr);
            kiln_m3_bottom_sheet_scaffold(KILN_HERE, { [](void*) { kiln_box(KILN_HERE, kiln_mod_size(nullptr, 100, 200), nullptr, {}); }, nullptr, nullptr },
                                          nullptr, &options, kpp::fn<kiln_m3_fn_padding_values>([&](kiln_padding) {
                carousel = kiln_m3_remember_carousel_state(KILN_HERE, 0, { [](void*) -> int32_t { return 5; }, nullptr, nullptr });
                kiln_m3_horizontal_uncontained_carousel(KILN_HERE, carousel, 100, nullptr, {
                    [](void*, kiln_m3_carousel_item*, int32_t) { kiln_box(KILN_HERE, kiln_mod_size(nullptr, 100, 100), nullptr, {}); },
                    nullptr, nullptr,
                }, nullptr);
            }));
        }));
    });
    h.Pump();
    CHECK(sheet && drawer && carousel);
    if (!sheet || !drawer || !carousel) return;
    const auto done = [&] { return kpp::fn<kiln_fn>([&] { ++ends; }); };
    kiln_m3_sheet_state_animate_to(sheet, KILN_M3_SHEET_VALUE_EXPANDED, nullptr, done());
    kiln_m3_drawer_state_animate_to(drawer, KILN_M3_DRAWER_VALUE_OPEN, nullptr, done());
    kiln_m3_carousel_state_animate_scroll_to_item(carousel, 2, nullptr, done());
    h.Frames(120);
    CHECK_EQ(ends, 3);
    CHECK_EQ(int(kiln_m3_sheet_state_current_value(sheet)), int(KILN_M3_SHEET_VALUE_EXPANDED));
    CHECK(kiln_m3_drawer_state_is_open(drawer));
    CHECK_EQ(kiln_pager_state_current_page(kiln_m3_carousel_state_pager(carousel)), 2);
    kiln_m3_sheet_state_animate_to(sheet, KILN_M3_SHEET_VALUE_HIDDEN, nullptr, done());
    kiln_m3_drawer_state_animate_to(drawer, KILN_M3_DRAWER_VALUE_CLOSED, nullptr, done());
    h.Frames(120);
    CHECK_EQ(ends, 5);
    CHECK_EQ(int(kiln_m3_sheet_state_current_value(sheet)), int(KILN_M3_SHEET_VALUE_HIDDEN));
    CHECK(!kiln_m3_drawer_state_is_open(drawer));
}

TEST(CApiScopedTaskDropsCallbacksForAMissingHandle) {
    int drops = 0;
    kiln_m3_slider_state_drag(nullptr, { [](void*, kiln_task*) { CHECK(false); }, &drops, [](void* p) { ++*static_cast<int*>(p); } },
                              { [](void*) { CHECK(false); }, &drops, [](void* p) { ++*static_cast<int*>(p); } });
    CHECK_EQ(drops, 2);
}

TEST(CApiToggleFabIconProgressLivesUntilTheModifierDetaches) {
    struct Progress {
        rt::State<float> value{ 0 };
        int drops = 0;
    } progress;
    Harness h;
    h.composition.SetContent([&] {
        kiln_box(KILN_HERE, nullptr, nullptr, { [](void* user) {
            auto* modifier = kiln_m3_toggle_fab_animate_icon_by(
                KILN_HERE, kiln_mod_test_tag(nullptr, "icon"),
                { [](void* p) { return static_cast<Progress*>(p)->value.Get(); }, user,
                  [](void* p) { ++static_cast<Progress*>(p)->drops; } }, {}, {});
            kiln_box(KILN_HERE, modifier, nullptr, {});
        }, &progress, nullptr });
    });
    h.Pump();
    const auto* icon = h.Find(h.owner.Root(), "icon");
    CHECK(icon && icon->Size().width == 24);
    CHECK_EQ(progress.drops, 0);
    progress.value.Set(1);
    h.Pump();
    CHECK(icon && icon->Size().width == 20);
    h.composition.SetContent([] {});
    h.Pump();
    CHECK_EQ(progress.drops, 1);
}

TEST(CApiMaterial3ThemeButtonAndCheckbox) {
    Harness h;
    h.Run(capi_m3);
    // The theme took the dark scheme given to it.
    CHECK(capi_m3_expected != KILN_COLOR_UNSPECIFIED);
    CHECK_EQ(capi_m3_primary, capi_m3_expected);
    CHECK_EQ(h.SubtreeText("button"), std::string("Clicked 0"));
    CHECK(h.Click("button"));
    h.Pump();
    CHECK_EQ(h.SubtreeText("button"), std::string("Clicked 1"));
    CHECK(h.Toggle("checkbox") == std::optional<int>(0));
    CHECK(h.Click("checkbox"));
    h.Pump();
    CHECK(h.Toggle("checkbox") == std::optional<int>(1));
}

TEST(CApiMaterial3SnackbarResultAndProvidedLocal) {
    Harness h;
    h.Run(capi_m3_snackbar);
    CHECK_EQ(capi_provided_color, KILN_ARGB(0xFF123456));
    CHECK(!capi_m3_snackbar_showing());   // NULL, not a handle to nothing
    capi_m3_show_snackbar();
    CHECK(capi_m3_snackbar_showing());
    h.Frames(30);
    CHECK_EQ(h.SubtreeText("host"), std::string("SavedUndo"));
    CHECK_EQ(capi_snack_result, -1);
    capi_m3_dismiss_snackbar();
    h.Frames(30);
    CHECK_EQ(capi_snack_result, int(KILN_M3_SNACKBAR_RESULT_ACTION_PERFORMED));
}

TEST(KilnppLambdasStateEffectsAndMaterial3) {
    kpp_effect_runs = kpp_disposals = 0;
    Harness h;
    h.composition.SetContent([] { kpp_content(); });
    h.Pump();
    CHECK_EQ(h.SubtreeText("kpp-button"), std::string("Taps 0"));
    CHECK(h.Has("row 0") && h.Has("row 4") && !h.Has("row 49"));
    CHECK(h.Has("tile 1") && h.Has("tile 2") && !h.Has("tile 3"));   // 40 dp: 0|1, then full-line 2; 3|4 below
    CHECK_EQ(kpp_field_text, std::string("hello"));
    CHECK(h.Click("kpp-button"));
    h.Pump();
    CHECK_EQ(h.SubtreeText("kpp-button"), std::string("Taps 1"));
    CHECK_EQ(kpp_effect_runs, 1);
    CHECK(h.Click("kpp-button"));
    h.Pump();
    CHECK_EQ(kpp_disposals, 1);
}

TEST(CApiGlassControlsAndBackHandling) {
    Harness h;
    capi_glass_backs = capi_glass_icons = 0;
    capi_glass_tab = -1;
    h.Run(capi_glass);
    CHECK_EQ(capi_glass_edge, 21.0f);   // the theme's number reaches the glass inside it
    CHECK(!capi_glass_dark);
    CHECK_EQ(capi_glass_icons, 2);
    CHECK_EQ(h.SubtreeText("glass-button"), std::string("Pressed 0"));
    CHECK(!ui::BackDispatcher::Main().HasEnabledCallbacks());
    CHECK(h.Click("glass-button"));
    h.Pump();
    CHECK_EQ(h.SubtreeText("glass-button"), std::string("Pressed 1"));
    ui::BackDispatcher::Main().Completed();
    h.Pump();
    CHECK_EQ(capi_glass_backs, 1);
    CHECK_EQ(h.SubtreeText("glass-tabs"), std::string("FirstSecond"));
}

TEST(KilnppGlassTabs) {
    Harness h;
    h.composition.SetContent([] { kpp_glass_content(); });
    h.Pump();
    CHECK_EQ(h.SubtreeText("kpp-tabs"), std::string("OneTwoThree"));
    CHECK_EQ(h.SubtreeText("kpp-glass-button"), std::string("Save 1"));
    CHECK_EQ(h.SubtreeText("kpp-piece"), std::string("On it"));
}

TEST(KilnppElementsShowWithTheirSettings) {
    Harness h;
    h.composition.SetContent([] { kpp_settings_content(); });
    h.Pump();
    const auto find = [&](const char* tag) { return h.Find(h.owner.Root(), tag); };
    const ui::LayoutNode* stack = find("kpp-stack");
    CHECK(stack && stack->Size().width == 50 && stack->Size().height == 30);   // the padding came first, so it is around the size
    CHECK_EQ(h.SubtreeText("kpp-number"), std::string("42"));
    CHECK_EQ(h.SubtreeText("kpp-half"), std::string("0.5"));
    CHECK_EQ(h.SubtreeText("kpp-styled"), std::string("a text long enough to be on the heap"));
    CHECK_EQ(h.SubtreeText("kpp-pager"), std::string("page 1"));
    CHECK(find("kpp-fab") != nullptr);
    CHECK(find("kpp-first") && find("kpp-second"));
    CHECK(find("kpp-loop0") && find("kpp-loop2"));
}

TEST(CApiBaseLayerLaysOutAndTakesGestures) {
    capi_base_log[0] = 0;
    capi_base_popup = false;
    capi_base_page = 1;
    Harness h;
    h.Run(capi_base);
    const auto at = [&](const char* tag) { const auto* n = h.Find(h.owner.Root(), tag); CHECK(n != nullptr); return n ? n->PositionInRoot() : ui::Offset{ -1, -1 }; };
    CHECK_EQ(at("flow-b").x, 40.0f);
    CHECK_EQ(at("flow-c").y - at("flow-a").y, 10.0f);   // the third did not fit in 100
    CHECK_EQ(at("grid-b").x, 35.0f);
    h.Tap("target");
    CHECK_EQ(std::string(capi_base_log), std::string("tap 20,20;"));
    h.Tap("target", 40);
    CHECK_EQ(std::string(capi_base_log), std::string("tap 20,20;long press;"));

    ui::DragAndDropEvent e;
    e.mimeTypes = { "image/png" };
    CHECK(!h.owner.DragAndDrop().OnDrag(e));   // not a text
    e.mimeTypes = { "text/plain" };
    e.positionInRoot = { at("target").x + 5, at("target").y + 5 };
    CHECK(h.owner.DragAndDrop().OnDrag(e));
    e.action = ui::DragAndDropEvent::Action::Location;
    h.owner.DragAndDrop().OnDrag(e);
    e.action = ui::DragAndDropEvent::Action::Drop;
    e.clip = ui::ClipEntry::WithText("dropped");
    CHECK(h.owner.DragAndDrop().OnDrag(e));
    CHECK_EQ(std::string(capi_base_log), std::string("tap 20,20;long press;dropped;"));

    CHECK(h.Has("page 1"));
    capi_base_page = 2;
    capi_base_popup = true;
    h.Run(capi_base);
    CHECK(h.Has("page 1") && h.Has("page 2"));   // both while it fades
    h.Frames(40);
    CHECK(!h.Has("page 1") && h.Has("page 2"));
    CHECK_EQ(int(h.owner.Popups().size()), 1);

    CHECK_EQ(kiln_anchored_drag_state_current_value(capi_base_sheet), 0);
    const auto sheet = at("sheet");
    h.Drag(sheet.x + 5, sheet.y + 5, sheet.y + 55, 10);
    h.Frames(60);
    CHECK_EQ(kiln_anchored_drag_state_current_value(capi_base_sheet), 1);
    CHECK_EQ(kiln_anchored_drag_state_offset(capi_base_sheet), 50.0f);
}

TEST(KilnppBaseLayer) {
    kpp_base_log.clear();
    kpp_base_page = 1;
    Harness h;
    h.composition.SetContent([] { kpp_base_content(); });
    h.Pump();
    const auto at = [&](const char* tag) { const auto* n = h.Find(h.owner.Root(), tag); CHECK(n != nullptr); return n ? n->PositionInRoot() : ui::Offset{ -1, -1 }; };
    CHECK_EQ(at("kflow1").x, 45.0f);
    CHECK_EQ(at("kflow2").y, 12.0f);
    CHECK_EQ(at("kflex-fixed").x, 70.0f);   // the other took what was left of 100, less the gap
    CHECK(h.owner.Popups().size() == 1 && h.Has("kvisible") && h.Has("kpage 1"));
    ui::SemanticsConfiguration c;
    CHECK(h.Find(h.owner.Root(), "kgesture", &c) && c.heading && c.stateDescription == "resting");
    h.Tap("kgesture");
    h.Frames(30);   // a second tap could still follow
    CHECK_EQ(kpp_base_log, std::string("tap 20;"));
    h.Tap("kgesture");
    h.Frames(4);
    h.Tap("kgesture");
    h.Frames(30);
    CHECK_EQ(kpp_base_log, std::string("tap 20;double;"));
}

TEST(CApiMaterial3TopAppBarFollowsTheListThroughNestedScroll) {
    Harness h;
    h.Run(capi_m3_app_bar);
    CHECK_EQ(capi_bar_height_offset(), 0.0f);
    // Drag the list up: the enterAlways bar moves up with it.
    h.Drag(100, 300, 200, 10);
    CHECK(capi_bar_height_offset() < -10.0f);
}

TEST(CApiAnnotatedTextFromABuilder) {
    Harness h;
    h.Run(capi_annotated);
    CHECK_EQ(h.Text("rich"), std::string("Read the terms."));
}

TEST(CApiVolitionRegistrationAnswersWhereDestinationsAndGo) {
    namespace v = ui::volition;
    kiln_volition_registration* r = capi_volition_register();
    CHECK(r != nullptr);
    const std::string where = v::Call({}, { "KilnActivity" }, "where", {});
    CHECK(where.find("\"screen\":\"item\",\"page\":4,\"editing\":false,\"stack\":[\"home\",\"item\"]") != std::string::npos);
    CHECK(v::Call({}, {}, "destinations", {}).find("item:<id>  opens an item") != std::string::npos);
    CHECK_EQ(v::Call({}, {}, "go", "item:42"), std::string("ok: opened item 42"));
    CHECK_EQ(v::Call({}, {}, "check", "page>3"), std::string("ok: page is 4"));
    kiln_volition_unregister(r);
    CHECK_EQ(capi_volition_dropped, 1);
    CHECK(v::Call({}, { "KilnActivity" }, "where", {}).find("screen") == std::string::npos);
}

kpp::VolitionRegistration kpp_volition_register();

TEST(KilnppVolitionRegistration) {
    namespace v = ui::volition;
    {
        auto r = kpp_volition_register();
        CHECK(v::Call({}, {}, "where", {}).find("\"screen\":\"kpp\",\"stack\":[\"a\",\"b\"]") != std::string::npos);
        CHECK_EQ(v::Call({}, {}, "go", "detail:7"), std::string("ok: detail 7"));
    }
    CHECK(v::Call({}, {}, "where", {}).find("kpp") == std::string::npos);   // unregistered with the handle
}

TEST(CApiAlignmentLinesPadFromABaselineAndAreTheComponentsOwn) {
    CHECK(reinterpret_cast<const void*>(kiln_first_baseline()) == &ui::FirstBaseline);
    CHECK(reinterpret_cast<const void*>(kiln_m3_min_interactive_top_alignment_line()) == &material3::MinimumInteractiveTopAlignmentLine);
    CHECK(reinterpret_cast<const void*>(kiln_m3_min_interactive_left_alignment_line()) == &material3::MinimumInteractiveLeftAlignmentLine);
    Harness h;
    h.Run([](void*) {
        kpp::column().content([] {
            kiln_basic_text(KILN_HERE, "Ag", kiln_mod_test_tag(NULL, "plain"), NULL, NULL);
            kiln_basic_text(KILN_HERE, "Ag", kiln_mod_padding_from(kiln_mod_test_tag(NULL, "padded"), kiln_first_baseline(), 30, KILN_DP_UNSPECIFIED),
                            NULL, NULL);
        });
    });
    const ui::LayoutNode* plain = h.Find(h.owner.Root(), "plain");
    const ui::LayoutNode* padded = h.Find(h.owner.Root(), "padded");
    CHECK(plain && padded);
    if (!plain || !padded) return;
    // FakeText puts a line's baseline at 0.8 of its height: 30 above it, the rest below.
    const float lineH = float(plain->Size().height);
    CHECK(std::abs(float(padded->Size().height) - (30 + lineH * 0.2f)) <= 1);
}

TEST(CApiScrollIndicatorStateFollowsAScrollAndFeedsTheScrollbar) {
    static const kiln_scroll_indicator_state* indicator;
    indicator = nullptr;
    Harness h;
    h.Run([](void*) {
        kiln_scroll_state* scroll = kiln_remember_scroll_state(KILN_HERE, 0);
        indicator = kiln_scrollable_state_scroll_indicator(kiln_scroll_state_scrollable(scroll));
        const kiln_modifier* m = kiln_mod_vertical_scroll(NULL, scroll, true);   // the harness root: 200 x 400
        m = kiln_m3_non_interactive_scrollbar(KILN_HERE, m, indicator, KILN_ORIENTATION_VERTICAL, NULL);
        kpp::column().modifier(kpp::Modifier(const_cast<kiln_modifier*>(m))).content([] { kiln_box(KILN_HERE, kiln_mod_size(NULL, 100, 1000), NULL, KILN_FN(NULL, NULL)); });
    });
    CHECK(indicator != nullptr);
    CHECK(kiln_scroll_indicator_state_viewport_size(indicator) == 400);
    CHECK(kiln_scroll_indicator_state_content_size(indicator) == 1000);
    CHECK(kiln_scroll_indicator_state_scroll_offset(indicator) == 0);
    CHECK(kiln_scroll_indicator_state_content_size(nullptr) == INT32_MAX);
}

TEST(CApiCarouselFlingBehavioursComeFromTheDefaults) {
    static int made;
    made = 0;
    Harness h;
    h.Run([](void*) {
        if (kiln_m3_carousel_free_fling(KILN_HERE)) ++made;
        kiln_m3_carousel_state* state = kiln_m3_remember_carousel_state(KILN_HERE, 0, kiln_m3_fn_to_int{ [](void*) -> int32_t { return 5; }, nullptr, nullptr });
        if (kiln_m3_carousel_single_advance_fling(KILN_HERE, state)) ++made;
        const auto spec = kpp::tween(64);
        if (kiln_m3_carousel_single_advance_fling_by_spec(KILN_HERE, state, spec)) ++made;
        kiln_decay_spec* decay = kiln_m3_top_app_bar_fling_animation_spec(KILN_HERE);
        if (kiln_m3_carousel_multi_browse_fling_by_spec(KILN_HERE, state, decay, spec)) ++made;
        if (kiln_m3_carousel_targeted_free_fling(KILN_HERE)) ++made;
    });
    CHECK(made == 5);
    const auto padding = kiln_m3_carousel_content_padding();
    CHECK(padding.start == 0 && padding.top == 0 && padding.end == 0 && padding.bottom == 0);
}

TEST(CApiCarouselDispatchRawDeltaUpdatesThePagerWithoutStartingAScroll) {
    kiln_m3_carousel_state* state = nullptr;
    Harness h;
    h.composition.SetContent([&] {
        state = kiln_m3_remember_carousel_state(KILN_HERE, 0, { [](void*) -> int32_t { return 5; }, nullptr, nullptr });
        kiln_m3_horizontal_uncontained_carousel(KILN_HERE, state, 100, nullptr, {
            [](void*, kiln_m3_carousel_item*, int32_t) { kiln_box(KILN_HERE, kiln_mod_size(nullptr, 100, 100), nullptr, {}); },
            nullptr, nullptr,
        }, nullptr);
    });
    h.Pump();
    if (!state) { CHECK(state != nullptr); return; }
    CHECK_EQ(kiln_m3_carousel_state_dispatch_raw_delta(state, 20), 20.0f);
    CHECK(!kiln_m3_carousel_state_is_scrolling(state));
    h.Pump();
    CHECK(kiln_pager_state_current_page_offset_fraction(kiln_m3_carousel_state_pager(state)) > 0);
}

TEST(CApiLazyVerticalGridPlacesItemsInColumnsWithFullLineSpans) {
    static kiln_lazy_grid_state* state;
    state = nullptr;
    Harness h;
    h.Run([](void*) {
        state = kiln_remember_lazy_grid_state(KILN_HERE, 0, 0);
        kpp::lazy_grid(kpp::Cells::fixed(4), [](kpp::LazyGrid s) {
            s.item(kpp::Key(int64_t(-1)), [](int32_t, int32_t, int32_t maxLineSpan) { return maxLineSpan; },
                   [] { kiln_box(KILN_HERE, kiln_mod_test_tag(kiln_mod_height(NULL, 20), "header"), NULL, KILN_FN(NULL, NULL)); });
            s.items(100, [](int32_t i) {
                kiln_box(KILN_HERE, kiln_mod_test_tag(kiln_mod_height(NULL, 50), ("cell" + std::to_string(i)).c_str()), NULL, KILN_FN(NULL, NULL));
            });
        }).state(state);
    });
    const ui::LayoutNode* header = h.Find(h.owner.Root(), "header");
    const ui::LayoutNode* c0 = h.Find(h.owner.Root(), "cell0");
    const ui::LayoutNode* c4 = h.Find(h.owner.Root(), "cell4");
    CHECK(header && c0 && c4);
    if (!header || !c0 || !c4) return;
    CHECK(header->Size().width == 200);   // the whole line
    CHECK(c0->Size().width == 50);        // a quarter of it
    CHECK(c4->PositionInRoot().y == 70);  // second row of cells, under the 20 tall header
    CHECK(!h.Has("cell60"));              // lazily composed
    CHECK(kiln_lazy_grid_state_can_scroll_forward(state));
    kiln_lazy_grid_state_scroll_to_item(state, 41, 0, kiln_fn{});
    h.Pump();
    CHECK(kiln_lazy_grid_state_first_visible_index(state) == 41);
    CHECK(h.Has("cell40"));
}

TEST(CApiTransitionStateAnimatesVisibilityAndIsTheTooltipsOwn) {
    static kiln_transition_state* state;
    static kiln_transition_state* tooltipTransition;
    static bool tooltipVisible;
    state = tooltipTransition = nullptr;
    Harness h;
    h.Run([](void*) {
        state = kiln_remember_transition_state(KILN_HERE, false);
        kiln_animated_visibility_by_state(KILN_HERE, state, NULL, NULL, NULL,
                                       KILN_FN([](void*) { kiln_box(KILN_HERE, kiln_mod_test_tag(kiln_mod_size(NULL, 10, 10), "shown"), NULL, KILN_FN(NULL, NULL)); }, NULL));
        kiln_m3_tooltip_state* tip = kiln_m3_remember_tooltip_state(KILN_HERE, true, false, NULL);
        tooltipTransition = kiln_m3_tooltip_state_transition(tip);
        tooltipVisible = kiln_m3_tooltip_state_is_visible(tip);
    });
    CHECK(state && !kiln_transition_state_value(state) && kiln_transition_state_is_idle(state));
    CHECK(!h.Has("shown"));
    kiln_transition_state_set_target(state, true);
    h.Pump();
    CHECK(kiln_transition_state_target(state));
    CHECK(h.Has("shown"));
    CHECK(!kiln_transition_state_is_idle(state));
    h.Frames(60);
    CHECK(kiln_transition_state_value(state) && kiln_transition_state_is_idle(state));
    // A tooltip state's transition is its visibility (TooltipState.transition).
    CHECK(tooltipTransition != nullptr);
    CHECK(kiln_transition_state_target(tooltipTransition) == tooltipVisible);
}

TEST(CApiFocusRequesterFocusesItsFocusable) {
    static kiln_focus_requester* second;
    static bool firstFocused, secondFocused;
    second = nullptr;
    firstFocused = secondFocused = false;
    Harness h;
    h.Run([](void*) {
        second = kiln_remember_focus_requester(KILN_HERE);
        kpp::column().content([] {
            kiln_box(KILN_HERE, kpp::Modifier().size(10, 10).on_focus_changed([](bool f) { firstFocused = f; }).focusable(), NULL, KILN_FN(NULL, NULL));
            kiln_box(KILN_HERE, kpp::Modifier().size(10, 10).on_focus_changed([](bool f) { secondFocused = f; }).focus_requester(second).focusable(),
                     NULL, KILN_FN(NULL, NULL));
        });
    });
    CHECK(second != nullptr);
    CHECK(!secondFocused);
    CHECK(kiln_focus_requester_request(second));
    h.Pump();
    CHECK(secondFocused && !firstFocused);
}

TEST(CApiLayoutCoordinatesReportWhereAnElementSits) {
    static kiln_offset inRoot, inParent;
    static kiln_int_size size, changed;
    static bool attached;
    inRoot = inParent = {};
    size = changed = {};
    attached = false;
    Harness h;
    h.Run([](void*) {
        kpp::column().content([] {
            kiln_box(KILN_HERE, kiln_mod_size(NULL, 10, 30), NULL, KILN_FN(NULL, NULL));
            kiln_box(KILN_HERE,
                     kpp::Modifier().padding(5).size(40, 20)
                         .on_globally_positioned([](const kiln_layout_coordinates* c) {
                             attached = kiln_layout_coordinates_is_attached(c);
                             size = kiln_layout_coordinates_size(c);
                             inRoot = kiln_layout_coordinates_position_in_root(c);
                             inParent = kiln_layout_coordinates_position_in_parent(c);
                         })
                         .on_size_changed([](kiln_int_size s) { changed = s; }),
                     NULL, KILN_FN(NULL, NULL));
        });
    });
    CHECK(attached);
    CHECK(size.width == 40 && size.height == 20);
    CHECK(changed.width == 40 && changed.height == 20);
    CHECK(inRoot.x == 5 && inRoot.y == 35);   // under the 30 tall box, inside the padding
    CHECK(inParent.y == 35);
}

TEST(CApiFontFamilyOfFontsReachesTheText) {
    Harness h;
    h.Run([](void*) {
        kiln_font font;
        kiln_font_init(&font);
        font.source = KILN_FONT_SOURCE_FILE;
        font.path = "/data/fonts/Brand.ttf";
        kiln_font_family family;
        kiln_font_family_init(&family);
        family.kind = KILN_FONT_FAMILY_KIND_FONTS;
        family.fonts = &font;
        family.fonts_count = 1;
        kiln_m3_text_options o;
        kiln_m3_text_options_init(&o);
        o.font_family = &family;
        kiln_m3_text(KILN_HERE, "Brand", NULL, &o);
    });
    CHECK(h.text.lastFont.kind == TextFontRequest::Kind::File);
    CHECK(h.text.lastFont.name == "/data/fonts/Brand.ttf");
}

TEST(CApiDrawScopeDrawsCanvasesAndWrapsContent) {
    static kiln_size canvasSize;
    static int innerDraws, outerDraws;
    static bool drawInner;
    canvasSize = {};
    innerDraws = outerDraws = 0;
    drawInner = true;
    Harness h;
    h.Run([](void*) {
        kpp::column().content([] {
            kiln_canvas(KILN_HERE, kiln_mod_size(NULL, 30, 20), kiln_fn_draw{ [](void*, kiln_draw* d) { canvasSize = kiln_draw_size(d); }, nullptr, nullptr });
            // drawWithContent first: the drawBehind after it is part of its content.
            kiln_modifier* m = kiln_mod_draw_with_content(kiln_mod_size(NULL, 10, 10),
                kiln_fn_draw{ [](void*, kiln_draw* d) {
                    ++outerDraws;
                    kiln_draw_save(d);
                    kiln_draw_translate(d, 2, 2);
                    if (drawInner) kiln_draw_content(d);
                    kiln_draw_restore(d);
                    kiln_draw_style stroke = KILN_STROKE(1);
                    kiln_draw_circle(d, KILN_ARGB(0xffff0000), kiln_offset{ 5, 5 }, -1, &stroke);
                    kiln_path* p = kiln_path_new();
                    kiln_path_move_to(p, 0, 0);
                    kiln_path_line_to(p, 10, 10);
                    kiln_draw_path(d, p, KILN_ARGB(0xff0000ff), &stroke);
                    kiln_path_free(p);
                }, nullptr, nullptr });
            m = kiln_mod_draw_behind(m, kiln_fn_draw{ [](void*, kiln_draw* d) {
                    ++innerDraws;
                    kiln_draw_rect(d, KILN_ARGB(0xff00ff00), kiln_offset{ 0, 0 }, kiln_draw_size(d), NULL);
                }, nullptr, nullptr });
            kiln_box(KILN_HERE, m, NULL, KILN_FN(NULL, NULL));
        });
    });
    h.owner.Draw(ui::DrawTarget{});
    CHECK(canvasSize.width == 30 && canvasSize.height == 20);
    CHECK(outerDraws == 1 && innerDraws == 1);
    drawInner = false;
    ui::Owner::SetDrawRetention(false);
    h.owner.Draw(ui::DrawTarget{});
    ui::Owner::SetDrawRetention(true);
    CHECK(outerDraws == 2 && innerDraws == 1);   // the content is drawn only when asked for
}

TEST(CApiTextLayoutResultDescribesTheLinesAndCanBeKept) {
    static kiln_text_layout_result* kept;
    static int layouts, m3Layouts;
    kept = nullptr;
    layouts = m3Layouts = 0;
    {
        Harness h;
        h.Run([](void*) {
            kpp::column().content([] {
                kiln_basic_text_options o;
                kiln_basic_text_options_init(&o);
                o.on_text_layout = kiln_fn_text_layout{ [](void*, const kiln_text_layout_result* l) {
                    ++layouts;
                    kiln_text_layout_result_free(kept);
                    kept = kiln_text_layout_result_keep(l);
                }, nullptr, nullptr };
                kiln_basic_text(KILN_HERE, "ab\ncd", NULL, NULL, &o);
                kiln_m3_text_options mo;
                kiln_m3_text_options_init(&mo);
                mo.on_text_layout = kiln_fn_text_layout{ [](void*, const kiln_text_layout_result*) { ++m3Layouts; }, nullptr, nullptr };
                kiln_m3_text(KILN_HERE, "M3", NULL, &mo);
            });
        });
        h.composition.SetContent([] {});
        h.Pump();
    // Kept past the callback and the composition (the text backend stays: the harness's here).
    CHECK(layouts >= 1 && m3Layouts >= 1);
    CHECK(kept != nullptr);
    CHECK(kiln_text_layout_result_line_count(kept) == 2);
    CHECK(kiln_text_layout_result_line_start(kept, 1) == 3);
    CHECK(kiln_text_layout_result_line_for_offset(kept, 4) == 1);
    CHECK(kiln_text_layout_result_line_top(kept, 1) > kiln_text_layout_result_line_top(kept, 0));
    CHECK(kiln_text_layout_result_line_top(kept, 7) == 0);   // out of range
    const kiln_rect box = kiln_text_layout_result_bounding_box(kept, 1);
    CHECK(box.right > box.left);
    CHECK(!kiln_text_layout_result_has_visual_overflow(kept));
    kiln_text_layout_result_free(kept);
    }
}

TEST(CApiInlineContentComposesInItsPlaceholder) {
    static std::string alternate;
    alternate.clear();
    Harness h;
    h.Run([](void*) {
        kiln_text_builder* b = kiln_text_builder_new();
        kiln_text_builder_append(b, "Go ");
        kiln_text_builder_append_inline_content(b, "icon", "[icon]");
        kiln_annotated_string* t = kiln_text_builder_build(b);
        kiln_text_builder_free(b);
        static kiln_inline_content icon;
        icon = {};
        icon.id = "icon";
        icon.width = kiln_text_unit{ 20, KILN_TEXT_UNIT_SP };
        icon.height = kiln_text_unit{ 10, KILN_TEXT_UNIT_SP };
        icon.vertical_align = KILN_PLACEHOLDER_CENTER;
        icon.content = kiln_fn_text{ [](void*, const char* alt) {
            alternate = alt;
            kiln_box(KILN_HERE, kiln_mod_test_tag(kiln_mod_fill_max_size(NULL, 1), "icon"), NULL, KILN_FN(NULL, NULL));
        }, nullptr, nullptr };
        kiln_basic_text_options o;
        kiln_basic_text_options_init(&o);
        o.inline_content = &icon;
        o.inline_content_count = 1;
        kpp::column().content([t, o] {
            kiln_basic_annotated_text(KILN_HERE, t, NULL, NULL, &o);
        });
    });
    CHECK(alternate == "[icon]");
    const ui::LayoutNode* icon = h.Find(h.owner.Root(), "icon");
    CHECK(icon != nullptr);
    if (icon) CHECK(icon->Size().width == 20 && icon->Size().height == 10);
}

TEST(CApiCustomLayoutMeasuresAndPlacesItsChildren) {
    static std::string ids;
    ids.clear();
    Harness h;
    h.Run([](void*) {
        kpp::column().content([] {
            // A diagonal layout: each child at the previous one's bottom-right corner.
            kiln_layout(KILN_HERE, kiln_mod_test_tag(NULL, "diagonal"),
                kiln_fn_measure{ [](void*, kiln_measure* s, kiln_measurable* const* ms, size_t n, kiln_int_constraints c) -> kiln_measure_result* {
                    static kiln_placeable* placed[8];
                    int w = 0, hgt = 0;
                    const kiln_int_constraints loose{ 0, c.max_width, 0, c.max_height };
                    for (size_t i = 0; i < n; ++i) {
                        ids += kiln_measurable_layout_id(ms[i]) ? kiln_measurable_layout_id(ms[i]) : "?";
                        placed[i] = kiln_measurable_measure(ms[i], loose);
                        w += kiln_placeable_width(placed[i]);
                        hgt += kiln_placeable_height(placed[i]);
                    }
                    static size_t count;
                    count = n;
                    return kiln_measure_layout(s, w, hgt, kiln_fn_place{ [](void*, kiln_placement* ps) {
                        int x = 0, y = 0;
                        for (size_t i = 0; i < count; ++i) {
                            kiln_place(ps, placed[i], x, y);
                            x += kiln_placeable_width(placed[i]);
                            y += kiln_placeable_height(placed[i]);
                        }
                    }, nullptr, nullptr });
                }, nullptr, nullptr },
                KILN_FN([](void*) {
                    kiln_box(KILN_HERE, kiln_mod_test_tag(kiln_mod_layout_id(kiln_mod_size(NULL, 10, 20), "a"), "a"), NULL, KILN_FN(NULL, NULL));
                    kiln_box(KILN_HERE, kiln_mod_test_tag(kiln_mod_layout_id(kiln_mod_size(NULL, 30, 5), "b"), "b"), NULL, KILN_FN(NULL, NULL));
                }, NULL));
        });
    });
    CHECK(ids == "ab");
    const ui::LayoutNode* d = h.Find(h.owner.Root(), "diagonal");
    const ui::LayoutNode* b = h.Find(h.owner.Root(), "b");
    CHECK(d && b);
    if (!d || !b) return;
    CHECK(d->Size().width == 40 && d->Size().height == 25);
    CHECK(b->PositionInRoot().x == 10 && b->PositionInRoot().y == 20);
}

TEST(CApiLayoutModifierWrapsWhatItModifies) {
    Harness h;
    h.Run([](void*) {
        kpp::column().content([] {
            // Modifier.layout: 8 px of space on each side, the content placed inside it.
            kiln_modifier* m = kiln_mod_layout(kiln_mod_test_tag(NULL, "padded"),
                kiln_fn_layout_modifier{ [](void*, kiln_measure* s, kiln_measurable* meas, kiln_int_constraints c) -> kiln_measure_result* {
                    kiln_int_constraints inner = c;
                    if (inner.max_width != INT32_MAX) inner.max_width -= 16;
                    if (inner.max_height != INT32_MAX) inner.max_height -= 16;
                    inner.min_width = inner.min_height = 0;
                    static kiln_placeable* p;
                    p = kiln_measurable_measure(meas, inner);
                    return kiln_measure_layout(s, kiln_placeable_width(p) + 16, kiln_placeable_height(p) + 16,
                        kiln_fn_place{ [](void*, kiln_placement* ps) { kiln_place(ps, p, 8, 8); }, nullptr, nullptr });
                }, nullptr, nullptr });
            kiln_box(KILN_HERE, kiln_mod_size(m, 20, 10), NULL, KILN_FN(NULL, NULL));
        });
    });
    const ui::LayoutNode* n = h.Find(h.owner.Root(), "padded");
    CHECK(n != nullptr);
    if (n) CHECK(n->Size().width == 36 && n->Size().height == 26);
}

TEST(CApiIntentsLaunchAndNew) {
    ui::Intent share;
    share.action = "android.intent.action.SEND";
    share.type = "image/png";
    share.extras.Put("android.intent.extra.STREAM", ui::BundleUri{ "content://media/1" });
    share.extras.Put("android.intent.extra.TEXT", std::string("hello"));
    share.clipUris = { "content://media/1" };
    ui::SetActivityIntent(share);
    static std::string action, type, stream, text, clip, gotData;
    action = type = stream = text = clip = gotData = "";
    {
        Harness h;
        h.Run([](void*) {
            const kiln_intent* i = kiln_activity_intent();
            if (i) {
                action = kiln_intent_action(i);
                type = kiln_intent_mime_type(i);
                stream = kiln_intent_extra_text(i, "android.intent.extra.STREAM");
                text = kiln_intent_extra_text(i, "android.intent.extra.TEXT");
                clip = kiln_intent_clip_uri_count(i) == 1 ? kiln_intent_clip_uri_at(i, 0) : "";
            }
            kiln_on_new_intent(KILN_HERE, kiln_fn_intent{ [](void*, const kiln_intent* n) { gotData = kiln_intent_data(n) ? kiln_intent_data(n) : ""; }, nullptr, nullptr });
        });
        ui::Intent view;
        view.data = "https://example.com/items/1";
        ui::DispatchNewIntent(view);
    }
    ui::SetActivityIntent(std::nullopt);
    CHECK(action == "android.intent.action.SEND" && type == "image/png");
    CHECK(stream == "content://media/1" && text == "hello" && clip == "content://media/1");
    CHECK(gotData == "https://example.com/items/1");
}

TEST(CApiAndroidViewMakesUpdatesAndReleasesItsView) {
    static int behind = 0;
    static int made, updates, released, dropped;
    made = updates = released = dropped = 0;
    static bool show;
    show = true;
    {
        Harness h;
        ui::InteropViewHost host;
        int view = 0;
        host.create = [&](int, const ui::InteropViewFactory& f) { return f(nullptr, &view) == &view; };
        host.with = [&](int, const ui::InteropViewBlock& b) { b(nullptr, &view); };
        host.release = [](int) {};
        host.measure = [](int, const ui::Constraints&) { return ui::IntSize{ 60, 40 }; };
        host.place = [](int, ui::IntRect, bool) {};
        host.touch = [](int, ui::Offset, bool) { return false; };
        h.owner.SetInteropViewHost(std::move(host));
        struct Dropped { ~Dropped() { ++dropped; } };
        h.Run([](void*) {
            if (!show) return;
            auto guard = std::make_shared<Dropped>();
            kpp::android_view([guard](void*, void* context) { ++made; return context; }).size(60, 40)
                .update([](void*, void*) { ++updates; }).on_release([](void*, void*) { ++released; });
            kpp::stack().content([] {
                kpp::spacer().size(60, 40).on_click([] { ++behind; });
                kpp::android_view([](void*, void* context) { return context; }).size(60, 40).ignores_touches().test_tag("over");
            });
        });
        h.Tap("over");
        CHECK(behind == 1);
        CHECK(made == 1);
        CHECK(updates >= 1);
        CHECK(released == 0);
        show = false;
        h.composition.SetContent([] {});
        h.Pump();
        CHECK(released == 1);
    }
    CHECK(dropped == 1);
}

TEST(CApiTextFieldKeyboardActionGetsTheDefaultToCall) {
    static int handled, defaults;
    handled = defaults = 0;
    Harness h;
    h.Run([](void*) {
        kiln_text_field_state* state = kiln_remember_text_field_state(kpp::Key{}, "a");
        kiln_m3_text_field_options o;
        kiln_m3_text_field_options_init(&o);
        o.on_keyboard_action = kpp::fn<kiln_fn_fn>([](kiln_fn performDefault) {
            ++handled;
            if (performDefault.call) { performDefault.call(performDefault.user); ++defaults; }
        });
        kiln_m3_text_field(kpp::Key{}, state, nullptr, &o);
    });
    h.owner.MoveFocus(ui::FocusDirection::Next);
    h.Pump();
    CHECK(h.owner.ActiveTextInput() != nullptr);
    if (!h.owner.ActiveTextInput()) return;
    h.owner.ActiveTextInput()->PerformImeAction(ui::ImeAction::Done);
    h.Pump();
    CHECK_EQ(handled, 1);
    CHECK_EQ(defaults, 1);
}

TEST(CApiDirectoriesAndSettings) {
    CHECK(std::string(kiln_files_dir()) == ui::FilesDir() && std::string(kiln_cache_dir()) == ui::CacheDir());
    const std::string dir = test::MakeTempDir("kiln-capi-prefs-");
    CHECK(!dir.empty());
    ui::SetAppDirectories(dir + "/f", dir + "/c", dir + "/n");
    static kiln_settings* prefs;
    static std::string name;
    static int64_t count;
    static bool dark;
    prefs = kiln_settings_open("capi");
    CHECK(prefs && kiln_settings_open("capi") == prefs);
    {
        Harness h;
        auto compose = [](void*) {
            name = kiln_settings_has(prefs, "name") ? kiln_settings_text(prefs, "name") : "none";
            count = kiln_settings_i64(prefs, "count", -1);
            dark = kiln_settings_bool(prefs, "dark", false);
        };
        h.Run(compose);
        CHECK(name == "none" && count == -1 && !dark);
        kiln_settings_set_text(prefs, "name", "Ada");
        kiln_settings_set_i64(prefs, "count", 7);
        kiln_settings_set_bool(prefs, "dark", true);
        for (int i = 0; i < 2000 && !dark; ++i) {
            h.Pump();
            usleep(1000);
        }
        CHECK(name == "Ada" && count == 7 && dark);
        kiln_settings_remove(prefs, "name");
        for (int i = 0; i < 2000 && name != "none"; ++i) {
            h.Pump();
            usleep(1000);
        }
        CHECK(name == "none" && count == 7);
    }
    CHECK(::access((dir + "/f/datastore/capi.preferences").c_str(), F_OK) == 0);
    ui::SetAppDirectories({}, {}, {});
}

TEST(CApiHttpFetchCallsBackOnTheMainThread) {
    struct Fake final : kiln::net::HttpEngine {
        kiln::net::HttpResponse Execute(const kiln::net::HttpRequest& request, kiln::net::HttpCall&) override {
            if (request.url == "fail") throw kiln::net::HttpError(kiln::net::HttpError::Kind::Connect, "refused");
            kiln::net::HttpResponse r;
            r.status = 201;
            r.statusText = "Created";
            r.url = request.url;
            r.headers.Add("X-Seen", request.headers.Get("x-token").value_or("none"));
            r.body = request.method + ":" + request.body;
            return r;
        }
    };
    auto real = kiln::net::GetHttpEngine();
    kiln::net::SetHttpEngine(std::make_shared<Fake>());
    static int status, calls, dropped;
    static std::string body, header, error;
    status = -1; calls = dropped = 0;
    kiln_fn_http_response done{};
    done.call = [](void*, kiln_http_response* r) {
        ++calls;
        status = kiln_http_response_status(r);
        if (status == 201) CHECK(std::string(kiln_http_response_status_text(r)) == "Created");
        uint8_t bytes[32];
        const auto count = kiln_http_response_body_bytes(r, bytes, sizeof bytes);
        CHECK(count <= sizeof bytes);
        if (count <= sizeof bytes) body.assign(reinterpret_cast<const char*>(bytes), count);
        const char* seen = "";
        kiln_http_response_header(r, "x-seen", &seen, 1);
        header = seen;
        error = kiln_http_response_error(r);
    };
    done.drop = [](void*) { ++dropped; };
    auto pump = [](int want) {
        for (int i = 0; i < 2000 && (calls < want || dropped < want); ++i) {
            kiln::rt::Dispatcher::Main().RunPending();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    };
    kiln_http_field token;
    kiln_http_field_init(&token);
    token.name = "X-Token";
    token.value = "abc";
    kiln_http_request request;
    kiln_http_request_init(&request);
    request.url = "x";
    request.method = "POST";
    request.headers = &token;
    request.headers_count = 1;
    const uint8_t payload[] = { 'd', 0, 't', 'a' };
    request.body_bytes = payload;
    request.body_bytes_count = sizeof payload;
    CHECK(kiln_http_start(&request, done, {}) != 0);
    pump(1);
    CHECK(calls == 1 && dropped == 1 && status == 201 && body == std::string("POST:d\0ta", 9) && header == "abc" && error.empty());
    request.url = "fail";
    kiln_http_start(&request, done, {});
    pump(2);
    CHECK(calls == 2 && dropped == 2 && status == 0 && error == "refused");
    // Cancelled before it ran: no callback, and the callback is dropped.
    request.url = "x";
    kiln_http_stop(kiln_http_start(&request, done, {}));
    for (int i = 0; i < 50; ++i) {
        kiln::rt::Dispatcher::Main().RunPending();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    CHECK(calls == 2 && dropped == 3);
    kiln::net::SetHttpEngine(real);
}

TEST(CApiAsyncImageReportsItsStates) {
    // Any bytes decode to a 2 x 2 image here.
    kiln::gfx::SetImageDecoder([](std::span<const std::uint8_t> b) -> std::optional<kiln::gfx::DecodedImage> {
        if (b.empty()) return std::nullopt;
        kiln::gfx::DecodedImage d;
        d.width = d.height = 2;
        d.rgba.assign(16, 200);
        return d;
    });
    static std::vector<int> states;
    states.clear();
    {
        Harness h;
        h.Run([](void*) {
            kiln_box(KILN_HERE, nullptr, nullptr, kiln_fn{ [](void*) {
                kiln_async_image_options o;
                kiln_async_image_options_init(&o);
                o.placeholder_color = KILN_ARGB(0xFF808080);
                o.on_state = kiln_fn_int{ [](void*, int32_t s) { states.push_back(s); }, nullptr, nullptr };
                kiln_async_image(KILN_HERE, "data:image/png;base64,AAEC", "Picture", kiln_mod_size(nullptr, 20, 20), &o);
            }, nullptr, nullptr });
        });
        for (int i = 0; i < 2000 && (states.size() < 2); ++i) {
            h.Pump();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }
    CHECK(states == (std::vector<int>{ 0, 1 }));
    kiln::gfx::SetImageDecoder({});
}

TEST(CApiPlayerOfTheAppsOwn) {
    std::map<int, media::MediaSessionSnapshot> shown;
    media::SetMediaSessionHost({ .update = [&](int id, const media::MediaSessionSnapshot& s) { shown[id] = s; }, .release = [&](int id) { shown.erase(id); } });
    // No content at all.
    kiln_player* player = kiln_player_open();
    kiln_media_item item;
    kiln_media_item_init(&item);
    item.uri = "asset:///a.mp3";
    kiln_media_metadata about;
    kiln_media_metadata_init(&about);
    about.title = "Alone";
    item.metadata = &about;
    kiln_player_set_items(player, &item, 1, -1, -1);
    kiln_media_session* session = kiln_media_session_open(player, nullptr);
    CHECK(shown.size() == 1 && shown.begin()->second.metadata.title == "Alone");
    CHECK(kiln_player_item_count(player) == 1);
    kiln_media_session_close(session);
    CHECK(shown.empty());
    kiln_player_close(player);
    // A listener that takes itself away while it is told.
    struct Engine final : media::PlayerEngine {
        void Load(media::EngineLoad) override {}
        void SetPlayWhenReady(bool) override {}
        void SeekTo(std::int64_t) override {}
        void SetRepeat(bool) override {}
        void SetVolume(float) override {}
        void SetSurface(ui::PlatformSurface) override {}
    };
    media::SetPlayerEngineFactory([] { return std::make_unique<Engine>(); });
    player = kiln_player_open();
    kiln_player_set_items(player, &item, 1, -1, -1);
    struct Once { kiln_player* player; int32_t listener; int told; } once{ player, 0, 0 };
    kiln_player_events events;
    kiln_player_events_init(&events);
    events.on_state.user = &once;
    events.on_state.call = [](void* user, kiln_playback_state) { auto& o = *static_cast<Once*>(user); ++o.told; kiln_player_remove_listener(o.player, o.listener); };
    once.listener = kiln_player_add_listener(player, &events);
    kiln_player_prepare(player);
    kiln_player_stop(player);
    CHECK_EQ(once.told, 1);
    kiln_player_close(player);
    media::SetPlayerEngineFactory({});
    media::SetMediaSessionHost({});
}

TEST(CApiMediaSessionAndAudioFocus) {
    capi_live_callbacks = capi_media_next = 0;
    capi_media_log[0] = 0;
    std::map<int, media::MediaSessionSnapshot> shown;
    int noisy = 0;
    media::SetMediaSessionHost({ .update = [&](int id, const media::MediaSessionSnapshot& s) { shown[id] = s; } });
    media::SetAudioHost({ .setNoisyReceiver = [&](int, bool on) { noisy += on ? 1 : -1; } });
    {
        Harness h;
        h.Run(capi_media);
        h.Pump();
        CHECK(shown.size() == 1 && shown.begin()->second.metadata.title == "Song" && shown.begin()->second.canSkipToNext);
        CHECK(!shown.begin()->second.canSkipToPrevious && noisy == 1);
        media::OnMediaSessionCommand(shown.begin()->first, media::MediaSessionCommand::SkipToNext);
        CHECK(capi_media_next == 1);
        const auto& s = shown.begin()->second;
        CHECK(s.customActions.size() == 1 && s.customActions[0].customAction == "like" && s.customActions[0].drawable == "media3_icon_heart_unfilled");
        CHECK(s.extras.size() == 1 && s.extras.at("k") == "v");
        const int id = shown.begin()->first;
        media::OnMediaSessionCustomAction(id, "like");
        media::OnMediaSessionSetRating(id, media::Rating{ .kind = media::Rating::Kind::Thumb, .isRated = true, .liked = true });
        media::OnMediaSessionMediaRequest(id, "unknown", "", "", false);
        media::OnMediaSessionMediaRequest(id, "known", "", "", false);
        h.Pump();
        CHECK(std::string(capi_media_log) == "custom like;rating 1 1 1;");
        CHECK(shown.begin()->second.queue.size() == 1 && shown.begin()->second.queue[0].mediaId == "known");
    }
    CHECK(noisy == 0 && capi_live_callbacks == 0);
    media::SetMediaSessionHost({});
    media::SetAudioHost({});
}

TEST(CApiCameraControlsAndPictures) {
    capi_camera_log[0] = 0;
    media::CameraHost::Callbacks callbacks;
    media::CameraInfo info;
    info.id = "0";
    info.jpegSizes = { { 640, 480 } };
    info.maxZoomRatio = 4;
    media::SetCameraHost({
        .cameras = [&] { return std::vector<media::CameraInfo>{ info }; },
        .open = [&](const std::string&, media::CameraHost::Callbacks c) {
            callbacks = std::move(c);
            rt::Dispatcher::Main().Post([&] { callbacks.onOpened(); });
            return std::uint64_t(1);
        },
        .configure = [](std::uint64_t, const media::CameraOutputs&, const media::CameraRequest&) { return true; },
        .setRequest = [](std::uint64_t, const media::CameraRequest&) {},
        .capture = [](std::uint64_t, const media::CameraRequest&, int, int, auto done) { done({ 0xFF, 0xD8 }, {}); },
        .close = [](std::uint64_t) {},
    });
    {
        Harness h;
        h.Run(capi_camera);
        h.Pump();
        h.Pump();
        CHECK(std::string(capi_camera_log) == "Requested zoomRatio 20 is not within valid range [1, 4];image -1 /tmp/kiln-capi-camera.jpg;");
    }
    std::remove("/tmp/kiln-capi-camera.jpg");
    media::SetCameraHost({});
}

namespace {
    // A struct of options with its defaults.
    template<typename T> T Made(void (*init)(T*)) { T o; init(&o); return o; }
    // Counts the calls and the drop of a callback.
    struct Heard { int calls = 0, drops = 0; };
    void Drop(void* user) { ++static_cast<Heard*>(user)->drops; }
}

TEST(CApiCameraAnalysisLendsPlanesAndDropsAnalyzersOnce) {
    struct Reset { ~Reset() { media::SetCameraHost({}); } } reset;
    media::CameraHost::Callbacks session;
    media::CameraOutputs outputs;
    media::SetCameraHost({
        .cameras = [] { return std::vector<media::CameraInfo>{ { .id = "camera", .yuvSizes = { { 640, 480 } },
            .activeArray = { 0, 0, 800, 600 }, .privateAnalysisAvailable = true } }; },
        .open = [&](const std::string&, media::CameraHost::Callbacks c) {
            session = std::move(c);
            rt::Dispatcher::Main().Post([&] { session.onOpened(); });
            return std::uint64_t(1);
        },
        .configure = [&](std::uint64_t, const media::CameraOutputs& o, const media::CameraRequest&) { outputs = o; return true; },
        .close = [](std::uint64_t) {},
    });
    auto numbers = Made(kiln_camera_numbers_init);
    kiln_camera_details_numbers(kiln_camera_details_of("camera"), &numbers);
    CHECK(numbers.private_analysis && !kiln_camera_details_of("missing"));
    auto analysis = Made(kiln_image_analysis_options_init);
    CHECK(analysis.size == sizeof(analysis) && analysis.format == KILN_ANALYSIS_FORMAT_YUV420 && analysis.queue_depth == 6);
    analysis.format = KILN_ANALYSIS_FORMAT_NV21;
    analysis.coordinates = KILN_ANALYSIS_COORDINATES_SENSOR;
    analysis.backpressure = KILN_ANALYSIS_BACKPRESSURE_BLOCK_PRODUCER;
    analysis.queue_depth = 2;
    auto options = Made(kiln_camera_options_init);
    options.analysis = &analysis;
    Heard first, second;
    const auto look = [](Heard& heard) -> kiln_fn_camera_frame {
        return { [](void* user, kiln_camera_frame* f) {
            ++static_cast<Heard*>(user)->calls;
            const auto size = kiln_camera_frame_size(f);
            CHECK(kiln_camera_frame_format(f) == KILN_ANALYSIS_FORMAT_NV21 && kiln_camera_frame_timestamp_ns(f) == 123 && size.width == 4 && size.height == 2);
            const auto* u = static_cast<const std::uint8_t*>(kiln_camera_frame_plane_data(f, 1));
            const auto* v = static_cast<const std::uint8_t*>(kiln_camera_frame_plane_data(f, 2));
            CHECK(kiln_camera_frame_plane_count(f) == 3 && u == v + 1 && kiln_camera_frame_pixel_stride(f, 2) == 2);
            CHECK(kiln_camera_frame_plane_size(f, 2) == 4 && v[0] == 44 && v[1] == 11);
            auto crop = Made(kiln_int_rect_init);
            kiln_camera_frame_crop(f, &crop);
            CHECK(kiln_camera_frame_rotation_degrees(f) == 90 && crop.right == 4);
            CHECK(kiln_camera_frame_sensor_to_buffer(f, nullptr, 0) == 9 && kiln_camera_frame_coordinate_transform(f, nullptr, 0) == 9);
        }, &heard, Drop };
    };
    Harness h;
    kiln_camera* camera = nullptr;
    h.composition.SetContent([&] { camera = kiln_remember_camera(KILN_HERE, "camera", &options, {}); });
    h.Pump();
    CHECK(camera && outputs.analysisFifoDepth == 2 && outputs.analysisSize.width == 640 && !outputs.privateAnalysis);
    kiln_camera_set_analysis_rotation(camera, 270);
    kiln_camera_set_analyzer(camera, look(first));
    const std::uint8_t y[]{ 1, 2, 3, 4, 5, 6, 7, 8 }, u[]{ 11, 22 }, v[]{ 44, 55 };
    const media::ImageFrame native{ .width = 4, .height = 2,
        .planes = {{{ y, sizeof(y), 4, 1 }, { u, sizeof(u), 2, 1 }, { v, sizeof(v), 2, 1 }}}, .planeCount = 3, .timestampNs = 123 };
    session.onAnalysisFrame(native);
    CHECK(first.calls == 1 && first.drops == 0);
    kiln_camera_set_analyzer(camera, look(second));
    CHECK(first.drops == 1 && second.drops == 0);
    session.onAnalysisFrame(native);
    CHECK(second.calls == 1);
    h.composition.SetContent([] {});
    h.Pump();
    session.onAnalysisFrame(native);
    CHECK(second.calls == 1 && second.drops == 1);
}

TEST(CApiCameraOpensWithItsFeaturesAndAgainWhenItsInputChanges) {
    struct Reset { ~Reset() { media::detail::SetCameraSessionQuery({}); media::SetCameraHost({}); } } reset;
    media::CameraHost::Callbacks callbacks;
    media::CameraRequest request;
    int opens = 0, closes = 0;
    media::SetCameraHost({
        .cameras = [] { return std::vector<media::CameraInfo>{ {.id="0", .previewSizes={{640,480}}, .previewStabilizationAvailable=true,
            .targetFrameRateRanges={{15,15},{30,30}}} }; },
        .open = [&](const std::string&, media::CameraHost::Callbacks value) {
            callbacks = std::move(value);
            rt::Dispatcher::Main().Post([&] { callbacks.onOpened(); });
            return std::uint64_t(++opens);
        },
        .configure = [&](std::uint64_t, const media::CameraOutputs&, const media::CameraRequest& value) { request = value; return true; },
        .close = [&](std::uint64_t) { ++closes; },
    });
    media::detail::SetCameraSessionQuery([](std::string_view, std::span<const media::CameraSessionStream> streams,
        const media::CameraSessionParameters& parameters) {
        CHECK(streams.size() == 1 && streams[0].kind == media::CameraSessionStreamKind::EmbeddedPreview);
        CHECK(parameters.stabilization == media::StabilizationMode::Preview);
        return media::CameraSessionSupport::Supported;
    });
    auto* details = kiln_camera_details_of("0");
    auto rates = Made(kiln_frame_rates_init);
    kiln_camera_details_frame_rate_at(details, 1, &rates);
    CHECK(kiln_camera_details_frame_rate_count(details) == 2 && rates.min == 30 && rates.max == 30);
    auto required = Made(kiln_camera_feature_init), preferred = required;
    required.kind = KILN_CAMERA_FEATURE_KIND_FRAME_RATES;
    required.min_frame_rate = required.max_frame_rate = 15;
    preferred.kind = KILN_CAMERA_FEATURE_KIND_STABILIZATION;
    preferred.stabilization = KILN_STABILIZATION_MODE_PREVIEW;
    auto options = Made(kiln_camera_options_init);
    options.required = &required;
    options.required_count = 1;
    options.preferred = &preferred;
    options.preferred_count = 1;
    kiln_camera* camera = nullptr;
    Harness h;
    const auto content = [&] { camera = kiln_remember_camera(KILN_HERE, "0", &options, kiln_key_i64(required.min_frame_rate + options.preferred_count)); };
    const auto show = [&] { h.composition.SetContent(content); h.Pump(); };
    show();
    CHECK((camera && opens == 1 && request.targetFrameRate == std::pair{15,15}));
    CHECK(kiln_camera_selected_feature_count(camera) == 2);
    auto feature = Made(kiln_camera_feature_init);
    kiln_camera_selected_feature_at(camera, 0, &feature);
    CHECK(feature.kind == KILN_CAMERA_FEATURE_KIND_FRAME_RATES && feature.min_frame_rate == 15 && feature.max_frame_rate == 15);
    kiln_camera_selected_feature_at(camera, 1, &feature);
    CHECK(feature.kind == KILN_CAMERA_FEATURE_KIND_STABILIZATION && feature.stabilization == KILN_STABILIZATION_MODE_PREVIEW);
    auto* const before = camera;
    show();
    CHECK(opens == 1);
    required.min_frame_rate = required.max_frame_rate = 30;
    show();
    CHECK((camera == before && opens == 2 && closes == 1 && request.targetFrameRate == std::pair{30,30}));
    // One feature cannot be both.
    options.preferred = &required;
    options.preferred_count = 1;
    required.min_frame_rate = required.max_frame_rate = 15;
    show();
    auto state = Made(kiln_camera_state_init);
    kiln_camera_status(camera, &state);
    CHECK(state.error == KILN_CAMERA_STATE_ERROR_STREAM_CONFIG && opens == 2 && closes == 2);
    options.required_count = options.preferred_count = 0;
    show();
    CHECK(opens == 3 && !request.targetFrameRate && !request.stabilization);
}

TEST(CApiCameraSizeRankIsAskedWhenItOpensAndDropped) {
    struct Reset { ~Reset() { media::SetCameraHost({}); } } reset;
    std::optional<media::CameraHost::Callbacks> events;
    media::CameraOutputs outputs;
    int opens = 0;
    media::SetCameraHost({
        .cameras = [] { return std::vector<media::CameraInfo>{{ .id = "0", .sensorOrientation = 90,
            .previewSizes = {{640,480}}, .jpegSizes = {{1600,1200},{640,480}} }}; },
        .open = [&](const auto&, auto callbacks) { events = std::move(callbacks); return std::uint64_t(++opens); },
        .configure = [&](auto, const auto& next, const auto&) { outputs = next; return true; },
        .close = [](auto) {},
    });
    Heard heard;
    auto size = Made(kiln_camera_size_choice_init);
    size.rank = { [](void* user, kiln_int_size s, std::int32_t rotation) -> std::int32_t {
        ++static_cast<Heard*>(user)->calls;
        CHECK(rotation == 270);
        return 10000 - s.width;
    }, &heard, Drop };
    auto images = Made(kiln_image_capture_options_init);
    images.image_size = &size;
    auto options = Made(kiln_camera_options_init);
    // Defaults must not borrow nested values from a callback: these options span recompositions.
    CHECK(!options.physical_cameras && !options.frame_rates);
    options.images = &images;
    options.size_rotation_degrees = 180;
    std::int64_t input = 0;
    {
        Harness harness;
        auto show = [&] {
            harness.composition.SetContent([&] { CHECK(kiln_remember_camera(KILN_HERE, "0", &options, kiln_key_i64(input))); });
            harness.Pump();
        };
        show();
        if (!events || !events->onOpened) { CHECK(false); return; }
        events->onOpened();
        CHECK((opens == 1 && heard.calls > 0 && heard.drops == 0 && outputs.jpegSize == ui::IntSize{640,480}));
        const int asked = heard.calls;
        show();
        CHECK(opens == 1 && heard.calls == asked && heard.drops == 1);   // the second call's own was not needed
        ++input;
        show();
        CHECK(opens == 2 && heard.calls > asked && heard.drops == 2);
    }
    CHECK(heard.drops == 3);
}

TEST(CApiCameraImageThatCannotBeTakenDropsItsCallbacks) {
    struct Reset { ~Reset() { media::SetCameraHost({}); } } reset;
    media::SetCameraHost({ .cameras = [] { return std::vector<media::CameraInfo>{{ .id = "0" }}; } });
    Heard write, done;
    auto place = Made(kiln_image_place_init);
    place.write = { [](void* user, kiln_image_bytes*) { ++static_cast<Heard*>(user)->calls; return true; }, &write, Drop };
    auto take = Made(kiln_take_image_options_init);
    take.place = &place;
    auto events = Made(kiln_take_image_events_init);
    events.on_done = { [](void* user, kiln_taken_image* image) {
        ++static_cast<Heard*>(user)->calls;
        CHECK(!kiln_taken_image_is_ok(image) && kiln_taken_image_error(image) != KILN_IMAGE_CAPTURE_RESULT_ERROR_NONE && *kiln_taken_image_message(image));
    }, &done, Drop };
    Harness h;
    kiln_camera* camera = nullptr;
    h.composition.SetContent([&] { camera = kiln_remember_camera(KILN_HERE, "0", nullptr, {}); });
    h.Pump();
    kiln_camera_take_image(camera, &take, &events);   // no images were asked for
    h.Pump();
    CHECK(write.calls == 0 && write.drops == 1 && done.calls == 1 && done.drops == 1);
}

TEST(CApiCameraViewPortCropsTheImage) {
    struct Reset { ~Reset() { media::SetCameraHost({}); } } reset;
    media::CameraHost::Callbacks events;
    media::SetCameraHost({
        .cameras = [] { return std::vector<media::CameraInfo>{{ .id="0", .jpegSizes={{640,480}}, .activeArray={0,0,640,480} }}; },
        .open = [&](const auto&, auto callbacks) { events = std::move(callbacks); return std::uint64_t(1); },
        .configure = [](auto, const auto&, const auto&) { return true; },
        .capture = [](auto, const auto&, int, int, auto done) {
            done({0xff,0xd8, 0xff,0xc0, 0,8, 8, 1,224, 2,128, 0, 0xff,0xd9}, {});
        },
        .close = [](auto) {},
        .encodeJpeg = [](const auto&, int) { return std::vector<std::uint8_t>{}; },
    });
    Harness harness;
    kiln_camera* camera = nullptr;
    const auto images = Made(kiln_image_capture_options_init);
    auto port = Made(kiln_camera_view_port_init);
    port.aspect_ratio = { 1, 1 };
    port.scale = KILN_VIEW_PORT_SCALE_FILL_CENTER;
    auto options = Made(kiln_camera_options_init);
    options.images = &images;
    options.view_port = &port;
    harness.composition.SetContent([&] { camera = kiln_remember_camera(KILN_HERE, "0", &options, {}); });
    harness.Pump();
    CHECK(camera && events.onOpened);
    if (!camera || !events.onOpened) return;
    auto out = Made(kiln_camera_output_numbers_init);
    kiln_camera_output(camera, KILN_CAMERA_RESOLUTION_OUTPUT_JPEG, 0, &out);
    CHECK(!out.open && !kiln_camera_video_quality(camera).set);
    events.onOpened();
    kiln_camera_output(camera, KILN_CAMERA_RESOLUTION_OUTPUT_JPEG, 0, &out);
    CHECK(out.open && out.buffer_size.width == 640 && out.buffer_size.height == 480 && out.rotation_degrees == 0);
    CHECK(out.crop && out.crop->left == 80 && out.crop->top == 0 && out.crop->right == 560 && out.crop->bottom == 480);
    CHECK(!kiln_camera_set_image_shape(camera, { 4, 0 }, 0));
    CHECK(kiln_camera_set_image_shape(camera, { 4, 5 }, 0));   // the view port still wins
    Heard heard;
    auto done = Made(kiln_take_image_events_init);
    done.on_done = { [](void* user, kiln_taken_image* image) {
        ++static_cast<Heard*>(user)->calls;
        auto crop = Made(kiln_int_rect_init);
        kiln_taken_image_crop(image, &crop);
        CHECK(crop.left == 80 && crop.top == 0 && crop.right == 560 && crop.bottom == 480);
    }, &heard, Drop };
    kiln_camera_take_image(camera, nullptr, &done);
    harness.Pump();
    CHECK(heard.calls == 1 && heard.drops == 1);
}

TEST(CApiCameraRawImageGivesTheDngAndBothCrops) {
    struct Reset { ~Reset() { media::SetCameraHost({}); } } reset;
    media::CameraHost::Callbacks events;
    media::SetCameraHost({
        .cameras = [] { return std::vector<media::CameraInfo>{{.id="0", .jpegSizes={{1920,1080}},
            .activeArray={0,0,800,600}, .rawSizes={{800,600}}, .rawJpegAvailable=true}}; },
        .configure = [](auto, const auto&, const auto&) { return true; },
        .close = [](auto) {},
        .openRaw = [&](const auto&, auto callbacks) { events = std::move(callbacks); return std::uint64_t(1); },
        .captureRaw = [](auto, const auto&, int, int, auto callbacks) {
            if (callbacks.onStarted) callbacks.onStarted();
            callbacks.onFinished({'I','I',42,0}, {0xff,0xd8,0xff,0xc0,0,8,8,4,56,7,128,0,0xff,0xd9}, {});
        },
        .encodeJpeg = [](const auto&, int) { return std::vector<std::uint8_t>{}; },
    });
    auto* details = kiln_camera_details_of("0");
    auto numbers = Made(kiln_camera_numbers_init);
    kiln_camera_details_numbers(details, &numbers);
    kiln_int_size raw{};
    CHECK(numbers.raw_with_jpeg && kiln_camera_details_sizes(details, KILN_CAMERA_SIZES_OF_RAW, &raw, 1) == 1 && raw.width == 800);
    Harness harness;
    kiln_camera* camera = nullptr;
    auto images = Made(kiln_image_capture_options_init);
    images.format = KILN_IMAGE_CAPTURE_FORMAT_RAW_JPEG;
    auto port = Made(kiln_camera_view_port_init);
    port.aspect_ratio = { 1, 1 };
    port.scale = KILN_VIEW_PORT_SCALE_FILL_CENTER;
    auto options = Made(kiln_camera_options_init);
    options.images = &images;
    options.view_port = &port;
    harness.composition.SetContent([&] { camera = kiln_remember_camera(KILN_HERE, "0", &options, {}); });
    harness.Pump();
    CHECK(camera && events.onOpened);
    if (!camera || !events.onOpened) return;
    events.onOpened();
    Heard started, heard;
    auto done = Made(kiln_take_image_events_init);
    done.on_started = { [](void* user) { ++static_cast<Heard*>(user)->calls; }, &started, Drop };
    done.on_done = { [](void* user, kiln_taken_image* image) {
        ++static_cast<Heard*>(user)->calls;
        CHECK(kiln_taken_image_is_ok(image) && kiln_taken_image_format(image) == KILN_IMAGE_CAPTURE_FORMAT_RAW_JPEG);
        std::uint8_t dng[4]{};
        CHECK(kiln_taken_image_jpeg(image, nullptr, 0) == 14 && kiln_taken_image_dng(image, dng, 4) == 4 && dng[2] == 42);
        auto jpeg = Made(kiln_int_rect_init), raw = jpeg;
        kiln_taken_image_crop(image, &jpeg);
        kiln_taken_image_raw_crop(image, &raw);
        CHECK(jpeg.left == 420 && jpeg.top == 0 && jpeg.right == 1500 && jpeg.bottom == 1080);
        CHECK(raw.left == 175 && raw.top == 75 && raw.right == 625 && raw.bottom == 525);
    }, &heard, Drop };
    kiln_camera_take_image(camera, nullptr, &done);
    harness.Pump();
    CHECK(started.calls == 1 && started.drops == 1 && heard.calls == 1 && heard.drops == 1);
}

TEST(CApiCameraVideoOnlyUsesTheStandaloneEncoderAndDefaultRate) {
    struct Reset { ~Reset() { media::detail::SetCameraSessionQuery({}); media::SetCameraHost({}); } } reset;
    int opens = 0, queries = 0;
    media::SetCameraHost({
        .cameras = [] { return std::vector<media::CameraInfo>{ {.id="0", .previewSizes={{640,480}}, .targetFrameRateRanges={{30,30}}} }; },
        .open = [&](const std::string&, media::CameraHost::Callbacks) { return std::uint64_t(++opens); },
        .close = [](std::uint64_t) {},
    });
    media::detail::SetCameraSessionQuery([&](std::string_view, std::span<const media::CameraSessionStream> streams,
                                          const media::CameraSessionParameters& parameters) {
        ++queries;
        CHECK((streams.size() == 1 && streams[0].kind == media::CameraSessionStreamKind::Encoder &&
            streams[0].dynamicRangeProfile == 1 && parameters.targetFps == std::pair{30,30}));
        return media::CameraSessionSupport::Supported;
    });
    const auto video = Made(kiln_video_capture_options_init);
    auto feature = Made(kiln_camera_feature_init);
    feature.kind = KILN_CAMERA_FEATURE_KIND_HLG10;
    auto options = Made(kiln_camera_options_init);
    options.video = &video;
    options.video_only = true;
    options.required = &feature;
    options.required_count = 1;
    Harness h;
    kiln_camera* camera = nullptr;
    const auto show = [&] {
        h.composition.SetContent([&] { camera = kiln_remember_camera(KILN_HERE, "0", &options, kiln_key_i64(std::int64_t(options.required_count))); });
        h.Pump();
    };
    show();
    auto state = Made(kiln_camera_state_init);
    kiln_camera_status(camera, &state);
    CHECK(!queries && !opens && state.error == KILN_CAMERA_STATE_ERROR_STREAM_CONFIG);
    options.required_count = 0;
    options.preferred = &feature;
    options.preferred_count = 1;
    show();
    CHECK(queries == 1 && opens == 1);
}

TEST(CApiCameraTellsTheStabilizationItReallyHas) {
    struct Reset { ~Reset() { media::SetCameraHost({}); } } reset;
    media::CameraHost::Callbacks session;
    media::CameraRequest request;
    media::CameraOutputs outputs;
    int opens = 0, closes = 0;
    media::SetCameraHost({
        .cameras = [] { return std::vector<media::CameraInfo>{ { .id = "camera", .yuvSizes = { { 640, 480 } },
            .previewStabilizationAvailable = true, .videoStabilizationAvailable = true } }; },
        .open = [&](const std::string&, media::CameraHost::Callbacks c) {
            session = std::move(c);
            rt::Dispatcher::Main().Post([&] { session.onOpened(); });
            return std::uint64_t(++opens);
        },
        .configure = [&](std::uint64_t, const media::CameraOutputs& o, const media::CameraRequest& r) {
            outputs = o; request = r; return true;
        },
        .close = [&](std::uint64_t) { ++closes; },
    });
    auto numbers = Made(kiln_camera_numbers_init);
    kiln_camera_details_numbers(kiln_camera_details_of("camera"), &numbers);
    CHECK(numbers.preview_stabilization && numbers.video_stabilization);
    auto video = Made(kiln_video_capture_options_init);
    video.stabilization = { true, true };
    auto analysis = Made(kiln_image_analysis_options_init);
    analysis.one_pixel_shift = { true, true };
    auto options = Made(kiln_camera_options_init);
    options.video = &video;
    options.analysis = &analysis;
    options.preview_stabilization = { true, true };
    Harness h;
    kiln_camera* camera = nullptr;
    std::vector<int> observed;   // -1: not told yet
    const auto now = [&] {
        auto state = Made(kiln_camera_state_init);
        kiln_camera_status(camera, &state);
        return state.stabilization.set ? int(state.stabilization.value) : -1;
    };
    const auto show = [&] {
        h.composition.SetContent([&] {
            camera = kiln_remember_camera(KILN_HERE, "camera", &options, kiln_key_i64(video.stabilization.value));
            observed.push_back(now());
        });
        h.Pump();
    };
    show();
    CHECK(opens == 1 && outputs.analysisSize.width == 640 && request.stabilization == media::StabilizationMode::Preview && now() == -1);
    session.onResult({ .stabilization = media::StabilizationMode::Off });
    CHECK(now() == KILN_STABILIZATION_MODE_OFF);
    h.Pump();
    CHECK(observed.back() == KILN_STABILIZATION_MODE_OFF);
    const auto old = session;
    video.stabilization = { true, false };
    observed.clear();
    show();
    CHECK(opens == 2 && closes == 1 && request.stabilization == media::StabilizationMode::Off);
    CHECK(!observed.empty() && std::ranges::all_of(observed, [](int mode) { return mode == -1; }));
    old.onResult({ .stabilization = media::StabilizationMode::Preview });
    CHECK(now() == -1);
}

TEST(CApiCameraScreenFlashTicketCountsOnce) {
    struct Reset { ~Reset() { media::SetCameraHost({}); } } reset;
    media::CameraHost::Callbacks session;
    media::CameraRequest request;
    int triggers = 0, pictures = 0;
    media::SetCameraHost({
        .cameras = [] { return std::vector<media::CameraInfo>{ {
            .id = "front", .facing = media::LensFacing::Front, .jpegSizes = { { 640, 480 } }, .aeModes = { 1, 5 },
        } }; },
        .open = [&](const std::string&, media::CameraHost::Callbacks c) {
            session = std::move(c);
            rt::Dispatcher::Main().Post([&] { session.onOpened(); });
            return std::uint64_t(1);
        },
        .configure = [](std::uint64_t, const media::CameraOutputs&, const media::CameraRequest&) { return true; },
        .setRequest = [&](std::uint64_t, const media::CameraRequest& r) { request = r; },
        .trigger = [&](std::uint64_t, const media::CameraRequest&, media::CameraTrigger t) {
            if (t == media::CameraTrigger::AePrecaptureStart) ++triggers;
        },
        .capture = [&](std::uint64_t, const media::CameraRequest&, int, int, auto done) { ++pictures; done({ 0xff, 0xd8 }, {}); },
        .close = [](std::uint64_t) {},
    });
    struct Light { int applies = 0, clears = 0, drops = 0; std::uint64_t ticket = 0; } light;
    const auto dropped = [](void* user) { ++static_cast<Light*>(user)->drops; };
    auto images = Made(kiln_image_capture_options_init);
    images.flash_mode = KILN_FLASH_MODE_SCREEN;
    images.on_screen_flash = { [](void* user, std::int64_t deadline, std::uint64_t ticket) {
        CHECK(deadline > 0 && ticket != 0);
        ++static_cast<Light*>(user)->applies;
        static_cast<Light*>(user)->ticket = ticket;
    }, &light, dropped };
    images.on_screen_flash_end = { [](void* user) { ++static_cast<Light*>(user)->clears; }, &light, dropped };
    auto options = Made(kiln_camera_options_init);
    options.images = &images;
    Harness h;
    kiln_camera* camera = nullptr;
    h.composition.SetContent([&] { camera = kiln_remember_camera(KILN_HERE, "front", &options, {}); });
    h.Pump();
    kiln_camera_take_image(camera, nullptr, nullptr);
    kiln_camera_take_image(camera, nullptr, nullptr);
    CHECK(light.applies == 1 && !light.clears && !triggers);
    const auto first = light.ticket;
    std::thread worker([first] {
        kiln_camera_screen_flash_ready(first);
        kiln_camera_screen_flash_ready(first);
    });
    worker.join();
    h.Pump();
    CHECK(triggers == 1 && pictures == 0);
    session.onResult({ .aeState = media::kAeStateConverged, .awbState = media::kAwbStateConverged, .requestRevision = request.revision });
    CHECK(pictures == 1 && light.clears == 1 && light.applies == 2 && light.ticket != first);
    kiln_camera_screen_flash_ready(first);
    h.Pump();
    CHECK(triggers == 1 && light.drops == 0);
    h.composition.SetContent([] {});
    h.Pump();
    CHECK(light.clears == 2 && light.drops == 2);
    kiln_camera_screen_flash_ready(light.ticket);
    h.Pump();
    CHECK(triggers == 1 && pictures == 1);
}

TEST(CApiCameraRecordingDestinations) {
    media::CameraHost::Callbacks cameraCallbacks;
    media::RecordingCallbacks callbacks;
    media::RecordingConfig config;
    media::CameraInfo info{ .id = "0", .previewSizes = { { 640, 480 } } };
    int starts = 0, stops = 0;
    std::vector<std::uint64_t> bound;
    media::SetCameraHost({
        .cameras = [&] { return std::vector{ info }; },
        .open = [&](const std::string&, media::CameraHost::Callbacks c) {
            cameraCallbacks = std::move(c);
            rt::Dispatcher::Main().Post([&] { cameraCallbacks.onOpened(); });
            return std::uint64_t(1);
        },
        .close = [](std::uint64_t) {},
        .startRecording = [&](std::uint64_t, const media::RecordingConfig& c, media::RecordingCallbacks cb) {
            ++starts;
            config = c;
            callbacks = std::move(cb);
            return std::uint64_t(starts);
        },
        .stopRecording = [&](std::uint64_t) { ++stops; },
        .bindRecordingSource = [&](std::uint64_t, std::uint64_t source) { bound.push_back(source); return true; },
    });
    {
        Harness h;
        kiln_camera* camera = nullptr;
        const auto video = Made(kiln_video_capture_options_init);
        auto options = Made(kiln_camera_options_init);
        options.video = &video;
        options.video_only = true;
        h.composition.SetContent([&] { camera = kiln_remember_camera(KILN_HERE, "0", &options, {}); });
        h.Pump();
        CHECK(camera != nullptr);
        struct Event {
            int finalized = 0, dropped = 0;
            int error = -1;
            std::string uri;
        } event;
        const kiln_fn_recording_event listen{
            [](void* user, kiln_recording_event* e) {
                if (kiln_recording_event_type(e) != KILN_VIDEO_RECORD_EVENT_TYPE_FINALIZE) return;
                auto& result = *static_cast<Event*>(user);
                ++result.finalized;
                result.error = kiln_recording_event_error(e);
                result.uri = kiln_recording_event_output_uri(e);
            }, &event, [](void* user) { ++static_cast<Event*>(user)->dropped; },
        };
        const auto finish = [&](media::VideoRecordEvent::Error error, const char* uri) { callbacks.onFinished(error, {}, uri); callbacks = {}; };
        auto o = Made(kiln_recording_options_init);
        CHECK(o.size == sizeof(o) && !o.gallery && !o.descriptor.set);
        char filename[] = "one.mp4";
        std::uint8_t bytes[] = { 1, 2, 3 };
        std::vector<kiln_gallery_value> values(6, Made(kiln_gallery_value_init));
        values[0].column = "_display_name"; values[0].kind = KILN_GALLERY_VALUE_KIND_TEXT; values[0].text = filename;
        values[1].column = "null"; values[1].kind = KILN_GALLERY_VALUE_KIND_NULL;
        values[2].column = "pending"; values[2].kind = KILN_GALLERY_VALUE_KIND_BOOL; values[2].i64 = 1;
        values[3].column = "duration"; values[3].kind = KILN_GALLERY_VALUE_KIND_I64; values[3].i64 = 99;
        values[4].column = "real"; values[4].kind = KILN_GALLERY_VALUE_KIND_F64; values[4].f64 = 2.5;
        values[5].column = "blob"; values[5].kind = KILN_GALLERY_VALUE_KIND_BYTES; values[5].bytes = bytes; values[5].bytes_count = sizeof(bytes);
        auto gallery = Made(kiln_gallery_entry_init);
        gallery.values = values.data();
        gallery.values_count = values.size();
        auto location = Made(kiln_recording_location_init);
        location.latitude = 9;
        location.longitude = -18;
        o.gallery = &gallery;
        o.location = &location;
        o.with_sound = o.muted = true;
        o.max_bytes = 60200;
        o.max_duration_ms = 3000;
        const auto shared = kiln_camera_start_recording(camera, &o, listen);
        filename[0] = 'n';
        bytes[0] = 0;
        CHECK(shared && starts == 1 && config.mediaStore.has_value());
        if (config.mediaStore) {
            CHECK(config.mediaStore->collectionUri == "content://media/external/video/media");
            const std::vector<std::pair<std::string, media::MediaStoreOutputOptions::Value>> expected{
                { "_display_name", std::string("one.mp4") }, { "null", std::monostate{} }, { "pending", true },
                { "duration", std::int64_t(99) }, { "real", 2.5 }, { "blob", std::vector<std::uint8_t>{ 1, 2, 3 } },
            };
            CHECK(config.mediaStore->contentValues == expected);
        }
        CHECK((config.location == media::RecordingLocation{ 9, -18 } && config.audio && config.muted));
        CHECK(config.fileSizeLimitBytes == 60200 && config.durationLimitMs == 3000);
        kiln_recording_stop(shared);
        CHECK(stops == 1 && event.finalized == 0 && event.dropped == 0);
        finish(media::VideoRecordEvent::Error::None, "content://media/external/video/media/1");
        CHECK(event.finalized == 1 && event.dropped == 1 && event.error == 0 && event.uri == "content://media/external/video/media/1");
        CHECK(!kiln_recording_is_active(shared));

        o = Made(kiln_recording_options_init);
        o.descriptor = { true, 42 };   // borrowed; this host records the options without touching it
        CHECK(kiln_camera_start_recording(camera, &o, listen) && starts == 2 && config.fileDescriptor == 42 && !config.location);
        finish(media::VideoRecordEvent::Error::DurationLimitReached, "");
        CHECK(event.finalized == 2 && event.dropped == 2 && event.error == KILN_VIDEO_RECORD_EVENT_ERROR_DURATION_LIMIT_REACHED && event.uri.empty());

        o = Made(kiln_recording_options_init);
        o.file = "retained.mp4";
        o.persistent = true;
        const auto retained = kiln_camera_start_recording(camera, &o, listen);
        CHECK(retained && config.file == "retained.mp4" && config.persistent && kiln_recording_is_persistent(retained));
        CHECK(!*kiln_recording_detach(retained) && !*kiln_recording_attach(retained, camera));
        CHECK((bound == std::vector<std::uint64_t>{ 0, 1 }));
        finish(media::VideoRecordEvent::Error::None, "retained.mp4");
        CHECK(event.finalized == 3 && event.dropped == 3 && event.uri == "retained.mp4");
    }
    media::SetCameraHost({});
}

TEST(CApiPlayerPlaylistAndTracks) {
    Harness h;
    h.Run(capi_playlist);
    h.Pump();
    const kiln_player_state& s = capi_playlist_state;
    CHECK(s.item_count == 2 && s.item_index == 0 && std::string(s.item_id) == "a" && std::string(s.title) == "First");
    CHECK(s.repeat_mode == KILN_REPEAT_MODE_ALL && s.speed == 1.5f && s.has_next_item && std::string(s.subtitles).empty());
    CHECK(!s.is_live && !s.is_dynamic && !s.live_offset_ms.set && s.position_ms == 0);   // a file: not live
    CHECK(std::string(capi_playlist_tracks) == "1: s0 text de supported");
}

namespace {
    std::string kppTracks;
    void KppPlaylist(void*) {
        const auto player = kpp::remember_player();
        static bool set = false;
        if (!set) {
            set = true;
            player.set_items({ kpp::MediaItem().uri("asset:///a.mp4").subtitles({ kpp::MediaItemSubtitleConfiguration().uri("a.srt").language("fr").label("Français") }) }, 0, 0);
            player.set_speed(2, 1);
            player.set_track_selection(kpp::TrackSelectionParameters().disabled_track_types({ KILN_TRACK_TYPE_TEXT }));
        }
        const auto tracks = player.tracks();
        kppTracks = std::to_string(tracks.count());
        if (tracks.count() == 1) kppTracks += " " + tracks.format(0, 0).label() + (tracks.is_track_supported(0, 0) ? " supported" : "") + (tracks.is_track_selected(0, 0) ? " selected" : "");
    }
}
TEST(KppPlayerTracks) {
    Harness h;
    h.Run(KppPlaylist);
    h.Pump();
    CHECK(kppTracks == "1 Français supported");
}

TEST(CApiPlayerItemsKeepTheirLicences) {
    struct Engine final : media::PlayerEngine {
        std::vector<media::EngineLoad>& loads;
        explicit Engine(std::vector<media::EngineLoad>& out) : loads(out) {}
        void Load(media::EngineLoad load) override { loads.push_back(std::move(load)); }
        void SetPlayWhenReady(bool) override {}
        void SeekTo(std::int64_t) override {}
        void SetRepeat(bool) override {}
        void SetVolume(float) override {}
        void SetSurface(ui::PlatformSurface) override {}
    };
    std::vector<media::EngineLoad> loads;
    struct Reset { ~Reset() { media::SetPlayerEngineFactory({}); } } reset;
    media::SetPlayerEngineFactory([&] { return std::make_unique<Engine>(loads); });
    Harness h;
    h.Run(+[](void*) {
        auto* player = kiln_remember_player(KILN_HERE);
        static bool set = false;
        if (std::exchange(set, true)) return;
        char url[] = "https://licenses.example.test/play";
        char value[] = "fixture";
        auto header = Made(kiln_license_header_init);
        header.name = "X-Test";
        header.value = value;
        auto license = Made(kiln_license_init);
        license.scheme = "clearkey";
        license.url = url;
        license.headers = &header;
        license.headers_count = 1;
        license.force_url = true;
        std::uint8_t keyId[]{ 9, 8, 7 };
        auto kept = Made(kiln_license_init);
        kept.scheme = "clearkey";
        kept.key_set_id = keyId;
        kept.key_set_id_count = sizeof(keyId);
        auto many = license;
        many.multi_session = true;
        std::vector<kiln_media_item> items(4, Made(kiln_media_item_init));
        items[0].uri = "asset:///encrypted.mp4";
        items[0].license = &license;
        items[1].uri = "asset:///clear.mp4";
        items[2].uri = "asset:///offline.mp4";
        items[2].license = &kept;
        items[3].uri = "asset:///multi-session.mp4";
        items[3].license = &many;
        kiln_player_set_items(player, items.data(), items.size(), 0, 0);
        url[0] = value[0] = '?';
        keyId[0] = 0;
        kiln_player_prepare(player);
        for (int i = 1; i < 4; ++i) kiln_player_seek_to_item(player, i, 0);
    });
    h.Pump();
    std::map<std::string, std::optional<media::MediaItem::DrmConfiguration>> by;
    for (const auto& load : loads) by[load.uri] = load.drmConfiguration;
    const auto& online = by["asset:///encrypted.mp4"];
    CHECK(online && online->scheme == media::stream::kClearkeyUuid && online->licenseUri == "https://licenses.example.test/play" && online->forceDefaultLicenseUri);
    CHECK(online && !online->multiSession && !online->offlineLicenseKeySetId);
    CHECK((online && online->licenseRequestHeaders == std::vector<std::pair<std::string, std::string>>{ { "X-Test", "fixture" } }));
    CHECK(by.contains("asset:///clear.mp4") && !by["asset:///clear.mp4"]);
    CHECK((by["asset:///offline.mp4"] && by["asset:///offline.mp4"]->offlineLicenseKeySetId == std::vector<std::uint8_t>{ 9, 8, 7 }));
    CHECK(by["asset:///multi-session.mp4"] && by["asset:///multi-session.mp4"]->multiSession);
}

namespace {
    std::vector<std::string> kppSpeech;
    void KppSpeech(void*) {
        const auto speaker = kpp::remember_text_to_speech();
        const auto recognizer = kpp::remember_speech_recognizer(kpp::SpeechRecognizerEvents().on_error([](kiln_recognition_error e) { kppSpeech.push_back("rec " + std::to_string(int(e))); }), false);
        if (speaker.status() == KILN_TTS_STATUS_FAILED && kppSpeech.empty()) kppSpeech.push_back("no engine");
        if (kppSpeech.size() == 1) recognizer.start();
    }
}

TEST(CApiSpeech) {
    capi_live_callbacks = 0;
    capi_speech_log[0] = 0;
    int ttsId = 0, recId = 0;
    std::vector<std::string> said;
    speech::SetTtsHost({ .create = [&](int id, const std::string&) { ttsId = id; },
                         .speak = [&](int, const std::string& text, const std::string& uid, int, float, float) { said.push_back(text + "/" + uid); return 0; } });
    speech::SetRecognizerHost({ .create = [&](int id, bool) { recId = id; return true; }, .start = [](int, const speech::RecognitionOptions&) {} });
    {
        Harness h;
        h.Run(capi_speech);
        h.Pump();
        auto say = Made(kiln_speech_options_init);
        say.flush = true;
        say.id = "u1";
        CHECK(kiln_text_to_speech_speak(capi_tts, "hi", &say) && said.empty());
        speech::OnTtsStatus(ttsId, true);
        speech::OnTtsUtterance(ttsId, int(speech::TtsEvent::Done), "u1", 0, 0);
        CHECK(said == std::vector<std::string>{ "hi/u1" });
        auto listen = Made(kiln_speech_recognizer_options_init);
        listen.language = "en-US";
        listen.partial_results = true;
        kiln_speech_recognizer_start(capi_recognizer, &listen);
        speech::OnRecognitionEvent(recId, speech::RecognitionEvent::Results, 0, { .candidates = { "hello" } });
        CHECK_EQ(std::string(capi_speech_log), std::string("tts ready;tts done u1;heard hello;"));
        CHECK(!kiln_speech_recognizer_is_available(false));
    }
    CHECK(capi_live_callbacks == 0);
    {
        // kiln++: no engine, no service (the hosts have neither).
        speech::SetTtsHost({});
        speech::SetRecognizerHost({});
        Harness h;
        h.Run(KppSpeech);
        h.Pump();
        CHECK((kppSpeech == std::vector<std::string>{ "no engine", "rec " + std::to_string(KILN_RECOGNITION_ERROR_NOT_AVAILABLE) }) && !kpp::speech_recognizer_is_available(false));
    }
}

TEST(CApiGetUriForFile) {
    const char* u = kiln_file_uri("/tmp/a.txt", nullptr);
    CHECK(u && std::string(u) == "file:///tmp/a.txt");
    ui::SetFileProvider("app.kiln.fileprovider", { { "cache", "/tmp" } });
    u = kiln_file_uri("/tmp/x/a.txt", "A");
    CHECK(u && std::string(u) == "content://app.kiln.fileprovider/cache/x/a.txt?displayName=A");
    CHECK(kiln_file_uri("/etc/passwd", nullptr) == nullptr);
    CHECK(kpp::file_uri("/etc/passwd").empty());
    ui::SetFileProvider({}, {});
}

TEST(CApiApplicationLocales) {
    kiln_application_set_locales("fr-CA,fr");
    CHECK(std::string(kiln_application_locales()) == "fr-CA,fr");
    CHECK(kpp::application_locales() == "fr-CA,fr");
    kpp::application_set_locales("");
    CHECK(std::string(kiln_application_locales()).empty());
}

TEST(CApiAlarms) {
    std::vector<std::string> fired;
    kpp::alarm_register_handler("capi-alarm", [&](const char* name, const char* payload, int64_t) { fired.push_back(std::string(name) + ":" + payload); });
    kiln_alarm a{};
    a.name = "capi-alarm";
    a.trigger_at_ms = 0;   // already past: goes off at once
    a.kind = KILN_ALARM_WINDOW;
    a.window_length_ms = 1000;
    a.payload = "p";
    CHECK(kiln_alarm_can_schedule_exact() && kiln_alarm_schedule(&a));
    kiln::rt::Dispatcher::Main().RunPending();
    CHECK(fired == std::vector<std::string>{ "capi-alarm:p" } && !kpp::alarm_is_pending("capi-alarm"));
    CHECK(kpp::alarm_schedule("capi-alarm", INT64_MAX / 2, "later") && kiln_alarm_is_pending("capi-alarm"));
    kpp::alarm_cancel("capi-alarm");
    CHECK(!kiln_alarm_is_pending("capi-alarm") && fired.size() == 1);
}

TEST(CApiSecureStore) {
    kiln_secure_store* s = kiln_secure_store_open("capi-secure");
    CHECK(s && kiln_secure_store_open("capi-secure") == s && !kiln_secure_store_text(s, "k"));
    kiln_secure_store_set_text(s, "k", "v");
    CHECK(std::string(kiln_secure_store_text(s, "k")) == "v");
    const auto store = kpp::secure_store_open("capi-secure");
    CHECK(store.text("k") == std::optional<std::string>("v"));
    store.remove("k");
    CHECK(!store.text("k"));
    kiln_secure_store_clear(s);
}

namespace {
    // Leaves `with` where the next call's locals will be.
    [[gnu::noinline]] void DirtyStack(int with) {
        volatile unsigned char bytes[16384];
        for (auto& b : bytes) b = static_cast<unsigned char>(with);
    }
    // What a program with another version of a struct has around it: the library writes `size` bytes and no more.
    template<typename T>
    void CheckInitWritesOnly(size_t size, void (*init)(T*, size_t)) {
        alignas(T) unsigned char memory[sizeof(T) + 64];
        std::memset(memory, 0xA5, sizeof(memory));
        DirtyStack(0x11);
        init(reinterpret_cast<T*>(memory), size);
        size_t said = 0;
        std::memcpy(&said, memory, sizeof(said));
        CHECK_EQ(said, std::min(size, sizeof(T)));
        for (size_t i = sizeof(T); i < size; ++i) CHECK(memory[i] == 0);
        for (size_t i = size; i < sizeof(memory); ++i) CHECK(memory[i] == 0xA5);
        // The same values, whatever was on the stack: only the bytes between fields may differ.
        T now;
        DirtyStack(0x22);
        init(&now, sizeof(T));
        T then = now;
        std::memcpy(reinterpret_cast<char*>(&then) + sizeof(size_t), memory + sizeof(size_t), said - sizeof(size_t));
#if __has_builtin(__builtin_clear_padding)
        __builtin_clear_padding(&now);
        __builtin_clear_padding(&then);
        CHECK(std::memcmp(&then, &now, sizeof(T)) == 0);
#endif
    }
}

TEST(CApiInitWritesNoMoreThanTheCallersStructHas) {
    // Written by hand and generated; from an older header, this one and a newer one.
    for (size_t size : { offsetof(kiln_row_options, vertical_alignment), sizeof(kiln_row_options), sizeof(kiln_row_options) + 16 })
        CheckInitWritesOnly(size, kiln_row_options_init_sized);
    for (size_t size : { offsetof(kiln_camera_options, extension), sizeof(kiln_camera_options), sizeof(kiln_camera_options) + 16 })
        CheckInitWritesOnly(size, kiln_camera_options_init_sized);

    // Too short for even its size: nothing is written.
    kiln_row_options untouched;
    std::memset(&untouched, 0xA5, sizeof(untouched));
    kiln_row_options_init_sized(&untouched, 4);
    CHECK_EQ(untouched.size, size_t(0xA5A5A5A5A5A5A5A5));

    kiln_row_options row;
    kiln_row_options_init(&row);
    CHECK_EQ(row.size, sizeof(row));
}
