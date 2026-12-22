// The C ABI (include/kiln/kiln.h) over the runtime and foundation.

#include "kiln/graphics/vector/Svg.h"
#include "kiln/capi/CApiSupport.h"
#include <kiln/Function.h>

#include "kiln/App.h"
#include "kiln/Assets.h"
#include "kiln/foundation/CallbackDrawing.h"
#include "kiln/text/CaseMapping.h"
#include "kiln/text/Html.h"
#include "kiln/text/Locale.h"
#include "kiln/text/LocaleFormat.h"
#include "kiln/foundation/Draw.h"
#include "kiln/graphics/PathMeasure.h"
#include "kiln/foundation/Back.h"
#include "kiln/foundation/Focus.h"
#include "kiln/foundation/PainterResource.h"
#include "kiln/foundation/activity/NewIntent.h"
#include "kiln/datastore/Preferences.h"
#include "kiln/net/Http.h"
#include "kiln/Trace.h"
#include "kiln/Log.h"
#include "kiln/ui/SplashScreen.h"
#include "kiln/ui/Share.h"
#include "kiln/ui/CustomTabs.h"
#include "kiln/ui/Shortcuts.h"
#include "kiln/ui/Biometric.h"
#include "kiln/ui/Location.h"
#include "kiln/ui/Notifications.h"
#include "kiln/ui/InsetsRulers.h"
#include "kiln/work/Work.h"
#include "kiln/glance/Glance.h"
#include "kiln/ui/Sensors.h"
#include "kiln/ui/Vibration.h"
#include "kiln/ui/PictureInPicture.h"
#include "kiln/foundation/AsyncImage.h"
#include "kiln/foundation/VideoSurface.h"
#include "kiln/media/MediaSession.h"
#include "kiln/ui/FileProvider.h"
#include "kiln/ui/AppLocales.h"
#include "kiln/ui/NightMode.h"
#include "kiln/security/SecureStore.h"
#include "kiln/work/Alarm.h"
#include "kiln/speech/SpeechRecognizer.h"
#include "kiln/speech/TextToSpeech.h"
#include "kiln/ui/AppDirectories.h"
#include "kiln/ui/AppResources.h"
#include "kiln/ui/ContentResolver.h"
#include "kiln/ui/PlatformServices.h"
#include "kiln/foundation/Animate.h"
#include "kiln/foundation/AndroidView.h"
#include "kiln/foundation/AnimatedVisibility.h"
#include "kiln/foundation/Border.h"
#include "kiln/foundation/CallbackLayout.h"
#include "kiln/foundation/Compose.h"
#include "kiln/foundation/Draggable.h"
#include "kiln/foundation/Gestures.h"
#include "kiln/foundation/Image.h"
#include "kiln/foundation/Insets.h"
#include "kiln/foundation/Layouts.h"
#include "kiln/foundation/Lazy.h"
#include "kiln/foundation/Pager.h"
#include "kiln/foundation/Scroll.h"
#include "kiln/foundation/Semantics.h"
#include "kiln/foundation/Subcompose.h"
#include "kiln/foundation/text/BasicText.h"
#include "kiln/foundation/text/BasicTextField.h"
#include "kiln/runtime/CoroutineScope.h"
#include "kiln/ui/Volition.h"
#include "kiln/runtime/Saveable.h"

#include <climits>
#include <cstdio>
#include <deque>
#include <map>
#include <mutex>

#ifdef __ANDROID__
#include <android/log.h>
#endif

using namespace kiln;
using namespace kiln::capi;
namespace fd = kiln::foundation;

struct kiln_lazy_scope { fd::LazyListScope* scope; };
struct kiln_lazy_grid_scope { fd::LazyGridScope* scope; };
struct kiln_lazy_staggered_grid_scope { fd::LazyStaggeredGridScope* scope; };

// The next step and the optional scope shared by every step of a task.
struct kiln_task {
    enum class Next { None, Delay, Frame } next = Next::None;
    std::int64_t millis = 0;
    std::shared_ptr<Owned<kiln_fn_task>> step;
    std::shared_ptr<Owned<kiln_fn_task_frame>> frameStep;
    const fd::ScrollScope* scrollScope = nullptr;
    const fd::DragScope* dragScope = nullptr;
};

namespace kiln::capi {

    void LogError(const char* function, const char* what) {
#ifdef __ANDROID__
        __android_log_print(ANDROID_LOG_ERROR, "kiln", "%s: %s", function, what);
#else
        std::fprintf(stderr, "kiln: %s: %s\n", function, what);
#endif
    }

    namespace {
        struct Arena {
            int depth = 0;
            std::deque<kiln_modifier> modifiers;
            std::vector<kiln_shape*> shapes;
            std::vector<kiln_text_style*> styles;
            std::vector<kiln_anim_spec*> specs;
            std::vector<kiln_rounded_polygon*> polygons;
            std::vector<kiln_window_insets*> insets;
            std::deque<std::string> strings;
            std::vector<std::shared_ptr<void>> values;
        };
        thread_local Arena t_Arena;
        thread_local std::string t_ReturnedString;
    }

    CallbackScope::CallbackScope() { ++t_Arena.depth; }
    CallbackScope::~CallbackScope() {
        if (--t_Arena.depth == 0) {
            t_Arena.modifiers.clear();
            for (auto* h : t_Arena.shapes) Release(h);
            for (auto* h : t_Arena.styles) Release(h);
            for (auto* h : t_Arena.specs) Release(h);
            t_Arena.shapes.clear();
            t_Arena.styles.clear();
            t_Arena.specs.clear();
            for (auto* h : t_Arena.polygons) Release(h);
            for (auto* h : t_Arena.insets) Release(h);
            t_Arena.polygons.clear();
            t_Arena.insets.clear();
            t_Arena.strings.clear();
            t_Arena.values.clear();
        }
    }

    kiln_shape* TransientShape(fd::ShapePtr shape) {
        if (!shape) return nullptr;
        auto* h = NewShape(std::move(shape));
        t_Arena.shapes.push_back(h);
        return h;
    }
    kiln_text_style* TransientTextStyle(text::TextStyle style) {
        auto* h = NewTextStyle(std::move(style));
        t_Arena.styles.push_back(h);
        return h;
    }
    kiln_anim_spec* TransientSpec(anim::SpecPtr spec) {
        if (!spec) return nullptr;
        auto* h = new kiln_anim_spec;
        h->spec = std::move(spec);
        t_Arena.specs.push_back(h);
        return h;
    }

    fd::Arrangement ToArrangement(const kiln_arrangement& a, bool vertical) {
        switch (a.kind) {
        case KILN_ARRANGE_END: return vertical ? fd::Arrangement::Bottom() : fd::Arrangement::End();
        case KILN_ARRANGE_CENTER: return fd::Arrangement::Center();
        case KILN_ARRANGE_SPACE_EVENLY: return fd::Arrangement::SpaceEvenly();
        case KILN_ARRANGE_SPACE_BETWEEN: return fd::Arrangement::SpaceBetween();
        case KILN_ARRANGE_SPACE_AROUND: return fd::Arrangement::SpaceAround();
        case KILN_ARRANGE_SPACED_BY: {
            const float bias = std::isnan(a.align_bias) ? -1.0f : a.align_bias;
            return vertical ? fd::Arrangement::SpacedBy(ui::Dp(a.spacing), ui::AlignmentV{ bias })
                            : fd::Arrangement::SpacedBy(ui::Dp(a.spacing), ui::AlignmentH{ bias });
        }
        case KILN_ARRANGE_START:
        case KILN_ARRANGE_AUTO:
        default: return vertical ? fd::Arrangement::Top() : fd::Arrangement::Start();
        }
    }
    fd::PaddingValues ToPadding(const kiln_padding& p) { return { ui::Dp(p.start), ui::Dp(p.top), ui::Dp(p.end), ui::Dp(p.bottom) }; }
    kiln_padding FromPadding(const fd::PaddingValues& p) { return { p.start.value, p.top.value, p.end.value, p.bottom.value }; }

    const char* TransientString(std::string s) {
        t_Arena.strings.push_back(std::move(s));
        return t_Arena.strings.back().c_str();
    }
    void KeepTransient(std::shared_ptr<void> value) { t_Arena.values.push_back(std::move(value)); }
    kiln_pager_state* TransientPager(const foundation::PagerState& state, std::shared_ptr<rt::CoroutineScope> scope, std::shared_ptr<const void> keep) {
        auto* p = NewTransient<kiln_pager_state>();
        p->state = const_cast<foundation::PagerState*>(&state);
        p->scope = scope ? std::move(scope) : std::make_shared<rt::CoroutineScope>();
        p->keep = std::move(keep);
        return p;
    }
    const foundation::ScrollIndicatorState& ToScrollIndicator(const kiln_scroll_indicator_state* s) {
        // Nothing to scroll: every size unknown, so an indicator draws nothing.
        struct Unknown final : foundation::ScrollIndicatorState {
            int ScrollOffset() const override { return INT_MAX; }
            int ContentSize() const override { return INT_MAX; }
            int ViewportSize() const override { return INT_MAX; }
        };
        static const Unknown unknown;
        return s ? *reinterpret_cast<const foundation::ScrollIndicatorState*>(s) : unknown;
    }
    const kiln_image_bitmap* TransientBitmap(gfx::ImageBitmap bitmap) {
        if (!bitmap) return nullptr;
        auto* h = new kiln_image_bitmap{ { 1 }, std::move(bitmap) };
        KeepTransient(std::shared_ptr<void>(h, [](void* p) { kiln_image_bitmap_release(static_cast<kiln_image_bitmap*>(p)); }));
        return h;
    }
    const kiln_text_layout_result* TransientTextLayout(const text::TextLayoutResult& r) {
        auto* h = new kiln_text_layout_result{ { 1 }, r };   // the arena's reference
        KeepTransient(std::shared_ptr<void>(h, [](void* p) { kiln_text_layout_result_release(static_cast<kiln_text_layout_result*>(p)); }));
        return h;
    }
    const kiln_layout_coordinates* TransientCoordinates(const ui::LayoutCoordinates& c) {
        auto* h = NewTransient<kiln_layout_coordinates>();
        h->c = c;
        return h;
    }
    kiln_fling_behavior* TransientFling(foundation::FlingBehavior fling) {
        if (!fling) return nullptr;
        auto* f = NewTransient<kiln_fling_behavior>();
        f->fling = std::move(fling);
        return f;
    }
    kiln_fling_behavior* TransientFling(foundation::TargetedFlingBehavior fling) {
        if (!fling) return nullptr;
        auto* f = TransientFling(foundation::AsFlingBehavior(fling));
        f->targeted = std::move(fling);
        return f;
    }

    kiln_fn TransientFn(kiln::Function<void()> fn) {
        using F = kiln::Function<void()>;
        kiln_fn c{};
        if (!fn) return c;
        auto kept = std::make_shared<F>(std::move(fn));
        c.user = kept.get();
        c.call = [](void* u) { (*static_cast<F*>(u))(); };
        KeepTransient(std::move(kept));
        return c;
    }

    kiln_rounded_polygon* TransientPolygon(gfx::shapes::RoundedPolygon polygon) {
        auto* h = new kiln_rounded_polygon{ {}, std::move(polygon) };
        h->refs = 1;
        t_Arena.polygons.push_back(h);
        return h;
    }
    kiln_window_insets* TransientInsets(fd::WindowInsets insets) {
        auto* h = new kiln_window_insets;
        h->insets = std::move(insets);
        t_Arena.insets.push_back(h);
        return h;
    }
    kiln_interaction_source* TransientSource(std::shared_ptr<fd::MutableInteractionSource> source) {
        if (!source) return nullptr;
        auto* h = NewTransient<kiln_interaction_source>();
        h->source = std::move(source);
        return h;
    }
    kiln_arrangement FromArrangement(const fd::Arrangement& a) {
        using K = fd::Arrangement::Kind;
        switch (a.kind) {
        case K::End: case K::AbsRight: return { KILN_ARRANGE_END, 0, NAN };
        case K::Center: case K::AbsCenter: return { KILN_ARRANGE_CENTER, 0, NAN };
        case K::SpaceEvenly: case K::AbsSpaceEvenly: return { KILN_ARRANGE_SPACE_EVENLY, 0, NAN };
        case K::SpaceBetween: case K::AbsSpaceBetween: return { KILN_ARRANGE_SPACE_BETWEEN, 0, NAN };
        case K::SpaceAround: case K::AbsSpaceAround: return { KILN_ARRANGE_SPACE_AROUND, 0, NAN };
        case K::Spaced: return { KILN_ARRANGE_SPACED_BY, a.space.value, a.alignBias.value_or(NAN) };
        default: return { KILN_ARRANGE_START, 0, NAN };
        }
    }
    kiln_border_stroke FromBorderStroke(const fd::BorderStroke& b) {
        // Solid strokes only; a gradient's first colour stands in.
        return { b.width.value, b.brush.colors.empty() ? KILN_COLOR_UNSPECIFIED : FromColor(b.brush.colors.front()) };
    }

    rt::Composition& CurrentComposition() {
        rt::Composition* c = rt::Composition::Current();
        if (!c) throw std::logic_error("a composable call outside content");
        return *c;
    }

    void InGroup(kiln_key key, const kiln::Function<void()>& body) {
        if (rt::Composition* c = rt::Composition::Current()) c->Section(body, ToKey(key));
        else body();
    }

    void LaunchIn(const std::shared_ptr<rt::CoroutineScope>& scope, kiln::Function<rt::Task<>()> task, kiln_fn done) {
        auto onDone = Fn(done);
        struct Finally {
            kiln::Function<void()> fn;
            ~Finally() { if (fn) fn(); }
        };
        scope->Launch([](kiln::Function<rt::Task<>()> task, kiln::Function<void()> onDone) -> rt::Task<> {
            Finally f{ std::move(onDone) };
            co_await task();
        }(std::move(task), std::move(onDone)));
    }



    kiln_modifier* NewModifier(ui::Modifier m) {
        t_Arena.modifiers.push_back({ std::move(m) });
        return &t_Arena.modifiers.back();
    }

    const char* ReturnString(std::string s) {
        t_ReturnedString = std::move(s);
        return t_ReturnedString.c_str();
    }

    kiln::Function<void()> Fn(kiln_fn f) {
        auto o = Own(f);
        if (!o) return {};
        return [o] { CallbackScope s; o->f.call(o->f.user); };
    }
    kiln::Function<void(bool)> Fn(kiln_fn_bool f) {
        auto o = Own(f);
        if (!o) return {};
        return [o](bool v) { CallbackScope s; o->f.call(o->f.user, v); };
    }
    kiln::Function<void(int)> Fn(kiln_fn_int f) {
        auto o = Own(f);
        if (!o) return {};
        return [o](int v) { CallbackScope s; o->f.call(o->f.user, v); };
    }
    kiln::Function<void(const text::TextLayoutResult&)> Fn(kiln_fn_text_layout f) {
        auto o = Own(f);
        if (!o) return {};
        return [o](const text::TextLayoutResult& r) { CallbackScope s; o->f.call(o->f.user, TransientTextLayout(r)); };
    }
    kiln::Function<void(ui::DrawScope&)> Fn(kiln_fn_draw f) {
        auto o = Own(f);
        if (!o) return {};
        return [o](ui::DrawScope& d) { CallbackScope s; o->f.call(o->f.user, reinterpret_cast<kiln_draw_scope*>(&d)); };
    }
    foundation::InlineTextContent ToInlineContent(const kiln_inline_content& c) {
        foundation::InlineTextContent out;
        out.placeholder.width = ToTextUnit(c.width);
        out.placeholder.height = ToTextUnit(c.height);
        out.placeholder.verticalAlign = c.vertical_align >= KILN_PLACEHOLDER_ABOVE_BASELINE && c.vertical_align <= KILN_PLACEHOLDER_TEXT_CENTER
            ? text::PlaceholderVerticalAlign(c.vertical_align) : text::PlaceholderVerticalAlign::AboveBaseline;
        if (auto fn = Fn(c.content)) out.children = [fn](const std::string& alt) { fn(alt); };
        return out;
    }
    ui::MeasureResult TakeMeasureResult(kiln_measure_result* r) {
        if (!r) return {};
        return std::move(r->r);
    }
    kiln::Function<void(float)> Fn(kiln_fn_float f) {
        auto o = Own(f);
        if (!o) return {};
        return [o](float v) { CallbackScope s; o->f.call(o->f.user, v); };
    }
    kiln::Function<void(const std::string&)> Fn(kiln_fn_str f) {
        auto o = Own(f);
        if (!o) return {};
        return [o](const std::string& v) { CallbackScope s; o->f.call(o->f.user, v.c_str()); };
    }

    fd::ShapePtr ToShape(const kiln_shape* s) { return s ? s->shape : nullptr; }
    const text::TextStyle* ToTextStyle(const kiln_text_style* s) { return s ? &s->style : nullptr; }
    kiln_shape* NewShape(fd::ShapePtr shape) {
        auto* s = new kiln_shape;
        s->shape = std::move(shape);
        return s;
    }
    kiln_text_style* NewTextStyle(text::TextStyle style) {
        auto* s = new kiln_text_style;
        s->style = std::move(style);
        return s;
    }

}

namespace {

    rt::Composition& Current() {
        rt::Composition* c = rt::Composition::Current();
        if (!c) throw std::logic_error("a composable call outside content");
        return *c;
    }



    rt::Task<> RunTask(std::shared_ptr<Owned<kiln_fn_task>> start, const fd::ScrollScope* scroll = nullptr, const fd::DragScope* drag = nullptr) {
        if (!start) co_return;
        kiln_task t;
        t.scrollScope = scroll;
        t.dragScope = drag;
        {
            CallbackScope s;
            start->f.call(start->f.user, &t);
        }
        start.reset();
        while (t.next != kiln_task::Next::None) {
            const auto next = t.next;
            t.next = kiln_task::Next::None;
            if (next == kiln_task::Next::Delay) {
                auto step = std::move(t.step);
                co_await rt::Delay(t.millis);
                CallbackScope s;
                step->f.call(step->f.user, &t);
            } else {
                auto step = std::move(t.frameStep);
                const std::int64_t time = co_await rt::NextFrame{};
                CallbackScope s;
                step->f.call(step->f.user, &t, time);
            }
        }
    }

}

namespace kiln::capi {
    foundation::MutatePriority ToMutatePriority(kiln_mutate_priority priority) {
        switch (priority) {
            case KILN_MUTATE_PRIORITY_USER_INPUT: return foundation::MutatePriority::UserInput;
            case KILN_MUTATE_PRIORITY_PREVENT_USER_INPUT: return foundation::MutatePriority::PreventUserInput;
            default: return foundation::MutatePriority::Default;
        }
    }

    kiln::Function<rt::Task<>(const foundation::ScrollScope&)> ScrollTask(kiln_fn_task f) {
        return [start = Own(f)](const foundation::ScrollScope& scope) { return RunTask(start, &scope); };
    }

    kiln::Function<rt::Task<>(const foundation::DragScope&)> DragTask(kiln_fn_task f) {
        return [start = Own(f)](const foundation::DragScope& scope) { return RunTask(start, nullptr, &scope); };
    }
}

#define TRY KILN_CAPI_TRY
#define CATCH(fallback) KILN_CAPI_CATCH(fallback)
#define CATCH_VOID KILN_CAPI_CATCH()

// The functions below were declared extern "C" in kiln.h.

KILN_API int kiln_abi_version(void) { return KILN_ABI_VERSION; }

// --- Content ------------------------------------------------------------------------------------

KILN_API void kiln_app_set_content(kiln_app* app, kiln_fn content) {
    TRY {
        if (!app) return;
        app->impl->SetContent(Fn(content));
    } CATCH_VOID
}

KILN_API void kiln_group(kiln_key key, kiln_fn content) {
    TRY {
        auto fn = Fn(content);
        Current().Section([fn] { if (fn) fn(); }, ToKey(key));
    } CATCH_VOID
}

// --- State --------------------------------------------------------------------------------------

namespace {
    template<typename T> struct StateOf;
    template<> struct StateOf<kiln_state_i64> { using type = rt::State<std::int64_t>; };
    template<> struct StateOf<kiln_state_f64> { using type = rt::State<double>; };
    template<> struct StateOf<kiln_state_str> { using type = rt::State<std::string>; };
    template<typename H> H* StateHandle(typename StateOf<H>::type& s) { return reinterpret_cast<H*>(&s); }
    template<typename H> typename StateOf<H>::type* Cell(H* h) { return reinterpret_cast<typename StateOf<H>::type*>(h); }
    template<typename H> const typename StateOf<H>::type* Cell(const H* h) { return reinterpret_cast<const typename StateOf<H>::type*>(h); }
}

KILN_API kiln_state_i64* kiln_remember_state_i64(kiln_key key, int64_t initial) {
    TRY { return StateHandle<kiln_state_i64>(Current().RememberState<std::int64_t>(initial, ToKey(key))); } CATCH(nullptr)
}
KILN_API kiln_state_f64* kiln_remember_state_f64(kiln_key key, double initial) {
    TRY { return StateHandle<kiln_state_f64>(Current().RememberState<double>(initial, ToKey(key))); } CATCH(nullptr)
}
KILN_API kiln_state_str* kiln_remember_state_str(kiln_key key, const char* initial) {
    TRY { return StateHandle<kiln_state_str>(Current().RememberState<std::string>(ToString(initial), ToKey(key))); } CATCH(nullptr)
}
KILN_API kiln_state_i64* kiln_remember_saveable_i64(kiln_key key, int64_t initial) {
    TRY {
        Current();
        return StateHandle<kiln_state_i64>(rt::RememberSaveableState<std::int64_t>(initial, rt::AutoSaver<std::int64_t>(), ToKey(key)));
    } CATCH(nullptr)
}
KILN_API kiln_state_f64* kiln_remember_saveable_f64(kiln_key key, double initial) {
    TRY {
        Current();
        return StateHandle<kiln_state_f64>(rt::RememberSaveableState<double>(initial, rt::AutoSaver<double>(), ToKey(key)));
    } CATCH(nullptr)
}
KILN_API kiln_state_str* kiln_remember_saveable_str(kiln_key key, const char* initial) {
    TRY {
        Current();
        return StateHandle<kiln_state_str>(rt::RememberSaveableState<std::string>(ToString(initial), rt::AutoSaver<std::string>(), ToKey(key)));
    } CATCH(nullptr)
}

KILN_API kiln_state_i64* kiln_state_i64_new(int64_t initial) { TRY { return StateHandle<kiln_state_i64>(*new rt::State<std::int64_t>(initial)); } CATCH(nullptr) }
KILN_API void kiln_state_i64_free(kiln_state_i64* s) { delete Cell(s); }
KILN_API kiln_state_f64* kiln_state_f64_new(double initial) { TRY { return StateHandle<kiln_state_f64>(*new rt::State<double>(initial)); } CATCH(nullptr) }
KILN_API void kiln_state_f64_free(kiln_state_f64* s) { delete Cell(s); }
KILN_API kiln_state_str* kiln_state_str_new(const char* initial) { TRY { return StateHandle<kiln_state_str>(*new rt::State<std::string>(ToString(initial))); } CATCH(nullptr) }
KILN_API void kiln_state_str_free(kiln_state_str* s) { delete Cell(s); }

KILN_API int64_t kiln_state_i64_get(const kiln_state_i64* s) { return s ? Cell(s)->Get() : 0; }
KILN_API void kiln_state_i64_set(kiln_state_i64* s, int64_t v) { TRY { if (s) Cell(s)->Set(v); } CATCH_VOID }
KILN_API double kiln_state_f64_get(const kiln_state_f64* s) { return s ? Cell(s)->Get() : 0; }
KILN_API void kiln_state_f64_set(kiln_state_f64* s, double v) { TRY { if (s) Cell(s)->Set(v); } CATCH_VOID }
KILN_API const char* kiln_state_str_get(const kiln_state_str* s) {
    TRY { return s ? ReturnString(Cell(s)->Get()) : ReturnString({}); } CATCH("")
}
KILN_API void kiln_state_str_set(kiln_state_str* s, const char* v) { TRY { if (s) Cell(s)->Set(ToString(v)); } CATCH_VOID }

KILN_API void* kiln_remember(kiln_key key, const uint64_t* keys, size_t keyCount, kiln_remember_init init) {
    TRY {
        struct Value {
            void* value = nullptr;
            void (*drop)(void*) = nullptr;
            ~Value() { if (drop && value) drop(value); }
        };
        auto& v = Current().Remember<std::shared_ptr<Value>>([&] {
            auto out = std::make_shared<Value>();
            CallbackScope s;
            out->value = init.call ? init.call(init.user) : nullptr;
            out->drop = init.drop_value;
            return out;
        }, ToKeys(keys, keyCount), ToKey(key));
        return v->value;
    } CATCH(nullptr)
}

namespace {
    // One is equal to another when the app says so: its readers do not run again.
    struct LocalValue {
        std::shared_ptr<void> value;
        bool (*equals)(const void*, const void*) = nullptr;
        bool operator==(const LocalValue& o) const {
            if (value == o.value) return true;
            if (!value || !o.value || !equals) return false;
            CallbackScope s;
            return equals(value.get(), o.value.get());
        }
    };
}
struct kiln_local { rt::Local<LocalValue> local{ LocalValue{} }; };
KILN_API kiln_local* kiln_local_new(void) { return new kiln_local; }
KILN_API void kiln_local_provide(kiln_key key, kiln_local* local, kiln_local_value v, kiln_fn content) {
    TRY {
        auto fn = Fn(content);
        LocalValue value{ std::shared_ptr<void>(v.value, [drop = v.drop](void* p) { if (drop && p) drop(p); }), v.equals };
        Current().Provide(local->local, std::move(value), [fn] { if (fn) fn(); }, ToKey(key));
    } CATCH_VOID
}
KILN_API void* kiln_local_current(const kiln_local* local) {
    TRY {
        auto* c = rt::Composition::Current();
        return c && local ? c->Read(local->local).value.get() : nullptr;
    } CATCH(nullptr)
}

KILN_API kiln_interaction_source* kiln_remember_interaction_source(kiln_key key) {
    TRY {
        return &Current().Remember<kiln_interaction_source>([] { return kiln_interaction_source{ std::make_shared<fd::MutableInteractionSource>() }; },
                                                             {}, ToKey(key));
    } CATCH(nullptr)
}
KILN_API bool kiln_interaction_source_is_pressed(const kiln_interaction_source* s) { return s && s->source->IsPressed(); }
KILN_API bool kiln_interaction_source_is_hovered(const kiln_interaction_source* s) { return s && s->source->IsHovered(); }
KILN_API bool kiln_interaction_source_is_focused(const kiln_interaction_source* s) { return s && s->source->IsFocused(); }
KILN_API bool kiln_interaction_source_is_dragged(const kiln_interaction_source* s) { return s && s->source->IsDragged(); }

// --- Effects ------------------------------------------------------------------------------------

KILN_API void kiln_side_effect(kiln_key, kiln_fn effect) {
    TRY {
        auto fn = Fn(effect);
        if (fn) Current().SideEffect(std::move(fn));
    } CATCH_VOID
}

KILN_API void kiln_back_handler(kiln_key key, bool enabled, kiln_fn on_back) {
    TRY {
        auto fn = Fn(on_back);
        InGroup(key, [&] { fd::BackHandler(enabled && fn, fn ? fn : [] {}); });
    } CATCH_VOID
}
KILN_API void kiln_disposable_effect(kiln_key key, const uint64_t* keys, size_t keyCount, kiln_fn_effect effect) {
    TRY {
        auto o = Own(effect);
        Current().DisposableEffect(ToKeys(keys, keyCount), [o]() -> kiln::Function<void()> {
            if (!o) return {};
            kiln_fn disposer;
            {
                CallbackScope s;
                disposer = o->f.call(o->f.user);
            }
            return Fn(disposer);
        }, ToKey(key));
    } CATCH_VOID
}

KILN_API void kiln_launched_effect(kiln_key key, const uint64_t* keys, size_t keyCount, kiln_fn_task start) {
    TRY {
        auto o = Own(start);
        Current().LaunchedEffect(ToKeys(keys, keyCount), [o] { return RunTask(o); }, ToKey(key));
    } CATCH_VOID
}

KILN_API void kiln_task_delay(kiln_task* task, int64_t millis, kiln_fn_task next) {
    if (!task) return;
    task->step = Own(next);
    task->frameStep.reset();
    task->millis = millis;
    task->next = task->step ? kiln_task::Next::Delay : kiln_task::Next::None;
}
KILN_API void kiln_task_next_frame(kiln_task* task, kiln_fn_task_frame next) {
    if (!task) return;
    task->frameStep = Own(next);
    task->step.reset();
    task->next = task->frameStep ? kiln_task::Next::Frame : kiln_task::Next::None;
}

KILN_API float kiln_task_scroll_by(kiln_task* task, float pixels) {
    TRY { return task && task->scrollScope ? task->scrollScope->ScrollBy(pixels) : 0.0f; } CATCH(0.0f)
}
KILN_API void kiln_task_drag_by(kiln_task* task, float pixels) {
    TRY { if (task && task->dragScope) task->dragScope->DragBy(pixels); } CATCH_VOID
}

// --- Shapes, text styles, specs, images ---------------------------------------------------------

KILN_API kiln_shape* kiln_shape_rectangle(void) { return NewShape(fd::RectangleShape()); }
KILN_API kiln_shape* kiln_shape_circle(void) { return NewShape(fd::CircleShape()); }
KILN_API kiln_shape* kiln_shape_rounded(float r) { return NewShape(fd::RoundedCorner(ui::Dp(r))); }
KILN_API kiln_shape* kiln_shape_rounded_percent(float p) { return NewShape(fd::RoundedCornerPercent(p)); }
KILN_API kiln_shape* kiln_shape_rounded_corners(float ts, float te, float be, float bs) {
    using fd::CornerSize;
    return NewShape(fd::RoundedCorner(CornerSize::Of(ui::Dp(ts)), CornerSize::Of(ui::Dp(te)), CornerSize::Of(ui::Dp(be)), CornerSize::Of(ui::Dp(bs))));
}
KILN_API kiln_shape* kiln_shape_cut(float s) { return NewShape(fd::CutCorner(ui::Dp(s))); }
KILN_API kiln_shape* kiln_shape_cut_corners(float ts, float te, float be, float bs) {
    using fd::CornerSize;
    return NewShape(fd::CutCorner(CornerSize::Of(ui::Dp(ts)), CornerSize::Of(ui::Dp(te)), CornerSize::Of(ui::Dp(be)), CornerSize::Of(ui::Dp(bs))));
}
KILN_API kiln_shape* kiln_shape_rounded_absolute(float tl, float tr, float br, float bl) {
    using fd::CornerSize;
    return NewShape(fd::AbsoluteRoundedCorner(CornerSize::Of(ui::Dp(tl)), CornerSize::Of(ui::Dp(tr)), CornerSize::Of(ui::Dp(br)), CornerSize::Of(ui::Dp(bl))));
}
KILN_API kiln_shape* kiln_shape_cut_absolute(float tl, float tr, float br, float bl) {
    using fd::CornerSize;
    return NewShape(fd::AbsoluteCutCorner(CornerSize::Of(ui::Dp(tl)), CornerSize::Of(ui::Dp(tr)), CornerSize::Of(ui::Dp(br)), CornerSize::Of(ui::Dp(bl))));
}
KILN_API kiln_shape* kiln_shape_retain(kiln_shape* s) { return Retain(s); }
KILN_API void kiln_shape_release(kiln_shape* s) { Release(s); }

KILN_API void kiln_text_style_options_init(kiln_text_style_options* o) {
    if (!o) return;
    *o = {};
    o->size = sizeof(*o);
    o->font_size_sp = NAN;
    o->letter_spacing_sp = NAN;
    o->line_height_sp = NAN;
}
KILN_API kiln_text_style* kiln_text_style_new(const kiln_text_style_options* in) {
    TRY {
        const auto o = ReadOptions(in, kiln_text_style_options_init);
        text::TextStyle s;
        s.span.color = ToColor(o.color);
        if (!std::isnan(o.font_size_sp)) s.span.fontSize = text::Sp(o.font_size_sp);
        if (o.font_weight > 0) s.span.fontWeight = text::FontWeight{ o.font_weight };
        if (o.italic.set) s.span.fontStyle = o.italic.value ? text::FontStyle::Italic : text::FontStyle::Normal;
        if (!std::isnan(o.letter_spacing_sp)) s.span.letterSpacing = text::Sp(o.letter_spacing_sp);
        if (!std::isnan(o.line_height_sp)) s.paragraph.lineHeight = text::Sp(o.line_height_sp);
        s.paragraph.textAlign = text::TextAlign(o.text_align);
        switch (o.decoration) {
        case KILN_TEXT_DECORATION_NONE: s.span.textDecoration = text::TextDecoration::None; break;
        case KILN_TEXT_DECORATION_UNDERLINE: s.span.textDecoration = text::TextDecoration::Underline; break;
        case KILN_TEXT_DECORATION_LINE_THROUGH: s.span.textDecoration = text::TextDecoration::LineThrough; break;
        case KILN_TEXT_DECORATION_BOTH: s.span.textDecoration = text::TextDecoration::Both; break;
        default: break;
        }
        s.span.background = ToColor(o.background);
        return NewTextStyle(o.base ? o.base->style.Merge(s) : std::move(s));
    } CATCH(nullptr)
}
KILN_API kiln_text_style* kiln_text_style_merge(const kiln_text_style* base, const kiln_text_style* other) {
    TRY {
        text::TextStyle s = base ? base->style : text::TextStyle{};
        if (other) s = s.Merge(other->style);
        return NewTextStyle(std::move(s));
    } CATCH(nullptr)
}
KILN_API kiln_text_style* kiln_text_style_retain(kiln_text_style* s) { return Retain(s); }
KILN_API void kiln_text_style_release(kiln_text_style* s) { Release(s); }

