#include <optional>
#include "Check.h"

#include "kiln/net/Http.h"

#include "kiln/ui/AppDirectories.h"
#include <unistd.h>
#include <kiln/Function.h>
#include "FakeText.h"

#include <kiln/kiln_m3.hpp>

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
    extern kiln_track capi_playlist_track;
    extern size_t capi_playlist_tracks;
    void capi_playlist(void* user);
    void capi_speech(void* user);
    extern char capi_speech_log[256];
    extern kiln_tts* capi_tts;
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

TEST(CApiButtonElevationOverridesOneStateWithoutChangingDefaults) {
    kiln_m3_button_elevation defaults, custom;
    kiln_m3_button_elevation_init(&defaults);
    kiln_m3_button_elevation_init(&custom);
    kiln_m3_button_defaults_elevated_button_elevation(KILN_HERE, &defaults);
    kiln_m3_button_defaults_elevated_button_elevation_default_elevation(KILN_HERE, {}, { true, 9 }, {}, {}, {}, &custom);
    CHECK_EQ(custom.default_elevation, defaults.default_elevation);
    CHECK_EQ(custom.pressed_elevation, 9.0f);
    CHECK_EQ(custom.focused_elevation, defaults.focused_elevation);
    CHECK_EQ(custom.hovered_elevation, defaults.hovered_elevation);
    CHECK_EQ(custom.disabled_elevation, defaults.disabled_elevation);
}