KILN_API kiln_anim_spec* kiln_anim_spring(float damping, float stiffness) {
    TRY {
        auto* s = new kiln_anim_spec;
        s->spec = anim::Spring(std::isnan(damping) ? anim::spring::DampingRatioNoBouncy : damping,
                               std::isnan(stiffness) ? anim::spring::StiffnessMedium : stiffness);
        return s;
    } CATCH(nullptr)
}
KILN_API kiln_anim_spec* kiln_anim_tween(int32_t duration, int32_t delay, kiln_easing easing) {
    TRY {
        anim::Easing e;
        switch (easing) {
        case KILN_EASING_LINEAR_OUT_SLOW_IN: e = anim::LinearOutSlowIn(); break;
        case KILN_EASING_FAST_OUT_LINEAR_IN: e = anim::FastOutLinearIn(); break;
        case KILN_EASING_LINEAR: e = anim::Linear(); break;
        default: e = anim::FastOutSlowIn(); break;
        }
        auto* s = new kiln_anim_spec;
        s->spec = anim::Tween(duration, delay, e);
        return s;
    } CATCH(nullptr)
}
KILN_API kiln_anim_spec* kiln_anim_spec_retain(kiln_anim_spec* s) { return Retain(s); }
KILN_API void kiln_anim_spec_release(kiln_anim_spec* s) { Release(s); }

namespace {
    kiln_image_bitmap* NewBitmap(gfx::ImageBitmap b) {
        if (b.Width() <= 0) return nullptr;
        auto* h = new kiln_image_bitmap;
        h->bitmap = std::move(b);
        return h;
    }
}
KILN_API kiln_image_bitmap* kiln_image_bitmap_decode(const uint8_t* bytes, size_t length) {
    TRY {
        if (!bytes) return nullptr;
        return NewBitmap(gfx::ImageBitmap::Decode({ bytes, length }));
    } CATCH(nullptr)
}
KILN_API kiln_image_bitmap* kiln_image_bitmap_from_asset(const char* path) {
    TRY {
        if (!path) return nullptr;
        const auto bytes = ReadAsset(path);
        return bytes ? NewBitmap(gfx::ImageBitmap::Decode(*bytes)) : nullptr;
    } CATCH(nullptr)
}
KILN_API kiln_image_bitmap* kiln_image_bitmap_from_pixels(int32_t w, int32_t h, const uint32_t* argb) {
    TRY {
        if (!argb || w <= 0 || h <= 0) return nullptr;
        std::vector<std::uint8_t> rgba(std::size_t(w) * std::size_t(h) * 4);
        for (std::size_t i = 0; i < std::size_t(w) * std::size_t(h); ++i) {
            const std::uint32_t p = argb[i];
            rgba[i * 4 + 0] = std::uint8_t(p >> 16);
            rgba[i * 4 + 1] = std::uint8_t(p >> 8);
            rgba[i * 4 + 2] = std::uint8_t(p);
            rgba[i * 4 + 3] = std::uint8_t(p >> 24);
        }
        return NewBitmap(gfx::ImageBitmap::FromPixels(w, h, rgba));
    } CATCH(nullptr)
}
KILN_API int32_t kiln_image_bitmap_width(const kiln_image_bitmap* b) { return b ? b->bitmap.Width() : 0; }
KILN_API int32_t kiln_image_bitmap_height(const kiln_image_bitmap* b) { return b ? b->bitmap.Height() : 0; }
KILN_API kiln_image_bitmap* kiln_image_bitmap_retain(kiln_image_bitmap* b) { return Retain(b); }
KILN_API void kiln_image_bitmap_release(kiln_image_bitmap* b) { Release(b); }

KILN_API kiln_shape* kiln_shape_from_polygon(const kiln_rounded_polygon* p, int32_t startAngle) {
    TRY { return p ? NewShape(fd::ToShape(p->polygon, startAngle)) : nullptr; } CATCH(nullptr)
}
KILN_API kiln_rounded_polygon* kiln_rounded_polygon_retain(kiln_rounded_polygon* p) { return Retain(p); }
KILN_API void kiln_rounded_polygon_release(kiln_rounded_polygon* p) { Release(p); }

namespace {
    kiln_window_insets* NewInsets(fd::WindowInsets i) {
        auto* h = new kiln_window_insets;
        h->insets = std::move(i);
        return h;
    }
    const fd::WindowInsets& InsetsOf(const kiln_window_insets* h) {
        static const fd::WindowInsets none;
        return h ? h->insets : none;
    }
}
KILN_API kiln_window_insets* kiln_window_insets_of(kiln_window_insets_type type) {
    TRY {
        using W = fd::WindowInsets;
        switch (type) {
        case KILN_INSETS_SYSTEM_BARS: return NewInsets(W::SystemBars());
        case KILN_INSETS_STATUS_BARS: return NewInsets(W::StatusBars());
        case KILN_INSETS_NAVIGATION_BARS: return NewInsets(W::NavigationBars());
        case KILN_INSETS_CAPTION_BAR: return NewInsets(W::CaptionBar());
        case KILN_INSETS_IME: return NewInsets(W::Ime());
        case KILN_INSETS_DISPLAY_CUTOUT: return NewInsets(W::DisplayCutout());
        case KILN_INSETS_SAFE_DRAWING: return NewInsets(W::SafeDrawing());
        case KILN_INSETS_SAFE_GESTURES: return NewInsets(W::SafeGestures());
        case KILN_INSETS_SAFE_CONTENT: return NewInsets(W::SafeContent());
        case KILN_INSETS_SYSTEM_GESTURES: return NewInsets(W::SystemGestures());
        case KILN_INSETS_MANDATORY_SYSTEM_GESTURES: return NewInsets(W::MandatorySystemGestures());
        case KILN_INSETS_TAPPABLE_ELEMENT: return NewInsets(W::TappableElement());
        case KILN_INSETS_WATERFALL: return NewInsets(W::Waterfall());
        default: return NewInsets(W());
        }
    } CATCH(nullptr)
}
KILN_API kiln_window_insets* kiln_window_insets_fixed(float l, float t, float r, float b) {
    TRY { return NewInsets(fd::WindowInsets::Fixed(ui::Dp(l), ui::Dp(t), ui::Dp(r), ui::Dp(b))); } CATCH(nullptr)
}
KILN_API kiln_window_insets* kiln_window_insets_union(const kiln_window_insets* a, const kiln_window_insets* b) {
    TRY { return NewInsets(InsetsOf(a).Union(InsetsOf(b))); } CATCH(nullptr)
}
KILN_API kiln_window_insets* kiln_window_insets_add(const kiln_window_insets* a, const kiln_window_insets* b) {
    TRY { return NewInsets(InsetsOf(a).Add(InsetsOf(b))); } CATCH(nullptr)
}
KILN_API kiln_window_insets* kiln_window_insets_exclude(const kiln_window_insets* a, const kiln_window_insets* b) {
    TRY { return NewInsets(InsetsOf(a).Exclude(InsetsOf(b))); } CATCH(nullptr)
}
KILN_API kiln_window_insets* kiln_window_insets_only(const kiln_window_insets* i, uint32_t sides) {
    TRY { return NewInsets(InsetsOf(i).Only(fd::WindowInsetsSides{ std::uint8_t(sides) })); } CATCH(nullptr)
}
KILN_API kiln_window_insets* kiln_window_insets_retain(kiln_window_insets* i) { return Retain(i); }
KILN_API void kiln_window_insets_release(kiln_window_insets* i) { Release(i); }

KILN_API const char* kiln_files_dir(void) { TRY { return ReturnString(ui::FilesDir()); } CATCH("") }
KILN_API const char* kiln_cache_dir(void) { TRY { return ReturnString(ui::CacheDir()); } CATCH("") }
KILN_API const char* kiln_no_backup_files_dir(void) { TRY { return ReturnString(ui::NoBackupFilesDir()); } CATCH("") }
KILN_API const char* kiln_database_path(const char* name) { TRY { return ReturnString(ui::DatabasePath(name ? name : "")); } CATCH("") }

struct kiln_preferences { std::shared_ptr<kiln::datastore::PreferencesDataStore> store; };
namespace {
    // Stores opened from C live for the process, as the handle has no release.
    kiln_preferences* PreferencesHandle(const std::string& name) {
        static auto* handles = new std::map<std::string, std::unique_ptr<kiln_preferences>>;
        auto& h = (*handles)[name];
        if (!h) h = std::make_unique<kiln_preferences>(kiln_preferences{ kiln::datastore::PreferencesDataStore::Open(name) });
        return h.get();
    }
    const kiln::datastore::Preferences& PreferencesIn(kiln_key key, kiln_preferences* p) {
        Current();
        return kiln::datastore::CollectAsState(p->store, ToKey(key)).Get();
    }
    template<typename T>
    void SetPreference(kiln_preferences* p, const char* name, T value) {
        if (!p || !name) return;
        p->store->Update([n = std::string(name), v = std::move(value)](kiln::datastore::MutablePreferences& m) { m.Set(kiln::datastore::PreferenceKey<T>{ n }, v); });
    }
}
struct kiln_secure_store {
    std::shared_ptr<kiln::security::SecureStore> store;
};
KILN_API kiln_secure_store* kiln_secure_store_open(const char* name) {
    TRY {
        if (!name) return nullptr;
        static auto* handles = new std::map<std::string, std::unique_ptr<kiln_secure_store>>;
        auto& h = (*handles)[name];
        if (!h) h = std::make_unique<kiln_secure_store>(kiln_secure_store{ kiln::security::SecureStore::Open(name) });
        return h.get();
    } CATCH(nullptr)
}
KILN_API const char* kiln_secure_store_get(kiln_secure_store* s, const char* key) {
    TRY {
        if (!s || !key) return nullptr;
        auto v = s->store->Get(key);
        return v ? ReturnString(std::move(*v)) : nullptr;
    } CATCH(nullptr)
}
KILN_API void kiln_secure_store_set(kiln_secure_store* s, const char* key, const char* value) {
    TRY { if (s && key) s->store->Set(key, value ? value : ""); } CATCH_VOID
}
KILN_API void kiln_secure_store_remove(kiln_secure_store* s, const char* key) {
    TRY { if (s && key) s->store->Remove(key); } CATCH_VOID
}
KILN_API void kiln_secure_store_clear(kiln_secure_store* s) {
    TRY { if (s) s->store->Clear(); } CATCH_VOID
}
KILN_API kiln_preferences* kiln_preferences_open(const char* name) {
    TRY { return name ? PreferencesHandle(name) : nullptr; } CATCH(nullptr)
}
KILN_API bool kiln_preferences_bool(kiln_key key, kiln_preferences* p, const char* name, bool fallback) {
    TRY { return p && name ? PreferencesIn(key, p).Get(kiln::datastore::BoolKey(name)).value_or(fallback) : fallback; } CATCH(fallback)
}
KILN_API int64_t kiln_preferences_i64(kiln_key key, kiln_preferences* p, const char* name, int64_t fallback) {
    TRY { return p && name ? PreferencesIn(key, p).Get(kiln::datastore::LongKey(name)).value_or(fallback) : fallback; } CATCH(fallback)
}
KILN_API double kiln_preferences_f64(kiln_key key, kiln_preferences* p, const char* name, double fallback) {
    TRY { return p && name ? PreferencesIn(key, p).Get(kiln::datastore::DoubleKey(name)).value_or(fallback) : fallback; } CATCH(fallback)
}
KILN_API const char* kiln_preferences_str(kiln_key key, kiln_preferences* p, const char* name, const char* fallback) {
    TRY {
        if (!p || !name) return fallback;
        auto v = PreferencesIn(key, p).Get(kiln::datastore::StringKey(name));
        return v ? ReturnString(std::move(*v)) : fallback;
    } CATCH(fallback)
}
KILN_API void kiln_preferences_set_bool(kiln_preferences* p, const char* name, bool value) { TRY { SetPreference<bool>(p, name, value); } CATCH_VOID }
KILN_API void kiln_preferences_set_i64(kiln_preferences* p, const char* name, int64_t value) { TRY { SetPreference<std::int64_t>(p, name, value); } CATCH_VOID }
KILN_API void kiln_preferences_set_f64(kiln_preferences* p, const char* name, double value) { TRY { SetPreference<double>(p, name, value); } CATCH_VOID }
KILN_API void kiln_preferences_set_str(kiln_preferences* p, const char* name, const char* value) { TRY { SetPreference<std::string>(p, name, std::string(value ? value : "")); } CATCH_VOID }
KILN_API void kiln_preferences_remove(kiln_preferences* p, const char* name) {
    TRY { if (p && name) p->store->Update([n = std::string(name)](kiln::datastore::MutablePreferences& m) { m.Remove(kiln::datastore::StringKey(n)); }); } CATCH()
}
KILN_API void kiln_preferences_clear(kiln_preferences* p) {
    TRY { if (p) p->store->Update([](kiln::datastore::MutablePreferences& m) { m.Clear(); }); } CATCH()
}

KILN_API int kiln_content_open_fd(const char* uri, const char* mode) {
    TRY { return uri ? ui::GetContentResolver().OpenFileDescriptor(uri, mode ? mode : "r") : -1; } CATCH(-1)
}
KILN_API const char* kiln_content_display_name(const char* uri) {
    TRY {
        auto info = uri ? ui::GetContentResolver().Query(uri) : std::nullopt;
        return info && info->displayName ? ReturnString(*info->displayName) : nullptr;
    } CATCH(nullptr)
}
KILN_API int64_t kiln_content_size(const char* uri) {
    TRY {
        auto info = uri ? ui::GetContentResolver().Query(uri) : std::nullopt;
        return info && info->size ? *info->size : -1;
    } CATCH(-1)
}
KILN_API const char* kiln_content_type(const char* uri) {
    TRY {
        auto info = uri ? ui::GetContentResolver().Query(uri) : std::nullopt;
        return info && info->mimeType ? ReturnString(*info->mimeType) : nullptr;
    } CATCH(nullptr)
}
KILN_API uint8_t* kiln_content_read(const char* uri, size_t* length) {
    TRY {
        if (length) *length = 0;
        auto bytes = uri ? ui::ReadContent(uri) : std::nullopt;
        if (!bytes) return nullptr;
        auto* out = static_cast<uint8_t*>(std::malloc(bytes->empty() ? 1 : bytes->size()));
        if (!out) return nullptr;
        if (!bytes->empty()) std::memcpy(out, bytes->data(), bytes->size());
        if (length) *length = bytes->size();
        return out;
    } CATCH(nullptr)
}
KILN_API void kiln_content_free(uint8_t* bytes) { std::free(bytes); }
KILN_API bool kiln_content_write(const char* uri, const uint8_t* bytes, size_t length, const char* mode) {
    TRY { return uri && ui::WriteContent(uri, std::span<const std::uint8_t>(bytes, bytes ? length : 0), mode ? mode : "wt"); } CATCH(false)
}
KILN_API bool kiln_content_take_persistable(const char* uri, bool read, bool write) {
    TRY { return uri && ui::GetContentResolver().TakePersistableUriPermission(uri, read, write); } CATCH(false)
}
KILN_API bool kiln_content_release_persistable(const char* uri, bool read, bool write) {
    TRY { return uri && ui::GetContentResolver().ReleasePersistableUriPermission(uri, read, write); } CATCH(false)
}

namespace kiln::capi {
    const kiln_intent* TransientIntent(ui::Intent i) {
        auto* h = NewTransient<kiln_intent>();
        h->i = std::move(i);
        return h;
    }
    const char* OptStr(const std::optional<std::string>& s) { return s ? ReturnString(*s) : nullptr; }
}
KILN_API const kiln_intent* kiln_activity_intent(void) {
    TRY {
        auto i = ui::ActivityIntent();
        return i ? TransientIntent(std::move(*i)) : nullptr;
    } CATCH(nullptr)
}
KILN_API const char* kiln_intent_action(const kiln_intent* i) { return i && !i->i.action.empty() ? ReturnString(i->i.action) : nullptr; }
KILN_API const char* kiln_intent_data(const kiln_intent* i) { return i ? OptStr(i->i.data) : nullptr; }
KILN_API const char* kiln_intent_type(const kiln_intent* i) { return i ? OptStr(i->i.type) : nullptr; }
KILN_API int32_t kiln_intent_flags(const kiln_intent* i) { return i ? i->i.flags : 0; }
KILN_API const char* kiln_intent_extra_string(const kiln_intent* i, const char* name) {
    if (!i || !name) return nullptr;
    const ui::BundleValue* v = i->i.extras.Get(name);
    if (!v) return nullptr;
    if (const auto* s = std::get_if<std::string>(v)) return ReturnString(*s);
    if (const auto* u = std::get_if<ui::BundleUri>(v)) return ReturnString(u->uri);
    return nullptr;
}
KILN_API bool kiln_intent_has_extra(const kiln_intent* i, const char* name) { return i && name && i->i.extras.Get(name); }
KILN_API int64_t kiln_intent_extra_i64(const kiln_intent* i, const char* name, int64_t fallback) {
    const ui::BundleValue* v = i && name ? i->i.extras.Get(name) : nullptr;
    if (!v) return fallback;
    if (const auto* n = std::get_if<std::int64_t>(v)) return *n;
    if (const auto* n = std::get_if<std::int32_t>(v)) return *n;
    if (const auto* b = std::get_if<bool>(v)) return *b;
    return fallback;
}
KILN_API size_t kiln_intent_extra_strings(const kiln_intent* i, const char* name, const char** items, size_t capacity) {
    const ui::BundleValue* v = i && name ? i->i.extras.Get(name) : nullptr;
    const auto* all = v ? std::get_if<std::vector<std::string>>(v) : nullptr;
    if (const auto* uris = v ? std::get_if<ui::BundleUriList>(v) : nullptr) all = &uris->uris;
    for (size_t n = 0; all && items && n < all->size() && n < capacity; ++n) items[n] = (*all)[n].c_str();
    return all ? all->size() : 0;
}
KILN_API size_t kiln_intent_clip_uri_count(const kiln_intent* i) { return i ? i->i.clipUris.size() : 0; }
KILN_API const char* kiln_intent_clip_uri(const kiln_intent* i, size_t index) {
    return i && index < i->i.clipUris.size() ? ReturnString(i->i.clipUris[index]) : nullptr;
}
KILN_API void kiln_on_new_intent(kiln_key key, kiln_fn_intent f) {
    TRY {
        auto own = Own(f);
        InGroup(key, [&] {
            fd::OnNewIntent([own](const ui::Intent& intent) {
                if (!own) return;
                CallbackScope cs;
                own->f.call(own->f.user, TransientIntent(intent));
            });
        });
    } CATCH_VOID
}

namespace {
    std::vector<text::FormatArg> ToFormatArgs(const kiln_format_arg* args, size_t count) {
        std::vector<text::FormatArg> out;
        for (size_t i = 0; args && i < count; ++i) {
            switch (args[i].kind) {
                case KILN_FORMAT_INT: out.emplace_back(args[i].i); break;
                case KILN_FORMAT_DOUBLE: out.emplace_back(args[i].d); break;
                default: out.emplace_back(args[i].s ? args[i].s : "null"); break;
            }
        }
        return out;
    }
}
KILN_API const char* kiln_string_resource(const char* name, const kiln_format_arg* args, size_t count) {
    TRY {
        if (!name) return nullptr;
        const auto a = ToFormatArgs(args, count);
        return ReturnString(count ? ui::StringResource(ui::StringRes{ name }, std::span<const text::FormatArg>(a)) : ui::StringResource(ui::StringRes{ name }));
    } CATCH(nullptr)
}
KILN_API const char* kiln_format_text(const char* pattern, const kiln_format_arg* args, size_t count, const char* language) {
    TRY {
        return ReturnString(text::FormatJava(ToString(pattern), ToFormatArgs(args, count), language && *language ? std::string(language) : text::Locale::Current().ToLanguageTag()));
    } CATCH("")
}
KILN_API const char* kiln_plural_string_resource(const char* name, int32_t quantity, const kiln_format_arg* args, size_t count) {
    TRY {
        if (!name) return nullptr;
        const auto a = ToFormatArgs(args, count);
        return ReturnString(count ? ui::PluralStringResource(ui::PluralsRes{ name }, quantity, std::span<const text::FormatArg>(a))
                                  : ui::PluralStringResource(ui::PluralsRes{ name }, quantity));
    } CATCH(nullptr)
}
KILN_API const char* kiln_string_array_resource(const char* name, size_t index) {
    TRY {
        if (!name) return nullptr;
        const auto items = ui::StringArrayResource(ui::StringArrayRes{ name });
        return index < items.size() ? ReturnString(items[index]) : nullptr;
    } CATCH(nullptr)
}
KILN_API size_t kiln_string_array_resource_size(const char* name) {
    TRY { return name ? ui::StringArrayResource(ui::StringArrayRes{ name }).size() : 0; } CATCH(0)
}
KILN_API bool kiln_color_resource(const char* name, kiln_color* out) {
    TRY {
        if (!name) return false;
        const ui::Color c = ui::ColorResource(ui::ColorRes{ name });
        if (out) *out = FromColor(c);
        return true;
    } CATCH(false)
}
KILN_API bool kiln_dimension_resource(const char* name, float* out) {
    TRY {
        if (!name) return false;
        const ui::Dp d = ui::DimensionResource(ui::DimenRes{ name });
        if (out) *out = d.value;
        return true;
    } CATCH(false)
}
KILN_API bool kiln_integer_resource(const char* name, int32_t* out) {
    TRY {
        if (!name) return false;
        const int v = ui::IntegerResource(ui::IntegerRes{ name });
        if (out) *out = v;
        return true;
    } CATCH(false)
}
KILN_API bool kiln_bool_resource(const char* name, bool* out) {
    TRY {
        if (!name) return false;
        const bool v = ui::BooleanResource(ui::BoolRes{ name });
        if (out) *out = v;
        return true;
    } CATCH(false)
}
KILN_API kiln_image_vector* kiln_vector_resource(const char* name) {
    TRY {
        if (!name) return nullptr;
        auto* c = rt::Composition::Current();
        const float density = (c ? c->Read(ui::LocalDensity) : ui::LocalDensity.Default()).density;
        auto* v = new kiln_image_vector;
        v->vector = fd::BuildVectorResource(ui::ReadDrawableResource(ui::DrawableRes{ name }).vector, density);
        return v;
    } CATCH(nullptr)
}
KILN_API kiln_image_bitmap* kiln_image_resource(const char* name) {
    TRY {
        if (!name) return nullptr;
        const ui::DrawableResource d = ui::ReadDrawableResource(ui::DrawableRes{ name });
        if (d.IsVector()) return nullptr;
        gfx::ImageBitmap b = gfx::ImageBitmap::Decode(d.bitmap);
        return b ? NewBitmap(std::move(b)) : nullptr;
    } CATCH(nullptr)
}
KILN_API kiln_image_vector* kiln_image_vector_from_paths(float w, float h, float vw, float vh, const char* const* paths, size_t count,
                                                         bool autoMirror) {
    TRY {
        gfx::vector::ImageVector::Builder b("", ui::Dp(w), ui::Dp(h), vw, vh, ui::Color::Unspecified(), gfx::BlendMode::SrcIn, autoMirror);
        for (size_t i = 0; paths && i < count; ++i)
            if (paths[i]) b.Path(gfx::vector::ParsePathString(paths[i]), gfx::Brush::SolidColor(ui::Color::Black()));
        auto* v = new kiln_image_vector;
        v->vector = b.Build();
        return v;
    } CATCH(nullptr)
}
KILN_API kiln_image_vector* kiln_image_vector_from_svg(const char* svg, bool autoMirror) {
    TRY {
        if (!svg) return nullptr;
        auto image = gfx::vector::ParseSvg(svg, autoMirror);
        auto* v = new kiln_image_vector;
        v->vector = std::move(image);
        return v;
    } CATCH(nullptr)
}
KILN_API const kiln_image_vector* kiln_icon_vector(const char* icon) {
    TRY {
        if (!icon) return nullptr;
        static auto& vectors = *new std::map<gfx::vector::ImageVectorPtr, kiln_image_vector>();
        const auto& image = gfx::vector::IconVector(icon);
        kiln_image_vector& v = vectors[image];
        v.vector = image;
        return &v;
    } CATCH(nullptr)
}
KILN_API kiln_image_vector* kiln_image_vector_retain(kiln_image_vector* v) { return Retain(v); }
KILN_API void kiln_image_vector_release(kiln_image_vector* v) { Release(v); }

// --- Modifiers ----------------------------------------------------------------------------------

#define MOD(expr) TRY { const ui::Modifier& base = ToModifier(m); (void)base; return NewModifier(expr); } CATCH(m)

KILN_API kiln_modifier* kiln_mod_then(kiln_modifier* m, const kiln_modifier* other) { MOD(base.Then(ToModifier(other))) }
KILN_API kiln_modifier* kiln_mod_padding(kiln_modifier* m, float s, float t, float e, float b) {
    MOD(fd::Padding(base, fd::PaddingValues{ ui::Dp(s), ui::Dp(t), ui::Dp(e), ui::Dp(b) }))
}
KILN_API kiln_modifier* kiln_mod_padding_all(kiln_modifier* m, float all) { MOD(fd::Padding(base, ui::Dp(all))) }
KILN_API kiln_modifier* kiln_mod_padding_hv(kiln_modifier* m, float h, float v) { MOD(fd::Padding(base, ui::Dp(h), ui::Dp(v))) }
KILN_API kiln_modifier* kiln_mod_size(kiln_modifier* m, float w, float h) { MOD(fd::SizeMod(base, ToDp(w), ToDp(h))) }
KILN_API kiln_modifier* kiln_mod_width(kiln_modifier* m, float w) { MOD(fd::Width(base, ToDp(w))) }
KILN_API kiln_modifier* kiln_mod_height(kiln_modifier* m, float h) { MOD(fd::Height(base, ToDp(h))) }
KILN_API kiln_modifier* kiln_mod_size_in(kiln_modifier* m, float minW, float minH, float maxW, float maxH) {
    MOD(fd::SizeIn(base, ToDp(minW), ToDp(minH), ToDp(maxW), ToDp(maxH)))
}
KILN_API kiln_modifier* kiln_mod_required_size(kiln_modifier* m, float w, float h) { MOD(fd::RequiredSize(base, ToDp(w), ToDp(h))) }
KILN_API kiln_modifier* kiln_mod_default_min_size(kiln_modifier* m, float w, float h) { MOD(fd::DefaultMinSize(base, ToDp(w), ToDp(h))) }
KILN_API kiln_modifier* kiln_mod_fill_max_width(kiln_modifier* m, float f) { MOD(fd::FillMax(base, fd::Axis::Horizontal, f)) }
KILN_API kiln_modifier* kiln_mod_fill_max_height(kiln_modifier* m, float f) { MOD(fd::FillMax(base, fd::Axis::Vertical, f)) }
KILN_API kiln_modifier* kiln_mod_fill_max_size(kiln_modifier* m, float f) { MOD(fd::FillMax(base, fd::Axis::Both, f)) }
KILN_API kiln_modifier* kiln_mod_wrap_content_size(kiln_modifier* m, kiln_alignment a) { MOD(fd::WrapContent(base, fd::Axis::Both, ToAlignment(a))) }
KILN_API kiln_modifier* kiln_mod_aspect_ratio(kiln_modifier* m, float r) { MOD(fd::AspectRatio(base, r)) }
KILN_API kiln_modifier* kiln_mod_offset(kiln_modifier* m, float x, float y) { MOD(fd::OffsetMod(base, ui::Dp(x), ui::Dp(y))) }
KILN_API kiln_modifier* kiln_mod_weight(kiln_modifier* m, float w, bool fill) { MOD(fd::Weight(base, w, fill)) }
KILN_API kiln_modifier* kiln_mod_align_in_box(kiln_modifier* m, kiln_alignment a) { MOD(fd::AlignInBox(base, ToAlignment(a))) }
KILN_API kiln_modifier* kiln_mod_align_in_row(kiln_modifier* m, float bias) { MOD(fd::AlignInRow(base, ui::AlignmentV{ bias })) }
KILN_API kiln_modifier* kiln_mod_align_in_column(kiln_modifier* m, float bias) { MOD(fd::AlignInColumn(base, ui::AlignmentH{ bias })) }
KILN_API kiln_modifier* kiln_mod_match_parent_size(kiln_modifier* m) { MOD(fd::MatchParentSize(base)) }
KILN_API const kiln_alignment_line* kiln_first_baseline(void) { return reinterpret_cast<const kiln_alignment_line*>(&ui::FirstBaseline); }
KILN_API const kiln_alignment_line* kiln_last_baseline(void) { return reinterpret_cast<const kiln_alignment_line*>(&ui::LastBaseline); }
KILN_API const kiln_alignment_line* kiln_alignment_line_named(const char* name, bool horizontal, bool last) {
    TRY {
        // Kept for good: a line is its address.
        static auto& lines = *new std::map<std::tuple<std::string, bool, bool>, ui::AlignmentLine>();
        const auto merge = last ? ui::AlignmentLine::Merge::Max : ui::AlignmentLine::Merge::Min;
        const auto it = lines.try_emplace({ ToString(name), horizontal, last }, ui::AlignmentLine{ merge, horizontal }).first;
        return reinterpret_cast<const kiln_alignment_line*>(&it->second);
    } CATCH(nullptr)
}
KILN_API kiln_modifier* kiln_mod_align_by(kiln_modifier* m, const kiln_alignment_line* line) {
    if (!line) return kiln_mod_then(m, nullptr);
    MOD(fd::AlignBy(base, *reinterpret_cast<const ui::AlignmentLine*>(line)))
}
KILN_API kiln_modifier* kiln_mod_padding_from(kiln_modifier* m, const kiln_alignment_line* line, float before, float after) {
    if (!line) return kiln_mod_then(m, nullptr);
    MOD(fd::PaddingFrom(base, *reinterpret_cast<const ui::AlignmentLine*>(line), ui::Dp(before), ui::Dp(after)))
}
namespace {
    kiln_offset ToCOffset(ui::Offset o) { return { o.x, o.y }; }
    kiln_rect ToCRect(const ui::Rect& r) { return { r.left, r.top, r.right, r.bottom }; }
    bool Attached(const kiln_layout_coordinates* c) { return c && c->c.IsAttached(); }
    kiln::Function<void(const ui::LayoutCoordinates&)> CoordinatesFn(kiln_fn_layout_coordinates f) {
        auto own = Own(f);
        if (!own) return {};
        return [own](const ui::LayoutCoordinates& lc) {
            CallbackScope cs;
            own->f.call(own->f.user, TransientCoordinates(lc));
        };
    }
}
KILN_API bool kiln_layout_coordinates_is_attached(const kiln_layout_coordinates* c) { return Attached(c); }
KILN_API kiln_int_size kiln_layout_coordinates_size(const kiln_layout_coordinates* c) {
    if (!Attached(c)) return { 0, 0 };
    const ui::IntSize s = c->c.Size();
    return { s.width, s.height };
}
KILN_API kiln_offset kiln_layout_coordinates_position_in_root(const kiln_layout_coordinates* c) { return Attached(c) ? ToCOffset(c->c.PositionInRoot()) : kiln_offset{}; }
KILN_API kiln_rect kiln_layout_coordinates_bounds_in_root(const kiln_layout_coordinates* c) { return Attached(c) ? ToCRect(c->c.BoundsInRoot()) : kiln_rect{}; }
KILN_API kiln_offset kiln_layout_coordinates_position_in_window(const kiln_layout_coordinates* c) { return Attached(c) ? ToCOffset(c->c.PositionInWindow()) : kiln_offset{}; }
KILN_API kiln_rect kiln_layout_coordinates_bounds_in_window(const kiln_layout_coordinates* c) { return Attached(c) ? ToCRect(c->c.BoundsInWindow()) : kiln_rect{}; }
KILN_API kiln_offset kiln_layout_coordinates_position_in_parent(const kiln_layout_coordinates* c) { return Attached(c) ? ToCOffset(c->c.PositionInParent()) : kiln_offset{}; }
KILN_API kiln_rect kiln_layout_coordinates_bounds_in_parent(const kiln_layout_coordinates* c) { return Attached(c) ? ToCRect(c->c.BoundsInParent()) : kiln_rect{}; }
KILN_API kiln_offset kiln_layout_coordinates_local_position_of(const kiln_layout_coordinates* c, const kiln_layout_coordinates* source, kiln_offset rel) {
    if (!Attached(c) || !Attached(source)) return {};
    return ToCOffset(c->c.LocalPositionOf(source->c, ui::Offset{ rel.x, rel.y }));
}
KILN_API kiln_rect kiln_layout_coordinates_local_bounding_box_of(const kiln_layout_coordinates* c, const kiln_layout_coordinates* source) {
    if (!Attached(c) || !Attached(source)) return {};
    return ToCRect(c->c.LocalBoundingBoxOf(source->c));
}
KILN_API kiln_modifier* kiln_mod_on_globally_positioned(kiln_modifier* m, kiln_fn_layout_coordinates f) { MOD(fd::OnGloballyPositioned(base, CoordinatesFn(f))) }
KILN_API kiln_modifier* kiln_mod_on_placed(kiln_modifier* m, kiln_fn_layout_coordinates f) { MOD(fd::OnPlaced(base, CoordinatesFn(f))) }
KILN_API kiln_modifier* kiln_mod_on_size_changed(kiln_modifier* m, kiln_fn_size f) {
    auto own = Own(f);
    MOD(fd::OnSizeChanged(base, [own](ui::IntSize s) {
        if (!own) return;
        CallbackScope cs;
        own->f.call(own->f.user, kiln_int_size{ s.width, s.height });
    }))
}
KILN_API kiln_modifier* kiln_mod_safe_drawing_padding(kiln_modifier* m) { MOD(fd::SafeDrawingPadding(base)) }
KILN_API kiln_modifier* kiln_mod_system_bars_padding(kiln_modifier* m) { MOD(fd::SystemBarsPadding(base)) }
KILN_API kiln_modifier* kiln_mod_ime_padding(kiln_modifier* m) { MOD(fd::ImePadding(base)) }
KILN_API kiln_modifier* kiln_mod_window_insets_padding(kiln_modifier* m, const kiln_window_insets* i) {
    MOD(fd::WindowInsetsPadding(base, InsetsOf(i)))
}
KILN_API kiln_modifier* kiln_mod_background(kiln_modifier* m, kiln_color c, const kiln_shape* s) {
    MOD(fd::Background(base, ToColor(c), s ? s->shape : fd::RectangleShape()))
}
KILN_API kiln_modifier* kiln_mod_border(kiln_modifier* m, float w, kiln_color c, const kiln_shape* s) {
    MOD(fd::Border(base, ui::Dp(w), ToColor(c), s ? s->shape : fd::RectangleShape()))
}
KILN_API kiln_modifier* kiln_mod_clip(kiln_modifier* m, const kiln_shape* s) {
    MOD(s ? fd::Clip(base, s->shape) : fd::ClipToBounds(base))
}
KILN_API kiln_modifier* kiln_mod_alpha(kiln_modifier* m, float a) { MOD(fd::Alpha(base, a)) }
KILN_API kiln_modifier* kiln_mod_rotate(kiln_modifier* m, float d) { MOD(fd::Rotate(base, d)) }
KILN_API kiln_modifier* kiln_mod_scale(kiln_modifier* m, float sx, float sy) {
    fd::GraphicsLayerParams p;
    p.scaleX = sx;
    p.scaleY = sy;
    MOD(fd::GraphicsLayer(base, p))
}
KILN_API kiln_modifier* kiln_mod_shadow(kiln_modifier* m, float e, const kiln_shape* s) {
    MOD(fd::ShadowMod(base, ui::Dp(e), s ? s->shape : fd::RectangleShape()))
}
KILN_API kiln_modifier* kiln_mod_z_index(kiln_modifier* m, float z) { MOD(fd::ZIndex(base, z)) }
KILN_API kiln_modifier* kiln_mod_clickable(kiln_modifier* m, bool enabled, kiln_fn onClick) {
    fd::ClickableOptions o;
    o.enabled = enabled;
    MOD(fd::Clickable(base, Fn(onClick), o))
}
KILN_API kiln_focus_requester* kiln_remember_focus_requester(kiln_key key) {
    TRY {
        auto& r = Current().Remember<std::shared_ptr<ui::FocusRequester>>([] { return std::make_shared<ui::FocusRequester>(); }, {}, ToKey(key));
        return reinterpret_cast<kiln_focus_requester*>(r.get());
    } CATCH(nullptr)
}
KILN_API bool kiln_focus_requester_request_focus(kiln_focus_requester* r) {
    TRY { return r && reinterpret_cast<ui::FocusRequester*>(r)->RequestFocus(); } CATCH(false)
}
KILN_API kiln_modifier* kiln_mod_focus_requester(kiln_modifier* m, kiln_focus_requester* r) {
    if (!r) return kiln_mod_then(m, nullptr);
    MOD(fd::FocusRequesterModifier(base, *reinterpret_cast<ui::FocusRequester*>(r)))
}
KILN_API kiln_modifier* kiln_mod_focusable(kiln_modifier* m, bool enabled) {
    MOD(fd::Focusable(base, enabled ? ui::Focusability::Always : ui::Focusability::Never))
}
KILN_API kiln_modifier* kiln_mod_on_focus_changed(kiln_modifier* m, kiln_fn_bool onChange) {
    auto fn = Fn(onChange);
    MOD(fd::OnFocusChanged(base, [fn](ui::FocusState s) { if (fn) fn(ui::IsFocused(s)); }))
}
KILN_API void kiln_clear_focus(bool force) {
    TRY { if (auto fm = ui::CurrentFocusManager()) fm->ClearFocus(force); } CATCH_VOID
}
KILN_API kiln_modifier* kiln_mod_toggleable(kiln_modifier* m, bool value, bool enabled, kiln_fn_bool onChange) {
    fd::ClickableOptions o;
    o.enabled = enabled;
    MOD(fd::Toggleable(base, value, Fn(onChange), o))
}
KILN_API kiln_modifier* kiln_mod_selectable(kiln_modifier* m, bool selected, bool enabled, kiln_fn onClick) {
    fd::ClickableOptions o;
    o.enabled = enabled;
    MOD(fd::Selectable(base, selected, Fn(onClick), o))
}
KILN_API kiln_modifier* kiln_mod_nested_scroll(kiln_modifier* m, const kiln_nested_scroll_connection* c) {
    if (!c) return m;
    auto conn = std::const_pointer_cast<ui::NestedScrollConnection>(std::static_pointer_cast<const ui::NestedScrollConnection>(c->p));
    MOD(fd::NestedScroll(base, conn))
}
KILN_API kiln_nested_scroll_connection* kiln_remember_nested_scroll_interop_connection(kiln_key key) {
    TRY {
        kiln_nested_scroll_connection* out = nullptr;
        InGroup(key, [&] { out = TransientOpaque<kiln_nested_scroll_connection>(fd::RememberNestedScrollInteropConnection()); });
        return out;
    } CATCH(nullptr)
}
KILN_API kiln_modifier* kiln_mod_vertical_scroll(kiln_modifier* m, kiln_scroll_state* s, bool enabled) {
    if (!s) return m;
    MOD(fd::VerticalScroll(base, *s->state, enabled))
}
KILN_API kiln_modifier* kiln_mod_horizontal_scroll(kiln_modifier* m, kiln_scroll_state* s, bool enabled) {
    if (!s) return m;
    MOD(fd::HorizontalScroll(base, *s->state, enabled))
}
KILN_API kiln_modifier* kiln_mod_test_tag(kiln_modifier* m, const char* tag) {
    std::string t = ToString(tag);
    MOD(fd::Semantics(base, [t](ui::SemanticsConfiguration& c) { c.testTag = t; }))
}
KILN_API kiln_modifier* kiln_mod_content_description(kiln_modifier* m, const char* d) {
    std::string t = ToString(d);
    MOD(fd::Semantics(base, [t](ui::SemanticsConfiguration& c) { c.contentDescription.push_back(t); }))
}

// --- Drawing ------------------------------------------------------------------------------------

struct kiln_path_measure {
    std::vector<kiln::gfx::ContourMeasure> contours;
    size_t at = 0;
    const kiln::gfx::ContourMeasure* Now() const { return at < contours.size() ? &contours[at] : nullptr; }
};

namespace {
    ui::DrawScope* ToDraw(kiln_draw_scope* s) { return reinterpret_cast<ui::DrawScope*>(s); }
    const ui::DrawScope* ToDraw(const kiln_draw_scope* s) { return reinterpret_cast<const ui::DrawScope*>(s); }
    ui::Offset ToOffset(kiln_offset o) { return { o.x, o.y }; }
    ui::Size ToSize(kiln_size s) { return { s.width, s.height }; }
    ui::Rect ToRect(kiln_rect r) { return { r.left, r.top, r.right, r.bottom }; }
    ui::DrawStyle ToStyle(const kiln_draw_style* st) {
        if (!st) return ui::DrawStyle::Fill();
        gfx::Stroke k;
        k.width = st->width;
        k.miter = st->miter;
        k.cap = gfx::StrokeCap(st->cap);
        k.join = gfx::StrokeJoin(st->join);
        return ui::DrawStyle::Stroke(std::move(k));
    }
    gfx::Brush Solid(kiln_color c) { return gfx::Brush::SolidColor(ToColor(c)); }
}
KILN_API kiln_path* kiln_path_new(void) { return new kiln_path{}; }
KILN_API void kiln_path_free(kiln_path* p) { delete p; }
KILN_API void kiln_path_move_to(kiln_path* p, float x, float y) { if (p) p->path.MoveTo(x, y); }
KILN_API void kiln_path_line_to(kiln_path* p, float x, float y) { if (p) p->path.LineTo(x, y); }
KILN_API void kiln_path_quadratic_to(kiln_path* p, float x1, float y1, float x2, float y2) { if (p) p->path.QuadraticTo(x1, y1, x2, y2); }
KILN_API void kiln_path_cubic_to(kiln_path* p, float x1, float y1, float x2, float y2, float x3, float y3) {
    if (p) p->path.CubicTo(x1, y1, x2, y2, x3, y3);
}
KILN_API void kiln_path_arc_to(kiln_path* p, kiln_rect oval, float start, float sweep, bool forceMoveTo) {
    if (p) p->path.ArcTo(ToRect(oval), start, sweep, forceMoveTo);
}
KILN_API void kiln_path_add_rect(kiln_path* p, kiln_rect r) { if (p) p->path.AddRect(ToRect(r)); }
KILN_API void kiln_path_add_oval(kiln_path* p, kiln_rect r) { if (p) p->path.AddOval(ToRect(r)); }
KILN_API void kiln_path_add_round_rect(kiln_path* p, kiln_rect r, float radius) { if (p) p->path.AddRoundRect(gfx::RoundRect::Uniform(ToRect(r), radius)); }
KILN_API void kiln_path_close(kiln_path* p) { if (p) p->path.Close(); }
KILN_API void kiln_path_reset(kiln_path* p) { if (p) p->path.Reset(); }

KILN_API kiln_path* kiln_path_copy(const kiln_path* p) { return p ? new kiln_path{ p->path } : nullptr; }
KILN_API kiln_path* kiln_path_from_svg(const char* data) {
    TRY {
        auto p = std::make_unique<kiln_path>();
        gfx::vector::ToPath(gfx::vector::ParsePathString(data ? data : ""), p->path);
        return p.release();
    } CATCH(nullptr)
}
KILN_API void kiln_path_set_fill(kiln_path* p, kiln_path_fill fill) { if (p) p->path.fillType = fill == KILN_PATH_FILL_EVEN_ODD ? gfx::FillType::EvenOdd : gfx::FillType::NonZero; }
KILN_API void kiln_path_relative_move_to(kiln_path* p, float dx, float dy) { if (p) p->path.RelativeMoveTo(dx, dy); }
KILN_API void kiln_path_relative_line_to(kiln_path* p, float dx, float dy) { if (p) p->path.RelativeLineTo(dx, dy); }
KILN_API void kiln_path_relative_quadratic_to(kiln_path* p, float dx1, float dy1, float dx2, float dy2) { if (p) p->path.RelativeQuadraticTo(dx1, dy1, dx2, dy2); }
KILN_API void kiln_path_relative_cubic_to(kiln_path* p, float dx1, float dy1, float dx2, float dy2, float dx3, float dy3) {
    if (p) p->path.RelativeCubicTo(dx1, dy1, dx2, dy2, dx3, dy3);
}
KILN_API void kiln_path_conic_to(kiln_path* p, float x1, float y1, float x2, float y2, float weight) { if (p) p->path.ConicTo(x1, y1, x2, y2, weight); }
KILN_API void kiln_path_add_arc(kiln_path* p, kiln_rect oval, float start, float sweep) { if (p) p->path.AddArc(ToRect(oval), start, sweep); }
KILN_API void kiln_path_add_round_rect_corners(kiln_path* p, kiln_rect r, kiln_offset tl, kiln_offset tr, kiln_offset br, kiln_offset bl) {
    if (p) p->path.AddRoundRect({ ToRect(r), ToOffset(tl), ToOffset(tr), ToOffset(br), ToOffset(bl) });
}
KILN_API void kiln_path_add_path(kiln_path* p, const kiln_path* other, kiln_offset offset) {
    if (p && other) p->path.AddPath(p == other ? gfx::Path(other->path) : other->path, ToOffset(offset));
}
KILN_API void kiln_path_translate(kiln_path* p, float dx, float dy) { if (p) p->path.Translate({ dx, dy }); }
KILN_API void kiln_path_transform(kiln_path* p, float a, float b, float c, float d, float e, float f) { if (p) p->path.Transform(gfx::Matrix{ a, b, c, d, e, f }); }
KILN_API bool kiln_path_combine(kiln_path* p, const kiln_path* other, kiln_path_operation op) {
    TRY {
        if (!p || !other) return false;
        gfx::Path out;
        if (!out.Op(p->path, other->path, gfx::PathOperation(op))) return false;
        p->path = std::move(out);
        return true;
    } CATCH(false)
}
KILN_API bool kiln_path_is_empty(const kiln_path* p) { return !p || p->path.IsEmpty(); }
KILN_API bool kiln_path_is_convex(const kiln_path* p) { return p && p->path.IsConvex(); }
KILN_API kiln_rect kiln_path_bounds(const kiln_path* p) {
    if (!p) return {};
    const ui::Rect r = p->path.Bounds();
    return { r.left, r.top, r.right, r.bottom };
}
KILN_API kiln_path_measure* kiln_path_measure_new(const kiln_path* p, bool forceClosed) {
    TRY { return new kiln_path_measure{ p ? gfx::MeasureContours(p->path, forceClosed) : std::vector<gfx::ContourMeasure>{}, 0 }; } CATCH(nullptr)
}
KILN_API void kiln_path_measure_free(kiln_path_measure* m) { delete m; }
KILN_API bool kiln_path_measure_next_contour(kiln_path_measure* m) { return m && m->at < m->contours.size() && ++m->at < m->contours.size(); }
KILN_API float kiln_path_measure_length(const kiln_path_measure* m) { return m && m->Now() ? m->Now()->Length() : 0; }
KILN_API bool kiln_path_measure_is_closed(const kiln_path_measure* m) { return m && m->Now() && m->Now()->IsClosed(); }
KILN_API kiln_offset kiln_path_measure_position(const kiln_path_measure* m, float distance) {
    if (!m || !m->Now()) return {};
    const ui::Offset o = m->Now()->Position(distance);
    return { o.x, o.y };
}
KILN_API kiln_offset kiln_path_measure_tangent(const kiln_path_measure* m, float distance) {
    if (!m || !m->Now()) return {};
    const ui::Offset o = m->Now()->Tangent(distance);
    return { o.x, o.y };
}
KILN_API bool kiln_path_measure_segment(const kiln_path_measure* m, float start, float stop, kiln_path* into, bool startWithMoveTo) {
    TRY { return m && into && m->Now() && m->Now()->GetSegment(start, stop, into->path, startWithMoveTo); } CATCH(false)
}

KILN_API kiln_size kiln_draw_scope_size(const kiln_draw_scope* s) {
    if (!s) return {};
    const ui::Size z = ToDraw(s)->GetSize();
    return { z.width, z.height };
}
KILN_API float kiln_draw_scope_density(const kiln_draw_scope* s) { return s ? ToDraw(s)->density : 1; }
KILN_API bool kiln_draw_scope_is_rtl(const kiln_draw_scope* s) { return s && ToDraw(s)->Direction() == ui::LayoutDirection::Rtl; }
KILN_API void kiln_draw_rect(kiln_draw_scope* s, kiln_color c, kiln_offset tl, kiln_size size, const kiln_draw_style* st) {
    TRY { if (s) ToDraw(s)->DrawRect(Solid(c), ToOffset(tl), ToSize(size), 1, ToStyle(st)); } CATCH_VOID
}
KILN_API void kiln_draw_round_rect(kiln_draw_scope* s, kiln_color c, kiln_offset tl, kiln_size size, float r, const kiln_draw_style* st) {
    TRY { if (s) ToDraw(s)->DrawRoundRect(Solid(c), ToOffset(tl), ToSize(size), ui::Offset{ r, r }, 1, ToStyle(st)); } CATCH_VOID
}
KILN_API void kiln_draw_circle(kiln_draw_scope* s, kiln_color c, kiln_offset center, float radius, const kiln_draw_style* st) {
    TRY { if (s) ToDraw(s)->DrawCircle(Solid(c), radius, ToOffset(center), 1, ToStyle(st)); } CATCH_VOID
}
KILN_API void kiln_draw_oval(kiln_draw_scope* s, kiln_color c, kiln_offset tl, kiln_size size, const kiln_draw_style* st) {
    TRY { if (s) ToDraw(s)->DrawOval(Solid(c), ToOffset(tl), ToSize(size), 1, ToStyle(st)); } CATCH_VOID
}
KILN_API void kiln_draw_arc(kiln_draw_scope* s, kiln_color c, float start, float sweep, bool useCenter, kiln_offset tl, kiln_size size,
                            const kiln_draw_style* st) {
    TRY { if (s) ToDraw(s)->DrawArc(Solid(c), start, sweep, useCenter, ToOffset(tl), ToSize(size), 1, ToStyle(st)); } CATCH_VOID
}
KILN_API void kiln_draw_line(kiln_draw_scope* s, kiln_color c, kiln_offset a, kiln_offset b, float width, kiln_stroke_cap cap) {
    TRY { if (s) ToDraw(s)->DrawLine(ToColor(c), ToOffset(a), ToOffset(b), width, gfx::StrokeCap(cap)); } CATCH_VOID
}
KILN_API void kiln_draw_path(kiln_draw_scope* s, const kiln_path* p, kiln_color c, const kiln_draw_style* st) {
    TRY { if (s && p) ToDraw(s)->DrawPath(p->path, Solid(c), 1, ToStyle(st)); } CATCH_VOID
}
KILN_API void kiln_draw_image(kiln_draw_scope* s, const kiln_image_bitmap* image, kiln_offset tl, float alpha) {
    TRY { if (s && image) ToDraw(s)->DrawImage(image->bitmap, ToOffset(tl), alpha); } CATCH_VOID
}
KILN_API void kiln_draw_save(kiln_draw_scope* s) { TRY { if (s) ToDraw(s)->Save(); } CATCH_VOID }
KILN_API void kiln_draw_restore(kiln_draw_scope* s) { TRY { if (s) ToDraw(s)->Restore(); } CATCH_VOID }
KILN_API void kiln_draw_translate(kiln_draw_scope* s, float dx, float dy) { TRY { if (s) ToDraw(s)->Translate({ dx, dy }); } CATCH_VOID }
KILN_API void kiln_draw_rotate(kiln_draw_scope* s, float degrees, kiln_offset pivot) { TRY { if (s) ToDraw(s)->Rotate(degrees, ToOffset(pivot)); } CATCH_VOID }
KILN_API void kiln_draw_scale(kiln_draw_scope* s, float sx, float sy, kiln_offset pivot) { TRY { if (s) ToDraw(s)->Scale(sx, sy, ToOffset(pivot)); } CATCH_VOID }
KILN_API void kiln_draw_clip_rect(kiln_draw_scope* s, kiln_rect r, float radius) { TRY { if (s) ToDraw(s)->ClipRect(ToRect(r), radius); } CATCH_VOID }
KILN_API void kiln_draw_clip_path(kiln_draw_scope* s, const kiln_path* p) { TRY { if (s && p) ToDraw(s)->ClipPath(p->path); } CATCH_VOID }
KILN_API void kiln_draw_multiply_alpha(kiln_draw_scope* s, float a) { TRY { if (s) ToDraw(s)->MultiplyAlpha(a); } CATCH_VOID }
KILN_API void kiln_draw_content(kiln_draw_scope* s) {
    TRY {
        if (auto* c = s ? foundation::detail::ContentOf(*ToDraw(s)) : nullptr) c->DrawContent();
    } CATCH_VOID
}
KILN_API kiln_modifier* kiln_mod_draw_behind(kiln_modifier* m, kiln_fn_draw f) { MOD(fd::DrawBehind(base, Fn(f))) }
KILN_API kiln_modifier* kiln_mod_draw_with_content(kiln_modifier* m, kiln_fn_draw f) {
    auto fn = Fn(f);
    MOD(fd::DrawWithContent(base, [fn](ui::ContentDrawScope& d) {
        if (!fn) { d.DrawContent(); return; }
        foundation::detail::DrawsContent content(d);
        fn(d);
    }))
}
KILN_API void kiln_canvas(kiln_key key, const kiln_modifier* m, kiln_fn_draw f) {
    TRY {
        auto fn = Fn(f);
        const ui::Modifier mod = ToModifier(m);
        InGroup(key, [&] { fd::Canvas(mod, fn ? fn : [](ui::DrawScope&) {}); });
    } CATCH_VOID
}

// --- Layouts ------------------------------------------------------------------------------------

KILN_API void kiln_box_options_init(kiln_box_options* o) {
    if (!o) return;
    *o = {};
    o->size = sizeof(*o);
    o->content_alignment = KILN_ALIGN_TOP_START;
}
KILN_API void kiln_box(kiln_key key, const kiln_modifier* m, const kiln_box_options* in, kiln_fn content) {
    TRY {
        const auto o = ReadOptions(in, kiln_box_options_init);
        fd::Box(ToModifier(m), ToAlignment(o.content_alignment), o.propagate_min_constraints, Fn(content), ToKey(key));
    } CATCH_VOID
}

KILN_API void kiln_row_options_init(kiln_row_options* o) {
    if (!o) return;
    *o = {};
    o->size = sizeof(*o);
    o->horizontal_arrangement = { KILN_ARRANGE_START, 0, NAN };
    o->vertical_alignment = KILN_ALIGN_START;
}
KILN_API void kiln_row(kiln_key key, const kiln_modifier* m, const kiln_row_options* in, kiln_fn content) {
    TRY {
        const auto o = ReadOptions(in, kiln_row_options_init);
        auto fn = Fn(content);
        fd::Row(ToModifier(m), ToArrangement(o.horizontal_arrangement, false), ui::AlignmentV{ o.vertical_alignment },
                fn ? fn : [] {}, ToKey(key));
    } CATCH_VOID
}

KILN_API void kiln_column_options_init(kiln_column_options* o) {
    if (!o) return;
    *o = {};
    o->size = sizeof(*o);
    o->vertical_arrangement = { KILN_ARRANGE_START, 0, NAN };
    o->horizontal_alignment = KILN_ALIGN_START;
}
KILN_API void kiln_column(kiln_key key, const kiln_modifier* m, const kiln_column_options* in, kiln_fn content) {
    TRY {
        const auto o = ReadOptions(in, kiln_column_options_init);
        auto fn = Fn(content);
        fd::Column(ToModifier(m), ToArrangement(o.vertical_arrangement, true), ui::AlignmentH{ o.horizontal_alignment },
                   fn ? fn : [] {}, ToKey(key));
    } CATCH_VOID
}

KILN_API void kiln_spacer(kiln_key key, const kiln_modifier* m) {
    TRY { fd::Spacer(ToModifier(m), ToKey(key)); } CATCH_VOID
}

namespace {
    kiln::ui::InteropViewBlock ViewBlock(kiln_fn_view f) {
        auto own = Own(f);
        if (!own) return {};
        return [own](void* env, void* view) {
            CallbackScope s;
            own->f.call(own->f.user, env, view);
        };
    }
    fd::AndroidViewOptions ViewOptions(const kiln_android_view_options* o) {
        if (!o) return {};
        return { ViewBlock(o->update), ViewBlock(o->on_reset), ViewBlock(o->on_release) };
    }
}
KILN_API void kiln_android_view(kiln_key key, const kiln_modifier* m, kiln_fn_view_factory factory, const kiln_android_view_options* options) {
    TRY {
        auto own = Own(factory);
        fd::AndroidViewOptions o = ViewOptions(options);
        if (!own) return;
        fd::AndroidView([own](void* env, void* context) -> void* {
            CallbackScope s;
            return own->f.call(own->f.user, env, context);
        }, ToModifier(m), std::move(o), ToKey(key));
    } CATCH_VOID
}
KILN_API void kiln_android_view_class(kiln_key key, const kiln_modifier* m, const char* className, const kiln_android_view_options* options) {
    TRY {
        fd::AndroidViewOptions o = ViewOptions(options);
        if (!className) return;
        fd::AndroidView(fd::AndroidViewClass(className), ToModifier(m), std::move(o), ToKey(key));
    } CATCH_VOID
}

KILN_API void kiln_box_with_constraints(kiln_key key, const kiln_modifier* m, const kiln_box_options* in, kiln_fn_constraints content) {
    TRY {
        const auto o = ReadOptions(in, kiln_box_options_init);
        auto own = Own(content);
        fd::BoxWithConstraints(ToModifier(m), ToAlignment(o.content_alignment), o.propagate_min_constraints,
            [own](const fd::BoxWithConstraintsScope& s) {
                if (!own) return;
                const kiln_constraints c{ s.MinWidth().value, s.MaxWidth().value, s.MinHeight().value, s.MaxHeight().value };
                CallbackScope cs;
                own->f.call(own->f.user, &c);
            }, ToKey(key));
    } CATCH_VOID
}

// --- Custom layouts -----------------------------------------------------------------------------

namespace {
    ui::MeasureScope* ToMS(kiln_measure_scope* s) { return reinterpret_cast<ui::MeasureScope*>(s); }
    const ui::MeasureScope* ToMS(const kiln_measure_scope* s) { return reinterpret_cast<const ui::MeasureScope*>(s); }
    ui::Measurable* ToMeas(kiln_measurable* m) { return reinterpret_cast<ui::Measurable*>(m); }
    ui::Placeable* ToPl(kiln_placeable* p) { return reinterpret_cast<ui::Placeable*>(p); }
    const ui::Placeable* ToPl(const kiln_placeable* p) { return reinterpret_cast<const ui::Placeable*>(p); }
    ui::PlacementScope* ToPS(kiln_placement_scope* s) { return reinterpret_cast<ui::PlacementScope*>(s); }
    const ui::Ruler& AnyRuler(const kiln_ruler* r) { return r->vertical ? static_cast<const ui::Ruler&>(*r->vertical) : *r->horizontal; }
    // One of the other direction, or none, is one nobody provides.
    ui::RectRulers Rulers(const kiln_ruler* l, const kiln_ruler* t, const kiln_ruler* r, const kiln_ruler* b) {
        ui::RectRulers out;
        if (l && l->vertical) out.left = *l->vertical;
        if (t && t->horizontal) out.top = *t->horizontal;
        if (r && r->vertical) out.right = *r->vertical;
        if (b && b->horizontal) out.bottom = *b->horizontal;
        return out;
    }
}
KILN_API float kiln_measure_scope_density(const kiln_measure_scope* s) { return s ? ToMS(s)->density : 1; }
KILN_API bool kiln_measure_scope_is_rtl(const kiln_measure_scope* s) { return s && ToMS(s)->Direction() == ui::LayoutDirection::Rtl; }
KILN_API kiln_measure_result* kiln_measure_scope_layout(kiln_measure_scope* s, int32_t w, int32_t h, kiln_fn_place place) {
    TRY {
        if (!s) return nullptr;
        auto own = Own(place);
        auto* r = NewTransient<kiln_measure_result>();
        r->r = ToMS(s)->Layout(std::max(0, w), std::max(0, h), [own](ui::PlacementScope& ps) {
            if (!own) return;
            CallbackScope cs;
            own->f.call(own->f.user, reinterpret_cast<kiln_placement_scope*>(&ps));
        });
        return r;
    } CATCH(nullptr)
}
KILN_API bool kiln_measure_scope_is_looking_ahead(const kiln_measure_scope* s) { return s && ToMS(s)->IsLookingAhead(); }
KILN_API kiln_measure_result* kiln_measure_result_set_line(kiln_measure_result* r, const kiln_alignment_line* line, int32_t position) {
    TRY { if (r && line) r->r.alignmentLines.emplace_back(reinterpret_cast<const ui::AlignmentLine*>(line), position); return r; } CATCH(r)
}
KILN_API kiln_measure_result* kiln_measure_result_set_ruler(kiln_measure_result* r, const kiln_ruler* ruler, float position) {
    TRY {
        if (r && ruler) r->r.rulers = [before = std::move(r->r.rulers), ruler = AnyRuler(ruler), position](ui::RulerScope& s) {
            if (before) before(s);
            s.Provides(ruler, position);
        };
        return r;
    } CATCH(r)
}
KILN_API kiln_placeable* kiln_measurable_measure(kiln_measurable* m, kiln_int_constraints c) {
    TRY { return m ? reinterpret_cast<kiln_placeable*>(&ToMeas(m)->Measure(ToConstraints(c))) : nullptr; } CATCH(nullptr)
}
KILN_API int32_t kiln_measurable_min_intrinsic_width(kiln_measurable* m, int32_t h) { TRY { return m ? ToMeas(m)->MinIntrinsicWidth(h) : 0; } CATCH(0) }
KILN_API int32_t kiln_measurable_max_intrinsic_width(kiln_measurable* m, int32_t h) { TRY { return m ? ToMeas(m)->MaxIntrinsicWidth(h) : 0; } CATCH(0) }
KILN_API int32_t kiln_measurable_min_intrinsic_height(kiln_measurable* m, int32_t w) { TRY { return m ? ToMeas(m)->MinIntrinsicHeight(w) : 0; } CATCH(0) }
KILN_API int32_t kiln_measurable_max_intrinsic_height(kiln_measurable* m, int32_t w) { TRY { return m ? ToMeas(m)->MaxIntrinsicHeight(w) : 0; } CATCH(0) }
KILN_API const char* kiln_measurable_layout_id(const kiln_measurable* m) {
    if (!m) return nullptr;
    const std::string* id = fd::LayoutIdOf(*reinterpret_cast<const ui::Measurable*>(m));
    return id ? id->c_str() : nullptr;
}
KILN_API float kiln_measurable_layout_number(const kiln_measurable* m, const char* name, float fallback) {
    TRY { return m ? fd::LayoutNumberOf(*reinterpret_cast<const ui::Measurable*>(m), ToString(name)).value_or(fallback) : fallback; } CATCH(fallback)
}
KILN_API int32_t kiln_placeable_width(const kiln_placeable* p) { return p ? ToPl(p)->Width() : 0; }
KILN_API int32_t kiln_placeable_height(const kiln_placeable* p) { return p ? ToPl(p)->Height() : 0; }
KILN_API int32_t kiln_placeable_get(kiln_placeable* p, const kiln_alignment_line* line) {
    if (!p || !line) return INT32_MIN;
    TRY { return ToPl(p)->Get(*reinterpret_cast<const ui::AlignmentLine*>(line)); } CATCH(INT32_MIN)
}
KILN_API void kiln_place(kiln_placement_scope* s, kiln_placeable* p, int32_t x, int32_t y) { TRY { if (s && p) ToPS(s)->Place(*ToPl(p), x, y); } CATCH_VOID }
KILN_API void kiln_place_relative(kiln_placement_scope* s, kiln_placeable* p, int32_t x, int32_t y) {
    TRY { if (s && p) ToPS(s)->PlaceRelative(*ToPl(p), x, y); } CATCH_VOID
}
KILN_API void kiln_place_at(kiln_placement_scope* s, kiln_placeable* p, int32_t x, int32_t y, float z) {
    TRY { if (s && p) ToPS(s)->Place(*ToPl(p), x, y, z); } CATCH_VOID
}
KILN_API void kiln_placement_scope_scrolled(kiln_placement_scope* s, kiln_fn place) {
    TRY { if (auto fn = Fn(place); fn && s) ToPS(s)->WithMotionFrameOfReferencePlacement(fn); } CATCH_VOID
}
KILN_API const kiln_layout_coordinates* kiln_placement_scope_coordinates(kiln_placement_scope* s) {
    TRY {
        const auto* c = s ? ToPS(s)->Coordinates() : nullptr;
        return c ? TransientCoordinates(*c) : nullptr;
    } CATCH(nullptr)
}
KILN_API const kiln_ruler* kiln_ruler_named(const char* name, bool vertical) {
    TRY {
        static auto& rulers = *new std::map<std::pair<std::string, bool>, kiln_ruler>();
        const auto [it, made] = rulers.try_emplace({ ToString(name), vertical });
        if (made) {
            if (vertical) it->second.vertical.emplace();
            else it->second.horizontal.emplace();
        }
        return &it->second;
    } CATCH(nullptr)
}
KILN_API const kiln_ruler* kiln_window_insets_ruler(kiln_window_insets_type type, uint32_t side) {
    TRY {
        using R = ui::WindowInsetsRulers;
        const R* of = nullptr;
        switch (type) {
        case KILN_INSETS_NONE: return nullptr;
        case KILN_INSETS_SYSTEM_BARS: of = &R::SystemBars(); break;
        case KILN_INSETS_STATUS_BARS: of = &R::StatusBars(); break;
        case KILN_INSETS_NAVIGATION_BARS: of = &R::NavigationBars(); break;
        case KILN_INSETS_CAPTION_BAR: of = &R::CaptionBar(); break;
        case KILN_INSETS_IME: of = &R::Ime(); break;
        case KILN_INSETS_DISPLAY_CUTOUT: of = &R::DisplayCutout(); break;
        case KILN_INSETS_SAFE_DRAWING: of = &R::SafeDrawing(); break;
        case KILN_INSETS_SAFE_GESTURES: of = &R::SafeGestures(); break;
        case KILN_INSETS_SAFE_CONTENT: of = &R::SafeContent(); break;
        case KILN_INSETS_SYSTEM_GESTURES: of = &R::SystemGestures(); break;
        case KILN_INSETS_MANDATORY_SYSTEM_GESTURES: of = &R::MandatorySystemGestures(); break;
        case KILN_INSETS_TAPPABLE_ELEMENT: of = &R::TappableElement(); break;
        case KILN_INSETS_WATERFALL: of = &R::Waterfall(); break;
        }
        if (!of) return nullptr;
        static auto& rulers = *new std::map<std::pair<int, uint32_t>, kiln_ruler>();
        const auto [it, made] = rulers.try_emplace({ int(type), side });
        if (made) {
            const ui::RectRulers& r = of->Current();
            if (side == KILN_SIDES_TOP) it->second.horizontal = r.top;
            else if (side == KILN_SIDES_BOTTOM) it->second.horizontal = r.bottom;
            else if (side == KILN_SIDES_RIGHT) it->second.vertical = r.right;
            else it->second.vertical = r.left;
        }
        return &it->second;
    } CATCH(nullptr)
}
KILN_API float kiln_placement_scope_ruler(kiln_placement_scope* s, const kiln_ruler* ruler, float fallback) {
    TRY { return s && ruler ? ToPS(s)->Current(AnyRuler(ruler), fallback) : fallback; } CATCH(fallback)
}
KILN_API kiln_modifier* kiln_mod_fit_inside(kiln_modifier* m, const kiln_ruler* l, const kiln_ruler* t, const kiln_ruler* r, const kiln_ruler* b) {
    MOD(fd::FitInside(base, Rulers(l, t, r, b)))
}
KILN_API kiln_modifier* kiln_mod_fit_outside(kiln_modifier* m, const kiln_ruler* l, const kiln_ruler* t, const kiln_ruler* r, const kiln_ruler* b) {
    MOD(fd::FitOutside(base, Rulers(l, t, r, b)))
}
KILN_API void kiln_layout(kiln_key key, const kiln_modifier* m, kiln_fn content, kiln_fn_measure measure) {
    TRY {
        auto fn = Fn(content);
        auto own = Own(measure);
        auto policy = std::make_shared<ui::LambdaMeasurePolicy>([own](ui::MeasureScope& s, std::span<ui::Measurable* const> children, const ui::Constraints& c) {
            if (!own) return s.Layout(c.minWidth, c.minHeight);
            CallbackScope cs;
            auto* r = own->f.call(own->f.user, reinterpret_cast<kiln_measure_scope*>(&s),
                                  reinterpret_cast<kiln_measurable* const*>(children.data()), children.size(), FromConstraints(c));
            return TakeMeasureResult(r);
        });
        const ui::Modifier mod = ToModifier(m);
        InGroup(key, [&] { fd::Layout(mod, policy, fn ? fn : [] {}); });
    } CATCH_VOID
}
KILN_API kiln_modifier* kiln_mod_layout(kiln_modifier* m, kiln_fn_layout_modifier measure) {
    auto own = Own(measure);
    MOD(fd::LayoutMod(base, [own](ui::MeasureScope& s, ui::Measurable& meas, const ui::Constraints& c) {
        if (!own) { ui::Placeable& p = meas.Measure(c); return s.Layout(p.Width(), p.Height(), [&p](ui::PlacementScope& ps) { ps.Place(p, 0, 0); }); }
        CallbackScope cs;
        return TakeMeasureResult(own->f.call(own->f.user, reinterpret_cast<kiln_measure_scope*>(&s), reinterpret_cast<kiln_measurable*>(&meas),
                                             FromConstraints(c)));
    }))
}
KILN_API kiln_modifier* kiln_mod_layout_id(kiln_modifier* m, const char* id) { MOD(fd::LayoutId(base, ToString(id))) }