TEST(CApiTextFieldDecoratorsComposeTheInnerFieldAndOwnTheContainer) {
    int containerDrops = 0;
    Harness h;
    h.composition.SetContent([&] {
        kpp::column().content([&] {
            auto* state = kiln_remember_text_field_state(KILN_HERE, "");
            for (bool outlined : { false, true }) {
                auto factory = outlined ? kiln_m3_outlined_text_field_defaults_decorator : kiln_m3_text_field_defaults_decorator;
                kiln_fn container{
                    [](void*) { kiln_basic_text(KILN_HERE, "Container", nullptr, nullptr, nullptr); },
                    &containerDrops,
                    [](void* p) { ++*static_cast<int*>(p); },
                };
                auto decorator = factory(KILN_HERE, state, nullptr, nullptr, container);
                CHECK(decorator.call && decorator.drop);
                if (decorator.call) {
                    decorator.call(decorator.user, KILN_FN([](void* p) {
                        const bool isOutlined = *static_cast<bool*>(p);
                        kiln_basic_text(KILN_HERE, "Inner", kiln_mod_test_tag(nullptr, isOutlined ? "outlined" : "filled"), nullptr, nullptr);
                    }, &outlined));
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
    kiln_m3_modal_wide_navigation_rail_properties properties;
    kiln_m3_modal_wide_navigation_rail_properties_init(&properties);
    properties.secure_policy = KILN_SECURE_FLAG_POLICY_SECURE_ON;
    properties.should_dismiss_on_back_press = false;
    kiln_m3_wide_navigation_rail_defaults_modal_expanded_properties(KILN_HERE, &properties);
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
            [](void*, kiln_m3_carousel_item_scope*, int32_t) { kiln_box(KILN_HERE, kiln_mod_size(nullptr, 100, 100), nullptr, {}); },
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
    CHECK(kiln_m3_carousel_state_is_scroll_in_progress(state));
    kiln_m3_carousel_state_scroll(state, kpp::fn<kiln_fn_task>([&](kiln_task*) { rejectedRan = true; }),
                                  KILN_MUTATE_PRIORITY_DEFAULT, kpp::fn<kiln_fn>([&] { ++rejectedDone; }));
    CHECK(!rejectedRan);
    CHECK_EQ(rejectedDone, 1);
    CHECK_EQ(done, 0);
    h.Frames(2);
    CHECK_EQ(consumed, 10.0f);
    CHECK_EQ(done, 1);
    CHECK(!kiln_m3_carousel_state_is_scroll_in_progress(state));
}

TEST(CApiScopedTaskDropsCallbacksForAMissingHandle) {
    int drops = 0;
    kiln_m3_slider_state_drag(nullptr, { [](void*, kiln_task*) { CHECK(false); }, &drops, [](void* p) { ++*static_cast<int*>(p); } },
                              { [](void*) { CHECK(false); }, &drops, [](void* p) { ++*static_cast<int*>(p); } });
    CHECK_EQ(drops, 2);
}

TEST(CApiChipElevationOverridesPreserveDependentDefaults) {
    kiln_m3_chip_elevation elevation;
    kiln_m3_chip_elevation_init(&elevation);
    kiln_m3_assist_chip_defaults_assist_chip_elevation_elevation(KILN_HERE, { true, 4 }, {}, {}, {}, { true, 0 }, {}, &elevation);
    CHECK_EQ(elevation.elevation, 4.0f);
    CHECK_EQ(elevation.pressed_elevation, 4.0f);
    CHECK_EQ(elevation.focused_elevation, 4.0f);
    CHECK_EQ(elevation.hovered_elevation, 4.0f);
    CHECK_EQ(elevation.dragged_elevation, 0.0f);
    CHECK_EQ(elevation.disabled_elevation, 4.0f);
}

TEST(CApiSearchAppBarColorDefaultsKeepExplicitTransparent) {
    Harness h;
    h.Run([](void*) {
        kiln_box(KILN_HERE, nullptr, nullptr, { [](void*) {
            kiln_m3_app_bar_with_search_colors defaults, colors;
            kiln_m3_app_bar_with_search_colors_init(&defaults);
            kiln_m3_app_bar_with_search_colors_init(&colors);
            kiln_m3_search_bar_defaults_app_bar_with_search_colors(KILN_HERE, &defaults);
            kiln_m3_search_bar_defaults_app_bar_with_search_colors_search_bar_colors(
                KILN_HERE, nullptr, KILN_COLOR_UNSPECIFIED, KILN_ARGB(0), KILN_COLOR_UNSPECIFIED,
                KILN_COLOR_UNSPECIFIED, KILN_ARGB(0xff123456), &colors);
            CHECK_EQ(colors.scrolled_search_bar_container_color, defaults.scrolled_search_bar_container_color);
            CHECK_EQ(colors.app_bar_container_color, KILN_ARGB(0));
            CHECK_EQ(colors.scrolled_app_bar_container_color, defaults.scrolled_app_bar_container_color);
            CHECK_EQ(colors.app_bar_navigation_icon_color, defaults.app_bar_navigation_icon_color);
            CHECK_EQ(colors.app_bar_action_icon_color, KILN_ARGB(0xff123456));
        }, nullptr, nullptr });
    });
}

TEST(CApiRadioButtonColorOverridesDistinguishTransparentFromUnspecified) {
    Harness h;
    h.Run([](void*) {
        kiln_m3_radio_button_colors defaults, colors;
        kiln_m3_radio_button_colors_init(&defaults);
        kiln_m3_radio_button_colors_init(&colors);
        kiln_m3_radio_button_defaults_colors(KILN_HERE, &defaults);
        kiln_m3_radio_button_defaults_colors_selected_color(KILN_HERE, KILN_COLOR_UNSPECIFIED, KILN_ARGB(0),
                                                           KILN_ARGB(0xff2300ab), KILN_COLOR_UNSPECIFIED, &colors);
        CHECK_EQ(colors.selected_color, defaults.selected_color);
        CHECK_EQ(colors.unselected_color, KILN_ARGB(0));
        CHECK_EQ(colors.disabled_selected_color, KILN_ARGB(0xff2300ab));
        CHECK_EQ(colors.disabled_unselected_color, defaults.disabled_unselected_color);
    });
}

TEST(CApiMenuColorOverridesKeepUnspecifiedRoles) {
    Harness h;
    h.Run([](void*) {
        kiln_m3_menu_item_colors defaults, colors;
        kiln_m3_menu_item_colors_init(&defaults);
        kiln_m3_menu_item_colors_init(&colors);
        kiln_m3_menu_defaults_item_colors(KILN_HERE, &defaults);
        kiln_m3_menu_defaults_item_colors_text_color(KILN_HERE, KILN_ARGB(0xff2300ab), KILN_COLOR_UNSPECIFIED, KILN_ARGB(0), KILN_COLOR_UNSPECIFIED,
                                                     KILN_COLOR_UNSPECIFIED, KILN_COLOR_UNSPECIFIED, &colors);
        CHECK_EQ(colors.text_color, KILN_ARGB(0xff2300ab));
        CHECK_EQ(colors.leading_icon_color, defaults.leading_icon_color);
        CHECK_EQ(colors.trailing_icon_color, KILN_ARGB(0));
        CHECK_EQ(colors.disabled_text_color, defaults.disabled_text_color);

        kiln_m3_selectable_menu_item_colors base, overrides, selectable;
        kiln_m3_selectable_menu_item_colors_init(&base);
        kiln_m3_selectable_menu_item_colors_init(&overrides);
        kiln_m3_selectable_menu_item_colors_init(&selectable);
        kiln_m3_menu_defaults_selectable_item_colors(KILN_HERE, &base);
        overrides.selected_container_color = KILN_ARGB(0xff00ff00);
        kiln_m3_menu_defaults_selectable_item_colors_overrides(KILN_HERE, &overrides, &selectable);
        CHECK_EQ(selectable.selected_container_color, KILN_ARGB(0xff00ff00));
        CHECK_EQ(selectable.text_color, base.text_color);
        CHECK_EQ(selectable.disabled_trailing_content_color, base.disabled_trailing_content_color);
    });
}

TEST(CApiToggleFabIconProgressLivesUntilTheModifierDetaches) {
    struct Progress {
        rt::State<float> value{ 0 };
        int drops = 0;
    } progress;
    Harness h;
    h.composition.SetContent([&] {
        kiln_box(KILN_HERE, nullptr, nullptr, { [](void* user) {
            auto* modifier = kiln_m3_toggle_floating_action_button_defaults_animate_icon_progress(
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

TEST(CApiFabElevationOverridesPreserveAbsentFieldsAndExplicitZero) {
    kiln_m3_floating_action_button_elevation elevation;
    kiln_m3_floating_action_button_elevation_init(&elevation);
    kiln_m3_floating_action_button_defaults_lowered_elevation_default_elevation(KILN_HERE, {}, {}, { true, 0 }, {}, &elevation);
    CHECK_EQ(elevation.default_elevation, 1.0f);
    CHECK_EQ(elevation.pressed_elevation, 1.0f);
    CHECK_EQ(elevation.focused_elevation, 0.0f);
    CHECK_EQ(elevation.hovered_elevation, 3.0f);
}

TEST(CApiCardElevationOverridesOnlyTheRequestedFields) {
    kiln_m3_card_elevation defaults, elevation;
    kiln_m3_card_elevation_init(&defaults);
    kiln_m3_card_elevation_init(&elevation);
    kiln_m3_card_defaults_outlined_card_elevation(KILN_HERE, &defaults);
    kiln_m3_card_defaults_outlined_card_elevation_default_elevation(KILN_HERE, { true, 5 }, {}, { true, 0 }, {}, {}, {}, &elevation);
    CHECK_EQ(elevation.default_elevation, 5.0f);
    CHECK_EQ(elevation.pressed_elevation, 5.0f);
    CHECK_EQ(elevation.focused_elevation, 0.0f);
    CHECK_EQ(elevation.hovered_elevation, 5.0f);
    CHECK_EQ(elevation.dragged_elevation, defaults.dragged_elevation);
    CHECK_EQ(elevation.disabled_elevation, defaults.disabled_elevation);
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
    capi_m3_show_snackbar();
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
    CHECK(reinterpret_cast<const void*>(kiln_m3_minimum_interactive_top_alignment_line()) == &material3::MinimumInteractiveTopAlignmentLine);
    CHECK(reinterpret_cast<const void*>(kiln_m3_minimum_interactive_left_alignment_line()) == &material3::MinimumInteractiveLeftAlignmentLine);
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
        if (kiln_m3_carousel_defaults_no_snap_fling_behavior(KILN_HERE)) ++made;
        kiln_m3_carousel_state* state = kiln_m3_remember_carousel_state(KILN_HERE, 0, kiln_m3_fn_to_int{ [](void*) -> int32_t { return 5; }, nullptr, nullptr });
        if (kiln_m3_carousel_defaults_single_advance_fling_behavior(KILN_HERE, state)) ++made;
        const auto spec = kpp::tween(64);
        if (kiln_m3_carousel_defaults_single_advance_fling_behavior_snap_animation_spec(KILN_HERE, state, spec)) ++made;
        kiln_decay_spec* decay = kiln_m3_top_app_bar_defaults_fling_animation_spec(KILN_HERE);
        if (kiln_m3_carousel_defaults_multi_browse_fling_behavior_decay_animation_spec(KILN_HERE, state, decay, spec)) ++made;
        if (kiln_m3_carousel_defaults_targeted_no_snap_fling_behavior(KILN_HERE)) ++made;
    });
    CHECK(made == 5);
    const auto padding = kiln_m3_carousel_defaults_content_padding();
    CHECK(padding.start == 0 && padding.top == 0 && padding.end == 0 && padding.bottom == 0);
}

TEST(CApiCarouselDispatchRawDeltaUpdatesThePagerWithoutStartingAScroll) {
    kiln_m3_carousel_state* state = nullptr;
    Harness h;
    h.composition.SetContent([&] {
        state = kiln_m3_remember_carousel_state(KILN_HERE, 0, { [](void*) -> int32_t { return 5; }, nullptr, nullptr });
        kiln_m3_horizontal_uncontained_carousel(KILN_HERE, state, 100, nullptr, {
            [](void*, kiln_m3_carousel_item_scope*, int32_t) { kiln_box(KILN_HERE, kiln_mod_size(nullptr, 100, 100), nullptr, {}); },
            nullptr, nullptr,
        }, nullptr);
    });
    h.Pump();
    if (!state) { CHECK(state != nullptr); return; }
    CHECK_EQ(kiln_m3_carousel_state_dispatch_raw_delta(state, 20), 20.0f);
    CHECK(!kiln_m3_carousel_state_is_scroll_in_progress(state));
    h.Pump();
    CHECK(kiln_pager_state_current_page_offset_fraction(kiln_m3_carousel_state_pager_state(state)) > 0);
}

TEST(CApiLazyVerticalGridPlacesItemsInColumnsWithFullLineSpans) {
    static kiln_lazy_grid_state* state;
    state = nullptr;
    Harness h;
    h.Run([](void*) {
        state = kiln_remember_lazy_grid_state(KILN_HERE, 0, 0);
        kpp::lazy_grid(kpp::Cells::fixed(4), [](kpp::LazyGridScope s) {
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
    CHECK(kiln_lazy_grid_state_first_visible_item_index(state) == 41);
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
        kiln_animated_visibility_state(KILN_HERE, state, NULL,
                                       KILN_FN([](void*) { kiln_box(KILN_HERE, kiln_mod_test_tag(kiln_mod_size(NULL, 10, 10), "shown"), NULL, KILN_FN(NULL, NULL)); }, NULL));
        kiln_m3_tooltip_state* tip = kiln_m3_remember_tooltip_state(KILN_HERE, true, false, NULL);
        tooltipTransition = kiln_m3_tooltip_state_transition(tip);
        tooltipVisible = kiln_m3_tooltip_state_is_visible(tip);
    });
    CHECK(state && !kiln_transition_state_current(state) && kiln_transition_state_is_idle(state));
    CHECK(!h.Has("shown"));
    kiln_transition_state_set_target(state, true);
    h.Pump();
    CHECK(kiln_transition_state_target(state));
    CHECK(h.Has("shown"));
    CHECK(!kiln_transition_state_is_idle(state));
    h.Frames(60);
    CHECK(kiln_transition_state_current(state) && kiln_transition_state_is_idle(state));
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
    CHECK(kiln_focus_requester_request_focus(second));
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
            kiln_canvas(KILN_HERE, kiln_mod_size(NULL, 30, 20), kiln_fn_draw{ [](void*, kiln_draw_scope* d) { canvasSize = kiln_draw_scope_size(d); }, nullptr, nullptr });
            // drawWithContent first: the drawBehind after it is part of its content.
            kiln_modifier* m = kiln_mod_draw_with_content(kiln_mod_size(NULL, 10, 10),
                kiln_fn_draw{ [](void*, kiln_draw_scope* d) {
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
            m = kiln_mod_draw_behind(m, kiln_fn_draw{ [](void*, kiln_draw_scope* d) {
                    ++innerDraws;
                    kiln_draw_rect(d, KILN_ARGB(0xff00ff00), kiln_offset{ 0, 0 }, kiln_draw_scope_size(d), NULL);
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
    static const kiln_text_layout_result* kept;
    static int layouts, m3Layouts;
    kept = nullptr;
    layouts = m3Layouts = 0;
    {
        Harness h;
        h.Run([](void*) {
            kpp::column().content([] {
                kiln_text_options o;
                kiln_text_options_init(&o);
                o.on_text_layout = kiln_fn_text_layout{ [](void*, const kiln_text_layout_result* l) {
                    ++layouts;
                    if (kept) kiln_text_layout_result_release(kept);
                    kept = kiln_text_layout_result_retain(l);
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
    kiln_text_layout_result_release(kept);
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
        kiln_inline_content icon{};
        icon.id = "icon";
        icon.width = kiln_text_unit{ 20, KILN_TEXT_UNIT_SP };
        icon.height = kiln_text_unit{ 10, KILN_TEXT_UNIT_SP };
        icon.vertical_align = KILN_PLACEHOLDER_CENTER;
        icon.content = kiln_fn_str{ [](void*, const char* alt) {
            alternate = alt;
            kiln_box(KILN_HERE, kiln_mod_test_tag(kiln_mod_fill_max_size(NULL, 1), "icon"), NULL, KILN_FN(NULL, NULL));
        }, nullptr, nullptr };
        kiln_text_options o;
        kiln_text_options_init(&o);
        o.inline_content = &icon;
        o.inline_content_count = 1;
        kpp::column().content([t, &o] {
            kiln_basic_text_annotated(KILN_HERE, t, NULL, NULL, &o);
        });
        kiln_annotated_string_release(t);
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
                KILN_FN([](void*) {
                    kiln_box(KILN_HERE, kiln_mod_test_tag(kiln_mod_layout_id(kiln_mod_size(NULL, 10, 20), "a"), "a"), NULL, KILN_FN(NULL, NULL));
                    kiln_box(KILN_HERE, kiln_mod_test_tag(kiln_mod_layout_id(kiln_mod_size(NULL, 30, 5), "b"), "b"), NULL, KILN_FN(NULL, NULL));
                }, NULL),
                kiln_fn_measure{ [](void*, kiln_measure_scope* s, kiln_measurable* const* ms, size_t n, kiln_int_constraints c) -> kiln_measure_result* {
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
                    return kiln_measure_scope_layout(s, w, hgt, kiln_fn_place{ [](void*, kiln_placement_scope* ps) {
                        int x = 0, y = 0;
                        for (size_t i = 0; i < count; ++i) {
                            kiln_place(ps, placed[i], x, y);
                            x += kiln_placeable_width(placed[i]);
                            y += kiln_placeable_height(placed[i]);
                        }
                    }, nullptr, nullptr });
                }, nullptr, nullptr });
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
                kiln_fn_layout_modifier{ [](void*, kiln_measure_scope* s, kiln_measurable* meas, kiln_int_constraints c) -> kiln_measure_result* {
                    kiln_int_constraints inner = c;
                    if (inner.max_width != INT32_MAX) inner.max_width -= 16;
                    if (inner.max_height != INT32_MAX) inner.max_height -= 16;
                    inner.min_width = inner.min_height = 0;
                    static kiln_placeable* p;
                    p = kiln_measurable_measure(meas, inner);
                    return kiln_measure_scope_layout(s, kiln_placeable_width(p) + 16, kiln_placeable_height(p) + 16,
                        kiln_fn_place{ [](void*, kiln_placement_scope* ps) { kiln_place(ps, p, 8, 8); }, nullptr, nullptr });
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
                type = kiln_intent_type(i);
                stream = kiln_intent_extra_string(i, "android.intent.extra.STREAM");
                text = kiln_intent_extra_string(i, "android.intent.extra.TEXT");
                clip = kiln_intent_clip_uri_count(i) == 1 ? kiln_intent_clip_uri(i, 0) : "";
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

TEST(CApiDirectoriesAndPreferences) {
    CHECK(std::string(kiln_files_dir()) == ui::FilesDir() && std::string(kiln_cache_dir()) == ui::CacheDir());
    const std::string dir = test::MakeTempDir("kiln-capi-prefs-");
    CHECK(!dir.empty());
    ui::SetAppDirectories(dir + "/f", dir + "/c", dir + "/n");
    static kiln_preferences* prefs;
    static std::string name;
    static int64_t count;
    static bool dark;
    prefs = kiln_preferences_open("capi");
    CHECK(prefs && kiln_preferences_open("capi") == prefs);
    {
        Harness h;
        auto compose = [](void*) {
            name = kiln_preferences_str(KILN_HERE, prefs, "name", "none");
            count = kiln_preferences_i64(KILN_HERE, prefs, "count", -1);
            dark = kiln_preferences_bool(KILN_HERE, prefs, "dark", false);
        };
        h.Run(compose);
        CHECK(name == "none" && count == -1 && !dark);
        kiln_preferences_set_str(prefs, "name", "Ada");
        kiln_preferences_set_i64(prefs, "count", 7);
        kiln_preferences_set_bool(prefs, "dark", true);
        for (int i = 0; i < 2000 && !dark; ++i) {
            h.Pump();
            usleep(1000);
        }
        CHECK(name == "Ada" && count == 7 && dark);
        kiln_preferences_remove(prefs, "name");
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
    kiln_fn_http done{};
    done.call = [](void*, const kiln_http_response* r) {
        ++calls;
        status = r->status;
        body.assign(r->body, r->body_size);
        const char* h = kiln_http_response_header(r, "x-seen");
        header = h ? h : "";
        error = r->error ? r->error : "";
    };
    done.drop = [](void*) { ++dropped; };
    auto pump = [](int want) {
        for (int i = 0; i < 2000 && (calls < want || dropped < want); ++i) {
            kiln::rt::Dispatcher::Main().RunPending();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    };
    const char* headers[] = { "X-Token", "abc" };
    kiln_http_request request{};
    request.size = sizeof request;
    request.url = "x";
    request.method = "POST";
    request.headers = headers;
    request.header_count = 1;
    request.body = "data";
    request.body_size = 4;
    CHECK(kiln_http_fetch(&request, done) != 0);
    pump(1);
    CHECK(calls == 1 && dropped == 1 && status == 201 && body == "POST:data" && header == "abc" && error.empty());
    request.url = "fail";
    kiln_http_fetch(&request, done);
    pump(2);
    CHECK(calls == 2 && dropped == 2 && status == 0 && error == "refused");
    // Cancelled before it ran: no callback, and the callback is dropped.
    request.url = "x";
    kiln_http_cancel(kiln_http_fetch(&request, done));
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
        CHECK(std::string(capi_camera_log) == "Requested zoomRatio 20 is not within valid range [1, 4];picture -1 /tmp/kiln-capi-camera.jpg;");
    }
    std::remove("/tmp/kiln-capi-camera.jpg");
    media::SetCameraHost({});
}

TEST(CApiAnalysisOptionsExposeBorrowedPlanesAndDropCallbacksOnce) {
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
    CHECK(kiln_camera_supports_private_analysis("camera") && !kiln_camera_supports_private_analysis("missing"));
    kiln_camera_analysis_options analysis;
    kiln_camera_analysis_options_init(&analysis);
    CHECK(analysis.size == sizeof(analysis) && analysis.format == KILN_CAMERA_ANALYSIS_YUV420 && analysis.queue_depth == 6);
    analysis.format = KILN_CAMERA_ANALYSIS_NV21;
    analysis.coordinates = KILN_CAMERA_ANALYSIS_SENSOR;
    analysis.backpressure = KILN_CAMERA_ANALYSIS_BLOCK_PRODUCER;
    analysis.queue_depth = 2;
    struct Counts { int frames = 0, drops = 0; } first, second;
    const auto callback = [](Counts& counts) -> kiln_fn_camera_analyzer {
        return { [](void* u, const kiln_camera_analysis_frame* f) {
            ++static_cast<Counts*>(u)->frames;
            CHECK(f->format == KILN_CAMERA_ANALYSIS_NV21 && f->timestamp_ns == 123 && f->width == 4 && f->height == 2);
            CHECK(f->plane_count == 3 && f->planes[1].data == f->planes[2].data + 1 && f->planes[2].pixel_stride == 2);
            CHECK(f->planes[2].size == 4 && f->planes[2].data[0] == 44 && f->planes[2].data[1] == 11);
            CHECK(f->rotation_degrees == 90 && f->crop_right == 4 && f->has_sensor_to_buffer && f->has_coordinate_transform);
        }, &counts, [](void* u) { ++static_cast<Counts*>(u)->drops; } };
    };
    Harness h;
    kiln_camera* camera = nullptr;
    h.composition.SetContent([&] { camera = kiln_remember_camera_with_analysis(KILN_HERE, "camera", nullptr, &analysis); });
    h.Pump();
    CHECK(camera && outputs.analysisFifoDepth == 2 && outputs.analysisSize.width == 640 && !outputs.privateAnalysis);
    kiln_camera_set_analysis_target_rotation(camera, 270);
    kiln_camera_set_analyzer(camera, callback(first));
    const std::uint8_t y[]{ 1, 2, 3, 4, 5, 6, 7, 8 }, u[]{ 11, 22 }, v[]{ 44, 55 };
    const media::ImageFrame native{ .width = 4, .height = 2,
        .planes = {{{ y, sizeof(y), 4, 1 }, { u, sizeof(u), 2, 1 }, { v, sizeof(v), 2, 1 }}}, .planeCount = 3, .timestampNs = 123 };
    session.onAnalysisFrame(native);
    CHECK(first.frames == 1 && first.drops == 0);
    kiln_camera_set_analyzer(camera, callback(second));
    CHECK(first.drops == 1 && second.drops == 0);
    session.onAnalysisFrame(native);
    CHECK(second.frames == 1);
    h.composition.SetContent([] {});
    h.Pump();
    session.onAnalysisFrame(native);
    CHECK(second.frames == 1 && second.drops == 1);
}

TEST(CApiCameraConstraintsCopyChoicesAndKeepTheLegacyCameraLayout) {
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
    kiln_camera_frame_rate_range ranges[]{{},{99,99}};
    CHECK(kiln_camera_frame_rate_ranges("0", nullptr, 0) == 2);
    CHECK(kiln_camera_frame_rate_ranges("0", ranges, 1) == 2);
    CHECK(ranges[0].minimum == 15 && ranges[0].maximum == 15 && ranges[1].minimum == 99);
    CHECK(kiln_camera_frame_rate_ranges("missing", ranges, 2) == 0);
    kiln_camera_session_constraints constraints;
    kiln_camera_session_constraints_init(&constraints);
    CHECK(constraints.size == sizeof(constraints) && !constraints.required && !constraints.preferred_count);
    kiln_camera_group_feature required{KILN_CAMERA_GROUP_FRAME_RATE, 15, 15};
    kiln_camera_group_feature preferred{KILN_CAMERA_GROUP_STABILIZATION, KILN_CAMERA_STABILIZATION_PREVIEW, 0};
    constraints.required = &required;
    constraints.required_count = 1;
    constraints.preferred = &preferred;
    constraints.preferred_count = 1;
    kiln_camera* camera = nullptr;
    Harness h;
    const auto content = [&] { camera = kiln_remember_camera_with_constraints(KILN_HERE, "0", nullptr, nullptr, nullptr, &constraints); };
    h.composition.SetContent(content);
    h.Pump();
    CHECK((camera && opens == 1 && request.targetFrameRate == std::pair{15,15}));
    size_t count = 0;
    kiln_camera_group_feature first{};
    CHECK(kiln_camera_get_selected_features(camera, &first, 1, &count) && count == 2);
    CHECK(first.kind == KILN_CAMERA_GROUP_FRAME_RATE && first.value == 15 && first.maximum_fps == 15);
    struct Counts { int calls = 0, drops = 0; } observed;
    const kiln_fn_camera_selected_features observer{
        .call = [](void* p, const kiln_camera_group_feature* features, size_t n) {
            ++static_cast<Counts*>(p)->calls;
            CHECK(n == 2 && features[1].kind == KILN_CAMERA_GROUP_STABILIZATION && features[1].value == KILN_CAMERA_STABILIZATION_PREVIEW);
        },
        .user = &observed,
        .drop = [](void* p) { ++static_cast<Counts*>(p)->drops; },
    };
    CHECK(kiln_camera_observe_selected_features(camera, observer) && !observed.calls && !observed.drops);
    h.Pump();
    CHECK(observed.calls == 1 && observed.drops == 1);
    CHECK(!kiln_camera_observe_selected_features(nullptr, observer) && observed.calls == 1 && observed.drops == 2);
    h.composition.SetContent(content);
    h.Pump();
    CHECK(opens == 1);
    required.value = required.maximum_fps = 30;
    h.composition.SetContent(content);
    h.Pump();
    CHECK((camera && opens == 2 && closes == 1 && request.targetFrameRate == std::pair{30,30}));
    constraints.preferred = &required;
    h.composition.SetContent(content);
    h.Pump();
    kiln_camera_state state{};
    kiln_camera_get_state(camera, &state);
    CHECK(camera && state.error == int(media::CameraState::Error::StreamConfig) && opens == 2 && closes == 2);
    constraints.preferred = &preferred;
    constraints.required = nullptr;
    h.composition.SetContent(content);
    h.Pump();
    CHECK(!camera && opens == 2);
    constraints.size = sizeof(size_t);
    h.composition.SetContent(content);
    h.Pump();
    CHECK(camera && opens == 3 && !request.targetFrameRate && !request.stabilization);
}

TEST(CApiCameraResolutionFilterIsOwnedAndReboundOnlyWhenItsRevisionChanges) {
    struct Reset { ~Reset() { media::SetCameraHost({}); } } reset;
    std::optional<media::CameraHost::Callbacks> events;
    media::CameraOutputs outputs;
    int opens = 0, filters = 0, drops = 0;
    media::SetCameraHost({
        .cameras = [] { return std::vector<media::CameraInfo>{{ .id = "0", .sensorOrientation = 90,
            .previewSizes = {{640,480}}, .jpegSizes = {{1600,1200},{640,480}} }}; },
        .open = [&](const auto&, auto callbacks) { events = std::move(callbacks); return std::uint64_t(++opens); },
        .configure = [&](auto, const auto& next, const auto&) { outputs = next; return true; },
        .close = [](auto) {},
    });
    struct Counts { int& filter; int& drop; } counts{filters, drops};
    kiln_camera_options camera;
    kiln_camera_options_init(&camera);
    camera.image_capture = true;
    kiln_camera_resolution_selector still{};
    still.filter = {
        .call = [](void* user, kiln_int_size* sizes, std::size_t count, std::int32_t rotation) -> std::size_t {
            ++static_cast<Counts*>(user)->filter;
            CHECK(count == 2 && rotation == 270);
            if (!count) return 0;
            sizes[0] = sizes[count - 1];
            return 1;
        },
        .user = &counts,
        .drop = [](void* user) { ++static_cast<Counts*>(user)->drop; },
    };
    const kiln_camera_resolution_selector defaultPreview{};
    const kiln_camera_resolution_options resolutions{ .preview = &defaultPreview, .still = &still, .target_rotation_degrees = 180 };
    {
        Harness harness;
        auto content = [&] {
            CHECK(kiln_remember_camera_with_resolutions(KILN_HERE, "0", &camera, nullptr, nullptr, nullptr, &resolutions));
        };
        harness.composition.SetContent(content);
        harness.Pump();
        if (!events || !events->onOpened) { CHECK(false); return; }
        events->onOpened();
        CHECK((opens == 1 && filters == 1 && drops == 0 && outputs.jpegSize == ui::IntSize{640,480}));
        harness.composition.SetContent(content);
        harness.Pump();
        CHECK(opens == 1 && filters == 1 && drops == 1);
        ++still.filter_revision;
        harness.composition.SetContent(content);
        harness.Pump();
        CHECK(opens == 2 && filters == 2 && drops == 2);
    }
    CHECK(drops == 3);
}

TEST(CApiStillDestinationsDropOwnedStreamsOnAnInvalidRequest) {
    struct Results { int writes = 0, drops = 0, final = 0, listenerDrops = 0; } actual;
    kiln_camera_still_destination stream{
        .kind = KILN_CAMERA_STILL_STREAM,
        .write = {
            .call = [](void* u, const uint8_t*, size_t) { ++static_cast<Results*>(u)->writes; return true; },
            .user = &actual,
            .drop = [](void* u) { ++static_cast<Results*>(u)->drops; },
        },
    };
    kiln_camera_still_destination invalid{.kind = KILN_CAMERA_STILL_MEDIA_STORE, .content_value_count = 1};
    kiln_camera_take_picture_to(nullptr, invalid, stream, 0, {
        .call = [](void* u, const kiln_camera_picture_event_with_dng* e, int32_t, kiln_camera_picture_crops) {
            CHECK(e && e->event.kind == KILN_CAMERA_PICTURE_FINISHED && e->event.error == int(media::ImageCaptureResult::Error::FileIo));
            ++static_cast<Results*>(u)->final;
        },
        .user = &actual,
        .drop = [](void* u) { ++static_cast<Results*>(u)->listenerDrops; },
    });
    CHECK(actual.writes == 0 && actual.drops == 1 && actual.final == 1 && actual.listenerDrops == 1);
}

TEST(CApiCameraViewPortReportsCropThroughTheOwnedPictureCallback) {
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
    kiln_camera* handle = nullptr;
    kiln_camera_options options;
    kiln_camera_options_init(&options);
    options.image_capture = true;
    const kiln_camera_view_port viewport{{1,1},0,KILN_CAMERA_VIEW_PORT_FILL_CENTER,false};
    harness.composition.SetContent([&] {
        handle = kiln_remember_camera_with_view_port(KILN_HERE, "0", &options, nullptr, nullptr, nullptr, nullptr, &viewport);
    });
    harness.Pump();
    CHECK(handle && events.onOpened);
    if (!handle || !events.onOpened) return;
    kiln_camera_resolution_info info{};
    CHECK(!kiln_camera_get_resolution_info(handle, KILN_CAMERA_RESOLUTION_OUTPUT_JPEG, 0, &info));
    CHECK(!kiln_camera_get_selected_video_quality(handle, nullptr));
    events.onOpened();
    CHECK(kiln_camera_get_resolution_info(handle, KILN_CAMERA_RESOLUTION_OUTPUT_JPEG, 0, &info));
    CHECK(info.size.width == 640 && info.size.height == 480 && info.crop.left == 80 && info.crop.top == 0 &&
          info.crop.right == 560 && info.crop.bottom == 480 && info.rotation_degrees == 0);
    CHECK(!kiln_camera_get_resolution_info(handle, KILN_CAMERA_RESOLUTION_OUTPUT_JPEG, 45, &info) && !info.crop.right);
    CHECK(!kiln_camera_set_still_crop_aspect_ratio(nullptr, 4, 5, 0));
    CHECK(!kiln_camera_set_still_crop_aspect_ratio(handle, 4, 0, 0));
    CHECK(kiln_camera_set_still_crop_aspect_ratio(handle, 4, 5, 0)); // the bound ViewPort still wins
    struct Counts { int final = 0, drop = 0; } counts;
    kiln_camera_take_picture_with_crop(handle, nullptr, nullptr, 0, {
        .call = [](void* p, const kiln_camera_picture_event_with_dng* result, int32_t, kiln_camera_crop_rect crop) {
            if (result->event.kind != KILN_CAMERA_PICTURE_FINISHED) return;
            ++static_cast<Counts*>(p)->final;
            CHECK(crop.left == 80 && crop.top == 0 && crop.right == 560 && crop.bottom == 480);
        },
        .user = &counts,
        .drop = [](void* p) { ++static_cast<Counts*>(p)->drop; },
    });
    harness.Pump();
    CHECK(counts.final == 1 && counts.drop == 1);
}

TEST(CApiCameraViewPortReturnsSeparateJpegAndRawCrops) {
    struct Reset { ~Reset() { media::SetCameraHost({}); } } reset;
    media::CameraHost::Callbacks events;
    media::SetCameraHost({
        .cameras = [] { return std::vector<media::CameraInfo>{{.id="0", .jpegSizes={{1920,1080}},
            .activeArray={0,0,800,600}, .rawSizes={{800,600}}, .rawJpegAvailable=true}}; },
        .configure = [](auto, const auto&, const auto&) { return true; },
        .close = [](auto) {},
        .openRaw = [&](const auto&, auto callbacks) { events = std::move(callbacks); return std::uint64_t(1); },
        .captureRaw = [](auto, const auto&, int, int, auto callbacks) {
            callbacks.onFinished({'I','I',42,0}, {0xff,0xd8,0xff,0xc0,0,8,8,4,56,7,128,0,0xff,0xd9}, {});
        },
        .encodeJpeg = [](const auto&, int) { return std::vector<std::uint8_t>{}; },
    });
    Harness harness;
    kiln_camera* handle = nullptr;
    kiln_camera_options options;
    kiln_camera_options_init(&options);
    options.image_capture = true;
    options.image_capture_format = KILN_CAMERA_CAPTURE_RAW_JPEG;
    const kiln_camera_view_port viewport{{1,1},0,KILN_CAMERA_VIEW_PORT_FILL_CENTER,false};
    harness.composition.SetContent([&] {
        handle = kiln_remember_camera_with_view_port(KILN_HERE, "0", &options, nullptr, nullptr, nullptr, nullptr, &viewport);
    });
    harness.Pump();
    CHECK(handle && events.onOpened);
    if (!handle || !events.onOpened) return;
    events.onOpened();
    struct Counts { int final = 0, drop = 0; } counts;
    kiln_camera_take_picture_with_crops(handle, nullptr, nullptr, 0, {
        .call = [](void* p, const kiln_camera_picture_event_with_dng* result, int32_t, kiln_camera_picture_crops crops) {
            if (result->event.kind != KILN_CAMERA_PICTURE_FINISHED) return;
            ++static_cast<Counts*>(p)->final;
            CHECK(result->event.error == -1 && result->event.jpeg_size == 14 && result->dng_size == 4);
            CHECK(crops.jpeg.left == 420 && crops.jpeg.top == 0 && crops.jpeg.right == 1500 && crops.jpeg.bottom == 1080);
            CHECK(crops.raw.left == 175 && crops.raw.top == 75 && crops.raw.right == 625 && crops.raw.bottom == 525);
        },
        .user = &counts,
        .drop = [](void* p) { ++static_cast<Counts*>(p)->drop; },
    });
    harness.Pump();
    CHECK(counts.final == 1 && counts.drop == 1);
}

TEST(CApiVideoOnlyGroupUsesTheStandaloneEncoderAndDefaultRate) {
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
    kiln_camera_options options;
    kiln_camera_options_init(&options);
    options.video_capture = true;
    kiln_camera_session_constraints group;
    kiln_camera_session_constraints_init(&group);
    kiln_camera_group_feature feature{KILN_CAMERA_GROUP_HLG10, 0, 0};
    group.required = &feature;
    group.required_count = 1;
    Harness h;
    kiln_camera* camera = nullptr;
    const auto content = [&] { camera = kiln_remember_video_camera_with_constraints(KILN_HERE, "0", &options, &group); };
    h.composition.SetContent(content);
    h.Pump();
    kiln_camera_state state{};
    kiln_camera_get_state(camera, &state);
    CHECK(camera && !queries && !opens && state.error == int(media::CameraState::Error::StreamConfig));
    group.required_count = 0;
    group.preferred = &feature;
    group.preferred_count = 1;
    h.composition.SetContent(content);
    h.Pump();
    CHECK(camera && queries == 1 && opens == 1);
    feature.value = 1;
    h.composition.SetContent(content);
    h.Pump();
    CHECK(!camera && queries == 1 && opens == 1);
}

TEST(CApiConfiguredCameraKeepsAnalysisAndReportsActualStabilization) {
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
    CHECK(kiln_camera_supports_stabilization("camera", KILN_CAMERA_STABILIZATION_PREVIEW));
    CHECK(!kiln_camera_supports_stabilization("missing", KILN_CAMERA_STABILIZATION_VIDEO));
    CHECK(!kiln_camera_supports_stabilization("camera", 123));
    kiln_camera_options options;
    kiln_camera_options_init(&options);
    options.video_capture = true;
    kiln_camera_analysis_options analysis;
    kiln_camera_analysis_options_init(&analysis);
    kiln_camera_session_features features;
    kiln_camera_session_features_init(&features);
    CHECK(features.size == sizeof(features) && features.analysis_pixel_shift == KILN_CAMERA_FEATURE_DEFAULT);
    features.preview_stabilization = KILN_CAMERA_FEATURE_ENABLED;
    features.video_stabilization = KILN_CAMERA_FEATURE_ENABLED;
    features.analysis_pixel_shift = KILN_CAMERA_FEATURE_ENABLED;
    Harness h;
    kiln_camera* camera = nullptr;
    std::vector<int32_t> observed;
    auto content = [&] {
        camera = kiln_remember_configured_camera(KILN_HERE, "camera", &options, &analysis, &features);
        int32_t mode = -1;
        kiln_camera_get_stabilization(camera, &mode);
        observed.push_back(mode);
    };
    h.composition.SetContent(content);
    h.Pump();
    CHECK(camera && opens == 1 && outputs.analysisSize.width == 640 && request.stabilization == media::StabilizationMode::Preview);
    int32_t actual = -1;
    CHECK(!kiln_camera_get_stabilization(camera, &actual) && actual == -1);
    session.onResult({ .stabilization = media::StabilizationMode::Off });
    CHECK(kiln_camera_get_stabilization(camera, &actual) && actual == KILN_CAMERA_STABILIZATION_OFF);
    h.Pump();
    CHECK(observed.back() == KILN_CAMERA_STABILIZATION_OFF);
    std::uint8_t sample = 0;
    kiln_camera_set_analyzer(camera, { [](void* out, const kiln_camera_analysis_frame* frame) {
        *static_cast<std::uint8_t*>(out) = frame->planes[0].data[0];
    }, &sample, nullptr });
    const std::uint8_t y[]{ 1, 7 }, u[]{ 2 }, v[]{ 3 };
    session.onAnalysisFrame({ .width = 2, .height = 1,
        .planes = {{{ y, sizeof(y), 2, 1 }, { u, sizeof(u), 1, 1 }, { v, sizeof(v), 1, 1 }}}, .planeCount = 3 });
    CHECK(sample == 7);
    h.composition.SetContent(content);
    h.Pump();
    CHECK(opens == 1 && closes == 0);
    const auto old = session;
    features.video_stabilization = KILN_CAMERA_FEATURE_DISABLED;
    observed.clear();
    h.composition.SetContent(content);
    h.Pump();
    CHECK(opens == 2 && closes == 1 && request.stabilization == media::StabilizationMode::Off);
    CHECK(!observed.empty() && std::ranges::all_of(observed, [](int32_t mode) { return mode == -1; }));
    old.onResult({ .stabilization = media::StabilizationMode::Preview });
    CHECK(!kiln_camera_get_stabilization(camera, nullptr));
    features.size = sizeof(size_t); // An older options prefix keeps all feature defaults.
    h.composition.SetContent(content);
    h.Pump();
    CHECK(opens == 3 && closes == 2 && !request.stabilization && outputs.analysisSize.width == 640);
    features.size = sizeof(features);
    features.preview_stabilization = 99;
    h.composition.SetContent(content);
    h.Pump();
    CHECK(!camera && opens == 3);
}

TEST(CApiScreenFlashReadinessIsOneShotAndDoesNotRetainReplacedUi) {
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
    struct Light { int applies = 0, clears = 0, drops = 0; std::uint64_t token = 0; } first, second;
    const auto callback = [](Light& light) -> kiln_fn_camera_screen_flash {
        return { [](void* user, int32_t event, int64_t deadline, uint64_t token) {
            auto& light = *static_cast<Light*>(user);
            if (event == KILN_CAMERA_SCREEN_FLASH_APPLY) {
                CHECK(deadline > 0 && token != 0);
                ++light.applies;
                light.token = token;
            } else {
                CHECK(event == KILN_CAMERA_SCREEN_FLASH_CLEAR && !deadline && !token);
                ++light.clears;
            }
        }, &light, [](void* user) { ++static_cast<Light*>(user)->drops; } };
    };
    Harness h;
    kiln_camera* camera = nullptr;
    h.composition.SetContent([&] { camera = kiln_remember_camera(KILN_HERE, "front", true, 1, KILN_CAMERA_FLASH_OFF); });
    h.Pump();
    kiln_camera_set_screen_flash(camera, callback(first));
    kiln_camera_set_flash_mode(camera, KILN_CAMERA_FLASH_SCREEN);
    kiln_camera_take_picture_with_events(camera, nullptr, 0, {});
    kiln_camera_take_picture_with_events(camera, nullptr, 0, {});
    CHECK(first.applies == 1 && !first.clears && !triggers);
    kiln_camera_set_screen_flash(camera, callback(second));
    CHECK(first.drops == 0 && second.applies == 0);
    std::thread worker([token = first.token] {
        kiln_camera_screen_flash_ready(token);
        kiln_camera_screen_flash_ready(token);
    });
    worker.join();
    h.Pump();
    CHECK(triggers == 1 && pictures == 0);
    session.onResult({ .aeState = media::kAeStateConverged, .awbState = media::kAwbStateConverged, .requestRevision = request.revision });
    CHECK(pictures == 1 && first.clears == 1 && first.drops == 1 && second.applies == 1);
    CHECK(second.token && second.token != first.token);
    kiln_camera_screen_flash_ready(first.token);
    h.Pump();
    CHECK(triggers == 1);
    kiln_camera_set_screen_flash(camera, {});
    CHECK(second.drops == 0);
    h.composition.SetContent([] {});
    h.Pump();
    CHECK(second.clears == 1 && second.drops == 1);
    kiln_camera_screen_flash_ready(second.token);
    h.Pump();
    CHECK(triggers == 1 && pictures == 1);
}

TEST(CApiRawCameraReportsDngWithoutChangingLegacyPictureEvents) {
    struct Reset { ~Reset() { media::SetCameraHost({}); } } reset;
    media::SetCameraHost({
        .cameras = [] { return std::vector<media::CameraInfo>{ {
            .id = "raw", .jpegSizes = { { 640, 480 } }, .rawSizes = { { 1800, 1350 } }, .rawJpegAvailable = true,
        } }; },
        .configure = [](std::uint64_t, const media::CameraOutputs& outputs, const media::CameraRequest&) {
            CHECK((outputs.rawSize == ui::IntSize{ 1800, 1350 } && outputs.jpegSize == ui::IntSize{ 640, 480 }));
            return true;
        },
        .close = [](std::uint64_t) {},
        .openRaw = [](const std::string&, media::CameraHost::Callbacks callbacks) {
            rt::Dispatcher::Main().Post(std::move(callbacks.onOpened));
            return std::uint64_t(1);
        },
        .captureRaw = [](std::uint64_t, const media::CameraRequest&, int, int, media::CameraHost::RawCallbacks callbacks) {
            if (callbacks.onStarted) callbacks.onStarted();
            callbacks.onFinished({ 'I', 'I', 42, 0 }, { 0xFF, 0xD8 }, {});
        },
    });
    int discovered = 0;
    CHECK(kiln_camera_query_raw_capabilities("raw", { [](void* user, const kiln_camera_raw_capabilities* c) {
        ++*static_cast<int*>(user);
        CHECK(c->simultaneous_jpeg && c->raw.count == 1 && c->raw.items && c->raw.items[0].width == 1800);
    }, &discovered, nullptr }));
    CHECK(discovered == 1 && !kiln_camera_query_raw_capabilities("missing", {}));
    Harness h;
    kiln_camera* camera = nullptr;
    h.composition.SetContent([&] {
        kiln_camera_options options;
        kiln_camera_options_init(&options);
        options.image_capture = true;
        options.image_capture_format = KILN_CAMERA_CAPTURE_RAW_JPEG;
        camera = kiln_remember_camera_with_options(KILN_HERE, "raw", &options);
    });
    h.Pump();
    CHECK(camera != nullptr);
    struct Events { int starts = 0, finishes = 0, drops = 0; } modern, legacy;
    kiln_camera_take_picture_with_dng(camera, nullptr, nullptr, 0, { [](void* user, const kiln_camera_picture_event_with_dng* e) {
        auto& state = *static_cast<Events*>(user);
        if (e->event.kind == KILN_CAMERA_PICTURE_STARTED) ++state.starts;
        if (e->event.kind != KILN_CAMERA_PICTURE_FINISHED) return;
        ++state.finishes;
        CHECK(e->event.error == -1 && e->event.format == KILN_CAMERA_CAPTURE_RAW_JPEG && state.starts == 1);
        CHECK(e->event.jpeg_size == 2 && e->event.jpeg && e->event.jpeg[1] == 0xD8);
        CHECK(e->dng_size == 4 && e->dng && e->dng[2] == 42);
    }, &modern, [](void* user) { ++static_cast<Events*>(user)->drops; } });
    kiln_camera_take_picture_with_events(camera, nullptr, 0, { [](void* user, const kiln_camera_picture_event* e) {
        auto& state = *static_cast<Events*>(user);
        if (e->kind == KILN_CAMERA_PICTURE_STARTED) ++state.starts;
        if (e->kind != KILN_CAMERA_PICTURE_FINISHED) return;
        ++state.finishes;
        CHECK(e->error == -1 && e->jpeg_size == 2 && e->jpeg && e->jpeg[0] == 0xFF);
    }, &legacy, [](void* user) { ++static_cast<Events*>(user)->drops; } });
    CHECK(modern.starts == 1 && modern.finishes == 1 && modern.drops == 1);
    CHECK(legacy.starts == 1 && legacy.finishes == 1 && legacy.drops == 1);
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
        h.composition.SetContent([&] { camera = kiln_remember_video_camera(KILN_HERE, "0", false, true); });
        h.Pump();
        CHECK(camera != nullptr);
        struct Event {
            int finalized = 0, dropped = 0;
            int error = -1;
            std::string uri;
        } event;
        kiln_fn_record_event listen{
            [](void* user, const kiln_record_event* e) {
                if (e->type != int(media::VideoRecordEvent::Type::Finalize)) return;
                auto& result = *static_cast<Event*>(user);
                ++result.finalized;
                result.error = e->error;
                result.uri = e->uri;
            }, &event, [](void* user) { ++static_cast<Event*>(user)->dropped; },
        };
        kiln_recording_options o;
        kiln_recording_options_init(&o);
        CHECK(o.size == sizeof(o) && o.destination == KILN_RECORDING_FILE && o.descriptor == -1);
        char filename[] = "one.mp4";
        std::uint8_t bytes[] = { 1, 2, 3 };
        const kiln_media_store_value fields[] = {
            { .column = "_display_name", .kind = KILN_MEDIA_STORE_STRING, .string = filename },
            { .column = "null", .kind = KILN_MEDIA_STORE_NULL },
            { .column = "pending", .kind = KILN_MEDIA_STORE_BOOL, .integer = 1 },
            { .column = "duration", .kind = KILN_MEDIA_STORE_INTEGER, .integer = 99 },
            { .column = "real", .kind = KILN_MEDIA_STORE_REAL, .real = 2.5 },
            { .column = "blob", .kind = KILN_MEDIA_STORE_BLOB, .bytes = bytes, .byte_count = sizeof(bytes) },
        };
        o.destination = KILN_RECORDING_MEDIA_STORE;
        o.content_values = fields;
        o.content_value_count = std::size(fields);
        o.has_location = o.with_audio = o.initial_muted = true;
        o.latitude = 9;
        o.longitude = -18;
        o.file_size_limit_bytes = 60200;
        o.duration_limit_ms = 3000;
        auto* shared = kiln_camera_start_recording_with_options(camera, &o, listen);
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
        callbacks.onFinished(media::VideoRecordEvent::Error::None, {}, "content://media/external/video/media/1");
        kiln_recording_free(shared);
        callbacks = {};
        CHECK(event.finalized == 1 && event.dropped == 1 && event.error == 0 && event.uri == "content://media/external/video/media/1");

        kiln_recording_options_init(&o);
        o.destination = KILN_RECORDING_DESCRIPTOR;
        o.descriptor = 42;   // borrowed; this host records the options without touching it
        auto* borrowed = kiln_camera_start_recording_with_options(camera, &o, listen);
        CHECK(borrowed && starts == 2 && config.fileDescriptor == 42 && !config.location);
        callbacks.onFinished(media::VideoRecordEvent::Error::DurationLimitReached, {}, {});
        kiln_recording_free(borrowed);
        callbacks = {};
        CHECK(event.finalized == 2 && event.dropped == 2 && event.error == 9 && event.uri.empty());

        // Both the existing path-only ABI and malformed-option callback ownership stay intact.
        auto* old = kiln_camera_start_recording(camera, "legacy.mp4", false, 0, 1000, 0, listen);
        CHECK(old && starts == 3 && config.file == "legacy.mp4" && config.durationLimitMs == 1000);
        callbacks.onFinished(media::VideoRecordEvent::Error::None, {}, "legacy.mp4");
        kiln_recording_free(old);
        callbacks = {};
        CHECK(event.finalized == 3 && event.dropped == 3 && event.uri == "legacy.mp4");
        o.destination = KILN_RECORDING_MEDIA_STORE;
        o.content_value_count = 1;
        CHECK(kiln_camera_start_recording_with_options(camera, &o, listen) == nullptr);
        CHECK(kiln_camera_start_recording_with_options(nullptr, &o, listen) == nullptr);
        CHECK(event.finalized == 3 && event.dropped == 5 && starts == 3 && stops == 1);

        kiln_recording_options_init(&o);
        o.file = "retained.mp4";
        auto* retained = kiln_camera_start_persistent_recording(camera, &o, listen);
        CHECK(retained && config.persistent && kiln_recording_is_persistent(retained));
        CHECK(kiln_recording_detach_source(retained));
        CHECK(kiln_recording_bind_source(retained, camera));
        CHECK((bound == std::vector<std::uint64_t>{ 0, 1 }));
        callbacks.onFinished(media::VideoRecordEvent::Error::None, {}, "retained.mp4");
        kiln_recording_free(retained);
        callbacks = {};
        CHECK(event.finalized == 4 && event.dropped == 6 && event.uri == "retained.mp4");
    }
    media::SetCameraHost({});
}

TEST(CApiPlayerPlaylistAndTracks) {
    {
        Harness h;
        h.Run(capi_playlist);
        h.Pump();
        const kiln_player_state& s = capi_playlist_state;
        CHECK(s.media_item_count == 2 && s.current_media_item_index == 0 && std::string(s.current_media_id) == "a" && std::string(s.title) == "First");
        CHECK(s.repeat_mode == KILN_REPEAT_ALL && s.playback_speed == 1.5f && s.has_next_media_item && std::string(s.cues).empty());
        CHECK(!s.is_live && !s.is_dynamic && s.live_offset_ms == -1 && s.position_ms == 0);   // a file: not live
        CHECK(capi_playlist_tracks == 1 && std::string(capi_playlist_track.group_id) == "s0" && capi_playlist_track.type == 3
              && std::string(capi_playlist_track.language) == "de" && capi_playlist_track.supported);
    }
}

namespace {
    std::vector<kpp::Player::Track> kppTracks;
    void KppPlaylist(void*) {
        kpp::Player player;
        static bool set = false;
        if (!set) {
            set = true;
            kiln_subtitle sub{ "a.srt", nullptr, "fr", "Français", 0, 0 };
            kiln_media_item item;
            kiln_media_item_init(&item);
            item.uri = "asset:///a.mp4";
            item.subtitles = &sub;
            item.subtitle_count = 1;
            player.setMediaItems({ item });
            player.setPlaybackSpeed(2);
            player.setTrackTypeDisabled(3, true);
        }
        kppTracks = player.tracks();
    }
}
TEST(KppPlayerTracks) {
    Harness h;
    h.Run(KppPlaylist);
    h.Pump();
    CHECK(kppTracks.size() == 1 && kppTracks[0].label == "Français" && kppTracks[0].supported && !kppTracks[0].selected);
}

TEST(CApiDrmPlaylistCopiesOptionsWithoutChangingLegacyItems) {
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
        kpp::Player player;
        static bool set = false;
        if (std::exchange(set, true)) return;
        kiln_media_item old[2];
        for (auto& item : old) kiln_media_item_init(&item);
        old[0].uri = "asset:///legacy-one.mp4";
        old[1].uri = "asset:///legacy-two.mp4";
        kiln_player_set_media_items(player.get(), old, 2, true);
        player.prepare();
        player.seekTo(1, 0);
        char uri[] = "https://licenses.example.test/play";
        char value[] = "fixture";
        const kiln_drm_header header{ "X-Test", value };
        kiln_media_drm_configuration drm;
        kiln_media_drm_configuration_init(&drm);
        std::ranges::copy(media::stream::kClearkeyUuid, drm.scheme_uuid);
        drm.license_uri = uri;
        drm.headers = &header;
        drm.header_count = 1;
        drm.force_default_license_uri = true;
        kiln_media_item_with_drm items[2]{};
        for (auto& item : items) kiln_media_item_init(&item.item);
        items[0].item.uri = "asset:///encrypted.mp4";
        items[0].drm = &drm;
        items[1].item.uri = "asset:///clear.mp4";
        player.addMediaItemsWithDrm({ items[0], items[1] });
        uri[0] = value[0] = '?';
        player.seekTo(2, 0);
        player.seekTo(3, 0);
        player.setMediaItemsWithDrm({ items[1] });
        kiln_media_offline_drm_configuration offline;
        kiln_media_offline_drm_configuration_init(&offline);
        std::ranges::copy(media::stream::kClearkeyUuid, offline.base.scheme_uuid);
        std::uint8_t keyId[]{ 9, 8, 7 };
        offline.key_set_id = keyId;
        offline.key_set_id_size = sizeof(keyId);
        items[0].item.uri = "asset:///offline.mp4";
        items[0].drm = &offline.base;
        player.addMediaItemsWithDrm({ items[0] });
        keyId[0] = 0;
        player.seekTo(1, 0);
        offline.key_set_id = nullptr;
        items[0].item.uri = "asset:///bad-offline.mp4";
        player.addMediaItemsWithDrm({ items[0] });
        player.seekTo(2, 0);
        CHECK(!player.setMediaItemsWithDrmFlags({ items[0] }, { KILN_DRM_MULTI_SESSION }));
        CHECK(!player.setMediaItemsWithDrmFlags({ items[1] }, { KILN_DRM_MULTI_SESSION }));
        CHECK(!player.setMediaItemsWithDrmFlags({ items[1] }, { 256 }));
        items[0].item.uri = "asset:///multi-session.mp4";
        items[0].drm = &drm;
        CHECK(player.addMediaItemsWithDrmFlags({ items[0] }, { KILN_DRM_MULTI_SESSION }));
        player.seekTo(3, 0);
    });
    h.Pump();
    std::erase_if(loads, [](const auto& load) { return load.uri.empty(); });
    CHECK(loads.size() == 8);
    if (loads.size() != 8) return;
    CHECK(loads[7].uri == "asset:///multi-session.mp4" && loads[7].drmConfiguration &&
        loads[7].drmConfiguration->multiSession && !loads[7].drmConfiguration->offlineLicenseKeySetId);
    CHECK(loads[5].uri == "asset:///offline.mp4" && loads[5].drmConfiguration);
    if (auto& drm = loads[5].drmConfiguration)
        CHECK((drm->offlineLicenseKeySetId == std::vector<std::uint8_t>{ 9, 8, 7 }));
    CHECK(loads[6].uri == "asset:///bad-offline.mp4" && loads[6].drmConfiguration);
    if (auto& drm = loads[6].drmConfiguration)
        CHECK(drm->offlineLicenseKeySetId && drm->offlineLicenseKeySetId->empty());
    CHECK(loads[0].uri == "asset:///legacy-one.mp4" && loads[1].uri == "asset:///legacy-two.mp4");
    CHECK(!loads[0].drmConfiguration && !loads[1].drmConfiguration && !loads[3].drmConfiguration && !loads[4].drmConfiguration);
    CHECK(loads[2].uri == "asset:///encrypted.mp4" && loads[2].drmConfiguration);
    if (const auto& config = loads[2].drmConfiguration) {
        CHECK(config->scheme == media::stream::kClearkeyUuid && config->licenseUri == "https://licenses.example.test/play" && config->forceDefaultLicenseUri);
        CHECK(!config->multiSession);
        CHECK((config->licenseRequestHeaders == std::vector<std::pair<std::string, std::string>>{ { "X-Test", "fixture" } }));
    }
}

namespace {
    std::vector<std::string> kppSpeech;
    void KppSpeech(void*) {
        kpp::TextToSpeech tts;
        if (tts.status() == 2 && kppSpeech.empty()) kppSpeech.push_back("no engine");
        tts.setListener([](kiln_tts_event e, const char*, int32_t, int32_t) { kppSpeech.push_back("tts " + std::to_string(int(e))); });
        tts.setSpeechRate(1.5f);
        kpp::SpeechRecognizer recognizer;
        recognizer.setListener([](kiln_recognition_event e, const char* text, float) { kppSpeech.push_back("rec " + std::to_string(int(e)) + " " + text); });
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
        CHECK(kiln_tts_speak(capi_tts, "hi", true, "u1") && said.empty());
        speech::OnTtsStatus(ttsId, true);
        speech::OnTtsUtterance(ttsId, int(speech::TtsEvent::Done), "u1", 0, 0);
        CHECK(said == std::vector<std::string>{ "hi/u1" });
        kiln_speech_recognizer_start(capi_recognizer, "en-US", true);
        speech::OnRecognitionEvent(recId, speech::RecognitionEvent::Results, 0, { .candidates = { "hello" } });
        CHECK(std::string(capi_speech_log) == "tts 5 -;tts 1 u1;rec 5 hello 0;");
        CHECK(!kiln_speech_recognition_available(false));
    }
    CHECK(capi_live_callbacks == 0);
    {
        // kiln++: no engine, no service (the hosts have neither).
        speech::SetTtsHost({});
        speech::SetRecognizerHost({});
        Harness h;
        h.Run(KppSpeech);
        h.Pump();
        CHECK((kppSpeech == std::vector<std::string>{ "no engine", "rec 6 " }) && !kpp::SpeechRecognizer::available());
    }
}

TEST(CApiGetUriForFile) {
    const char* u = kiln_get_uri_for_file("/tmp/a.txt", nullptr);
    CHECK(u && std::string(u) == "file:///tmp/a.txt");
    ui::SetFileProvider("app.kiln.fileprovider", { { "cache", "/tmp" } });
    u = kiln_get_uri_for_file("/tmp/x/a.txt", "A");
    CHECK(u && std::string(u) == "content://app.kiln.fileprovider/cache/x/a.txt?displayName=A");
    CHECK(kiln_get_uri_for_file("/etc/passwd", nullptr) == nullptr);
    CHECK(kpp::get_uri_for_file("/etc/passwd").empty());
    ui::SetFileProvider({}, {});
}

TEST(CApiApplicationLocales) {
    kiln_set_application_locales("fr-CA,fr");
    CHECK(std::string(kiln_get_application_locales()) == "fr-CA,fr");
    CHECK(kpp::get_application_locales() == "fr-CA,fr");
    kpp::set_application_locales("");
    CHECK(std::string(kiln_get_application_locales()).empty());
}

TEST(CApiAlarms) {
    std::vector<std::string> fired;
    kpp::register_alarm_handler("capi-alarm", [&](const char* name, const char* payload, int64_t) { fired.push_back(std::string(name) + ":" + payload); });
    kiln_alarm a{};
    a.name = "capi-alarm";
    a.trigger_at_ms = 0;   // already past: goes off at once
    a.kind = KILN_ALARM_WINDOW;
    a.window_length_ms = 1000;
    a.payload = "p";
    CHECK(kiln_alarm_can_schedule_exact() && kiln_alarm_schedule(&a));
    kiln::rt::Dispatcher::Main().RunPending();
    CHECK(fired == std::vector<std::string>{ "capi-alarm:p" } && !kpp::alarm_pending("capi-alarm"));
    CHECK(kpp::schedule_alarm("capi-alarm", INT64_MAX / 2, "later") && kiln_alarm_is_pending("capi-alarm"));
    kpp::cancel_alarm("capi-alarm");
    CHECK(!kiln_alarm_is_pending("capi-alarm") && fired.size() == 1);
}

TEST(CApiSecureStore) {
    kiln_secure_store* s = kiln_secure_store_open("capi-secure");
    CHECK(s && kiln_secure_store_open("capi-secure") == s && !kiln_secure_store_get(s, "k"));
    kiln_secure_store_set(s, "k", "v");
    CHECK(std::string(kiln_secure_store_get(s, "k")) == "v");
    kpp::SecureStore pp("capi-secure");
    CHECK(pp.get("k") == std::optional<std::string>("v"));
    pp.remove("k");
    CHECK(!pp.get("k"));
    kiln_secure_store_clear(s);
}