// --- Text and images ----------------------------------------------------------------------------

KILN_API void kiln_text_options_init(kiln_text_options* o) {
    if (!o) return;
    *o = {};
    o->size = sizeof(*o);
    o->overflow = KILN_TEXT_OVERFLOW_CLIP;
    o->soft_wrap = true;
    o->max_lines = INT32_MAX;
    o->min_lines = 1;
}
KILN_API const kiln_text_layout_result* kiln_text_layout_result_retain(const kiln_text_layout_result* l) {
    if (l) const_cast<kiln_text_layout_result*>(l)->refs.fetch_add(1, std::memory_order_relaxed);
    return l;
}
KILN_API void kiln_text_layout_result_release(const kiln_text_layout_result* l) {
    if (l && const_cast<kiln_text_layout_result*>(l)->refs.fetch_sub(1, std::memory_order_acq_rel) == 1) delete l;
}
KILN_API kiln_int_size kiln_text_layout_result_size(const kiln_text_layout_result* l) {
    if (!l) return {};
    const ui::IntSize s = l->r.Size();
    return { s.width, s.height };
}
KILN_API float kiln_text_layout_result_first_baseline(const kiln_text_layout_result* l) { return l ? l->r.FirstBaseline() : 0; }
KILN_API float kiln_text_layout_result_last_baseline(const kiln_text_layout_result* l) { return l ? l->r.LastBaseline() : 0; }
KILN_API bool kiln_text_layout_result_did_overflow_width(const kiln_text_layout_result* l) { return l && l->r.DidOverflowWidth(); }
KILN_API bool kiln_text_layout_result_did_overflow_height(const kiln_text_layout_result* l) { return l && l->r.DidOverflowHeight(); }
KILN_API bool kiln_text_layout_result_has_visual_overflow(const kiln_text_layout_result* l) { return l && l->r.HasVisualOverflow(); }
KILN_API int32_t kiln_text_layout_result_line_count(const kiln_text_layout_result* l) { return l ? l->r.LineCount() : 0; }
#define KILN_TL_LINE(expr, fallback) \
    if (!l || line < 0 || line >= l->r.LineCount()) return fallback; \
    TRY { return expr; } CATCH(fallback)
KILN_API int32_t kiln_text_layout_result_line_start(const kiln_text_layout_result* l, int32_t line) { KILN_TL_LINE(l->r.LineStart(line), 0) }
KILN_API int32_t kiln_text_layout_result_line_end(const kiln_text_layout_result* l, int32_t line, bool visibleEnd) { KILN_TL_LINE(l->r.LineEnd(line, visibleEnd), 0) }
KILN_API bool kiln_text_layout_result_is_line_ellipsized(const kiln_text_layout_result* l, int32_t line) { KILN_TL_LINE(l->r.IsLineEllipsized(line), false) }
KILN_API float kiln_text_layout_result_line_top(const kiln_text_layout_result* l, int32_t line) { KILN_TL_LINE(l->r.LineTop(line), 0.0f) }
KILN_API float kiln_text_layout_result_line_bottom(const kiln_text_layout_result* l, int32_t line) { KILN_TL_LINE(l->r.LineBottom(line), 0.0f) }
KILN_API float kiln_text_layout_result_line_baseline(const kiln_text_layout_result* l, int32_t line) { KILN_TL_LINE(l->r.LineBaseline(line), 0.0f) }
KILN_API float kiln_text_layout_result_line_left(const kiln_text_layout_result* l, int32_t line) { KILN_TL_LINE(l->r.LineLeft(line), 0.0f) }
KILN_API float kiln_text_layout_result_line_right(const kiln_text_layout_result* l, int32_t line) { KILN_TL_LINE(l->r.LineRight(line), 0.0f) }
#undef KILN_TL_LINE
KILN_API int32_t kiln_text_layout_result_line_for_offset(const kiln_text_layout_result* l, int32_t offset) {
    if (!l) return 0;
    TRY { return l->r.LineForOffset(offset); } CATCH(0)
}
KILN_API int32_t kiln_text_layout_result_line_for_vertical_position(const kiln_text_layout_result* l, float y) {
    if (!l) return 0;
    TRY { return l->r.LineForVerticalPosition(y); } CATCH(0)
}
KILN_API float kiln_text_layout_result_horizontal_position(const kiln_text_layout_result* l, int32_t offset, bool primary) {
    if (!l) return 0;
    TRY { return l->r.HorizontalPosition(offset, primary); } CATCH(0.0f)
}
KILN_API int32_t kiln_text_layout_result_offset_for_position(const kiln_text_layout_result* l, kiln_offset p) {
    if (!l) return 0;
    TRY { return l->r.OffsetForPosition(ui::Offset{ p.x, p.y }); } CATCH(0)
}
KILN_API kiln_rect kiln_text_layout_result_bounding_box(const kiln_text_layout_result* l, int32_t offset) {
    if (!l) return {};
    TRY { const RectF b = l->r.BoundingBox(offset); return kiln_rect{ b.x, b.y, b.x + b.w, b.y + b.h }; } CATCH(kiln_rect{})
}
KILN_API kiln_rect kiln_text_layout_result_cursor_rect(const kiln_text_layout_result* l, int32_t offset) {
    if (!l) return {};
    TRY { const CursorRect c = l->r.Cursor(offset); return kiln_rect{ c.x, c.top, c.x, c.bottom }; } CATCH(kiln_rect{})
}

namespace {
    fd::BasicTextOptions ToBasicTextOptions(const kiln_text_options* in) {
        const auto o = ReadOptions(in, kiln_text_options_init);
        fd::BasicTextOptions bo;
        bo.overflow = text::TextOverflow(o.overflow);
        bo.softWrap = o.soft_wrap;
        bo.maxLines = o.max_lines;
        bo.minLines = o.min_lines;
        bo.onTextLayout = Fn(o.on_text_layout);
        for (size_t i = 0; o.inline_content && i < o.inline_content_count; ++i)
            if (o.inline_content[i].id) bo.inlineContent[o.inline_content[i].id] = ToInlineContent(o.inline_content[i]);
        return bo;
    }
}
KILN_API void kiln_basic_text(kiln_key key, const char* utf8, const kiln_modifier* m, const kiln_text_style* style,
                              const kiln_text_options* in) {
    TRY {
        fd::BasicText(ToString(utf8), ToModifier(m), style ? style->style : text::TextStyle{}, ToBasicTextOptions(in), ToKey(key));
    } CATCH_VOID
}

struct kiln_text_builder {
    text::AnnotatedStringBuilder b;
    std::vector<int> open;   // what each pop goes back to
    int bullets = 0;
    std::vector<bool> isBullet;
    void Opened(int index, bool bullet = false) { open.push_back(index); isBullet.push_back(bullet); bullets += bullet; }
};
namespace {
    text::LinkInteractionListener LinkListener(kiln_fn_str onClick, bool url) {
        auto fn = Fn(onClick);
        if (!fn) return {};
        return [fn, url](const text::LinkAnnotation& l) { fn(url ? l.url : l.tag); };
    }
}
KILN_API kiln_text_builder* kiln_text_builder_new(void) { TRY { return new kiln_text_builder; } CATCH(nullptr) }
KILN_API void kiln_text_builder_append(kiln_text_builder* b, const char* t) { TRY { if (b && t) b->b.Append(t); } CATCH_VOID }
KILN_API void kiln_text_builder_push_style(kiln_text_builder* b, const kiln_text_style* s) {
    TRY { if (b) b->Opened(b->b.PushStyle(s ? s->style.span : text::SpanStyle{})); } CATCH_VOID
}
KILN_API void kiln_text_builder_push_link_url(kiln_text_builder* b, const char* url, kiln_fn_str onClick) {
    TRY { if (b) b->Opened(b->b.PushLink(text::LinkAnnotation::Url(ToString(url), {}, LinkListener(onClick, true)))); } CATCH_VOID
}
KILN_API void kiln_text_builder_push_link_clickable(kiln_text_builder* b, const char* tag, kiln_fn_str onClick) {
    TRY { if (b) b->Opened(b->b.PushLink(text::LinkAnnotation::Clickable(ToString(tag), {}, LinkListener(onClick, false)))); } CATCH_VOID
}
KILN_API void kiln_text_builder_push_paragraph(kiln_text_builder* b, const kiln_text_style* s) {
    TRY { if (b) b->Opened(b->b.PushStyle(s ? s->style.paragraph : text::ParagraphStyle{})); } CATCH_VOID
}
KILN_API void kiln_text_builder_push_bullet(kiln_text_builder* b) {
    TRY {
        if (!b) return;
        const auto indent = text::Bullet::DefaultIndentation() * float(b->bullets + 1);
        b->Opened(b->b.PushStyle(text::ParagraphStyle{ .textIndent = text::TextIndent{ indent, indent } }), true);
        b->b.PushBullet(text::Bullet::Default());
    } CATCH_VOID
}
KILN_API void kiln_text_builder_push_annotation(kiln_text_builder* b, const char* tag, const char* value) {
    TRY { if (b) b->Opened(b->b.PushStringAnnotation(ToString(tag), ToString(value))); } CATCH_VOID
}
KILN_API void kiln_text_builder_pop(kiln_text_builder* b) {
    TRY {
        if (!b || b->open.empty()) return;
        b->b.Pop(b->open.back());
        b->bullets -= b->isBullet.back();
        b->open.pop_back();
        b->isBullet.pop_back();
    } CATCH_VOID
}
KILN_API void kiln_text_builder_append_annotated(kiln_text_builder* b, const kiln_annotated_string* t) {
    TRY { if (b && t) b->b.Append(t->text); } CATCH_VOID
}
KILN_API void kiln_text_builder_append_inline_content(kiln_text_builder* b, const char* id, const char* alt) {
    TRY { if (b && id) fd::AppendInlineContent(b->b, id, alt ? alt : "\xEF\xBF\xBD"); } CATCH_VOID
}
KILN_API kiln_annotated_string* kiln_text_builder_build(const kiln_text_builder* b) {
    TRY {
        auto* s = new kiln_annotated_string;
        if (b) s->text = b->b.ToAnnotatedString();
        return s;
    } CATCH(nullptr)
}
KILN_API void kiln_text_builder_free(kiln_text_builder* b) { delete b; }
KILN_API kiln_annotated_string* kiln_annotated_string_retain(kiln_annotated_string* s) { return Retain(s); }
KILN_API void kiln_annotated_string_release(kiln_annotated_string* s) { Release(s); }
KILN_API kiln_annotated_string* kiln_annotated_string_change_case(const kiln_annotated_string* from, kiln_case_change change, const char* language) {
    TRY {
        if (!from) return nullptr;
        const std::string l = language && *language ? language : text::Locale::Current().ToLanguageTag();
        auto* s = new kiln_annotated_string;
        switch (change) {
            case KILN_CASE_UPPER: s->text = text::ToUpperCase(from->text, l); break;
            case KILN_CASE_LOWER: s->text = text::ToLowerCase(from->text, l); break;
            case KILN_CASE_CAPITALIZE: s->text = text::Capitalize(from->text, l); break;
            default: s->text = text::Decapitalize(from->text, l); break;
        }
        return s;
    } CATCH(nullptr)
}
KILN_API kiln_annotated_string* kiln_annotated_string_from_html(const char* html, const kiln_text_style* linkStyle, kiln_fn_str onLink) {
    TRY {
        text::TextLinkStyles styles;
        if (linkStyle) styles.style = linkStyle->style.span;
        auto listener = LinkListener(onLink, true);
        auto* s = new kiln_annotated_string;
        s->text = text::FromHtml(ToString(html), styles, std::move(listener));
        return s;
    } CATCH(nullptr)
}
KILN_API const char* kiln_annotated_string_text(const kiln_annotated_string* s) {
    TRY { return ReturnString(s ? s->text.Text() : std::string()); } CATCH("")
}
KILN_API int32_t kiln_annotated_string_length(const kiln_annotated_string* s) { return s ? s->text.Length() : 0; }
KILN_API const char* kiln_annotated_string_annotation(const kiln_annotated_string* s, const char* tag, int32_t offset) {
    TRY {
        if (!s || !tag) return nullptr;
        const auto found = s->text.GetStringAnnotations(tag, offset, offset + 1);
        return found.empty() ? nullptr : ReturnString(found.back().item);
    } CATCH(nullptr)
}
KILN_API void kiln_basic_text_annotated(kiln_key key, const kiln_annotated_string* t, const kiln_modifier* m, const kiln_text_style* style,
                                        const kiln_text_options* in) {
    TRY {
        if (!t) return;
        fd::BasicText(t->text, ToModifier(m), style ? style->style : text::TextStyle{}, ToBasicTextOptions(in), ToKey(key));
    } CATCH_VOID
}

KILN_API void kiln_image_options_init(kiln_image_options* o) {
    if (!o) return;
    *o = {};
    o->size = sizeof(*o);
    o->alignment = KILN_ALIGN_CENTER;
    o->content_scale = KILN_CONTENT_SCALE_FIT;
    o->alpha = 1;
}
namespace {
    fd::ContentScale ToContentScale(kiln_content_scale s) {
        switch (s) {
        case KILN_CONTENT_SCALE_CROP: return fd::ContentScale::Crop();
        case KILN_CONTENT_SCALE_FILL_HEIGHT: return fd::ContentScale::FillHeight();
        case KILN_CONTENT_SCALE_FILL_WIDTH: return fd::ContentScale::FillWidth();
        case KILN_CONTENT_SCALE_INSIDE: return fd::ContentScale::Inside();
        case KILN_CONTENT_SCALE_NONE: return fd::ContentScale::None();
        case KILN_CONTENT_SCALE_FILL_BOUNDS: return fd::ContentScale::FillBounds();
        default: return fd::ContentScale::Fit();
        }
    }
}
KILN_API void kiln_image(kiln_key key, const kiln_image_bitmap* bitmap, const char* description, const kiln_modifier* m,
                         const kiln_image_options* in) {
    TRY {
        if (!bitmap) return;
        const auto o = ReadOptions(in, kiln_image_options_init);
        const fd::ContentScale scale = ToContentScale(o.content_scale);
        const gfx::ImageBitmap bmp = bitmap->bitmap;
        const auto desc = ToOptString(description);
        const ui::Modifier mod = ToModifier(m);
        InGroup(key, [&] { fd::Image(bmp, desc, mod, ToAlignment(o.alignment), scale, o.alpha); });
    } CATCH_VOID
}

KILN_API void kiln_icon(kiln_key key, const char* icon, const char* description, const kiln_modifier* m, kiln_color tint) {
    TRY {
        if (!icon) return;
        const auto image = gfx::vector::IconVector(icon);
        std::optional<gfx::ColorFilter> filter;
        if (tint != KILN_COLOR_UNSPECIFIED) filter = gfx::ColorFilter::Tint(ToColor(tint));
        InGroup(key, [&] {
            fd::Image(fd::RememberVectorPainter(image), ToOptString(description), ToModifier(m), fd::Alignment::Center(), fd::ContentScale::Fit(), 1, filter);
        });
    } CATCH_VOID
}

KILN_API void kiln_async_image_options_init(kiln_async_image_options* o) {
    if (!o) return;
    *o = {};
    o->size = sizeof(*o);
    o->alignment = KILN_ALIGN_CENTER;
    o->content_scale = KILN_CONTENT_SCALE_FIT;
    o->alpha = 1;
}
KILN_API void kiln_async_image(kiln_key key, const char* model, const char* description, const kiln_modifier* m,
                               const kiln_async_image_options* in) {
    // The callback is owned from here, also when the call fails.
    std::shared_ptr<kiln::capi::Owned<kiln_fn_int>> onState;
    if (in && in->size >= offsetof(kiln_async_image_options, on_state) + sizeof(kiln_fn_int)) onState = kiln::capi::Own(in->on_state);
    TRY {
        const auto o = ReadOptions(in, kiln_async_image_options_init);
        auto painterOf = [](const kiln_image_bitmap* b, kiln_color c) -> std::shared_ptr<fd::Painter> {
            if (b) return std::make_shared<fd::BitmapPainter>(b->bitmap);
            if (c != KILN_COLOR_UNSPECIFIED) return std::make_shared<fd::ColorPainter>(ToColor(c));
            return nullptr;
        };
        fd::AsyncImageOptions options;
        options.placeholder = painterOf(o.placeholder, o.placeholder_color);
        options.error = painterOf(o.error, o.error_color);
        options.alignment = ToAlignment(o.alignment);
        options.contentScale = ToContentScale(o.content_scale);
        options.alpha = o.alpha;
        if (onState) options.onState = [onState](const fd::AsyncImageState& st) {
            kiln::capi::CallbackScope scope;
            onState->f.call(onState->f.user, st.kind == fd::AsyncImageState::Kind::Loading ? 0 : st.kind == fd::AsyncImageState::Kind::Success ? 1 : 2);
        };
        options.crossfadeMillis = o.crossfade_millis;
        kiln::image::ImageRequest request;
        request.data = ToString(model);
        if (o.circle_crop) request.transformations.list.push_back(std::make_shared<kiln::image::CircleCropTransformation>());
        if (o.corner_radius > 0) request.transformations.list.push_back(std::make_shared<kiln::image::RoundedCornersTransformation>(o.corner_radius));
        const auto desc = ToOptString(description);
        const ui::Modifier mod = ToModifier(m);
        InGroup(key, [&] { fd::AsyncImage(request, desc, mod, options); });
    } CATCH_VOID
}

// --- media ----------------------------------------------------------------------------------

struct kiln_player {
    kiln::media::Player* player;
};

KILN_API kiln_player* kiln_remember_player(kiln_key key) {
    TRY {
        kiln_player* out = nullptr;
        InGroup(key, [&] {
            auto& c = *rt::Composition::Current();
            auto& p = c.RememberNew<kiln::media::Player>({}, {});
            out = &c.Remember<kiln_player>([&] { return kiln_player{ &p }; });
        });
        return out;
    } CATCH(nullptr)
}
KILN_API void kiln_player_set_media_uri(kiln_player* p, const char* uri) {
    TRY { if (p) p->player->SetMediaUri(ToString(uri)); } CATCH_VOID
}
KILN_API void kiln_player_play(kiln_player* p) {
    TRY { if (p) p->player->Play(); } CATCH_VOID
}
KILN_API void kiln_player_pause(kiln_player* p) {
    TRY { if (p) p->player->Pause(); } CATCH_VOID
}
KILN_API void kiln_player_seek_to(kiln_player* p, int64_t ms) {
    TRY { if (p) p->player->SeekTo(ms); } CATCH_VOID
}
KILN_API void kiln_player_set_repeat(kiln_player* p, bool repeat) {
    TRY { if (p) p->player->SetRepeat(repeat); } CATCH_VOID
}
KILN_API void kiln_player_set_volume(kiln_player* p, float volume) {
    TRY { if (p) p->player->SetVolume(volume); } CATCH_VOID
}
KILN_API void kiln_player_get_state(kiln_player* p, kiln_player_state* out) {
    TRY {
        if (!p || !out) return;
        // Read through a collected state inside content, so the caller recomposes on changes.
        const kiln::media::PlayerState& s = rt::Composition::Current() ? rt::CollectAsState(p->player->StateFlow()).Get() : p->player->State();
        static thread_local std::string error;
        error = s.error;
        out->state = kiln_playback_state(int(s.state));
        out->play_when_ready = s.playWhenReady;
        out->is_playing = s.isPlaying;
        out->has_video = s.hasVideo;
        out->has_audio = s.hasAudio;
        out->position_ms = s.positionMs;
        out->duration_ms = s.durationMs;
        out->video_width = s.videoWidth;
        out->video_height = s.videoHeight;
        out->rotation_degrees = s.rotationDegrees;
        out->error = error.c_str();
        static thread_local std::string mediaId, title, cues;
        mediaId = s.currentMediaId;
        title = s.mediaMetadata.title;
        cues.clear();
        for (const auto& cue : s.currentCues.cues) cues += (cues.empty() ? "" : "\n") + cue.text.Text();
        out->current_media_item_index = s.currentMediaItemIndex;
        out->media_item_count = s.mediaItemCount;
        out->has_next_media_item = s.hasNextMediaItem;
        out->has_previous_media_item = s.hasPreviousMediaItem;
        out->repeat_mode = int32_t(s.repeatMode);
        out->shuffle_mode_enabled = s.shuffleModeEnabled;
        out->playback_speed = s.playbackParameters.speed;
        out->buffered_position_ms = s.bufferedPositionMs;
        out->current_media_id = mediaId.c_str();
        out->title = title.c_str();
        out->pixel_width_height_ratio = s.videoSize.pixelWidthHeightRatio;
        out->cues = cues.c_str();
        out->is_live = s.isCurrentMediaItemLive;
        out->is_dynamic = s.isCurrentMediaItemDynamic;
        const std::int64_t offset = p->player->CurrentLiveOffsetMs();
        out->live_offset_ms = offset == kiln::media::kTimeUnset ? -1 : offset;
    } CATCH_VOID
}

namespace {
    kiln::media::MediaItem ToMediaItem(const kiln_media_item& c) {
        kiln::media::MediaItem m = kiln::media::MediaItem::FromUri(ToString(c.uri));
        m.mediaId = ToString(c.media_id);
        m.mimeType = ToString(c.mime_type);
        m.mediaMetadata.title = ToString(c.title);
        m.mediaMetadata.artist = ToString(c.artist);
        m.mediaMetadata.artworkUri = ToString(c.artwork_uri);
        m.clippingConfiguration.startPositionMs = std::max<int64_t>(c.clip_start_ms, 0);
        m.clippingConfiguration.endPositionMs = c.clip_end_ms < 0 ? kiln::media::kTimeEndOfSource : c.clip_end_ms;
        if (c.size >= offsetof(kiln_media_item, live_max_playback_speed) + sizeof c.live_max_playback_speed) {
            auto& live = m.liveConfiguration;
            live.targetOffsetMs = c.live_target_offset_ms < 0 ? kiln::media::kTimeUnset : c.live_target_offset_ms;
            live.minOffsetMs = c.live_min_offset_ms < 0 ? kiln::media::kTimeUnset : c.live_min_offset_ms;
            live.maxOffsetMs = c.live_max_offset_ms < 0 ? kiln::media::kTimeUnset : c.live_max_offset_ms;
            live.minPlaybackSpeed = c.live_min_playback_speed > 0 ? c.live_min_playback_speed : kiln::media::kRateUnset;
            live.maxPlaybackSpeed = c.live_max_playback_speed > 0 ? c.live_max_playback_speed : kiln::media::kRateUnset;
        }
        for (size_t k = 0; c.subtitles && k < c.subtitle_count; ++k) {
            const kiln_subtitle& t = c.subtitles[k];
            m.subtitleConfigurations.push_back({ .uri = ToString(t.uri), .mimeType = ToString(t.mime_type), .language = ToString(t.language),
                                                 .label = ToString(t.label), .selectionFlags = t.selection_flags, .roleFlags = t.role_flags });
        }
        return m;
    }
    kiln::media::MediaItem ToMediaItem(const kiln_media_item_with_drm& c) {
        auto item = ToMediaItem(c.item);
        const auto* drm = c.drm;
        if (!drm || drm->size < sizeof(kiln_media_drm_configuration)) return item;
        auto& config = item.drmConfiguration.emplace(kiln::media::MediaItem::DrmConfiguration{});
        std::copy_n(drm->scheme_uuid, config.scheme.size(), config.scheme.begin());
        config.licenseUri = ToString(drm->license_uri);
        config.forceDefaultLicenseUri = drm->force_default_license_uri;
        if (drm->size >= sizeof(kiln_media_offline_drm_configuration)) {
            const auto& offline = *reinterpret_cast<const kiln_media_offline_drm_configuration*>(drm);
            auto& id = config.offlineLicenseKeySetId.emplace();
            if (offline.key_set_id && offline.key_set_id_size > 0 && offline.key_set_id_size <= std::size_t(INT32_MAX))
                id.assign(offline.key_set_id, offline.key_set_id + offline.key_set_id_size);
        }
        for (std::size_t i = 0; drm->headers && i < drm->header_count; ++i) {
            const auto& h = drm->headers[i];
            if (h.name && h.name[0] && h.value) config.licenseRequestHeaders.emplace_back(h.name, h.value);
        }
        return item;
    }
    template<class Item>
    std::vector<kiln::media::MediaItem> ToMediaItems(const Item* items, size_t count) {
        std::vector<kiln::media::MediaItem> out;
        if (items) {
            out.reserve(count);
            for (std::size_t i = 0; i < count; ++i) out.push_back(ToMediaItem(items[i]));
        }
        return out;
    }
    std::optional<std::vector<media::MediaItem>> ToDrmPlaybackItems(const kiln_media_item_with_drm* items, size_t count,
                                                                  const uint32_t* flags) {
        if (!items && count) return std::nullopt;
        auto result = ToMediaItems(items, count);
        for (std::size_t i = 0; flags && i < count; ++i) {
            if (!flags[i]) continue;
            auto& drm = result[i].drmConfiguration;
            if (flags[i] != KILN_DRM_MULTI_SESSION || !drm || drm->offlineLicenseKeySetId) return std::nullopt;
            drm->multiSession = true;
        }
        return result;
    }
    std::vector<std::string> ToStrings(const char* const* v, size_t n) {
        std::vector<std::string> out;
        for (size_t i = 0; v && i < n; ++i) out.push_back(ToString(v[i]));
        return out;
    }
    template<typename F> void EditSelection(kiln_player* p, F&& f) {
        auto params = p->player->GetTrackSelectionParameters();
        f(params);
        p->player->SetTrackSelectionParameters(std::move(params));
    }
}
KILN_API void kiln_media_item_init(kiln_media_item* item) {
    if (!item) return;
    *item = {};
    item->size = sizeof *item;
    item->clip_end_ms = -1;
    item->live_target_offset_ms = item->live_min_offset_ms = item->live_max_offset_ms = -1;
}
KILN_API void kiln_media_drm_configuration_init(kiln_media_drm_configuration* options) {
    if (!options) return;
    *options = {};
    options->size = sizeof *options;
}
KILN_API void kiln_media_offline_drm_configuration_init(kiln_media_offline_drm_configuration* options) {
    if (!options) return;
    *options = {};
    options->base.size = sizeof *options;
}
KILN_API void kiln_player_set_media_items(kiln_player* p, const kiln_media_item* items, size_t count, bool reset) {
    TRY { if (p) p->player->SetMediaItems(ToMediaItems(items, count), reset); } CATCH_VOID
}
KILN_API void kiln_player_add_media_items(kiln_player* p, int32_t index, const kiln_media_item* items, size_t count) {
    TRY {
        if (!p) return;
        if (index < 0) p->player->AddMediaItems(ToMediaItems(items, count));
        else p->player->AddMediaItems(index, ToMediaItems(items, count));
    } CATCH_VOID
}
KILN_API void kiln_player_set_media_items_with_drm(kiln_player* p, const kiln_media_item_with_drm* items, size_t count, bool reset) {
    TRY { if (p) p->player->SetMediaItems(ToMediaItems(items, count), reset); } CATCH_VOID
}
KILN_API void kiln_player_add_media_items_with_drm(kiln_player* p, int32_t index, const kiln_media_item_with_drm* items, size_t count) {
    TRY {
        if (!p) return;
        if (index < 0) p->player->AddMediaItems(ToMediaItems(items, count));
        else p->player->AddMediaItems(index, ToMediaItems(items, count));
    } CATCH_VOID
}
KILN_API bool kiln_player_set_media_items_with_drm_flags(kiln_player* p, const kiln_media_item_with_drm* items,
                                                        size_t count, const uint32_t* flags, bool reset) {
    TRY {
        if (!p) return false;
        auto converted = ToDrmPlaybackItems(items, count, flags);
        if (!converted) return false;
        p->player->SetMediaItems(std::move(*converted), reset);
        return true;
    } CATCH(false)
}
KILN_API bool kiln_player_add_media_items_with_drm_flags(kiln_player* p, int32_t index, const kiln_media_item_with_drm* items,
                                                        size_t count, const uint32_t* flags) {
    TRY {
        if (!p) return false;
        auto converted = ToDrmPlaybackItems(items, count, flags);
        if (!converted) return false;
        if (index < 0) p->player->AddMediaItems(std::move(*converted));
        else p->player->AddMediaItems(index, std::move(*converted));
        return true;
    } CATCH(false)
}
KILN_API void kiln_player_move_media_items(kiln_player* p, int32_t from, int32_t to, int32_t newIndex) {
    TRY { if (p) p->player->MoveMediaItems(from, to, newIndex); } CATCH_VOID
}
KILN_API void kiln_player_remove_media_items(kiln_player* p, int32_t from, int32_t to) {
    TRY { if (p) p->player->RemoveMediaItems(from, to); } CATCH_VOID
}
KILN_API void kiln_player_prepare(kiln_player* p) {
    TRY { if (p) p->player->Prepare(); } CATCH_VOID
}
KILN_API void kiln_player_stop(kiln_player* p) {
    TRY { if (p) p->player->Stop(); } CATCH_VOID
}
KILN_API void kiln_player_seek_to_media_item(kiln_player* p, int32_t index, int64_t ms) {
    TRY { if (p) p->player->SeekTo(index, ms); } CATCH_VOID
}
KILN_API void kiln_player_seek_to_next(kiln_player* p) {
    TRY { if (p) p->player->SeekToNext(); } CATCH_VOID
}
KILN_API void kiln_player_seek_to_previous(kiln_player* p) {
    TRY { if (p) p->player->SeekToPrevious(); } CATCH_VOID
}
KILN_API void kiln_player_seek_back(kiln_player* p) {
    TRY { if (p) p->player->SeekBack(); } CATCH_VOID
}
KILN_API void kiln_player_seek_forward(kiln_player* p) {
    TRY { if (p) p->player->SeekForward(); } CATCH_VOID
}
KILN_API void kiln_player_set_repeat_mode(kiln_player* p, kiln_repeat_mode mode) {
    TRY { if (p && mode >= KILN_REPEAT_OFF && mode <= KILN_REPEAT_ALL) p->player->SetRepeatMode(kiln::media::RepeatMode(int(mode))); } CATCH_VOID
}
KILN_API void kiln_player_set_shuffle_mode_enabled(kiln_player* p, bool enabled) {
    TRY { if (p) p->player->SetShuffleModeEnabled(enabled); } CATCH_VOID
}
KILN_API void kiln_player_seek_to_default_position(kiln_player* p) {
    TRY { if (p) p->player->SeekToDefaultPosition(); } CATCH_VOID
}
KILN_API void kiln_player_set_playback_parameters(kiln_player* p, float speed, float pitch) {
    TRY { if (p) p->player->SetPlaybackParameters({ speed, pitch }); } CATCH_VOID
}
KILN_API size_t kiln_player_track_count(kiln_player* p) {
    TRY {
        if (!p) return 0;
        const auto& s = rt::Composition::Current() ? rt::CollectAsState(p->player->StateFlow()).Get() : p->player->State();
        size_t n = 0;
        for (const auto& g : s.tracks.groups) n += g.formats.size();
        return n;
    } CATCH(0)
}
KILN_API bool kiln_player_get_track(kiln_player* p, size_t i, kiln_track* out) {
    TRY {
        if (!p || !out) return false;
        const auto& s = rt::Composition::Current() ? rt::CollectAsState(p->player->StateFlow()).Get() : p->player->State();
        static thread_local std::string group, language, label, mime;
        for (const auto& g : s.tracks.groups) {
            if (i >= g.formats.size()) {
                i -= g.formats.size();
                continue;
            }
            const auto& f = g.formats[i];
            group = g.id;
            language = f.language;
            label = f.label;
            mime = f.sampleMimeType;
            *out = { group.c_str(), int32_t(g.type), int32_t(i), language.c_str(), label.c_str(), mime.c_str(), g.trackSupported[i], g.trackSelected[i] };
            return true;
        }
        return false;
    } CATCH(false)
}
KILN_API void kiln_player_set_preferred_audio_languages(kiln_player* p, const char* const* v, size_t n) {
    TRY { if (p) EditSelection(p, [&](auto& t) { t.preferredAudioLanguages = ToStrings(v, n); }); } CATCH_VOID
}
KILN_API void kiln_player_set_preferred_text_languages(kiln_player* p, const char* const* v, size_t n) {
    TRY { if (p) EditSelection(p, [&](auto& t) { t.preferredTextLanguages = ToStrings(v, n); }); } CATCH_VOID
}
KILN_API void kiln_player_set_track_type_disabled(kiln_player* p, int32_t type, bool disabled) {
    TRY { if (p) EditSelection(p, [&](auto& t) { t.SetTrackTypeDisabled(kiln::media::TrackType(type), disabled); }); } CATCH_VOID
}
KILN_API void kiln_player_select_track(kiln_player* p, int32_t type, const char* group, int32_t track) {
    TRY {
        if (!p) return;
        EditSelection(p, [&](auto& t) {
            const auto ty = kiln::media::TrackType(type);
            if (!group) t.ClearOverridesOfType(ty);
            else t.SetOverrideForType({ .type = ty, .groupId = group, .trackIndices = track < 0 ? std::vector<int>{} : std::vector<int>{ track } });
        });
    } CATCH_VOID
}
KILN_API void kiln_player_set_max_video_size(kiln_player* p, int32_t w, int32_t h) {
    TRY { if (p) EditSelection(p, [&](auto& t) { t.SetMaxVideoSize(w < 0 ? INT_MAX : w, h < 0 ? INT_MAX : h); }); } CATCH_VOID
}
KILN_API void kiln_player_set_max_video_bitrate(kiln_player* p, int32_t bitrate) {
    TRY { if (p) EditSelection(p, [&](auto& t) { t.maxVideoBitrate = bitrate < 0 ? INT_MAX : bitrate; }); } CATCH_VOID
}
KILN_API void kiln_player_set_viewport_size(kiln_player* p, int32_t w, int32_t h, bool orientationMayChange) {
    TRY {
        if (!p) return;
        EditSelection(p, [&](auto& t) {
            if (w < 0 || h < 0) t.SetViewportSizeToPhysicalDisplaySize(orientationMayChange);
            else t.SetViewportSize(w, h, orientationMayChange);
        });
    } CATCH_VOID
}
KILN_API void kiln_player_set_audio_attributes(kiln_player* p, int32_t usage, int32_t content, bool handle) {
    TRY {
        if (p) p->player->SetAudioAttributes({ kiln::media::AudioUsage(usage), kiln::media::AudioContentType(content) }, handle);
    } CATCH_VOID
}
KILN_API void kiln_player_set_handle_audio_becoming_noisy(kiln_player* p, bool handle) {
    TRY { if (p) p->player->SetHandleAudioBecomingNoisy(handle); } CATCH_VOID
}

struct kiln_tts {
    kiln::speech::TextToSpeech* tts;
};
struct kiln_speech_recognizer {
    kiln::speech::SpeechRecognizer* recognizer;
};
KILN_API kiln_tts* kiln_remember_tts(kiln_key key, const char* engine) {
    TRY {
        kiln_tts* out = nullptr;
        InGroup(key, [&] {
            auto& c = *rt::Composition::Current();
            auto& t = c.RememberNew<kiln::speech::TextToSpeech>({}, {}, ToString(engine));
            out = &c.Remember<kiln_tts>([&] { return kiln_tts{ &t }; });
        });
        return out;
    } CATCH(nullptr)
}
KILN_API void kiln_tts_set_listener(kiln_tts* t, kiln_fn_tts_event listener) {
    auto owned = kiln::capi::Own(listener);
    TRY {
        if (!t) return;
        auto event = [owned](kiln_tts_event e, const std::string* id, int32_t a, int32_t b) {
            kiln::capi::CallbackScope scope;
            owned->f.call(owned->f.user, e, id ? id->c_str() : nullptr, a, b);
        };
        t->tts->SetOnStatusChanged([event](kiln::speech::TtsStatus s) {
            event(s == kiln::speech::TtsStatus::Ready ? KILN_TTS_ENGINE_READY : KILN_TTS_ENGINE_FAILED, nullptr, 0, 0);
        });
        t->tts->SetListener({
            .onStart = [event](const std::string& id) { event(KILN_TTS_START, &id, 0, 0); },
            .onDone = [event](const std::string& id) { event(KILN_TTS_DONE, &id, 0, 0); },
            .onError = [event](const std::string& id, kiln::speech::TtsError e) { event(KILN_TTS_ERROR, &id, int32_t(e), 0); },
            .onStop = [event](const std::string& id, bool interrupted) { event(KILN_TTS_STOP, &id, interrupted, 0); },
            .onRangeStart = [event](const std::string& id, int start, int end) { event(KILN_TTS_RANGE_START, &id, start, end); },
        });
    } CATCH_VOID
}
KILN_API int32_t kiln_tts_status(kiln_tts* t) {
    TRY { return t ? int32_t(t->tts->Status()) : 2; } CATCH(2)
}
KILN_API bool kiln_tts_speak(kiln_tts* t, const char* text, bool flush, const char* id) {
    TRY {
        if (!t || !text) return false;
        return t->tts->Speak(text, { .queue = flush ? kiln::speech::QueueMode::Flush : kiln::speech::QueueMode::Add, .id = ToString(id) });
    } CATCH(false)
}
KILN_API void kiln_tts_stop(kiln_tts* t) {
    TRY { if (t) t->tts->Stop(); } CATCH_VOID
}
KILN_API bool kiln_tts_is_speaking(kiln_tts* t) {
    TRY { return t && t->tts->IsSpeaking(); } CATCH(false)
}
KILN_API void kiln_tts_set_speech_rate(kiln_tts* t, float rate) {
    TRY { if (t) t->tts->SetSpeechRate(rate); } CATCH_VOID
}
KILN_API void kiln_tts_set_pitch(kiln_tts* t, float pitch) {
    TRY { if (t) t->tts->SetPitch(pitch); } CATCH_VOID
}
KILN_API int32_t kiln_tts_set_language(kiln_tts* t, const char* tag) {
    TRY { return t && tag ? int32_t(t->tts->SetLanguage(tag)) : -2; } CATCH(-2)
}
KILN_API kiln_speech_recognizer* kiln_remember_speech_recognizer(kiln_key key, bool onDevice) {
    TRY {
        kiln_speech_recognizer* out = nullptr;
        InGroup(key, [&] {
            auto& c = *rt::Composition::Current();
            auto& r = c.RememberNew<kiln::speech::SpeechRecognizer>({}, {}, onDevice);
            out = &c.Remember<kiln_speech_recognizer>([&] { return kiln_speech_recognizer{ &r }; });
        });
        return out;
    } CATCH(nullptr)
}
KILN_API void kiln_speech_recognizer_set_listener(kiln_speech_recognizer* r, kiln_fn_recognition listener) {
    auto owned = kiln::capi::Own(listener);
    TRY {
        if (!r) return;
        auto event = [owned](kiln_recognition_event e, const std::string& text, float value) {
            kiln::capi::CallbackScope scope;
            owned->f.call(owned->f.user, e, text.c_str(), value);
        };
        r->recognizer->SetListener({
            .onReadyForSpeech = [event] { event(KILN_RECOGNITION_READY, {}, 0); },
            .onBeginningOfSpeech = [event] { event(KILN_RECOGNITION_BEGINNING, {}, 0); },
            .onRmsChanged = [event](float db) { event(KILN_RECOGNITION_RMS, {}, db); },
            .onEndOfSpeech = [event] { event(KILN_RECOGNITION_END, {}, 0); },
            .onPartialResults = [event](const kiln::speech::RecognitionResult& p) { event(KILN_RECOGNITION_PARTIAL, p.Best(), 0); },
            .onResults = [event](const kiln::speech::RecognitionResult& p) { event(KILN_RECOGNITION_RESULTS, p.Best(), 0); },
            .onError = [event](kiln::speech::RecognitionError e) { event(KILN_RECOGNITION_ERROR, {}, float(int(e))); },
        });
    } CATCH_VOID
}
KILN_API void kiln_speech_recognizer_start(kiln_speech_recognizer* r, const char* language, bool partial) {
    TRY { if (r) r->recognizer->Start({ .language = ToString(language), .partialResults = partial }); } CATCH_VOID
}
KILN_API void kiln_speech_recognizer_stop(kiln_speech_recognizer* r) {
    TRY { if (r) r->recognizer->Stop(); } CATCH_VOID
}
KILN_API void kiln_speech_recognizer_cancel(kiln_speech_recognizer* r) {
    TRY { if (r) r->recognizer->Cancel(); } CATCH_VOID
}
KILN_API bool kiln_speech_recognition_available(bool onDevice) {
    TRY { return onDevice ? kiln::speech::SpeechRecognizer::IsOnDeviceAvailable() : kiln::speech::SpeechRecognizer::IsAvailable(); } CATCH(false)
}
struct kiln_media_session {
    kiln::media::MediaSession* session;
};
KILN_API void kiln_media_session_options_init(kiln_media_session_options* o) {
    if (!o) return;
    *o = {};
    o->size = sizeof(*o);
    o->notification = true;
}
KILN_API kiln_media_session* kiln_remember_media_session(kiln_key key, kiln_player* p, const kiln_media_session_options* in) {
    TRY {
        if (!p) return nullptr;
        const auto o = ReadOptions(in, kiln_media_session_options_init);
        kiln_media_session* out = nullptr;
        InGroup(key, [&] {
            auto& c = *rt::Composition::Current();
            kiln::media::MediaSessionOptions options;
            if (o.on_skip_to_previous.call) options.onSkipToPrevious = Fn(o.on_skip_to_previous);
            if (o.on_skip_to_next.call) options.onSkipToNext = Fn(o.on_skip_to_next);
            options.sessionActivityUri = ToString(o.session_activity_uri);
            options.notification = o.notification;
            if (o.on_custom_command.call) options.onCustomCommand = Fn(o.on_custom_command);
            if (auto f = Own(o.on_set_rating))
                options.onSetRating = [f](const kiln::media::Rating& r) {
                    CallbackScope scope;
                    f->f.call(f->f.user, int32_t(r.kind), r.isRated, r.liked, r.maxStars, r.value);
                };
            if (auto f = Own(o.on_media_request))
                options.onAddMediaItems = [f](std::vector<kiln::media::MediaItem> items) -> std::optional<std::vector<kiln::media::MediaItem>> {
                    if (items.empty()) return std::nullopt;
                    const auto& r = items[0];
                    CallbackScope scope;
                    const char* uri = f->f.call(f->f.user, r.mediaId.c_str(), r.requestMetadata.mediaUri.c_str(), r.requestMetadata.searchQuery.c_str());
                    if (!uri) return std::nullopt;
                    kiln::media::MediaItem item = kiln::media::MediaItem::FromUri(uri);
                    item.mediaId = r.mediaId;
                    item.requestMetadata = r.requestMetadata;
                    return std::vector<kiln::media::MediaItem>{ std::move(item) };
                };
            auto& session = c.RememberNew<kiln::media::MediaSession>({}, {}, *p->player, std::move(options));
            out = &c.Remember<kiln_media_session>([&] { return kiln_media_session{ &session }; });
        });
        return out;
    } CATCH(nullptr)
}
KILN_API void kiln_command_button_init(kiln_command_button* b) {
    if (!b) return;
    *b = {};
    b->enabled = true;
    b->compact_view_index = -1;
}
KILN_API void kiln_media_session_set_media_button_preferences(kiln_media_session* s, const kiln_command_button* buttons, size_t count) {
    TRY {
        if (!s) return;
        std::vector<kiln::media::CommandButton> out;
        for (size_t i = 0; buttons && i < count; ++i) {
            const kiln_command_button& b = buttons[i];
            kiln::media::CommandButton c;
            c.icon = b.icon;
            c.iconResource = ToString(b.icon_resource);
            c.displayName = ToString(b.display_name);
            c.customAction = ToString(b.custom_action);
            if (c.customAction.empty() && b.player_command > 0) c.playerCommand = kiln::media::PlayerCommand(b.player_command);
            for (size_t j = 0; b.slots && j < b.slot_count; ++j) c.slots.push_back(b.slots[j]);
            c.enabled = b.enabled;
            c.compactViewIndex = b.compact_view_index;
            out.push_back(std::move(c));
        }
        s->session->SetMediaButtonPreferences(std::move(out));
    } CATCH_VOID
}
KILN_API void kiln_media_session_set_extras(kiln_media_session* s, const char* const* keys, const char* const* values, size_t count) {
    TRY {
        if (!s) return;
        std::map<std::string, std::string> extras;
        for (size_t i = 0; keys && values && i < count; ++i) extras[ToString(keys[i])] = ToString(values[i]);
        s->session->SetSessionExtras(std::move(extras));
    } CATCH_VOID
}
KILN_API void kiln_media_session_set_metadata(kiln_media_session* s, const char* title, const char* artist, const char* album, const char* artwork) {
    TRY {
        if (s) s->session->SetMetadata({ .title = ToString(title), .artist = ToString(artist), .albumTitle = ToString(album),
                                         .artworkUri = ToString(artwork) });
    } CATCH_VOID
}

KILN_API void kiln_video_surface(kiln_key key, const kiln_modifier* m, kiln_player* p, bool keep) {
    TRY {
        if (!p) return;
        const ui::Modifier mod = ToModifier(m);
        InGroup(key, [&] { fd::VideoSurface(mod, *p->player, keep); });
    } CATCH_VOID
}
KILN_API void kiln_protected_video_surface(kiln_key key, const kiln_modifier* m, kiln_player* p, bool keep) {
    TRY {
        if (!p) return;
        const ui::Modifier mod = ToModifier(m);
        InGroup(key, [&] { fd::VideoSurface(mod, *p->player, fd::VideoSurfaceOptions{ .keepAspectRatio = keep, .protectedPlayback = true }); });
    } CATCH_VOID
}
KILN_API const char* kiln_find_camera(int32_t facing) {
    TRY {
        static thread_local std::string id;
        auto camera = kiln::media::FindCamera(facing == 0 ? kiln::media::LensFacing::Front : facing == 2 ? kiln::media::LensFacing::External : kiln::media::LensFacing::Back);
        if (!camera) return nullptr;
        id = camera->id;
        return id.c_str();
    } CATCH(nullptr)
}
KILN_API void kiln_camera_preview(kiln_key key, const kiln_modifier* m, const char* id) {
    TRY {
        const ui::Modifier mod = ToModifier(m);
        const std::string camera = ToString(id);
        InGroup(key, [&] { fd::CameraPreview(mod, camera); });
    } CATCH_VOID
}

KILN_API bool kiln_check_self_permission(const char* permission) {
    TRY { return kiln::ui::CheckSelfPermission(ToString(permission)); } CATCH(false)
}
struct kiln_camera_presence_subscription { std::shared_ptr<void> watch; };
KILN_API kiln_camera_presence_subscription* kiln_camera_listen_for_presence(kiln_fn_camera_presence_change listener) {
    TRY {
        auto owned = Own(listener);
        if (!owned) return nullptr;
        auto watch = media::ListenForCameraPresence([owned](const media::CameraPresenceChange& change) {
            std::vector<const char*> added, removed;
            added.reserve(change.added.size());
            removed.reserve(change.removed.size());
            for (const auto& id : change.added) added.push_back(id.c_str());
            for (const auto& id : change.removed) removed.push_back(id.c_str());
            const kiln_camera_presence_change event{added.data(), added.size(), removed.data(), removed.size()};
            CallbackScope scope;
            owned->f.call(owned->f.user, &event);
        });
        return watch ? new kiln_camera_presence_subscription{std::move(watch)} : nullptr;
    } CATCH(nullptr)
}
KILN_API void kiln_camera_presence_unsubscribe(kiln_camera_presence_subscription* subscription) { delete subscription; }

struct kiln_camera {
    kiln::media::Camera* camera;
};
namespace {
    const media::CameraState& ObservedCameraState(media::Camera& camera, rt::Key site = {}) {
        if (!rt::Composition::Current()) return camera.State();
        auto& flow = camera.StateFlow();
        // A remembered handle can point to a replacement camera. Seed a fresh state at that
        // call site immediately rather than showing the retired session until collection starts.
        const rt::Key session(std::int64_t(site.value ^ reinterpret_cast<std::uintptr_t>(flow.Identity())));
        return rt::CollectAsState(flow, session).Get();
    }

    kiln::media::CameraDone CameraDone(kiln_fn_camera_done f) {
        auto o = Own(f);
        if (!o) return {};
        return [o](std::optional<kiln::media::CameraError> e) {
            CallbackScope s;
            o->f.call(o->f.user, e ? e->message.c_str() : nullptr);
        };
    }
}
KILN_API kiln_camera* kiln_remember_camera(kiln_key key, const char* id, bool imageCapture, int32_t captureMode, int32_t flashMode) {
    TRY {
        kiln_camera* out = nullptr;
        const std::string cameraId = ToString(id);
        InGroup(key, [&] {
            auto& c = *rt::Composition::Current();
            kiln::media::CameraOptions options;
            if (imageCapture)
                options.imageCapture = kiln::media::ImageCaptureOptions{ .captureMode = media::CaptureMode(captureMode == 0 || captureMode == 2 ? captureMode : 1),
                                                                         .flashMode = kiln::media::FlashMode(std::clamp(flashMode, 0, 2)) };
            auto& cam = c.RememberNew<kiln::media::Camera>(rt::Keys{ cameraId, imageCapture }, {}, cameraId, options);
            auto& handle = c.Remember<kiln_camera>([&] { return kiln_camera{ &cam }; });
            handle.camera = &cam;
            out = &handle;
        });
        return out;
    } CATCH(nullptr)
}
KILN_API kiln_camera* kiln_remember_video_camera(kiln_key key, const char* id, bool imageCapture, bool videoCapture) {
    TRY {
        kiln_camera* out = nullptr;
        const std::string cameraId = ToString(id);
        InGroup(key, [&] {
            auto& c = *rt::Composition::Current();
            kiln::media::CameraOptions options;
            if (imageCapture) options.imageCapture = kiln::media::ImageCaptureOptions{};
            if (videoCapture) options.videoCapture = kiln::media::VideoCaptureOptions{};
            auto& cam = c.RememberNew<kiln::media::Camera>(rt::Keys{ cameraId, imageCapture, videoCapture }, {}, cameraId, options);
            auto& handle = c.Remember<kiln_camera>([&] { return kiln_camera{ &cam }; });
            handle.camera = &cam;
            out = &handle;
        });
        return out;
    } CATCH(nullptr)
}
KILN_API void kiln_camera_options_init(kiln_camera_options* o) {
    if (!o) return;
    *o = { .size = sizeof(*o), .capture_mode = int32_t(media::CaptureMode::MinimizeLatency),
           .flash_mode = int32_t(media::FlashMode::Off) };
}
KILN_API void kiln_camera_session_features_init(kiln_camera_session_features* out) {
    if (out) *out = { .size = sizeof(*out) };
}
KILN_API kiln_camera* kiln_remember_configured_camera(kiln_key key, const char* id, const kiln_camera_options* in,
                                                     const kiln_camera_analysis_options* inputAnalysis,
                                                     const kiln_camera_session_features* inputFeatures) {
    return kiln_remember_camera_with_constraints(key, id, in, inputAnalysis, inputFeatures, nullptr);
}
KILN_API void kiln_camera_session_constraints_init(kiln_camera_session_constraints* out) {
    if (out) *out = { .size = sizeof(*out) };
}
KILN_API size_t kiln_camera_frame_rate_ranges(const char* id, kiln_camera_frame_rate_range* ranges, size_t capacity) {
    TRY {
        const auto cameraId = ToString(id);
        for (const auto& info : media::Cameras()) if (info.id == cameraId) {
            if (ranges) for (std::size_t i = 0; i < std::min(capacity, info.targetFrameRateRanges.size()); ++i)
                ranges[i] = { info.targetFrameRateRanges[i].first, info.targetFrameRateRanges[i].second };
            return info.targetFrameRateRanges.size();
        }
        return 0;
    } CATCH(0)
}
static kiln_camera* RememberConstrainedCamera(kiln_key key, const char* id, const kiln_camera_options* in,
    const kiln_camera_analysis_options* inputAnalysis, const kiln_camera_session_features* inputFeatures,
    const kiln_camera_session_constraints* inputConstraints, bool videoOnly, const kiln_camera_resolution_options* resolutions = nullptr,
    const kiln_camera_view_port* viewPort = nullptr, const kiln_camera_resolution_selector* postview = nullptr) {
    using Filter = kiln_fn_camera_resolution_filter;
    const auto own = [](const auto* selector) { return kiln::capi::Own(selector ? selector->filter : Filter{}); };
    const auto previewFilter = own(resolutions ? resolutions->preview : nullptr);
    const auto stillFilter = own(resolutions ? resolutions->still : nullptr);
    const auto analysisFilter = own(resolutions ? resolutions->analysis : nullptr);
    const auto postviewFilter = own(postview);
    TRY {
        const auto o = ReadOptions(in, kiln_camera_options_init);
        const auto a = ReadOptions(inputAnalysis, kiln_camera_analysis_options_init);
        const auto f = ReadOptions(inputFeatures, kiln_camera_session_features_init);
        const auto constraints = ReadOptions(inputConstraints, kiln_camera_session_constraints_init);
        if (viewPort && (viewPort->aspect_ratio.width <= 0 || viewPort->aspect_ratio.height <= 0 ||
            viewPort->rotation_degrees % 90 != 0 || viewPort->scale < KILN_CAMERA_VIEW_PORT_FILL_START ||
            viewPort->scale > KILN_CAMERA_VIEW_PORT_FIT)) return nullptr;
        const auto rate = constraints.frame_rate;
        const bool exactRate = rate.minimum || rate.maximum;
        if (exactRate && (rate.minimum <= 0 || rate.maximum < rate.minimum)) return nullptr;
        const bool grouped = constraints.required_count || constraints.preferred_count;
        if (videoOnly && (!grouped || !o.video_capture || o.image_capture)) return nullptr;
        if (grouped && (exactRate || f.preview_stabilization != KILN_CAMERA_FEATURE_DEFAULT ||
            f.video_stabilization != KILN_CAMERA_FEATURE_DEFAULT)) return nullptr;
        std::optional<media::OrdinaryCameraFeatureGroup> group;
        auto convert = [](const auto* items, std::size_t count, std::vector<media::OrdinaryCameraFeature>& to) {
            if (!items && count) return false;
            for (std::size_t i = 0; i < count; ++i) {
                const auto& feature = items[i];
                if (feature.maximum_fps && feature.kind != KILN_CAMERA_GROUP_FRAME_RATE) return false;
                switch (feature.kind) {
                    case KILN_CAMERA_GROUP_STABILIZATION:
                        if (feature.value < KILN_CAMERA_STABILIZATION_OFF || feature.value > KILN_CAMERA_STABILIZATION_PREVIEW) return false;
                        to.emplace_back(media::StabilizationMode(feature.value));
                        break;
                    case KILN_CAMERA_GROUP_FRAME_RATE:
                        if (feature.value <= 0 || feature.maximum_fps < feature.value) return false;
                        to.emplace_back(std::pair{int(feature.value), int(feature.maximum_fps)});
                        break;
                    case KILN_CAMERA_GROUP_QUALITY:
                        if (feature.value < KILN_CAMERA_GROUP_QUALITY_SD || feature.value > KILN_CAMERA_GROUP_QUALITY_UHD) return false;
                        to.emplace_back(media::Quality(int(media::Quality::Sd) + feature.value));
                        break;
                    case KILN_CAMERA_GROUP_HLG10:
                        if (feature.value != 0) return false;
                        to.emplace_back(media::CameraGroupDynamicRange::Hlg10);
                        break;
                    case KILN_CAMERA_GROUP_STILL_FORMAT:
                        if (feature.value != KILN_CAMERA_CAPTURE_JPEG && feature.value != KILN_CAMERA_CAPTURE_JPEG_ULTRA_HDR) return false;
                        to.emplace_back(media::ImageCaptureFormat(feature.value));
                        break;
                    default: return false;
                }
            }
            return true;
        };
        if (grouped) {
            group.emplace();
            group->videoOnly = videoOnly;
            if (!convert(constraints.required, constraints.required_count, group->required) ||
                !convert(constraints.preferred, constraints.preferred_count, group->preferred)) return nullptr;
        }
        const auto validSetting = [](int32_t v) { return v >= KILN_CAMERA_FEATURE_DEFAULT && v <= KILN_CAMERA_FEATURE_ENABLED; };
        if (!validSetting(f.preview_stabilization) || !validSetting(f.video_stabilization) || !validSetting(f.analysis_pixel_shift) ||
            (!o.video_capture && f.video_stabilization != KILN_CAMERA_FEATURE_DEFAULT) ||
            (!inputAnalysis && f.analysis_pixel_shift != KILN_CAMERA_FEATURE_DEFAULT)) return nullptr;
        if (inputAnalysis && (a.format < KILN_CAMERA_ANALYSIS_YUV420 || a.format > KILN_CAMERA_ANALYSIS_PRIVATE ||
            a.backpressure < KILN_CAMERA_ANALYSIS_KEEP_LATEST || a.backpressure > KILN_CAMERA_ANALYSIS_BLOCK_PRODUCER ||
            a.coordinates < KILN_CAMERA_ANALYSIS_ORIGINAL || a.coordinates > KILN_CAMERA_ANALYSIS_SENSOR)) return nullptr;
        const auto setting = [](int32_t v) -> std::optional<bool> {
            if (v == KILN_CAMERA_FEATURE_DEFAULT) return std::nullopt;
            return v == KILN_CAMERA_FEATURE_ENABLED;
        };
        const auto convertSelector = [](const kiln_camera_resolution_selector* in, const auto& filter) -> std::optional<media::ResolutionSelector> {
            if (!in) return std::nullopt;
            if ((in->aspect != KILN_CAMERA_RESOLUTION_4_3 && in->aspect != KILN_CAMERA_RESOLUTION_16_9) ||
                in->fallback < KILN_CAMERA_RESOLUTION_EXACT || in->fallback > KILN_CAMERA_RESOLUTION_LOWER ||
                in->bound.width < 0 || in->bound.height < 0 || bool(in->bound.width) != bool(in->bound.height))
                throw std::invalid_argument("Invalid camera resolution selector.");
            media::ResolutionSelector result{
                .aspect = media::ResolutionAspectRatio(in->aspect),
                .aspectFallback = in->exact_aspect ? media::AspectRatioFallback::None : media::AspectRatioFallback::Auto,
                .preferHigherResolution = in->prefer_higher_resolution,
            };
            if (in->bound.width) result.strategy = media::ResolutionStrategy{
                {in->bound.width, in->bound.height}, media::ResolutionFallback(in->fallback)};
            if (filter) result.filter = [filter](std::span<const ui::IntSize> input, int rotation) {
                std::vector<kiln_int_size> values;
                for (auto s : input) values.push_back({s.width, s.height});
                kiln::capi::CallbackScope scope;
                const auto count = filter->f.call(filter->f.user, values.data(), values.size(), rotation);
                if (count > values.size()) throw std::invalid_argument("Camera resolution filter returned too many sizes.");
                std::vector<ui::IntSize> ordered;
                for (std::size_t i = 0; i < count; ++i) ordered.push_back({values[i].width, values[i].height});
                return ordered;
            };
            return result;
        };
        if (resolutions && ((resolutions->still && !o.image_capture) || (resolutions->analysis && !inputAnalysis) ||
            resolutions->target_rotation_degrees % 90 != 0)) return nullptr;
        if (postview && (!o.image_capture || o.extension_mode <= 0)) return nullptr;
        const auto cameraId = ToString(id);
        if (cameraId.empty() || o.extension_mode < 0 ||
            (o.image_capture && (o.image_capture_format < KILN_CAMERA_CAPTURE_JPEG ||
                                 o.image_capture_format > KILN_CAMERA_CAPTURE_RAW_JPEG))) return nullptr;
        kiln_camera* result = nullptr;
        InGroup(key, [&] {
            struct Bound {
                std::unique_ptr<media::Camera> camera;
                rt::Keys config;
                kiln_camera handle{};
            };
            auto& c = *rt::Composition::Current();
            auto& bound = c.Remember<Bound>([] { return Bound{}; });
            rt::Keys config{ cameraId, o.image_capture, o.video_capture, o.auto_rotation_enabled, o.capture_mode, o.flash_mode,
                             o.extension_mode, o.image_capture_format, o.still_options,
                             f.preview_stabilization, f.video_stabilization, f.analysis_pixel_shift,
                             rate.minimum, rate.maximum, constraints.required_count, constraints.preferred_count, bool(inputAnalysis), videoOnly };
            for (const auto& [items, count] : { std::pair{constraints.required, constraints.required_count},
                     std::pair{constraints.preferred, constraints.preferred_count} })
                for (std::size_t i = 0; i < count; ++i) {
                    const auto& feature = items[i];
                    const rt::Keys featureKey{feature.kind, feature.value, feature.maximum_fps};
                    config.hashes.insert(config.hashes.end(), featureKey.hashes.begin(), featureKey.hashes.end());
                }
            if (inputAnalysis) {
                const rt::Keys analysisKey{ a.format, a.target_width, a.target_height, a.backpressure,
                    a.queue_depth, a.coordinates, a.rotate_output };
                config.hashes.insert(config.hashes.end(), analysisKey.hashes.begin(), analysisKey.hashes.end());
            }
            config.hashes.push_back(viewPort != nullptr);
            if (viewPort) {
                const rt::Keys cropKey{viewPort->aspect_ratio.width, viewPort->aspect_ratio.height, viewPort->rotation_degrees,
                    int(viewPort->scale), viewPort->right_to_left};
                config.hashes.insert(config.hashes.end(), cropKey.hashes.begin(), cropKey.hashes.end());
            }
            if (resolutions || postview) {
                config.hashes.push_back(std::hash<int>{}(resolutions ? resolutions->target_rotation_degrees : 0));
                for (auto* s : {resolutions ? resolutions->preview : nullptr, resolutions ? resolutions->still : nullptr,
                                resolutions ? resolutions->analysis : nullptr, postview}) {
                    config.hashes.push_back(s != nullptr);
                    if (s) {
                        const rt::Keys selectorKey{int(s->aspect), s->exact_aspect, s->prefer_higher_resolution, s->bound.width,
                            s->bound.height, int(s->fallback), s->filter.call, s->filter_revision};
                        config.hashes.insert(config.hashes.end(), selectorKey.hashes.begin(), selectorKey.hashes.end());
                    }
                }
            }
            if (!bound.camera || bound.config != config) {
                media::CameraOptions options;
                if (o.image_capture) options.imageCapture = media::ImageCaptureOptions{
                    .captureMode = media::CaptureMode(o.capture_mode == 0 || o.capture_mode == 2 ? o.capture_mode : 1),
                    .flashMode = media::FlashMode(std::clamp(o.flash_mode, 0, 2)),
                    .postviewEnabled = (o.still_options & KILN_CAMERA_STILL_POSTVIEW) != 0,
                    .outputFormat = media::ImageCaptureFormat(o.image_capture_format),
                };
                if (o.video_capture) options.videoCapture = media::VideoCaptureOptions{
                    .stabilizationEnabled = setting(f.video_stabilization),
                };
                options.extensionMode = media::ExtensionMode(o.extension_mode);
                options.autoRotationEnabled = o.auto_rotation_enabled;
                options.previewStabilizationEnabled = setting(f.preview_stabilization);
                if (exactRate) options.targetFrameRate = std::pair{int(rate.minimum), int(rate.maximum)};
                options.featureGroup = std::move(group);
                if (inputAnalysis) options.imageAnalysis = media::ImageAnalysisOptions{
                    .format = media::AnalysisFormat(a.format), .targetResolution = { a.target_width, a.target_height },
                    .backpressure = media::AnalysisBackpressure(a.backpressure), .queueDepth = a.queue_depth,
                    .outputImageRotationEnabled = a.rotate_output, .coordinates = media::AnalysisCoordinates(a.coordinates),
                    .onePixelShiftEnabled = setting(f.analysis_pixel_shift),
                };
                if (resolutions) {
                    options.resolutionTargetRotationDegrees = resolutions->target_rotation_degrees;
                    options.previewResolutionSelector = convertSelector(resolutions->preview, previewFilter);
                    if (options.imageCapture) options.imageCapture->resolutionSelector = convertSelector(resolutions->still, stillFilter);
                    if (options.imageAnalysis) options.imageAnalysis->resolutionSelector = convertSelector(resolutions->analysis, analysisFilter);
                }
                if (postview) options.imageCapture->postviewResolutionSelector = convertSelector(postview, postviewFilter);
                if (viewPort) options.viewPort = media::CameraViewPort{
                    {viewPort->aspect_ratio.width, viewPort->aspect_ratio.height}, viewPort->rotation_degrees,
                    media::ViewPortScale(viewPort->scale), viewPort->right_to_left};
                // Close before reopening the same ID. Surface teardown ignores expired bindings.
                bound.handle.camera = nullptr;
                bound.camera.reset();
                bound.camera = std::make_unique<media::Camera>(cameraId, std::move(options));
                bound.config = std::move(config);
            }
            bound.handle.camera = bound.camera.get();
            result = &bound.handle;
        });
        return result;
    } CATCH(nullptr)
}
namespace {
    kiln_camera_group_feature ToCSelectedFeature(const media::OrdinaryCameraFeature& feature) {
        return std::visit([](auto value) -> kiln_camera_group_feature {
            using T = decltype(value);
            if constexpr (std::is_same_v<T, media::StabilizationMode>) return {KILN_CAMERA_GROUP_STABILIZATION, int(value), 0};
            else if constexpr (std::is_same_v<T, std::pair<int,int>>) return {KILN_CAMERA_GROUP_FRAME_RATE, value.first, value.second};
            else if constexpr (std::is_same_v<T, media::Quality>) return {KILN_CAMERA_GROUP_QUALITY, int(value) - int(media::Quality::Sd), 0};
            else if constexpr (std::is_same_v<T, media::ImageCaptureFormat>) return {KILN_CAMERA_GROUP_STILL_FORMAT, int(value), 0};
            else return {KILN_CAMERA_GROUP_HLG10, 0, 0};
        }, feature);
    }
}
KILN_API bool kiln_camera_get_selected_video_quality(kiln_camera* camera, kiln_camera_group_quality* quality) {
    TRY {
        if (!camera || !camera->camera) return false;
        const auto selected = camera->camera->SelectedVideoQuality();
        if (!selected) return false;
        if (quality) *quality = kiln_camera_group_quality(int(*selected) - int(media::Quality::Sd));
        return true;
    } CATCH(false)
}
KILN_API bool kiln_camera_get_selected_features(kiln_camera* camera, kiln_camera_group_feature* features,
                                               size_t capacity, size_t* count) {
    TRY {
        if (count) *count = 0;
        if (!camera || !camera->camera) return false;
        const auto selection = camera->camera->SelectedFeatures();
        if (!selection) return false;
        if (count) *count = selection->size();
        if (features) for (size_t i = 0; i < std::min(capacity, selection->size()); ++i)
            features[i] = ToCSelectedFeature((*selection)[i]);
        return true;
    } CATCH(false)
}
KILN_API bool kiln_camera_observe_selected_features(kiln_camera* camera, kiln_fn_camera_selected_features observer) {
    TRY {
        auto callback = Own(observer);
        if (!camera || !camera->camera || !callback) return false;
        return camera->camera->ObserveSelectedFeatures([callback = std::move(callback)](std::span<const media::OrdinaryCameraFeature> selection) {
            std::vector<kiln_camera_group_feature> features;
            features.reserve(selection.size());
            for (const auto& feature : selection) features.push_back(ToCSelectedFeature(feature));
            kiln::capi::CallbackScope scope;
            callback->f.call(callback->f.user, features.data(), features.size());
        });
    } CATCH(false)
}
KILN_API kiln_camera* kiln_remember_camera_with_constraints(kiln_key key, const char* id, const kiln_camera_options* in,
    const kiln_camera_analysis_options* analysis, const kiln_camera_session_features* features,
    const kiln_camera_session_constraints* constraints) {
    return RememberConstrainedCamera(key, id, in, analysis, features, constraints, false);
}
KILN_API kiln_camera* kiln_remember_camera_with_resolutions(kiln_key key, const char* id, const kiln_camera_options* in,
    const kiln_camera_analysis_options* analysis, const kiln_camera_session_features* features,
    const kiln_camera_session_constraints* constraints, const kiln_camera_resolution_options* resolutions) {
    return RememberConstrainedCamera(key, id, in, analysis, features, constraints, false, resolutions);
}
KILN_API kiln_camera* kiln_remember_camera_with_view_port(kiln_key key, const char* id, const kiln_camera_options* in,
    const kiln_camera_analysis_options* analysis, const kiln_camera_session_features* features,
    const kiln_camera_session_constraints* constraints, const kiln_camera_resolution_options* resolutions,
    const kiln_camera_view_port* viewPort) {
    return RememberConstrainedCamera(key, id, in, analysis, features, constraints, false, resolutions, viewPort);
}
KILN_API kiln_camera* kiln_remember_camera_with_postview_resolution(kiln_key key, const char* id, const kiln_camera_options* in,
    const kiln_camera_resolution_options* resolutions, const kiln_camera_view_port* viewPort,
    const kiln_camera_resolution_selector* postview) {
    return RememberConstrainedCamera(key, id, in, nullptr, nullptr, nullptr, false, resolutions, viewPort, postview);
}
KILN_API kiln_camera* kiln_remember_video_camera_with_constraints(kiln_key key, const char* id, const kiln_camera_options* in,
    const kiln_camera_session_constraints* constraints) {
    return kiln_remember_video_camera_with_view_port(key, id, in, constraints, nullptr);
}
KILN_API kiln_camera* kiln_remember_video_camera_with_view_port(kiln_key key, const char* id, const kiln_camera_options* in,
    const kiln_camera_session_constraints* constraints, const kiln_camera_view_port* viewPort) {
    return RememberConstrainedCamera(key, id, in, nullptr, nullptr, constraints, true, nullptr, viewPort);
}
KILN_API kiln_camera* kiln_remember_camera_with_options(kiln_key key, const char* id, const kiln_camera_options* in) {
    return kiln_remember_configured_camera(key, id, in, nullptr, nullptr);
}
KILN_API void kiln_camera_analysis_options_init(kiln_camera_analysis_options* o) {
    if (o) *o = { .size = sizeof(*o), .format = KILN_CAMERA_ANALYSIS_YUV420, .target_width = 640, .target_height = 480,
        .backpressure = KILN_CAMERA_ANALYSIS_KEEP_LATEST, .queue_depth = 6, .coordinates = KILN_CAMERA_ANALYSIS_ORIGINAL };
}
KILN_API bool kiln_camera_supports_private_analysis(const char* id) {
    TRY {
        const auto cameraId = ToString(id);
        return std::ranges::any_of(media::Cameras(), [&](const auto& info) { return info.id == cameraId && info.privateAnalysisAvailable; });
    } CATCH(false)
}
KILN_API kiln_camera* kiln_remember_camera_with_analysis(kiln_key key, const char* id, const kiln_camera_options* in,
                                                       const kiln_camera_analysis_options* analysis) {
    if (analysis) return kiln_remember_configured_camera(key, id, in, analysis, nullptr);
    kiln_camera_analysis_options defaults;
    kiln_camera_analysis_options_init(&defaults);
    return kiln_remember_configured_camera(key, id, in, &defaults, nullptr);
}
KILN_API bool kiln_camera_supports_stabilization(const char* id, int32_t mode) {
    TRY {
        if (mode != KILN_CAMERA_STABILIZATION_PREVIEW && mode != KILN_CAMERA_STABILIZATION_VIDEO) return false;
        const auto cameraId = ToString(id);
        return std::ranges::any_of(media::Cameras(), [&](const auto& info) {
            return info.id == cameraId && (mode == KILN_CAMERA_STABILIZATION_PREVIEW ?
                info.previewStabilizationAvailable : info.videoStabilizationAvailable);
        });
    } CATCH(false)
}
KILN_API bool kiln_camera_get_stabilization(kiln_camera* camera, int32_t* mode) {
    TRY {
        if (!camera || !camera->camera) return false;
        auto& c = *camera->camera;
        const auto& state = ObservedCameraState(c);
        if (!state.stabilization) return false;
        if (mode) *mode = int32_t(*state.stabilization);
        return true;
    } CATCH(false)
}
namespace {
    template<class Callback, class Invoke>
    void SetCameraAnalyzer(kiln_camera* camera, Callback analyzer, Invoke invoke) {
        auto fn = Own(analyzer);
        if (!camera || !camera->camera) return;
        if (!fn) { camera->camera->SetAnalyzer({}); return; }
        camera->camera->SetAnalyzer([fn = std::move(fn), invoke](const media::ImageFrame& f) {
            kiln_camera_analysis_frame frame{ .width = f.width, .height = f.height, .format = int32_t(f.format),
                .rotation_degrees = f.rotationDegrees, .plane_count = std::clamp(f.planeCount, 0, 3), .timestamp_ns = f.timestampNs };
            for (int i = 0; i < frame.plane_count; ++i) {
                const auto& p = f.planes[i];
                frame.planes[i] = { p.data, p.size, p.rowStride, p.pixelStride };
            }
            const auto& r = f.cropRect;
            frame.crop_left = r.left; frame.crop_top = r.top; frame.crop_right = r.right; frame.crop_bottom = r.bottom;
            if (f.sensorToBufferTransform) {
                frame.has_sensor_to_buffer = true;
                std::ranges::copy(*f.sensorToBufferTransform, frame.sensor_to_buffer);
            }
            if (f.coordinateTransform) {
                frame.has_coordinate_transform = true;
                std::ranges::copy(*f.coordinateTransform, frame.coordinate_transform);
            }
            frame.hardware_buffer = f.hardwareBuffer;
            CallbackScope scope;
            invoke(fn->f, &frame, int32_t(f.flashState));
        });
    }
}
KILN_API void kiln_camera_set_analyzer(kiln_camera* camera, kiln_fn_camera_analyzer analyzer) {
    TRY { SetCameraAnalyzer(camera, analyzer, [](const auto& f, const auto* frame, int32_t) { f.call(f.user, frame); }); } CATCH_VOID
}
KILN_API void kiln_camera_set_analyzer_with_metadata(kiln_camera* camera, kiln_fn_camera_analyzer_with_metadata analyzer) {
    TRY { SetCameraAnalyzer(camera, analyzer, [](const auto& f, const auto* frame, int32_t flash) { f.call(f.user, frame, flash); }); } CATCH_VOID
}
KILN_API void kiln_camera_set_analysis_target_rotation(kiln_camera* camera, int32_t degrees) {
    TRY { if (camera && camera->camera && degrees % 90 == 0) camera->camera->SetTargetRotation((degrees % 360 + 360) % 360); } CATCH_VOID
}
KILN_API bool kiln_camera_is_extension_available(const char* id, int32_t mode) {
    TRY { return mode >= 0 && media::IsExtensionAvailable(ToString(id), media::ExtensionMode(mode)); } CATCH(false)
}
KILN_API void kiln_camera_get_extension_state(kiln_camera* camera, kiln_camera_extension_state* out) {
    TRY {
        if (!out) return;
        *out = {};
        if (!camera || !camera->camera) return;
        auto& cam = *camera->camera;
        const auto& state = ObservedCameraState(cam);
        out->has_strength = state.extensionStrength.has_value();
        out->has_mode = state.currentExtensionMode.has_value();
        out->strength = state.extensionStrength.value_or(0);
        out->mode = int32_t(state.currentExtensionMode.value_or(media::ExtensionMode::None));
    } CATCH_VOID
}
KILN_API bool kiln_camera_set_extension_strength(kiln_camera* camera, int32_t strength) {
    TRY { return camera && camera->camera && camera->camera->SetExtensionStrength(strength); } CATCH(false)
}
KILN_API bool kiln_camera_estimated_capture_latency_range(const char* cameraId, int32_t mode, kiln_camera_latency_range* out) {
    TRY {
        if (out) *out = {};
        if (mode < 0) return false;
        const auto range = media::EstimatedCaptureLatencyRange(ToString(cameraId), media::ExtensionMode(mode));
        if (!range) return false;
        if (out) *out = { range->minimumMs, range->maximumMs };
        return true;
    } CATCH(false)
}
KILN_API void kiln_camera_get_realtime_capture_latency(kiln_camera* camera, kiln_camera_capture_latency* out) {
    TRY {
        if (!out) return;
        *out = {};
        if (!camera || !camera->camera) return;
        const auto value = camera->camera->GetRealtimeCaptureLatencyEstimate();
        *out = { value.captureMs.value_or(0), value.processingMs.value_or(0), value.captureMs.has_value(), value.processingMs.has_value() };
    } CATCH_VOID
}
KILN_API bool kiln_camera_query_extension_capabilities(const char* id, int32_t mode, kiln_fn_camera_capabilities callback) {
    TRY {
        auto receive = Own(callback);
        if (mode <= 0) return false;
        const auto caps = media::ExtensionCapabilities(ToString(id), media::ExtensionMode(mode));
        if (!caps) return false;
        if (!receive) return true;
        const auto toC = [](const auto& sizes) {
            std::vector<kiln_int_size> result;
            result.reserve(sizes.size());
            for (const auto& s : sizes) result.push_back({ s.width, s.height });
            return result;
        };
        const auto preview = toC(caps->previewSizes), jpeg = toC(caps->jpegSizes);
        const auto yuv = toC(caps->yuvSizes), hdr = toC(caps->jpegRSizes);
        const auto& ctl = caps->controls;
        const kiln_camera_extension_capabilities result{
            { preview.data(), preview.size() }, { jpeg.data(), jpeg.size() },
            { yuv.data(), yuv.size() }, { hdr.data(), hdr.size() },
            caps->strengthAvailable, caps->currentModeAvailable, caps->postviewAvailable, caps->captureProcessProgressAvailable,
            ctl.zoomRatio, ctl.cropRegion, ctl.autofocus, ctl.afRegions, ctl.aeRegions, ctl.awbRegions,
            ctl.flash, ctl.torch, ctl.exposureCompensation, ctl.aeLock, ctl.awbLock,
        };
        CallbackScope scope;
        receive->f.call(receive->f.user, &result);
        return true;
    } CATCH(false)
}

KILN_API bool kiln_camera_query_raw_capabilities(const char* id, kiln_fn_camera_raw_capabilities callback) {
    TRY {
        auto receive = Own(callback);
        if (!id) return false;
        auto cameras = media::Cameras();
        auto it = std::find_if(cameras.begin(), cameras.end(), [&](const auto& camera) { return camera.id == id; });
        if (it == cameras.end() || it->rawSizes.empty()) return false;
        if (!receive) return true;
        std::vector<kiln_int_size> sizes;
        sizes.reserve(it->rawSizes.size());
        for (const auto& size : it->rawSizes) sizes.push_back({ size.width, size.height });
        const kiln_camera_raw_capabilities result{ { sizes.data(), sizes.size() }, it->rawJpegAvailable };
        CallbackScope scope;
        receive->f.call(receive->f.user, &result);
        return true;
    } CATCH(false)
}

namespace {
    void TakeCameraPicture(kiln_camera* camera, media::OutputFileOptions output, std::int32_t rotation,
                           kiln::Function<void(const kiln_camera_picture_event_with_dng&, int32_t, kiln_camera_picture_crops)> emit) {
        if (!camera || !camera->camera) {
            if (emit) emit({ .event = { .kind = KILN_CAMERA_PICTURE_FINISHED, .error = int32_t(media::ImageCaptureResult::Error::InvalidCamera),
                                        .message = "Not bound to a valid Camera" } }, KILN_CAMERA_FLASH_UNKNOWN, {});
            return;
        }
        media::ImageCaptureCallbacks events;
        if (emit) {
            events.onCaptureStarted = [emit] { emit({ .event = { .kind = KILN_CAMERA_PICTURE_STARTED } }, KILN_CAMERA_FLASH_UNKNOWN, {}); };
            events.onCaptureProcessProgressed = [emit](int progress) {
                emit({ .event = { .kind = KILN_CAMERA_PICTURE_PROGRESS, .progress = progress } }, KILN_CAMERA_FLASH_UNKNOWN, {});
            };
            events.onPostviewBitmapAvailable = [emit](const gfx::ImageBitmap& bitmap) {
                std::unique_ptr<kiln_image_bitmap, decltype(&kiln_image_bitmap_release)> handle(NewBitmap(bitmap), kiln_image_bitmap_release);
                if (handle) emit({ .event = { .kind = KILN_CAMERA_PICTURE_POSTVIEW, .postview = handle.get() } }, KILN_CAMERA_FLASH_UNKNOWN, {});
            };
            events.onFinished = [emit](media::ImageCaptureResult result) {
                emit({ .event = { .kind = KILN_CAMERA_PICTURE_FINISHED, .error = int32_t(result.error), .rotation = result.rotationDegrees,
                                  .format = int32_t(result.format), .message = result.message.c_str(), .saved_uri = result.savedUri.c_str(),
                                  .jpeg = result.jpeg.data(), .jpeg_size = result.jpeg.size() },
                       .saved_raw_uri = result.savedRawUri.c_str(), .dng = result.dng.data(), .dng_size = result.dng.size() }, int32_t(result.flashState),
                    {{result.cropRect.left, result.cropRect.top, result.cropRect.right, result.cropRect.bottom},
                     {result.rawCropRect.left, result.rawCropRect.top, result.rawCropRect.right, result.rawCropRect.bottom}});
            };
        }
        camera->camera->TakePictureWithCallbacks(std::move(output), std::move(events), rotation);
    }
}

KILN_API void kiln_camera_take_picture_with_events(kiln_camera* camera, const char* file, int32_t rotation, kiln_fn_camera_picture_event callback) {
    TRY {
        kiln::Function<void(const kiln_camera_picture_event_with_dng&, int32_t, kiln_camera_picture_crops)> emit;
        if (auto receive = Own(callback)) emit = [receive](const kiln_camera_picture_event_with_dng& event, int32_t, kiln_camera_picture_crops) {
            CallbackScope scope;
            receive->f.call(receive->f.user, &event.event);
        };
        TakeCameraPicture(camera, { .file = ToString(file) }, rotation, std::move(emit));
    } CATCH_VOID
}

KILN_API void kiln_camera_take_picture_with_dng(kiln_camera* camera, const char* file, const char* rawFile, int32_t rotation,
                                               kiln_fn_camera_picture_event_with_dng callback) {
    TRY {
        kiln::Function<void(const kiln_camera_picture_event_with_dng&, int32_t, kiln_camera_picture_crops)> emit;
        if (auto receive = Own(callback)) emit = [receive](const kiln_camera_picture_event_with_dng& event, int32_t, kiln_camera_picture_crops) {
            CallbackScope scope;
            receive->f.call(receive->f.user, &event);
        };
        TakeCameraPicture(camera, { .file = ToString(file), .rawFile = ToString(rawFile) }, rotation, std::move(emit));
    } CATCH_VOID
}
KILN_API void kiln_camera_take_picture_with_metadata(kiln_camera* camera, const char* file, const char* rawFile, int32_t rotation,
                                                    kiln_fn_camera_picture_event_with_metadata callback) {
    TRY {
        kiln::Function<void(const kiln_camera_picture_event_with_dng&, int32_t, kiln_camera_picture_crops)> emit;
        if (auto receive = Own(callback)) emit = [receive](const kiln_camera_picture_event_with_dng& event, int32_t flash, kiln_camera_picture_crops) {
            CallbackScope scope;
            receive->f.call(receive->f.user, &event, flash);
        };
        TakeCameraPicture(camera, { .file = ToString(file), .rawFile = ToString(rawFile) }, rotation, std::move(emit));
    } CATCH_VOID
}

KILN_API void kiln_camera_take_picture_with_crop(kiln_camera* camera, const char* file, const char* rawFile, int32_t rotation,
                                                kiln_fn_camera_picture_event_with_crop callback) {
    TRY {
        kiln::Function<void(const kiln_camera_picture_event_with_dng&, int32_t, kiln_camera_picture_crops)> emit;
        if (auto receive = Own(callback)) emit = [receive](const kiln_camera_picture_event_with_dng& event, int32_t flash, kiln_camera_picture_crops crop) {
            CallbackScope scope;
            receive->f.call(receive->f.user, &event, flash, crop.jpeg);
        };
        TakeCameraPicture(camera, { .file = ToString(file), .rawFile = ToString(rawFile) }, rotation, std::move(emit));
    } CATCH_VOID
}
KILN_API void kiln_camera_take_picture_with_crops(kiln_camera* camera, const char* file, const char* rawFile, int32_t rotation,
                                                kiln_fn_camera_picture_event_with_crops callback) {
    TRY {
        kiln::Function<void(const kiln_camera_picture_event_with_dng&, int32_t, kiln_camera_picture_crops)> emit;
        if (auto receive = Own(callback)) emit = [receive](const kiln_camera_picture_event_with_dng& event, int32_t flash, kiln_camera_picture_crops crop) {
            CallbackScope scope;
            receive->f.call(receive->f.user, &event, flash, crop);
        };
        TakeCameraPicture(camera, { .file = ToString(file), .rawFile = ToString(rawFile) }, rotation, std::move(emit));
    } CATCH_VOID
}

struct kiln_recording {
    kiln::media::Recording recording;
};
namespace {
    auto RecordingEventListener(kiln_fn_record_event listener) {
        return [out = Own(listener)](const media::VideoRecordEvent& e) {
            if (!out) return;
            kiln_record_event x{};
            x.type = int32_t(e.type);
            x.error = int32_t(e.error);
            x.recorded_duration_nanos = e.stats.recordedDurationNanos;
            x.num_bytes_recorded = e.stats.numBytesRecorded;
            x.audio_state = int32_t(e.stats.audioState);
            x.message = e.message.c_str();
            x.uri = e.outputUri.c_str();
            CallbackScope s;
            out->f.call(out->f.user, &x);
        };
    }

    using RecordingColumn = media::MediaStoreOutputOptions::Value;
    std::optional<RecordingColumn> RecordingColumnValue(const kiln_media_store_value& column) {
        switch (column.kind) {
            case KILN_MEDIA_STORE_NULL: return std::monostate{};
            case KILN_MEDIA_STORE_BOOL: return column.integer != 0;
            case KILN_MEDIA_STORE_INTEGER: return column.integer;
            case KILN_MEDIA_STORE_REAL: return column.real;
            case KILN_MEDIA_STORE_STRING: return ToString(column.string);
            case KILN_MEDIA_STORE_BLOB:
                if (column.byte_count == 0) return std::vector<std::uint8_t>{};
                if (!column.bytes) return std::nullopt;
                return std::vector<std::uint8_t>(column.bytes, column.bytes + column.byte_count);
            default: return std::nullopt;
        }
    }
}

KILN_API void kiln_camera_take_picture_to_with_metadata(kiln_camera* camera, kiln_camera_still_destination primary,
    kiln_camera_still_destination raw, int32_t rotation, const kiln_camera_still_metadata* metadata,
    kiln_fn_camera_picture_event_with_crops listener) {
    TRY {
        auto primaryWrite = Own(primary.write), rawWrite = Own(raw.write);
        auto receive = Own(listener);
        kiln::Function<void(const kiln_camera_picture_event_with_dng&, int32_t, kiln_camera_picture_crops)> emit;
        if (receive) emit = [receive](const kiln_camera_picture_event_with_dng& event, int32_t flash, kiln_camera_picture_crops crops) {
            CallbackScope scope;
            receive->f.call(receive->f.user, &event, flash, crops);
        };
        const auto parse = [](const kiln_camera_still_destination& input, auto write, std::string& file, media::StillSaveTarget& target) {
            if (input.kind != KILN_CAMERA_STILL_STREAM && write) return false;
            switch (input.kind) {
                case KILN_CAMERA_STILL_MEMORY: return true;
                case KILN_CAMERA_STILL_FILE:
                    file = ToString(input.file);
                    return !file.empty();
                case KILN_CAMERA_STILL_MEDIA_STORE: {
                    if (input.content_value_count && !input.content_values) return false;
                    media::MediaStoreStillOutput row;
                    if (input.collection_uri) row.collectionUri = input.collection_uri;
                    row.contentValues.reserve(input.content_value_count);
                    for (std::size_t i = 0; i < input.content_value_count; ++i) {
                        const auto& value = input.content_values[i];
                        auto data = RecordingColumnValue(value);
                        if (!value.column || !data) return false;
                        row.contentValues.emplace_back(value.column, std::move(*data));
                    }
                    target = std::move(row);
                    return true;
                }
                case KILN_CAMERA_STILL_STREAM:
                    if (!write) return false;
                    target = media::StillOutputStream{[write = std::move(write)](std::span<const std::uint8_t> bytes) {
                        CallbackScope scope;
                        return write->f.call(write->f.user, bytes.data(), bytes.size());
                    }};
                    return true;
                default: return false;
            }
        };
        media::OutputFileOptions output;
        if (!parse(primary, std::move(primaryWrite), output.file, output.target) ||
            !parse(raw, std::move(rawWrite), output.rawFile, output.rawTarget)) {
            if (emit) emit({ .event = { .kind = KILN_CAMERA_PICTURE_FINISHED, .error = int32_t(media::ImageCaptureResult::Error::FileIo),
                                        .message = "Invalid still save destination." } }, KILN_CAMERA_FLASH_UNKNOWN, {});
            return;
        }
        if (metadata) {
            media::StillSaveMetadata record{ .reversedHorizontal = metadata->reversed_horizontal, .reversedVertical = metadata->reversed_vertical };
            if (metadata->has_location) {
                record.location = media::StillLocation{ .latitude = metadata->latitude, .longitude = metadata->longitude,
                    .altitudeMeters = metadata->has_altitude ? std::optional{metadata->altitude_meters} : std::nullopt,
                    .speedMetersPerSecond = metadata->has_speed ? std::optional{metadata->speed_meters_per_second} : std::nullopt,
                    .timeMillis = metadata->has_time ? std::optional{metadata->time_ms} : std::nullopt,
                    .provider = ToString(metadata->provider) };
            }
            output.jpegMetadata = std::move(record);
        }
        TakeCameraPicture(camera, std::move(output), rotation, std::move(emit));
    } CATCH_VOID
}

KILN_API void kiln_camera_take_picture_to(kiln_camera* camera, kiln_camera_still_destination primary, kiln_camera_still_destination raw,
                                         int32_t rotation, kiln_fn_camera_picture_event_with_crops listener) {
    kiln_camera_take_picture_to_with_metadata(camera, primary, raw, rotation, nullptr, listener);
}

KILN_API void kiln_recording_options_init(kiln_recording_options* o) {
    if (o) *o = { .size = sizeof(*o), .destination = KILN_RECORDING_FILE, .descriptor = -1 };
}
static kiln_recording* StartCameraRecording(kiln_camera* c, const kiln_recording_options* in,
                                            kiln_fn_record_event listener, bool persistent) {
    TRY {
        auto event = RecordingEventListener(listener);
        if (!c || !c->camera) return nullptr;
        const auto o = ReadOptions(in, kiln_recording_options_init);
        const auto location = o.has_location ? std::optional{ media::RecordingLocation{ o.latitude, o.longitude } } : std::nullopt;
        media::RecordingDestination destination;
        switch (o.destination) {
            case KILN_RECORDING_FILE:
                destination = media::FileOutputOptions{ ToString(o.file), o.file_size_limit_bytes, o.duration_limit_ms, location };
                break;
            case KILN_RECORDING_DESCRIPTOR:
                destination = media::FileDescriptorOutputOptions{ o.descriptor, o.file_size_limit_bytes, o.duration_limit_ms, location };
                break;
            case KILN_RECORDING_MEDIA_STORE: {
                if (o.content_value_count && !o.content_values) return nullptr;
                media::MediaStoreOutputOptions output{ .fileSizeLimitBytes = o.file_size_limit_bytes, .durationLimitMs = o.duration_limit_ms,
                                                       .location = location };
                if (o.collection_uri) output.collectionUri = o.collection_uri;
                output.contentValues.reserve(o.content_value_count);
                for (size_t i = 0; i < o.content_value_count; ++i) {
                    const auto& column = o.content_values[i];
                    auto value = RecordingColumnValue(column);
                    if (!column.column || !value) return nullptr;
                    output.contentValues.emplace_back(column.column, std::move(*value));
                }
                destination = std::move(output);
                break;
            }
            default: return nullptr;
        }
        auto r = std::make_unique<kiln_recording>();
        r->recording = c->camera->StartRecordingWithOptions(std::move(destination),
            { .withAudio = o.with_audio, .displayRotation = o.display_rotation, .initialMuted = o.initial_muted, .persistent = persistent },
            std::move(event));
        return r.release();
    } CATCH(nullptr)
}
KILN_API kiln_recording* kiln_camera_start_recording_with_options(kiln_camera* c, const kiln_recording_options* in,
                                                                  kiln_fn_record_event listener) {
    return StartCameraRecording(c, in, listener, false);
}
KILN_API kiln_recording* kiln_camera_start_persistent_recording(kiln_camera* c, const kiln_recording_options* in,
                                                               kiln_fn_record_event listener) {
    return StartCameraRecording(c, in, listener, true);
}
KILN_API kiln_recording* kiln_camera_start_recording(kiln_camera* c, const char* file, bool audio, int64_t sizeLimit, int64_t durationLimit,
                                                     int32_t rotation, kiln_fn_record_event listener) {
    const kiln_recording_options options{ .size = sizeof(kiln_recording_options), .destination = KILN_RECORDING_FILE,
        .file = file, .with_audio = audio, .file_size_limit_bytes = sizeLimit, .duration_limit_ms = durationLimit,
        .display_rotation = rotation };
    return kiln_camera_start_recording_with_options(c, &options, listener);
}
KILN_API bool kiln_recording_is_persistent(const kiln_recording* r) { TRY { return r && r->recording.IsPersistent(); } CATCH(false) }
KILN_API bool kiln_recording_detach_source(kiln_recording* r) { TRY { return r && !r->recording.DetachSource(); } CATCH(false) }
KILN_API bool kiln_recording_bind_source(kiln_recording* r, kiln_camera* c) {
    TRY { return r && c && c->camera && !r->recording.BindSource(*c->camera); } CATCH(false)
}
KILN_API void kiln_recording_pause(kiln_recording* r) { TRY { if (r) r->recording.Pause(); } CATCH_VOID }
KILN_API void kiln_recording_resume(kiln_recording* r) { TRY { if (r) r->recording.Resume(); } CATCH_VOID }
KILN_API void kiln_recording_mute(kiln_recording* r, bool m) { TRY { if (r) r->recording.Mute(m); } CATCH_VOID }
KILN_API void kiln_recording_stop(kiln_recording* r) { TRY { if (r) r->recording.Stop(); } CATCH_VOID }
KILN_API void kiln_recording_free(kiln_recording* r) { TRY { delete r; } CATCH_VOID }
KILN_API bool kiln_camera_get_resolution_info(kiln_camera* cam, kiln_camera_resolution_output output, int32_t rotation,
                                             kiln_camera_resolution_info* out) {
    TRY {
        if (!out) return false;
        *out = {};
        if (!cam || !cam->camera || rotation % 90 != 0 || output < KILN_CAMERA_RESOLUTION_OUTPUT_PREVIEW ||
             output > KILN_CAMERA_RESOLUTION_OUTPUT_VIDEO) return false;
        const auto info = cam->camera->ResolutionInfo(media::CameraResolutionOutput(output), rotation);
        if (!info) return false;
        *out = {{info->size.width, info->size.height}, {info->crop.left, info->crop.top, info->crop.right, info->crop.bottom}, info->rotationDegrees};
        return true;
    } CATCH(false)
}
KILN_API void kiln_camera_set_default_force_repeating_stream(bool enabled) {
    media::SetDefaultCameraForceRepeatingStream(enabled);
}
KILN_API bool kiln_camera_set_default_open_retry_ceiling(int64_t milliseconds) {
    return media::SetDefaultCameraOpenRetryCeiling(milliseconds);
}
KILN_API void kiln_camera_get_state(kiln_camera* cam, kiln_camera_state* out) {
    TRY {
        if (!out) return;
        *out = {};
        if (!cam || !cam->camera) { out->type = int32_t(media::CameraState::Type::Closed); return; }
        const kiln::media::CameraState& s = ObservedCameraState(*cam->camera);
        static thread_local std::string message;
        message = s.errorMessage;
        out->type = int32_t(s.type);
        out->error = int32_t(s.error);
        out->error_message = message.c_str();
        out->zoom_ratio = s.zoom.zoomRatio;
        out->min_zoom_ratio = s.zoom.minZoomRatio;
        out->max_zoom_ratio = s.zoom.maxZoomRatio;
        out->linear_zoom = s.zoom.linearZoom;
        out->exposure_index = s.exposure.exposureCompensationIndex;
        out->exposure_min = s.exposure.rangeLower;
        out->exposure_max = s.exposure.rangeUpper;
        out->torch = s.torch == kiln::media::TorchState::On;
        out->has_flash_unit = cam->camera->Info().hasFlashUnit;
    } CATCH_VOID
}
KILN_API void kiln_camera_set_zoom_ratio(kiln_camera* c, float r, kiln_fn_camera_done d) {
    TRY { auto done = CameraDone(d); if (c && c->camera) c->camera->SetZoomRatio(r, std::move(done)); } CATCH_VOID
}
KILN_API void kiln_camera_set_linear_zoom(kiln_camera* c, float z, kiln_fn_camera_done d) {
    TRY { auto done = CameraDone(d); if (c && c->camera) c->camera->SetLinearZoom(z, std::move(done)); } CATCH_VOID
}
KILN_API float kiln_camera_get_intrinsic_zoom_ratio(const char* id) {
    TRY { return media::IntrinsicZoomRatio(ToString(id)); } CATCH(1.0f)
}
KILN_API float kiln_camera_get_active_intrinsic_zoom_ratio(kiln_camera* c) {
    TRY { return c && c->camera ? ObservedCameraState(*c->camera).zoom.activeIntrinsicZoomRatio : 1.0f; } CATCH(1.0f)
}
KILN_API void kiln_camera_enable_torch(kiln_camera* c, bool on, kiln_fn_camera_done d) {
    TRY { auto done = CameraDone(d); if (c && c->camera) c->camera->EnableTorch(on, std::move(done)); } CATCH_VOID
}
KILN_API void kiln_camera_get_torch_strength(kiln_camera* c, kiln_camera_torch_strength* out) {
    TRY {
        if (!out) return;
        *out = { 1, 1, 1 };
        if (c && c->camera) {
            const auto& info = c->camera->Info();
            *out = { info.defaultTorchStrengthLevel, info.maxTorchStrengthLevel, c->camera->State().torchStrengthLevel };
        }
    } CATCH_VOID
}
KILN_API void kiln_camera_set_torch_strength_level(kiln_camera* c, int32_t level, kiln_fn_camera_done d) {
    TRY { auto done = CameraDone(d); if (c && c->camera) c->camera->SetTorchStrengthLevel(level, std::move(done)); } CATCH_VOID
}
KILN_API void kiln_camera_get_low_light_boost(kiln_camera* c, kiln_camera_low_light_boost* out) {
    TRY {
        if (!out) return;
        *out = { false, KILN_CAMERA_LOW_LIGHT_OFF };
        if (!c || !c->camera) return;
        auto& camera = *c->camera;
        const auto& state = ObservedCameraState(camera);
        *out = { camera.Info().lowLightBoostAvailable, int32_t(state.lowLightBoost) };
    } CATCH_VOID
}
KILN_API void kiln_camera_enable_low_light_boost(kiln_camera* c, bool on, kiln_fn_camera_done d) {
    TRY { auto done = CameraDone(d); if (c && c->camera) c->camera->EnableLowLightBoost(on, std::move(done)); } CATCH_VOID
}
KILN_API bool kiln_camera_supports_zero_shutter_lag(const char* id) {
    TRY {
        const auto cameraId = ToString(id);
        return std::ranges::any_of(media::Cameras(), [&](const auto& info) {
            return info.id == cameraId && info.zeroShutterLagAvailable;
        });
    } CATCH(false)
}
KILN_API bool kiln_camera_supports_night_mode_indicator(const char* id) {
    TRY {
        const auto cameraId = ToString(id);
        return std::ranges::any_of(media::Cameras(), [&](const auto& info) {
            return info.id == cameraId && info.nightModeIndicatorAvailable;
        });
    } CATCH(false)
}
KILN_API int32_t kiln_camera_get_night_mode_indicator(kiln_camera* c) {
    TRY {
        return c && c->camera ? int32_t(ObservedCameraState(*c->camera).nightModeIndicator) : KILN_CAMERA_NIGHT_UNKNOWN;
    } CATCH(KILN_CAMERA_NIGHT_UNKNOWN)
}
KILN_API bool kiln_camera_must_play_shutter_sound(void) {
    TRY { return media::MustPlayShutterSound(); } CATCH(false)
}
KILN_API void kiln_camera_set_exposure_compensation_index(kiln_camera* c, int32_t i, kiln_fn_camera_done d) {
    TRY { auto done = CameraDone(d); if (c && c->camera) c->camera->SetExposureCompensationIndex(i, std::move(done)); } CATCH_VOID
}
KILN_API void kiln_camera_focus_and_meter(kiln_camera* c, float x, float y, kiln_fn_bool done) {
    TRY {
        auto o = Own(done);
        if (!c || !c->camera) return;
        c->camera->StartFocusAndMetering(kiln::media::FocusMeteringAction::Of({ x, y }),
                                         [o](std::optional<kiln::media::FocusMeteringResult> r, std::optional<kiln::media::CameraError>) {
            if (!o) return;
            CallbackScope s;
            o->f.call(o->f.user, r && r->isFocusSuccessful);
        });
    } CATCH_VOID
}
KILN_API void kiln_camera_cancel_focus_and_metering(kiln_camera* c) { TRY { if (c && c->camera) c->camera->CancelFocusAndMetering(); } CATCH_VOID }
namespace {
    struct ScreenFlashReadiness {
        std::mutex mutex;
        std::uint64_t next = 1;
        std::map<std::uint64_t, kiln::Function<void()>> pending;
    };
    ScreenFlashReadiness& FlashReadiness() {
        static ScreenFlashReadiness readiness;
        return readiness;
    }
}

KILN_API void kiln_camera_set_screen_flash(kiln_camera* camera, kiln_fn_camera_screen_flash callback) {
    TRY {
        auto receive = Own(callback);
        if (!camera || !camera->camera) return;
        if (!receive) { camera->camera->SetScreenFlash({}); return; }
        auto token = std::make_shared<std::uint64_t>(0); // UI thread only; the registry is shared.
        camera->camera->SetScreenFlash({
            .apply = [receive, token](std::int64_t expiration, kiln::Function<void()> ready) {
                auto& state = FlashReadiness();
                {
                    std::lock_guard lock(state.mutex);
                    *token = state.next++;
                    state.pending.emplace(*token, std::move(ready));
                }
                CallbackScope scope;
                receive->f.call(receive->f.user, KILN_CAMERA_SCREEN_FLASH_APPLY, expiration, *token);
            },
            .clear = [receive, token] {
                auto& state = FlashReadiness();
                {
                    std::lock_guard lock(state.mutex);
                    state.pending.erase(std::exchange(*token, 0));
                }
                CallbackScope scope;
                receive->f.call(receive->f.user, KILN_CAMERA_SCREEN_FLASH_CLEAR, 0, 0);
            },
        });
    } CATCH_VOID
}
KILN_API void kiln_camera_screen_flash_ready(uint64_t token) {
    TRY {
        if (!token) return;
        auto& state = FlashReadiness();
        kiln::Function<void()> ready;
        {
            std::lock_guard lock(state.mutex);
            if (auto entry = state.pending.extract(token)) ready = std::move(entry.mapped());
        }
        if (ready) ready();
    } CATCH_VOID
}
KILN_API void kiln_camera_set_flash_mode(kiln_camera* c, int32_t mode) {
    TRY {
        if (c && c->camera) c->camera->SetFlashMode(media::FlashMode(mode == KILN_CAMERA_FLASH_SCREEN ? mode : std::clamp(mode, 0, 2)));
    } CATCH_VOID
}
KILN_API bool kiln_camera_set_still_crop_aspect_ratio(kiln_camera* c, int32_t width, int32_t height, int32_t referenceRotation) {
    TRY { return c && c->camera && c->camera->SetStillCropAspectRatio(width, height, referenceRotation); } CATCH(false)
}
KILN_API void kiln_camera_take_picture(kiln_camera* c, const char* file, int32_t rotation, kiln_fn_picture done) {
    TRY {
        auto o = Own(done);
        if (!c || !c->camera) return;
        c->camera->TakePicture({ .file = ToString(file) }, [o](kiln::media::ImageCaptureResult r) {
            if (!o) return;
            CallbackScope s;
            const bool ok = r.error == kiln::media::ImageCaptureResult::Error::None;
            o->f.call(o->f.user, int32_t(r.error), ok ? r.savedUri.c_str() : r.message.c_str());
        }, rotation);
    } CATCH_VOID
}
KILN_API bool kiln_camera_set_preview_mirror_mode(kiln_camera* c, int32_t mode) {
    TRY { return c && c->camera && c->camera->SetPreviewMirrorMode(media::MirrorMode(mode)); } CATCH(false)
}
KILN_API int32_t kiln_camera_get_preview_mirror_mode(kiln_camera* c) {
    TRY {
        if (!c || !c->camera) return -1;
        const auto& flow = c->camera->PreviewMirrorModeFlow();
        const rt::Key session(std::int64_t(reinterpret_cast<std::uintptr_t>(flow.Identity())));
        return int32_t(rt::Composition::Current() ? rt::CollectAsState(flow, session).Get() : flow.Value());
    } CATCH(-1)
}
KILN_API bool kiln_camera_set_video_mirror_mode(kiln_camera* c, int32_t mode) {
    TRY { return c && c->camera && c->camera->SetVideoMirrorMode(media::MirrorMode(mode)); } CATCH(false)
}
KILN_API int32_t kiln_camera_get_video_mirror_mode(kiln_camera* c) {
    TRY { return c && c->camera ? int32_t(c->camera->VideoMirrorMode()) : -1; } CATCH(-1)
}
KILN_API void kiln_camera_preview_of(kiln_key key, const kiln_modifier* m, kiln_camera* c, bool tap, bool pinch) {
    TRY {
        if (!c || !c->camera) return;
        const ui::Modifier mod = ToModifier(m);
        InGroup(key, [&] { fd::CameraPreview(mod, *c->camera, { .tapToFocus = tap, .pinchToZoom = pinch }); });
    } CATCH_VOID
}

KILN_API kiln_text_field_state* kiln_remember_text_field_state(kiln_key key, const char* initial) {
    TRY {
        kiln_text_field_state* out = nullptr;
        const std::string init = ToString(initial);
        InGroup(key, [&] {
            auto& c = *rt::Composition::Current();
            auto& s = c.RememberNew<fd::TextFieldState>({}, {}, init);
            out = &c.Remember<kiln_text_field_state>([&] { return kiln_text_field_state{ &s }; });
        });
        return out;
    } CATCH(nullptr)
}
KILN_API const char* kiln_text_field_state_text(const kiln_text_field_state* s) {
    TRY { return ReturnString(s ? s->state->TextUtf8() : std::string()); } CATCH("")
}
KILN_API void kiln_text_field_state_set_text(kiln_text_field_state* s, const char* text) {
    TRY { if (s) s->state->SetTextAndPlaceCursorAtEnd(ToString(text)); } CATCH_VOID
}
// --- Scrolling ----------------------------------------------------------------------------------

KILN_API kiln_scroll_state* kiln_remember_scroll_state(kiln_key key, int32_t initial) {
    TRY {
        kiln_scroll_state* out = nullptr;
        InGroup(key, [&] {
            auto& state = fd::RememberScrollState(initial);
            auto scope = rt::RememberCoroutineScope();
            out = &rt::Composition::Current()->Remember<kiln_scroll_state>([&] { return kiln_scroll_state{ &state, scope }; });
        });
        return out;
    } CATCH(nullptr)
}
KILN_API int32_t kiln_scroll_state_value(const kiln_scroll_state* s) { return s ? s->state->Value() : 0; }
KILN_API kiln_scrollable_state* kiln_scroll_state_scrollable(kiln_scroll_state* s) {
    return s ? reinterpret_cast<kiln_scrollable_state*>(static_cast<fd::ScrollableState*>(s->state)) : nullptr;
}
namespace {
    const fd::ScrollIndicatorState* ToIndicator(const kiln_scroll_indicator_state* s) { return reinterpret_cast<const fd::ScrollIndicatorState*>(s); }
}
KILN_API const kiln_scroll_indicator_state* kiln_scrollable_state_scroll_indicator(const kiln_scrollable_state* s) {
    return s ? reinterpret_cast<const kiln_scroll_indicator_state*>(reinterpret_cast<const fd::ScrollableState*>(s)->ScrollIndicator()) : nullptr;
}
KILN_API int32_t kiln_scroll_indicator_state_scroll_offset(const kiln_scroll_indicator_state* s) { return s ? ToIndicator(s)->ScrollOffset() : INT32_MAX; }
KILN_API int32_t kiln_scroll_indicator_state_content_size(const kiln_scroll_indicator_state* s) { return s ? ToIndicator(s)->ContentSize() : INT32_MAX; }
KILN_API int32_t kiln_scroll_indicator_state_viewport_size(const kiln_scroll_indicator_state* s) { return s ? ToIndicator(s)->ViewportSize() : INT32_MAX; }
KILN_API kiln_scrollable_state* kiln_lazy_list_state_scrollable(kiln_lazy_list_state* s) {
    return s ? reinterpret_cast<kiln_scrollable_state*>(static_cast<fd::ScrollableState*>(s->state)) : nullptr;
}
KILN_API int32_t kiln_scroll_state_max_value(const kiln_scroll_state* s) { return s ? s->state->MaxValue() : 0; }
KILN_API void kiln_scroll_state_animate_to(kiln_scroll_state* s, int32_t value, kiln_fn done) {
    TRY {
        if (!s) { Fn(done); return; }
        fd::ScrollState* st = s->state;
        LaunchIn(s->scope, [st, value] { return st->AnimateScrollTo(value); }, done);
    } CATCH_VOID
}
KILN_API void kiln_scroll_state_scroll_to(kiln_scroll_state* s, int32_t value, kiln_fn done) {
    TRY {
        auto fn = Fn(done);
        if (s) s->state->ScrollTo(value);
        if (fn) fn();
    } CATCH_VOID
}

KILN_API kiln_lazy_list_state* kiln_remember_lazy_list_state(kiln_key key, int32_t index, int32_t offset) {
    TRY {
        kiln_lazy_list_state* out = nullptr;
        InGroup(key, [&] {
            auto& state = fd::RememberLazyListState(index, offset);
            auto scope = rt::RememberCoroutineScope();
            out = &rt::Composition::Current()->Remember<kiln_lazy_list_state>([&] { return kiln_lazy_list_state{ &state, scope }; });
        });
        return out;
    } CATCH(nullptr)
}
KILN_API int32_t kiln_lazy_list_state_first_visible_item_index(const kiln_lazy_list_state* s) { return s ? s->state->FirstVisibleItemIndex() : 0; }
KILN_API int32_t kiln_lazy_list_state_first_visible_item_scroll_offset(const kiln_lazy_list_state* s) {
    return s ? s->state->FirstVisibleItemScrollOffset() : 0;
}
KILN_API bool kiln_lazy_list_state_can_scroll_forward(const kiln_lazy_list_state* s) { return s && s->state->CanScrollForward(); }
KILN_API bool kiln_lazy_list_state_can_scroll_backward(const kiln_lazy_list_state* s) { return s && s->state->CanScrollBackward(); }
KILN_API void kiln_lazy_list_state_scroll_to_item(kiln_lazy_list_state* s, int32_t index, int32_t offset, kiln_fn done) {
    TRY {
        auto fn = Fn(done);
        if (s) s->state->ScrollToItem(index, offset);
        if (fn) fn();
    } CATCH_VOID
}
KILN_API void kiln_lazy_list_state_animate_scroll_to_item(kiln_lazy_list_state* s, int32_t index, int32_t offset, kiln_fn done) {
    TRY {
        if (!s) { Fn(done); return; }
        fd::LazyListState* st = s->state;
        LaunchIn(s->scope, [st, index, offset] { return st->AnimateScrollToItem(index, offset); }, done);
    } CATCH_VOID
}

KILN_API void kiln_lazy_item(kiln_lazy_scope* scope, const kiln_key* key, kiln_fn content) {
    TRY {
        if (!scope) return;
        auto fn = Fn(content);
        scope->scope->Item(fn ? fn : [] {}, key ? ToKey(*key) : rt::Key::Positional());
    } CATCH_VOID
}
KILN_API void kiln_lazy_items(kiln_lazy_scope* scope, int32_t count, kiln_fn_int content, kiln_fn_item_key itemKey) {
    TRY {
        if (!scope) return;
        auto fn = Fn(content);
        kiln::Function<rt::Key(int)> keyFn;
        if (auto k = Own(itemKey)) keyFn = [k](int i) { CallbackScope s; return ToKey(k->f.call(k->f.user, i)); };
        scope->scope->Items(count, fn ? fn : [](int) {}, std::move(keyFn));
    } CATCH_VOID
}
KILN_API void kiln_lazy_sticky_header(kiln_lazy_scope* scope, const kiln_key* key, kiln_fn_int content) {
    TRY {
        if (!scope) return;
        auto fn = Fn(content);
        scope->scope->StickyHeader(fn ? fn : [](int) {}, key ? ToKey(*key) : rt::Key::Positional());
    } CATCH_VOID
}

KILN_API void kiln_lazy_list_options_init(kiln_lazy_list_options* o) {
    if (!o) return;
    *o = {};
    o->size = sizeof(*o);
    o->arrangement = { KILN_ARRANGE_START, 0, NAN };
    o->alignment = KILN_ALIGN_START;
    o->user_scroll_enabled = true;
}

namespace {
    void LazyList(bool vertical, kiln_key key, const kiln_modifier* m, kiln_lazy_list_state* state, const kiln_lazy_list_options* in,
                  kiln_fn_lazy content) {
        const auto o = ReadOptions(in, kiln_lazy_list_options_init);
        fd::LazyListOptions lo;
        lo.contentPadding = ToPadding(o.content_padding);
        if (o.has_arrangement) lo.arrangement = ToArrangement(o.arrangement, vertical);
        lo.reverseLayout = o.reverse_layout;
        lo.horizontalAlignment = ui::AlignmentH{ o.alignment };
        lo.verticalAlignment = ui::AlignmentV{ o.alignment };
        lo.userScrollEnabled = o.user_scroll_enabled;
        if (o.fling_behavior) lo.flingBehavior = o.fling_behavior->fling;
        auto own = Own(content);
        auto items = [own](fd::LazyListScope& s) {
            if (!own) return;
            kiln_lazy_scope scope{ &s };
            CallbackScope cs;
            own->f.call(own->f.user, &scope);
        };
        const ui::Modifier mod = ToModifier(m);
        InGroup(key, [&] {
            fd::LazyListState& st = state ? *state->state : fd::RememberLazyListState();
            if (vertical) fd::LazyColumn(mod, st, items, lo);
            else fd::LazyRow(mod, st, items, lo);
        });
    }
}
KILN_API void kiln_lazy_column(kiln_key key, const kiln_modifier* m, kiln_lazy_list_state* state, const kiln_lazy_list_options* o,
                               kiln_fn_lazy content) {
    TRY { LazyList(true, key, m, state, o, content); } CATCH_VOID
}
KILN_API void kiln_lazy_row(kiln_key key, const kiln_modifier* m, kiln_lazy_list_state* state, const kiln_lazy_list_options* o,
                            kiln_fn_lazy content) {
    TRY { LazyList(false, key, m, state, o, content); } CATCH_VOID
}

KILN_API kiln_lazy_grid_state* kiln_remember_lazy_grid_state(kiln_key key, int32_t index, int32_t offset) {
    TRY {
        kiln_lazy_grid_state* out = nullptr;
        InGroup(key, [&] {
            auto& state = fd::RememberLazyGridState(index, offset);
            auto scope = rt::RememberCoroutineScope();
            out = &rt::Composition::Current()->Remember<kiln_lazy_grid_state>([&] { return kiln_lazy_grid_state{ &state, scope }; });
        });
        return out;
    } CATCH(nullptr)
}
KILN_API int32_t kiln_lazy_grid_state_first_visible_item_index(const kiln_lazy_grid_state* s) { return s ? s->state->FirstVisibleItemIndex() : 0; }
KILN_API int32_t kiln_lazy_grid_state_first_visible_item_scroll_offset(const kiln_lazy_grid_state* s) {
    return s ? s->state->FirstVisibleItemScrollOffset() : 0;
}
KILN_API bool kiln_lazy_grid_state_can_scroll_forward(const kiln_lazy_grid_state* s) { return s && s->state->CanScrollForward(); }
KILN_API bool kiln_lazy_grid_state_can_scroll_backward(const kiln_lazy_grid_state* s) { return s && s->state->CanScrollBackward(); }
KILN_API kiln_scrollable_state* kiln_lazy_grid_state_scrollable(kiln_lazy_grid_state* s) {
    return s ? reinterpret_cast<kiln_scrollable_state*>(static_cast<fd::ScrollableState*>(s->state)) : nullptr;
}
KILN_API void kiln_lazy_grid_state_scroll_to_item(kiln_lazy_grid_state* s, int32_t index, int32_t offset, kiln_fn done) {
    TRY {
        auto fn = Fn(done);
        if (s) s->state->ScrollToItem(index, offset);
        if (fn) fn();
    } CATCH_VOID
}
KILN_API void kiln_lazy_grid_state_animate_scroll_to_item(kiln_lazy_grid_state* s, int32_t index, int32_t offset, kiln_fn done) {
    TRY {
        if (!s) { Fn(done); return; }
        fd::LazyGridState* st = s->state;
        LaunchIn(s->scope, [st, index, offset] { return st->AnimateScrollToItem(index, offset); }, done);
    } CATCH_VOID
}

namespace {
    fd::GridSpan ToGridSpan(kiln_fn_grid_span span) {
        auto own = Own(span);
        if (!own) return {};
        return [own](const fd::GridItemSpanScope& sc, int i) {
            CallbackScope cs;
            return int(own->f.call(own->f.user, i, sc.maxCurrentLineSpan, sc.maxLineSpan));
        };
    }
    fd::GridCells ToGridCells(const kiln_grid_cells& c) {
        switch (c.kind) {
        case KILN_GRID_CELLS_ADAPTIVE: return fd::GridCells::Adaptive(ui::Dp(c.size));
        case KILN_GRID_CELLS_FIXED_SIZE: return fd::GridCells::FixedSize(ui::Dp(c.size));
        default: return fd::GridCells::Fixed(c.count);
        }
    }
}
KILN_API void kiln_lazy_grid_item(kiln_lazy_grid_scope* scope, const kiln_key* key, kiln_fn_grid_span span, kiln_fn content) {
    TRY {
        if (!scope) return;
        auto fn = Fn(content);
        kiln::Function<int(const fd::GridItemSpanScope&)> one;
        if (auto sp = ToGridSpan(span)) one = [sp](const fd::GridItemSpanScope& sc) { return sp(sc, 0); };
        scope->scope->Item(fn ? fn : [] {}, key ? ToKey(*key) : rt::Key::Positional(), std::move(one));
    } CATCH_VOID
}
KILN_API void kiln_lazy_grid_items(kiln_lazy_grid_scope* scope, int32_t count, kiln_fn_int content, kiln_fn_item_key itemKey,
                                   kiln_fn_grid_span span) {
    TRY {
        if (!scope) return;
        auto fn = Fn(content);
        kiln::Function<rt::Key(int)> keyFn;
        if (auto k = Own(itemKey)) keyFn = [k](int i) { CallbackScope s; return ToKey(k->f.call(k->f.user, i)); };
        scope->scope->Items(count, fn ? fn : [](int) {}, std::move(keyFn), ToGridSpan(span));
    } CATCH_VOID
}
KILN_API void kiln_lazy_grid_sticky_header(kiln_lazy_grid_scope* scope, const kiln_key* key, kiln_fn_int content) {
    TRY {
        if (!scope) return;
        auto fn = Fn(content);
        scope->scope->StickyHeader(fn ? fn : [](int) {}, key ? ToKey(*key) : rt::Key::Positional());
    } CATCH_VOID
}
KILN_API void kiln_lazy_grid_options_init(kiln_lazy_grid_options* o) {
    if (!o) return;
    *o = {};
    o->size = sizeof(*o);
    o->main_axis_arrangement = { KILN_ARRANGE_AUTO, 0, NAN };
    o->cross_axis_arrangement = { KILN_ARRANGE_START, 0, NAN };
    o->user_scroll_enabled = true;
}
namespace {
    void LazyGrid(bool vertical, kiln_key key, const kiln_modifier* m, kiln_grid_cells cells, kiln_lazy_grid_state* state,
                  const kiln_lazy_grid_options* in, kiln_fn_lazy_grid content) {
        const auto o = ReadOptions(in, kiln_lazy_grid_options_init);
        fd::LazyGridOptions go;
        go.contentPadding = ToPadding(o.content_padding);
        // KILN_ARRANGE_AUTO: LazyGridOptions' default, which follows reverseLayout.
        if (o.main_axis_arrangement.kind != KILN_ARRANGE_AUTO) go.mainAxisArrangement = ToArrangement(o.main_axis_arrangement, vertical);
        go.crossAxisArrangement = ToArrangement(o.cross_axis_arrangement, !vertical);
        go.reverseLayout = o.reverse_layout;
        go.userScrollEnabled = o.user_scroll_enabled;
        if (o.fling_behavior) go.flingBehavior = o.fling_behavior->fling;
        auto own = Own(content);
        auto items = [own](fd::LazyGridScope& s) {
            if (!own) return;
            kiln_lazy_grid_scope scope{ &s };
            CallbackScope cs;
            own->f.call(own->f.user, &scope);
        };
        const ui::Modifier mod = ToModifier(m);
        const fd::GridCells gc = ToGridCells(cells);
        InGroup(key, [&] {
            fd::LazyGridState& st = state ? *state->state : fd::RememberLazyGridState();
            if (vertical) fd::LazyVerticalGrid(mod, gc, st, items, go);
            else fd::LazyHorizontalGrid(mod, gc, st, items, go);
        });
    }
}
KILN_API void kiln_lazy_vertical_grid(kiln_key key, const kiln_modifier* m, kiln_grid_cells columns, kiln_lazy_grid_state* state,
                                      const kiln_lazy_grid_options* o, kiln_fn_lazy_grid content) {
    TRY { LazyGrid(true, key, m, columns, state, o, content); } CATCH_VOID
}
KILN_API void kiln_lazy_horizontal_grid(kiln_key key, const kiln_modifier* m, kiln_grid_cells rows, kiln_lazy_grid_state* state,
                                        const kiln_lazy_grid_options* o, kiln_fn_lazy_grid content) {
    TRY { LazyGrid(false, key, m, rows, state, o, content); } CATCH_VOID
}

KILN_API kiln_lazy_staggered_grid_state* kiln_remember_lazy_staggered_grid_state(kiln_key key, int32_t index, int32_t offset) {
    TRY {
        kiln_lazy_staggered_grid_state* out = nullptr;
        InGroup(key, [&] {
            auto& state = fd::RememberLazyStaggeredGridState(index, offset);
            auto scope = rt::RememberCoroutineScope();
            out = &rt::Composition::Current()->Remember<kiln_lazy_staggered_grid_state>([&] { return kiln_lazy_staggered_grid_state{ &state, scope }; });
        });
        return out;
    } CATCH(nullptr)
}
KILN_API int32_t kiln_lazy_staggered_grid_state_first_visible_item_index(const kiln_lazy_staggered_grid_state* s) {
    return s ? s->state->FirstVisibleItemIndex() : 0;
}
KILN_API int32_t kiln_lazy_staggered_grid_state_first_visible_item_scroll_offset(const kiln_lazy_staggered_grid_state* s) {
    return s ? s->state->FirstVisibleItemScrollOffset() : 0;
}
KILN_API bool kiln_lazy_staggered_grid_state_can_scroll_forward(const kiln_lazy_staggered_grid_state* s) { return s && s->state->CanScrollForward(); }
KILN_API bool kiln_lazy_staggered_grid_state_can_scroll_backward(const kiln_lazy_staggered_grid_state* s) { return s && s->state->CanScrollBackward(); }
KILN_API kiln_scrollable_state* kiln_lazy_staggered_grid_state_scrollable(kiln_lazy_staggered_grid_state* s) {
    return s ? reinterpret_cast<kiln_scrollable_state*>(static_cast<fd::ScrollableState*>(s->state)) : nullptr;
}
KILN_API void kiln_lazy_staggered_grid_state_scroll_to_item(kiln_lazy_staggered_grid_state* s, int32_t index, int32_t offset, kiln_fn done) {
    TRY {
        auto fn = Fn(done);
        if (s) s->state->ScrollToItem(index, offset);
        if (fn) fn();
    } CATCH_VOID
}
KILN_API void kiln_lazy_staggered_grid_state_animate_scroll_to_item(kiln_lazy_staggered_grid_state* s, int32_t index, int32_t offset,
                                                                    kiln_fn done) {
    TRY {
        if (!s) { Fn(done); return; }
        fd::LazyStaggeredGridState* st = s->state;
        LaunchIn(s->scope, [st, index, offset] { return st->AnimateScrollToItem(index, offset); }, done);
    } CATCH_VOID
}
KILN_API void kiln_lazy_staggered_grid_item(kiln_lazy_staggered_grid_scope* scope, const kiln_key* key, bool fullLine, kiln_fn content) {
    TRY {
        if (!scope) return;
        auto fn = Fn(content);
        scope->scope->Item(fn ? fn : [] {}, key ? ToKey(*key) : rt::Key::Positional(), fullLine);
    } CATCH_VOID
}
KILN_API void kiln_lazy_staggered_grid_items(kiln_lazy_staggered_grid_scope* scope, int32_t count, kiln_fn_int content,
                                             kiln_fn_item_key itemKey, kiln_fn_item_full_line fullLine) {
    TRY {
        if (!scope) return;
        auto fn = Fn(content);
        kiln::Function<rt::Key(int)> keyFn;
        if (auto k = Own(itemKey)) keyFn = [k](int i) { CallbackScope s; return ToKey(k->f.call(k->f.user, i)); };
        kiln::Function<bool(int)> fullFn;
        if (auto f = Own(fullLine)) fullFn = [f](int i) { CallbackScope s; return f->f.call(f->f.user, i); };
        scope->scope->Items(count, fn ? fn : [](int) {}, std::move(keyFn), std::move(fullFn));
    } CATCH_VOID
}
KILN_API void kiln_lazy_staggered_grid_options_init(kiln_lazy_staggered_grid_options* o) {
    if (!o) return;
    *o = {};
    o->size = sizeof(*o);
    o->cross_axis_arrangement = { KILN_ARRANGE_START, 0, NAN };
    o->user_scroll_enabled = true;
}
namespace {
    void LazyStaggeredGrid(bool vertical, kiln_key key, const kiln_modifier* m, kiln_grid_cells cells, kiln_lazy_staggered_grid_state* state,
                           const kiln_lazy_staggered_grid_options* in, kiln_fn_lazy_staggered_grid content) {
        const auto o = ReadOptions(in, kiln_lazy_staggered_grid_options_init);
        fd::LazyStaggeredGridOptions so;
        so.contentPadding = ToPadding(o.content_padding);
        so.mainAxisItemSpacing = ui::Dp(o.main_axis_item_spacing);
        so.crossAxisArrangement = ToArrangement(o.cross_axis_arrangement, !vertical);
        so.reverseLayout = o.reverse_layout;
        so.userScrollEnabled = o.user_scroll_enabled;
        if (o.fling_behavior) so.flingBehavior = o.fling_behavior->fling;
        auto own = Own(content);
        auto items = [own](fd::LazyStaggeredGridScope& s) {
            if (!own) return;
            kiln_lazy_staggered_grid_scope scope{ &s };
            CallbackScope cs;
            own->f.call(own->f.user, &scope);
        };
        const ui::Modifier mod = ToModifier(m);
        const fd::GridCells gc = ToGridCells(cells);
        InGroup(key, [&] {
            fd::LazyStaggeredGridState& st = state ? *state->state : fd::RememberLazyStaggeredGridState();
            if (vertical) fd::LazyVerticalStaggeredGrid(mod, gc, st, items, so);
            else fd::LazyHorizontalStaggeredGrid(mod, gc, st, items, so);
        });
    }
}
KILN_API void kiln_lazy_vertical_staggered_grid(kiln_key key, const kiln_modifier* m, kiln_grid_cells columns,
                                                kiln_lazy_staggered_grid_state* state, const kiln_lazy_staggered_grid_options* o,
                                                kiln_fn_lazy_staggered_grid content) {
    TRY { LazyStaggeredGrid(true, key, m, columns, state, o, content); } CATCH_VOID
}
KILN_API void kiln_lazy_horizontal_staggered_grid(kiln_key key, const kiln_modifier* m, kiln_grid_cells rows,
                                                  kiln_lazy_staggered_grid_state* state, const kiln_lazy_staggered_grid_options* o,
                                                  kiln_fn_lazy_staggered_grid content) {
    TRY { LazyStaggeredGrid(false, key, m, rows, state, o, content); } CATCH_VOID
}

KILN_API kiln_pager_state* kiln_remember_pager_state(kiln_key key, int32_t initialPage, kiln_fn_count pageCount) {
    TRY {
        auto own = Own(pageCount);
        kiln::Function<int()> count = [own] {
            if (!own) return 0;
            CallbackScope s;
            return int(own->f.call(own->f.user));
        };
        kiln_pager_state* out = nullptr;
        InGroup(key, [&] {
            auto& state = fd::RememberPagerState(initialPage, 0, count);
            auto scope = rt::RememberCoroutineScope();
            out = &rt::Composition::Current()->Remember<kiln_pager_state>([&] { return kiln_pager_state{ &state, scope }; });
        });
        return out;
    } CATCH(nullptr)
}
KILN_API int32_t kiln_pager_state_current_page(const kiln_pager_state* s) { return s ? s->state->CurrentPage() : 0; }
KILN_API int32_t kiln_pager_state_settled_page(const kiln_pager_state* s) { return s ? s->state->SettledPage() : 0; }
KILN_API float kiln_pager_state_current_page_offset_fraction(const kiln_pager_state* s) { return s ? s->state->CurrentPageOffsetFraction() : 0; }
KILN_API void kiln_pager_state_animate_scroll_to_page(kiln_pager_state* s, int32_t page, kiln_fn done) {
    TRY {
        if (!s) { Fn(done); return; }
        fd::PagerState* st = s->state;
        LaunchIn(s->scope, [st, page, keep = s->keep] { return st->AnimateScrollToPage(page); }, done);
    } CATCH_VOID
}
KILN_API void kiln_pager_state_scroll_to_page(kiln_pager_state* s, int32_t page, kiln_fn done) {
    TRY {
        auto fn = Fn(done);
        if (s) s->state->ScrollToPage(page);
        if (fn) fn();
    } CATCH_VOID
}
KILN_API void kiln_pager_options_init(kiln_pager_options* o) {
    if (!o) return;
    *o = {};
    o->size = sizeof(*o);
    o->user_scroll_enabled = true;
    o->snap_pages = 1;
    o->snap_threshold = 0.5f;
}
namespace {
    void Pager(bool horizontal, kiln_key key, const kiln_modifier* m, kiln_pager_state* state, const kiln_pager_options* in, kiln_fn_int page) {
        if (!state) return;
        const auto o = ReadOptions(in, kiln_pager_options_init);
        fd::PagerOptions po;
        po.contentPadding = ToPadding(o.content_padding);
        po.pageSpacing = ui::Dp(o.page_spacing);
        po.beyondViewportPageCount = o.beyond_viewport_page_count;
        po.userScrollEnabled = o.user_scroll_enabled;
        po.reverseLayout = o.reverse_layout;
        if (o.page_size > 0) po.pageSize = fd::PageSize::Fixed(ui::Dp(o.page_size));
        if (auto own = Own(o.page_size_by))
            po.pageSize = fd::PageSize::Custom([own](const ui::Density&, int available, int spacing) { CallbackScope cs; return own->f.call(own->f.user, available, spacing); });
        po.snapPosition = o.snap_position == 1 ? fd::SnapPosition::Center() : o.snap_position == 2 ? fd::SnapPosition::End() : fd::SnapPosition::Start();
        po.verticalAlignment = ui::AlignmentV{ o.cross_alignment };
        po.horizontalAlignment = ui::AlignmentH{ o.cross_alignment };
        if (auto own = Own(o.page_key)) po.key = [own](int i) { CallbackScope cs; return ToKey(own->f.call(own->f.user, i)); };
        if (o.fling) po.flingBehavior = o.fling->fling;
        else if (o.snap_pages != 1 || o.snap_threshold != 0.5f)
            po.flingBehavior = fd::PagerFlingBehavior(*state->state, fd::PagerSnapDistance::AtMost(o.snap_pages > 0 ? o.snap_pages : INT32_MAX), o.snap_threshold);
        if (o.nested_scroll) po.pageNestedScrollConnection = std::const_pointer_cast<ui::NestedScrollConnection>(std::static_pointer_cast<const ui::NestedScrollConnection>(o.nested_scroll->p));
        auto fn = Fn(page);
        if (!fn) fn = [](int) {};
        if (horizontal) fd::HorizontalPager(ToModifier(m), *state->state, fn, std::move(po), ToKey(key));
        else fd::VerticalPager(ToModifier(m), *state->state, fn, std::move(po), ToKey(key));
    }
}
KILN_API void kiln_horizontal_pager(kiln_key key, const kiln_modifier* m, kiln_pager_state* s, const kiln_pager_options* o, kiln_fn_int page) {
    TRY { Pager(true, key, m, s, o, page); } CATCH_VOID
}
KILN_API void kiln_vertical_pager(kiln_key key, const kiln_modifier* m, kiln_pager_state* s, const kiln_pager_options* o, kiln_fn_int page) {
    TRY { Pager(false, key, m, s, o, page); } CATCH_VOID
}

// --- Animation ----------------------------------------------------------------------------------

KILN_API float kiln_animate_float(kiln_key key, float target, const kiln_anim_spec* spec) {
    TRY {
        Current();
        return fd::AnimateFloatAsState(target, spec ? spec->spec : anim::Spring(), {}, ToKey(key));
    } CATCH(target)
}
KILN_API float kiln_animate_dp(kiln_key key, float target, const kiln_anim_spec* spec) {
    TRY {
        Current();
        return spec ? fd::AnimateDpAsState(ui::Dp(target), spec->spec, {}, ToKey(key)).value
                    : fd::AnimateDpAsState(ui::Dp(target), anim::Spring(1.0f, anim::spring::StiffnessMedium, 0.4f), {}, ToKey(key)).value;
    } CATCH(target)
}
KILN_API kiln_color kiln_animate_color(kiln_key key, kiln_color target, const kiln_anim_spec* spec) {
    TRY {
        Current();
        return FromColor(fd::AnimateColorAsState(ToColor(target), spec ? spec->spec : anim::Spring(), {}, ToKey(key)));
    } CATCH(target)
}

KILN_API void kiln_animated_visibility(kiln_key key, bool visible, const kiln_modifier* m, kiln_fn content) {
    TRY {
        auto fn = Fn(content);
        fd::AnimatedVisibility(visible, ToModifier(m), fn ? fn : [] {}, fd::FadeIn() + fd::ExpandIn(), fd::ShrinkOut() + fd::FadeOut(), ToKey(key));
    } CATCH_VOID
}

namespace {
    fd::MutableTransitionState<bool>* ToTransition(const kiln_transition_state* s) {
        return reinterpret_cast<fd::MutableTransitionState<bool>*>(const_cast<kiln_transition_state*>(s));
    }
}
KILN_API kiln_transition_state* kiln_remember_transition_state(kiln_key key, bool initial) {
    TRY {
        kiln_transition_state* out = nullptr;
        InGroup(key, [&] {
            auto& st = rt::Composition::Current()->Remember<std::shared_ptr<fd::MutableTransitionState<bool>>>(
                [&] { return std::make_shared<fd::MutableTransitionState<bool>>(initial); });
            out = reinterpret_cast<kiln_transition_state*>(st.get());
        });
        return out;
    } CATCH(nullptr)
}
KILN_API bool kiln_transition_state_current(const kiln_transition_state* s) { return s && ToTransition(s)->CurrentState(); }
KILN_API bool kiln_transition_state_target(const kiln_transition_state* s) { return s && ToTransition(s)->TargetState(); }
KILN_API void kiln_transition_state_set_target(kiln_transition_state* s, bool target) {
    TRY { if (s) ToTransition(s)->SetTargetState(target); } CATCH_VOID
}
KILN_API bool kiln_transition_state_is_idle(const kiln_transition_state* s) { return !s || ToTransition(s)->IsIdle(); }
KILN_API void kiln_animated_visibility_state(kiln_key key, kiln_transition_state* s, const kiln_modifier* m, kiln_fn content) {
    TRY {
        auto fn = Fn(content);
        if (!s) return;
        fd::AnimatedVisibility(*ToTransition(s), ToModifier(m), fn ? fn : [] {}, fd::FadeIn() + fd::ExpandIn(), fd::FadeOut() + fd::ShrinkOut(),
                               ToKey(key));
    } CATCH_VOID
}


// --- Volition ------------------------------------------------------------------------------------

struct kiln_volition_fields { kiln::ui::volition::Object* object; };
struct kiln_volition_lines { std::vector<std::string>* lines; };
struct kiln_volition_registration { std::shared_ptr<void> handle; };

namespace {
    void PutField(kiln_volition_fields* f, const char* key, kiln::ui::volition::Value v) {
        if (!f || !f->object || !key) return;
        f->object->push_back({ key, std::move(v) });
    }
}

KILN_API void kiln_volition_adapter_init(kiln_volition_adapter* a) {
    if (!a) return;
    *a = {};
    a->size = sizeof(*a);
}

KILN_API kiln_volition_registration* kiln_volition_register(const kiln_volition_adapter* in) {
    TRY {
        namespace v = kiln::ui::volition;
        const auto o = ReadOptions(in, kiln_volition_adapter_init);
        v::Adapter adapter;
        if (auto state = Own(o.state))
            adapter.state = [state](v::Object& fields) { kiln_volition_fields f{ &fields }; state->f.call(state->f.user, &f); };
        if (auto lines = Own(o.destinations))
            adapter.destinations = [lines] {
                std::vector<std::string> out;
                kiln_volition_lines l{ &out };
                lines->f.call(lines->f.user, &l);
                return out;
            };
        if (auto go = Own(o.go))
            adapter.go = [go](const std::string& name, const std::optional<std::string>& argument) -> std::optional<std::string> {
                const char* answer = go->f.call(go->f.user, name.c_str(), argument ? argument->c_str() : nullptr);
                if (!answer) return std::nullopt;
                return std::string(answer);
            };
        return new kiln_volition_registration{ v::Register(std::move(adapter)) };
    } CATCH(nullptr)
}

KILN_API void kiln_volition_unregister(kiln_volition_registration* r) { delete r; }

KILN_API void kiln_volition_field_string(kiln_volition_fields* f, const char* key, const char* value) {
    PutField(f, key, value ? kiln::ui::volition::Value(std::string(value)) : kiln::ui::volition::Value(nullptr));
}
KILN_API void kiln_volition_field_number(kiln_volition_fields* f, const char* key, double value) { PutField(f, key, value); }
KILN_API void kiln_volition_field_bool(kiln_volition_fields* f, const char* key, bool value) { PutField(f, key, value); }
KILN_API void kiln_volition_field_strings(kiln_volition_fields* f, const char* key, const char* const* values, size_t count) {
    std::vector<kiln::ui::volition::Value> list;
    for (size_t i = 0; i < count; ++i) list.push_back(std::string(values && values[i] ? values[i] : ""));
    PutField(f, key, std::move(list));
}
KILN_API void kiln_volition_line(kiln_volition_lines* l, const char* line) {
    if (l && l->lines && line) l->lines->push_back(line);
}

// --- HTTP -----------------------------------------------------------------------------------

namespace {
    std::map<std::uint64_t, kiln::rt::Job>& HttpJobs() {
        static auto* jobs = new std::map<std::uint64_t, kiln::rt::Job>;
        return *jobs;
    }
    kiln::rt::Task<> RunHttp(kiln::net::HttpRequest request, std::shared_ptr<kiln::capi::Owned<kiln_fn_http>> done, std::uint64_t id) {
        kiln_http_response out{};
        kiln::net::HttpResponse response;
        std::string error;
        try {
            response = co_await kiln::net::Fetch(std::move(request));
            out.status = response.status;
            out.status_text = response.statusText.c_str();
            out.url = response.url.c_str();
            out.body = response.body.c_str();
            out.body_size = response.body.size();
            out.headers_ = &response.headers;
        } catch (const std::exception& e) {
            error = e.what();
            if (error.empty()) error = "request failed";
            out.status_text = out.url = out.body = "";
            out.error = error.c_str();
        }
        if (done) {
            kiln::capi::CallbackScope scope;
            done->f.call(done->f.user, &out);
        }
        // Not from inside the job: its frame goes when the map entry does.
        kiln::rt::Dispatcher::Main().Post([id] { HttpJobs().erase(id); });
    }
}
KILN_API uint64_t kiln_http_fetch(const kiln_http_request* request, kiln_fn_http done) {
    auto owned = kiln::capi::Own(done);
    TRY {
        if (!request || !request->url) return 0;
        kiln::net::HttpRequest r;
        r.url = request->url;
        if (request->method) r.method = request->method;
        for (size_t i = 0; request->headers && i < request->header_count; ++i) {
            const char* name = request->headers[i * 2];
            const char* value = request->headers[i * 2 + 1];
            if (name && value) r.headers.Add(name, value);
        }
        if (request->body && request->body_size) r.body.assign(static_cast<const char*>(request->body), request->body_size);
        if (request->body_file) r.bodyFile = request->body_file;
        if (request->response_file) r.responseFile = request->response_file;
        if (request->connect_timeout_ms) r.connectTimeoutMs = std::max(0, request->connect_timeout_ms);
        if (request->read_timeout_ms) r.readTimeoutMs = std::max(0, request->read_timeout_ms);
        r.followRedirects = !request->no_redirects;
        static std::uint64_t next = 0;
        const std::uint64_t id = ++next;
        HttpJobs().emplace(id, kiln::rt::Launch(kiln::rt::Dispatcher::Main(), RunHttp(std::move(r), std::move(owned), id)));
        return id;
    } CATCH(0)
}
KILN_API void kiln_http_cancel(uint64_t request) {
    TRY { HttpJobs().erase(request); } CATCH_VOID
}
KILN_API const char* kiln_http_response_header(const kiln_http_response* response, const char* name) {
    TRY {
        if (!response || !response->headers_ || !name) return nullptr;
        auto v = static_cast<const kiln::net::Headers*>(response->headers_)->Get(name);
        return v ? ReturnString(std::move(*v)) : nullptr;
    } CATCH(nullptr)
}
KILN_API bool kiln_network_connected(kiln_key key) {
    TRY {
        return kiln::rt::CollectAsState(kiln::net::Connectivity(), ToKey(key)).Get().connected;
    } CATCH(true)
}

// --- Picture-in-picture -----------------------------------------------------------------------

KILN_API bool kiln_enter_picture_in_picture(int32_t w, int32_t h) {
    TRY { return kiln::ui::EnterPictureInPictureMode({ .aspectWidth = w, .aspectHeight = h }); } CATCH(false)
}
KILN_API bool kiln_set_picture_in_picture_params(int32_t w, int32_t h, bool autoEnter) {
    TRY { return kiln::ui::SetPictureInPictureParams({ .aspectWidth = w, .aspectHeight = h, .autoEnter = autoEnter }); } CATCH(false)
}
KILN_API bool kiln_is_in_picture_in_picture(void) { TRY { return kiln::ui::IsInPictureInPictureMode(); } CATCH(false) }
KILN_API void kiln_set_requested_orientation(int32_t o) { TRY { kiln::ui::SetRequestedOrientation(kiln::ui::ScreenOrientation(o)); } CATCH_VOID }

// --- Tracing --------------------------------------------------------------------------------

KILN_API void kiln_trace_begin(const char* name) { if (name) kiln::trace::Begin(name); }
KILN_API void kiln_trace_end(void) { kiln::trace::End(); }
KILN_API void kiln_trace_counter(const char* name, int64_t value) { if (name) kiln::trace::Counter(name, value); }
KILN_API bool kiln_trace_enabled(void) { return kiln::trace::Enabled(); }
KILN_API void kiln_trace_async_begin(const char* name, int32_t cookie) { if (name) kiln::trace::AsyncBegin(name, cookie); }
KILN_API void kiln_trace_async_end(const char* name, int32_t cookie) { if (name) kiln::trace::AsyncEnd(name, cookie); }

// --- Logging --------------------------------------------------------------------------------

KILN_API void kiln_log(kiln_log_level level, const char* tag, const char* message) {
    TRY { kiln::log::Write(kiln::log::Level(level), tag ? tag : "kiln", message ? message : ""); } CATCH_VOID
}
KILN_API bool kiln_log_is_loggable(kiln_log_level level, const char* tag) {
    TRY { return kiln::log::IsLoggable(kiln::log::Level(level), tag ? tag : "kiln"); } CATCH(false)
}

KILN_API void kiln_keep_splash_screen(bool keep) { kiln::ui::KeepSplashScreenOnScreen(keep); }

// --- Sharing --------------------------------------------------------------------------------

KILN_API bool kiln_share(const char* text, const char* subject, const char* const* streams, size_t count, const char* mime, const char* title) {
    TRY {
        kiln::ui::ShareContent c;
        c.text = text ? text : "";
        c.subject = subject ? subject : "";
        for (size_t i = 0; streams && i < count; ++i) if (streams[i]) c.streams.push_back(streams[i]);
        c.mimeType = mime ? mime : "";
        return kiln::ui::Share(c, title ? std::optional<std::string>(title) : std::nullopt);
    } CATCH(false)
}
KILN_API bool kiln_open_uri(const char* uri) { TRY { return uri && kiln::ui::OpenUri(uri); } CATCH(false) }
KILN_API void kiln_set_application_locales(const char* tags) {
    TRY {
        std::vector<std::string> out;
        std::string all = tags ? tags : "";
        for (std::size_t start = 0; start < all.size();) {
            std::size_t comma = all.find(',', start);
            if (comma == std::string::npos) comma = all.size();
            if (comma > start) out.push_back(all.substr(start, comma - start));
            start = comma + 1;
        }
        kiln::ui::SetApplicationLocales(std::move(out));
    } CATCH_VOID
}
KILN_API void kiln_set_default_night_mode(kiln_night_mode mode) {
    TRY { kiln::ui::SetDefaultNightMode(kiln::ui::NightMode(int(mode))); } CATCH_VOID
}
KILN_API kiln_night_mode kiln_get_default_night_mode(void) {
    TRY { return kiln_night_mode(int(kiln::ui::GetDefaultNightMode())); } CATCH(KILN_NIGHT_MODE_FOLLOW_SYSTEM)
}
KILN_API bool kiln_is_system_in_dark_theme(void) {
    TRY { return ui::IsSystemInDarkTheme(); } CATCH(false)
}
KILN_API const char* kiln_get_application_locales(void) {
    TRY {
        std::string joined;
        for (const auto& t : kiln::ui::GetApplicationLocales()) joined += (joined.empty() ? "" : ",") + t;
        return ReturnString(std::move(joined));
    } CATCH(nullptr)
}
KILN_API const char* kiln_get_uri_for_file(const char* path, const char* name) {
    TRY {
        if (!path) return nullptr;
        return ReturnString(kiln::ui::GetUriForFile(path, name ? name : ""));
    } CATCH(nullptr)
}
KILN_API bool kiln_should_show_permission_rationale(const char* p) {
    TRY { return p && kiln::ui::ShouldShowRequestPermissionRationale(p); } CATCH(false)
}

// --- Custom Tabs and shortcuts -------------------------------------------------------------

KILN_API bool kiln_launch_custom_tab(const char* url, kiln_color toolbar, bool showTitle) {
    TRY {
        if (!url) return false;
        kiln::ui::CustomTabsOptions o;
        if (toolbar != KILN_COLOR_UNSPECIFIED) o.toolbarColor = ToColor(toolbar);
        o.showTitle = showTitle;
        return kiln::ui::LaunchCustomTab(url, o);
    } CATCH(false)
}
KILN_API bool kiln_set_dynamic_shortcuts(const kiln_shortcut* s, size_t count) {
    TRY {
        std::vector<kiln::ui::Shortcut> list;
        for (size_t i = 0; s && i < count; ++i) {
            if (!s[i].id) continue;
            kiln::ui::Shortcut sc;
            sc.id = s[i].id;
            sc.shortLabel = s[i].short_label ? s[i].short_label : "";
            sc.longLabel = s[i].long_label ? s[i].long_label : "";
            sc.data = s[i].data ? s[i].data : "";
            sc.icon = s[i].icon ? s[i].icon : "";
            sc.rank = s[i].rank;
            list.push_back(std::move(sc));
        }
        return kiln::ui::SetDynamicShortcuts(list);
    } CATCH(false)
}
KILN_API void kiln_remove_all_dynamic_shortcuts(void) { TRY { kiln::ui::RemoveAllDynamicShortcuts(); } CATCH_VOID }
KILN_API void kiln_report_shortcut_used(const char* id) { TRY { if (id) kiln::ui::ReportShortcutUsed(id); } CATCH_VOID }

// --- Device ---------------------------------------------------------------------------------

KILN_API bool kiln_vibrate_waveform(const int64_t* t, const int32_t* a, size_t n, int32_t repeat) {
    TRY {
        if (!t || n == 0) return false;
        std::vector<std::int64_t> timings(t, t + n);
        std::vector<int> amps;
        if (a) amps.assign(a, a + n);
        return kiln::ui::Vibrate(n == 1 && !repeat ? kiln::ui::VibrationEffect::OneShot(timings[0], amps.empty() ? -1 : amps[0])
                                                   : kiln::ui::VibrationEffect::Waveform(std::move(timings), std::move(amps), repeat));
    } CATCH(false)
}
KILN_API bool kiln_vibrate_predefined(int32_t effect) { TRY { return kiln::ui::Vibrate(kiln::ui::VibrationEffect::CreatePredefined(effect)); } CATCH(false) }
KILN_API void kiln_cancel_vibration(void) { TRY { kiln::ui::CancelVibration(); } CATCH_VOID }

namespace {
    std::map<std::uint64_t, kiln::ui::SensorSubscription>& SensorSubs() {
        static auto* m = new std::map<std::uint64_t, kiln::ui::SensorSubscription>;
        return *m;
    }
    std::map<std::uint64_t, kiln::rt::Job>& DeviceJobs() {
        static auto* m = new std::map<std::uint64_t, kiln::rt::Job>;
        return *m;
    }
    std::uint64_t g_NextDeviceId = 0;
    // Runs the task until it finishes; its job is dropped afterwards (not from inside it).
    void LaunchDeviceTask(kiln::rt::Task<> task) {
        const std::uint64_t id = ++g_NextDeviceId;
        auto job = kiln::rt::Launch(kiln::rt::Dispatcher::Main(), std::move(task));
        if (!job.Done()) DeviceJobs().emplace(id, std::move(job));
    }
    void ForgetDoneDeviceJobs() { std::erase_if(DeviceJobs(), [](const auto& e) { return e.second.Done(); }); }
}
KILN_API bool kiln_has_sensor(int32_t type) { TRY { return kiln::ui::HasSensor(kiln::ui::SensorType(type)); } CATCH(false) }
KILN_API uint64_t kiln_sensor_listen(int32_t type, int32_t period, kiln_fn_sensor listener) {
    auto owned = kiln::capi::Own(listener);
    TRY {
        if (!owned) return 0;
        auto sub = kiln::ui::ListenToSensor(kiln::ui::SensorType(type), period, [owned](const kiln::ui::SensorEvent& e) {
            kiln::capi::CallbackScope scope;
            owned->f.call(owned->f.user, e.values.data(), e.valueCount, e.timestampNanos);
        });
        if (!sub) return 0;
        const std::uint64_t id = ++g_NextDeviceId;
        SensorSubs().emplace(id, std::move(sub));
        return id;
    } CATCH(0)
}
KILN_API void kiln_sensor_stop(uint64_t id) { TRY { SensorSubs().erase(id); } CATCH_VOID }
KILN_API void kiln_current_location(kiln_fn_location done) {
    auto owned = kiln::capi::Own(done);
    TRY {
        ForgetDoneDeviceJobs();
        LaunchDeviceTask([](std::shared_ptr<kiln::capi::Owned<kiln_fn_location>> d) -> kiln::rt::Task<> {
            const auto l = co_await kiln::ui::CurrentLocation();
            if (!d) co_return;
            kiln::capi::CallbackScope scope;
            d->f.call(d->f.user, l.has_value(), l ? l->latitude : 0, l ? l->longitude : 0, l && l->accuracy ? *l->accuracy : 0.0f);
        }(owned));
    } CATCH_VOID
}
KILN_API bool kiln_last_known_location(double* lat, double* lon) {
    TRY {
        const auto l = kiln::ui::LastKnownLocation();
        if (!l) return false;
        if (lat) *lat = l->latitude;
        if (lon) *lon = l->longitude;
        return true;
    } CATCH(false)
}
KILN_API int32_t kiln_can_authenticate(int32_t a) { TRY { return kiln::ui::CanAuthenticate(a); } CATCH(-2) }
KILN_API void kiln_authenticate(const char* title, const char* subtitle, const char* negative, int32_t a, kiln_fn_biometric done) {
    auto owned = kiln::capi::Own(done);
    TRY {
        kiln::ui::BiometricPromptInfo info;
        info.title = title ? title : "";
        info.subtitle = subtitle ? subtitle : "";
        if (negative) info.negativeButtonText = negative;
        info.allowedAuthenticators = a ? a : kiln::ui::kBiometricWeak;
        ForgetDoneDeviceJobs();
        LaunchDeviceTask([](kiln::ui::BiometricPromptInfo info, std::shared_ptr<kiln::capi::Owned<kiln_fn_biometric>> d) -> kiln::rt::Task<> {
            const auto r = co_await kiln::ui::Authenticate(std::move(info));
            if (!d) co_return;
            kiln::capi::CallbackScope scope;
            d->f.call(d->f.user, r.succeeded, r.errorCode, r.errorMessage.c_str());
        }(std::move(info), owned));
    } CATCH_VOID
}

// --- Notifications --------------------------------------------------------------------------

KILN_API bool kiln_create_notification_channel(const char* id, const char* name, int32_t importance) {
    TRY { return id && name && kiln::ui::CreateNotificationChannel({ id, name, "", importance ? importance : kiln::ui::kImportanceDefault }); } CATCH(false)
}
// --- background work --------------------------------------------------------------------------

namespace {
    // A C worker's answer: kiln_work_complete posts it to the worker's dispatcher.
    struct WorkDone {
        std::optional<kiln::work::Result> result;
        std::coroutine_handle<> h;
        std::weak_ptr<kiln::rt::JobState> job;
        kiln::rt::Dispatcher* home = nullptr;
    };
    struct AwaitWorkDone {
        std::shared_ptr<WorkDone> s;
        bool await_ready() const noexcept { return s->result.has_value(); }
        template<typename P>
        void await_suspend(std::coroutine_handle<P> h) {
            s->h = h;
            s->job = h.promise().job;
        }
        kiln::work::Result await_resume() const { return *s->result; }
    };
}
struct kiln_work_done {
    std::shared_ptr<WorkDone> state;
};

KILN_API void kiln_work_register_worker(const char* name, kiln_fn_worker worker) {
    auto owned = kiln::capi::Own(worker);
    TRY {
        kiln::work::RegisterWorker(name ? name : "", [owned](kiln::work::WorkContext c) -> kiln::rt::Task<kiln::work::Result> {
            auto s = std::make_shared<WorkDone>();
            s->home = &kiln::rt::Dispatcher::Main();
            {
                kiln::capi::CallbackScope scope;
                // A C work's input is the string under "input".
                const std::string input = c.input.GetString("input").value_or("");
                owned->f.call(owned->f.user, c.name.c_str(), input.c_str(), c.runAttemptCount, new kiln_work_done{ s });
            }
            co_return co_await AwaitWorkDone{ s };
        });
    } CATCH_VOID
}

KILN_API void kiln_work_complete(kiln_work_done* done, kiln_work_result result) {
    if (!done) return;
    std::shared_ptr<WorkDone> s = std::move(done->state);
    delete done;
    kiln::work::Result r = result == KILN_WORK_RETRY ? kiln::work::Result::Retry()
                         : result == KILN_WORK_FAILURE ? kiln::work::Result::Failure() : kiln::work::Result::Success();
    // Resumed on the worker's dispatcher after it has suspended (never inside its callback).
    s->home->PostFromAnyThread([s, r] {
        s->result = r;
        if (!s->h) return;
        auto job = s->job.lock();
        if (!job || job->cancelled) return;
        kiln::rt::ResumeJob(job, std::exchange(s->h, {}));
    });
}

KILN_API void kiln_work_enqueue(const char* name, const kiln_work_request* r, bool keep) {
    TRY {
        if (!name || !r) return;
        kiln::work::WorkRequest w;
        w.worker = r->worker ? r->worker : "";
        w.input = kiln::work::WorkDataOf({ { "input", std::string(r->input ? r->input : "") } });
        w.constraints.requiredNetwork = kiln::work::NetworkType(std::clamp(int(r->network), 0, int(kiln::work::NetworkType::TemporarilyUnmetered)));
        w.constraints.requiresCharging = r->requires_charging;
        w.constraints.requiresDeviceIdle = r->requires_device_idle;
        w.constraints.requiresBatteryNotLow = r->requires_battery_not_low;
        w.constraints.requiresStorageNotLow = r->requires_storage_not_low;
        w.initialDelayMillis = r->initial_delay_ms;
        w.backoffPolicy = r->linear_backoff ? kiln::work::BackoffPolicy::Linear : kiln::work::BackoffPolicy::Exponential;
        if (r->backoff_delay_ms > 0) w.backoffDelayMillis = r->backoff_delay_ms;
        w.repeatIntervalMillis = std::max<int64_t>(r->repeat_interval_ms, 0);
        w.flexMillis = std::max<int64_t>(r->flex_ms, 0);
        w.expedited = r->expedited;
        kiln::work::EnqueueUniqueWork(name, keep ? kiln::work::ExistingWorkPolicy::Keep : kiln::work::ExistingWorkPolicy::Replace, std::move(w));
    } CATCH_VOID
}
KILN_API void kiln_work_cancel(const char* name) {
    TRY { if (name) kiln::work::CancelUniqueWork(name); } CATCH_VOID
}
KILN_API void kiln_work_cancel_all(void) {
    TRY { kiln::work::CancelAllWork(); } CATCH_VOID
}
KILN_API bool kiln_work_is_scheduled(const char* name) {
    TRY {
        if (!name) return false;
        for (const kiln::work::WorkInfo& i : kiln::work::GetWorkInfosForUniqueWork(name))
            if (!kiln::work::IsFinished(i.state)) return true;
        return false;
    } CATCH(false)
}

KILN_API void kiln_alarm_register_handler(const char* name, kiln_fn_alarm handler) {
    auto owned = kiln::capi::Own(handler);
    TRY {
        kiln::alarm::RegisterAlarmHandler(name ? name : "", [owned](const kiln::alarm::Alarm& a) {
            kiln::capi::CallbackScope scope;
            owned->f.call(owned->f.user, a.name.c_str(), a.payload.c_str(), a.triggerAtMillis);
        });
    } CATCH_VOID
}
KILN_API bool kiln_alarm_schedule(const kiln_alarm* a) {
    TRY {
        if (!a || !a->name) return false;
        static constexpr kiln::alarm::AlarmKind kinds[] = {
            kiln::alarm::AlarmKind::ExactWhileIdle, kiln::alarm::AlarmKind::Exact, kiln::alarm::AlarmKind::AlarmClock,
            kiln::alarm::AlarmKind::Inexact, kiln::alarm::AlarmKind::InexactWhileIdle, kiln::alarm::AlarmKind::Window,
        };
        kiln::alarm::Alarm alarm{
            .name = a->name,
            .triggerAtMillis = a->trigger_at_ms,
            .kind = kinds[std::clamp(int(a->kind), 0, int(std::size(kinds)) - 1)],
            .windowLengthMillis = std::max<int64_t>(a->window_length_ms, 0),
            .payload = a->payload ? a->payload : "",
            .showUri = a->show_uri ? a->show_uri : "",
        };
        return kiln::alarm::Schedule(alarm);
    } CATCH(false)
}
KILN_API void kiln_alarm_cancel(const char* name) {
    TRY { if (name) kiln::alarm::Cancel(name); } CATCH_VOID
}
KILN_API bool kiln_alarm_is_pending(const char* name) {
    TRY {
        if (!name) return false;
        for (const auto& a : kiln::alarm::Pending())
            if (a.name == name) return true;
        return false;
    } CATCH(false)
}
KILN_API bool kiln_alarm_can_schedule_exact(void) {
    TRY { return kiln::alarm::CanScheduleExactAlarms(); } CATCH(true)
}
KILN_API void kiln_alarm_open_exact_settings(void) {
    TRY { kiln::alarm::OpenExactAlarmSettings(); } CATCH_VOID
}

// --- home-screen widgets ----------------------------------------------------------------------

namespace {
    namespace gl = kiln::glance;
    // The C API's string parameters, as one action parameter.
    const gl::ActionParameters::Key<std::string> kGlanceParams{ "kiln.params" };
    gl::Dimension GlanceDimension(int32_t kind, float dp) {
        switch (kind) {
            case 1: return gl::Dimension::Fill();
            case 2: return gl::Dimension::Expand();
            case 3: return gl::Dimension::Dp(dp);
            default: return gl::Dimension::Wrap();
        }
    }
    gl::Action GlanceAction(const kiln_glance_action& a) {
        if (a.kind == 1) return gl::StartActivity(a.uri ? a.uri : "");
        if (a.kind == 2) return gl::ActionRunCallback(a.key ? a.key : "", gl::ActionParametersOf({ kGlanceParams.to(a.params ? a.params : "") }));
        return {};
    }
    gl::GlanceModifier GlanceModifierOf(const kiln_glance_modifier* m) {
        gl::GlanceModifier out;
        if (!m) return out;
        if (m->background) out = gl::Background(out, m->background);
        if (m->width_kind) out = gl::Width(out, GlanceDimension(m->width_kind, m->width_dp));
        if (m->height_kind) out = gl::Height(out, GlanceDimension(m->height_kind, m->height_dp));
        if (m->padding_start || m->padding_top || m->padding_end || m->padding_bottom)
            out = gl::Padding(out, m->padding_start, m->padding_top, m->padding_end, m->padding_bottom);
        if (m->corner_radius > 0) out = gl::CornerRadius(out, m->corner_radius);
        if (m->click.kind) out = gl::Clickable(out, GlanceAction(m->click));
        return out;
    }
    gl::Alignment GlanceAlignment(kiln_alignment a) {
        gl::Alignment out;
        out.horizontal = a.horizontal < -0.5f ? gl::HorizontalAlignment::Start : a.horizontal > 0.5f ? gl::HorizontalAlignment::End : gl::HorizontalAlignment::CenterHorizontally;
        out.vertical = a.vertical < -0.5f ? gl::VerticalAlignment::Top : a.vertical > 0.5f ? gl::VerticalAlignment::Bottom : gl::VerticalAlignment::CenterVertically;
        return out;
    }
    kiln::Function<void()> GlanceContent(kiln_fn content) {
        auto owned = kiln::capi::Own(content);
        return [owned] {
            kiln::capi::CallbackScope scope;
            owned->f.call(owned->f.user);
        };
    }
}

KILN_API void kiln_glance_box(const kiln_glance_modifier* m, kiln_alignment a, kiln_fn content) {
    auto c = GlanceContent(content);
    TRY { gl::Box(GlanceModifierOf(m), GlanceAlignment(a), std::move(c)); } CATCH_VOID
}
KILN_API void kiln_glance_row(const kiln_glance_modifier* m, kiln_alignment a, kiln_fn content) {
    auto c = GlanceContent(content);
    TRY { gl::Row(GlanceModifierOf(m), GlanceAlignment(a), std::move(c)); } CATCH_VOID
}
KILN_API void kiln_glance_column(const kiln_glance_modifier* m, kiln_alignment a, kiln_fn content) {
    auto c = GlanceContent(content);
    TRY { gl::Column(GlanceModifierOf(m), GlanceAlignment(a), std::move(c)); } CATCH_VOID
}
KILN_API void kiln_glance_text(const char* text, const kiln_glance_modifier* m, float size, uint32_t color, int32_t weight, int32_t maxLines) {
    TRY {
        gl::TextStyle style;
        style.fontSize = size;
        if (color) style.color = color;   // else TextDefaults' black
        style.fontWeight = weight >= 700 ? gl::FontWeight::Bold : weight >= 500 ? gl::FontWeight::Medium : gl::FontWeight::Normal;
        gl::Text(ToString(text), GlanceModifierOf(m), style, maxLines > 0 ? maxLines : INT_MAX);
    } CATCH_VOID
}
KILN_API void kiln_glance_button(const char* text, kiln_glance_action onClick, const kiln_glance_modifier* m) {
    TRY { gl::Button(ToString(text), GlanceAction(onClick), GlanceModifierOf(m)); } CATCH_VOID
}
KILN_API void kiln_glance_image(const char* drawable, const char* description, const kiln_glance_modifier* m) {
    TRY { gl::Image(gl::ImageProvider::Resource(ToString(drawable)), ToString(description), GlanceModifierOf(m)); } CATCH_VOID
}
KILN_API void kiln_glance_spacer(const kiln_glance_modifier* m) {
    TRY { gl::Spacer(GlanceModifierOf(m)); } CATCH_VOID
}
KILN_API void kiln_glance_check_box(bool checked, kiln_glance_action onChange, const char* text, const kiln_glance_modifier* m) {
    TRY { gl::CheckBox(checked, GlanceAction(onChange), GlanceModifierOf(m), ToString(text)); } CATCH_VOID
}
KILN_API void kiln_glance_register_widget(const char* name, int32_t sizeMode, kiln_fn_glance_content content) {
    kiln_glance_register_widget_with_update_strategy(name, sizeMode, KILN_GLANCE_UPDATE_BACKGROUND_SESSION, content);
}
KILN_API void kiln_glance_register_widget_with_update_strategy(const char* name, int32_t sizeMode,
    kiln_glance_update_strategy strategy, kiln_fn_glance_content content) {
    auto owned = kiln::capi::Own(content);
    TRY {
        gl::GlanceAppWidget w;
        w.sizeMode = sizeMode == 1 ? gl::SizeMode::Exact : gl::SizeMode::Single;
        if (strategy == KILN_GLANCE_UPDATE_IMMEDIATE) w.updateStrategy = gl::WidgetUpdateStrategy::Immediate;
        w.content = [owned](const gl::WidgetContext& c) {
            kiln::capi::CallbackScope scope;
            owned->f.call(owned->f.user, c.name.c_str(), c.appWidgetId, c.size.width, c.size.height);
        };
        gl::RegisterWidget(ToString(name), std::move(w));
    } CATCH_VOID
}
KILN_API void kiln_glance_register_action(const char* key, kiln_fn_glance_action action) {
    auto owned = kiln::capi::Own(action);
    TRY {
        gl::RegisterActionCallback(ToString(key), [owned](const gl::ActionContext& c) {
            kiln::capi::CallbackScope scope;
            const std::string params = c.parameters.GetOrDefault(kGlanceParams, std::string());
            const std::optional<bool> checked = c.parameters.Get(gl::ToggleableStateKey);
            owned->f.call(owned->f.user, c.widget.c_str(), c.appWidgetId, params.c_str(), checked ? (*checked ? 1 : 0) : -1);
        });
    } CATCH_VOID
}
KILN_API void kiln_glance_update_all(const char* name) {
    TRY { gl::UpdateAll(ToString(name)); } CATCH_VOID
}
KILN_API bool kiln_glance_request_pin(const char* name) {
    TRY { return gl::RequestPin(ToString(name)); } CATCH(false)
}

KILN_API bool kiln_notify(int32_t id, const char* channel, const char* title, const char* text, const char* data) {
    TRY {
        kiln::ui::Notification n;
        n.id = id;
        n.channelId = channel ? channel : "";
        n.title = title ? title : "";
        n.text = text ? text : "";
        n.data = data ? data : "";
        return kiln::ui::Notify(n);
    } CATCH(false)
}
KILN_API void kiln_cancel_notification(int32_t id) { TRY { kiln::ui::CancelNotification(id); } CATCH_VOID }
KILN_API bool kiln_notifications_enabled(void) { TRY { return kiln::ui::AreNotificationsEnabled(); } CATCH(false) }
