// The C ABI (include/kiln/kiln.h) over the runtime and foundation.

#include "kiln/graphics/vector/Svg.h"
#include "kiln/capi/CApiSupport.h"
#include <kiln/Function.h>

#include "kiln/App.h"
#include "kiln/runtime/TaskDispatchers.h"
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
#include "kiln/Trace.h"
#include "kiln/Log.h"
#include "kiln/ui/SplashScreen.h"
#include "kiln/ui/Share.h"
#include "kiln/ui/InsetsRulers.h"
#include "kiln/ui/Vibration.h"
#include "kiln/ui/PictureInPicture.h"
#include "kiln/foundation/AsyncImage.h"
#include "kiln/ui/FileProvider.h"
#include "kiln/ui/AppLocales.h"
#include "kiln/ui/NightMode.h"
#include "kiln/work/Alarm.h"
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
#include <map>
#include <mutex>

#ifdef __ANDROID__
#include <android/log.h>
#endif

using namespace kiln;
using namespace kiln::capi;
namespace fd = kiln::foundation;

// As the generated glue has them.
struct kiln_overscroll_effect : kiln::capi::Handle<kiln::foundation::OverscrollEffect> {};
struct kiln_lazy_layout_cache_window : kiln::capi::Handle<kiln::foundation::LazyLayoutCacheWindow> {};
struct kiln_arrangement_rule { std::shared_ptr<const kiln::foundation::ArrangementPolicy> policy; };
namespace {
    // What kind the items declared next are.
    struct ContentTypes {
        std::shared_ptr<Owned<kiln_fn_item_key>> type;
        rt::Key One() const { return type ? ToKey(type->f.call(type->f.user, 0)) : rt::Key::Positional(); }
        kiln::Function<rt::Key(int)> Each() const {
            if (!type) return {};
            return [k = type](int i) { CallbackScope s; return ToKey(k->f.call(k->f.user, i)); };
        }
    };
}
struct kiln_lazy { fd::LazyListScope* scope; ContentTypes types; };
struct kiln_lazy_grid { fd::LazyGridScope* scope; ContentTypes types; };
struct kiln_staggered_grid { fd::LazyStaggeredGridScope* scope; ContentTypes types; };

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
        // What C is lent, freed one by one from the last: freeing one can run code of the app's that makes
        // or frees others.
        struct Loans {
            struct Value { void* p; void (*drop)(void*); };
            std::vector<Value> values;
            void Truncate(std::size_t size) {
                while (values.size() > size) {
                    const Value v = values.back();
                    values.pop_back();
                    v.drop(v.p);
                }
            }
            Loans() = default;
            Loans(const Loans&) = delete;
            ~Loans() { Truncate(0); }
        };
        // Outside content they live until the outermost callback returns, or until the end of the pool
        // they were made in (kiln_pool_begin).
        struct Arena : Loans {
            int depth = 0;
            std::vector<std::size_t> pools;
        };
        thread_local Arena t_Arena;
        thread_local std::string t_ReturnedString;

        // Made by content, they live as long as it: content inside it that uses them runs again on its own.
        Loans& Lender() {
            if (t_Arena.pools.empty())
                if (auto* c = rt::Composition::Current())
                    if (auto* lent = c->Lent()) {
                        if (!*lent) *lent = std::make_shared<Loans>();
                        return *static_cast<Loans*>(lent->get());
                    }
            return t_Arena;
        }
        template<typename T>
        T* Lend(T* p) {
            Lender().values.push_back({ p, [](void* v) { delete static_cast<T*>(v); } });
            return p;
        }
    }
    bool InContent() {
        auto* c = rt::Composition::Current();
        return c && c->Lent();
    }

    CallbackScope::CallbackScope() { ++t_Arena.depth; }
    CallbackScope::~CallbackScope() {
        // Inside a pool, what was there before it is still in use.
        if (--t_Arena.depth == 0) t_Arena.Truncate(t_Arena.pools.empty() ? 0 : t_Arena.pools.back());
    }

    namespace {
        template<typename T>
        T* Lent(T* h) {
            if (h) Lender().values.push_back({ h, [](void* p) { Release(static_cast<T*>(p)); } });
            return h;
        }
    }

    kiln_shape* TransientShape(fd::ShapePtr shape) { return shape ? Lent(new kiln_shape{ { 1 }, std::move(shape) }) : nullptr; }
    kiln_text_style* TransientTextStyle(text::TextStyle style) { return Lent(new kiln_text_style{ { 1 }, std::move(style) }); }
    kiln_anim_spec* TransientSpec(anim::SpecPtr spec) { return spec ? Lent(new kiln_anim_spec{ { 1 }, std::move(spec) }) : nullptr; }

    fd::Arrangement ToArrangement(const kiln_arrangement& a, bool vertical) {
        if (a.rule) return fd::Arrangement::Custom(a.rule->policy);
        const bool abs = a.absolute && !vertical;
        switch (a.kind) {
        case KILN_ARRANGE_END: return vertical ? fd::Arrangement::Bottom() : abs ? fd::Arrangement::AbsoluteRight() : fd::Arrangement::End();
        case KILN_ARRANGE_CENTER: return abs ? fd::Arrangement::AbsoluteCenter() : fd::Arrangement::Center();
        case KILN_ARRANGE_SPACE_EVENLY: return abs ? fd::Arrangement::AbsoluteSpaceEvenly() : fd::Arrangement::SpaceEvenly();
        case KILN_ARRANGE_SPACE_BETWEEN: return abs ? fd::Arrangement::AbsoluteSpaceBetween() : fd::Arrangement::SpaceBetween();
        case KILN_ARRANGE_SPACE_AROUND: return abs ? fd::Arrangement::AbsoluteSpaceAround() : fd::Arrangement::SpaceAround();
        case KILN_ARRANGE_SPACED_BY: {
            const ui::Dp space(a.spacing);
            const float bias = std::isnan(a.align_bias) ? -1.0f : a.align_bias;
            if (vertical) return fd::Arrangement::SpacedBy(space, ui::AlignmentV{ bias });
            if (!abs) return fd::Arrangement::SpacedBy(space, ui::AlignmentH{ bias });
            return std::isnan(a.align_bias) ? fd::Arrangement::AbsoluteSpacedBy(space) : fd::Arrangement::AbsoluteSpacedBy(space, ui::AlignmentH{ bias });
        }
        case KILN_ARRANGE_START:
        case KILN_ARRANGE_AUTO:
        default: return vertical ? fd::Arrangement::Top() : abs ? fd::Arrangement::AbsoluteLeft() : fd::Arrangement::Start();
        }
    }
    fd::PaddingValues ToPadding(const kiln_padding& p) { return { ui::Dp(p.start), ui::Dp(p.top), ui::Dp(p.end), ui::Dp(p.bottom) }; }
    kiln_padding FromPadding(const fd::PaddingValues& p) { return { p.start.value, p.top.value, p.end.value, p.bottom.value }; }

    const char* TransientString(std::string s) {
        return Lend(new std::string(std::move(s)))->c_str();
    }
    void KeepTransient(std::shared_ptr<void> value) { Lend(new std::shared_ptr<void>(std::move(value))); }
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
    kiln_image_bitmap* TransientBitmap(gfx::ImageBitmap bitmap) { return bitmap.Width() > 0 ? Lent(new kiln_image_bitmap{ { 1 }, std::move(bitmap) }) : nullptr; }
    kiln_image_vector* TransientVector(gfx::vector::ImageVectorPtr vector) { return !vector ? nullptr : Lent(new kiln_image_vector{ { 1 }, std::move(vector) }); }
    kiln_annotated_string* TransientAnnotated(text::AnnotatedString text) { return Lent(new kiln_annotated_string{ { 1 }, std::move(text) }); }
    const kiln_text_layout_result* TransientTextLayout(const text::TextLayoutResult& r) { return Lent(new kiln_text_layout_result{ { 1 }, r }); }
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

    kiln_rounded_polygon* TransientPolygon(gfx::shapes::RoundedPolygon polygon) { return Lent(new kiln_rounded_polygon{ { 1 }, std::move(polygon) }); }
    kiln_window_insets* TransientInsets(fd::WindowInsets insets) { return Lent(new kiln_window_insets{ { 1 }, std::move(insets) }); }
    kiln_interaction_source* TransientSource(std::shared_ptr<fd::MutableInteractionSource> source) {
        if (!source) return nullptr;
        auto* h = NewTransient<kiln_interaction_source>();
        h->source = std::move(source);
        return h;
    }
    kiln_arrangement FromArrangement(const fd::Arrangement& a) {
        using K = fd::Arrangement::Kind;
        kiln_arrangement c{ KILN_ARRANGE_START, 0, NAN, false, nullptr };
        if (a.policy) {
            auto* rule = NewTransient<kiln_arrangement_rule>();
            rule->policy = a.policy;
            c.rule = rule;
        }
        switch (a.kind) {
        case K::AbsLeft: c.absolute = true; [[fallthrough]];
        case K::Start: break;
        case K::AbsRight: c.absolute = true; [[fallthrough]];
        case K::End: c.kind = KILN_ARRANGE_END; break;
        case K::AbsCenter: c.absolute = true; [[fallthrough]];
        case K::Center: c.kind = KILN_ARRANGE_CENTER; break;
        case K::AbsSpaceEvenly: c.absolute = true; [[fallthrough]];
        case K::SpaceEvenly: c.kind = KILN_ARRANGE_SPACE_EVENLY; break;
        case K::AbsSpaceBetween: c.absolute = true; [[fallthrough]];
        case K::SpaceBetween: c.kind = KILN_ARRANGE_SPACE_BETWEEN; break;
        case K::AbsSpaceAround: c.absolute = true; [[fallthrough]];
        case K::SpaceAround: c.kind = KILN_ARRANGE_SPACE_AROUND; break;
        case K::Spaced:
            c.kind = KILN_ARRANGE_SPACED_BY;
            c.spacing = a.space.value;
            c.align_bias = a.alignBias.value_or(NAN);
            c.absolute = !a.rtlMirror && !a.alignIsVertical;
        }
        return c;
    }
    kiln_border_stroke FromBorderStroke(const fd::BorderStroke& b) {
        // Solid strokes only; a gradient's first colour stands in.
        return { b.width.value, b.brush.colors.empty() ? KILN_COLOR_UNSPECIFIED : FromColor(b.brush.colors.front()) };
    }

    rt::Composition& CurrentComposition() {
        return rt::Composition::Here();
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
        return Lend(new kiln_modifier{ std::move(m) });
    }

    const char* ReturnString(std::string s) {
        if (t_Arena.depth || !t_Arena.pools.empty() || InContent()) return TransientString(std::move(s));
        t_ReturnedString = std::move(s);      // a thread of the app's: until the next one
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
        return [o](ui::DrawScope& d) { CallbackScope s; o->f.call(o->f.user, reinterpret_cast<kiln_draw*>(&d)); };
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
    kiln::Function<void(const std::string&)> Fn(kiln_fn_text f) {
        auto o = Own(f);
        if (!o) return {};
        return [o](const std::string& v) { CallbackScope s; o->f.call(o->f.user, v.c_str()); };
    }

    fd::ShapePtr ToShape(const kiln_shape* s) { return s ? s->shape : nullptr; }
    const text::TextStyle* ToTextStyle(const kiln_text_style* s) { return s ? &s->style : nullptr; }

}

namespace {

    rt::Composition& Current() {
        return rt::Composition::Here();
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
    template<> struct StateOf<kiln_state_text> { using type = rt::State<std::string>; };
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
KILN_API kiln_state_text* kiln_remember_state_text(kiln_key key, const char* initial) {
    TRY { return StateHandle<kiln_state_text>(Current().RememberState<std::string>(ToString(initial), ToKey(key))); } CATCH(nullptr)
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
KILN_API kiln_state_text* kiln_remember_saveable_text(kiln_key key, const char* initial) {
    TRY {
        Current();
        return StateHandle<kiln_state_text>(rt::RememberSaveableState<std::string>(ToString(initial), rt::AutoSaver<std::string>(), ToKey(key)));
    } CATCH(nullptr)
}

KILN_API kiln_state_i64* kiln_state_i64_new(int64_t initial) { TRY { return StateHandle<kiln_state_i64>(*new rt::State<std::int64_t>(initial)); } CATCH(nullptr) }
KILN_API void kiln_state_i64_free(kiln_state_i64* s) { delete Cell(s); }
KILN_API kiln_state_f64* kiln_state_f64_new(double initial) { TRY { return StateHandle<kiln_state_f64>(*new rt::State<double>(initial)); } CATCH(nullptr) }
KILN_API void kiln_state_f64_free(kiln_state_f64* s) { delete Cell(s); }
KILN_API kiln_state_text* kiln_state_text_new(const char* initial) { TRY { return StateHandle<kiln_state_text>(*new rt::State<std::string>(ToString(initial))); } CATCH(nullptr) }
KILN_API void kiln_state_text_free(kiln_state_text* s) { delete Cell(s); }

KILN_API int64_t kiln_state_i64_value(const kiln_state_i64* s) { return s ? Cell(s)->Get() : 0; }
KILN_API void kiln_state_i64_set(kiln_state_i64* s, int64_t v) { TRY { if (s) Cell(s)->Set(v); } CATCH_VOID }
KILN_API double kiln_state_f64_value(const kiln_state_f64* s) { return s ? Cell(s)->Get() : 0; }
KILN_API void kiln_state_f64_set(kiln_state_f64* s, double v) { TRY { if (s) Cell(s)->Set(v); } CATCH_VOID }
KILN_API const char* kiln_state_text_value(const kiln_state_text* s) {
    TRY { return s ? ReturnString(Cell(s)->Get()) : ReturnString({}); } CATCH("")
}
KILN_API void kiln_state_text_set(kiln_state_text* s, const char* v) { TRY { if (s) Cell(s)->Set(ToString(v)); } CATCH_VOID }

KILN_API void* kiln_remember(kiln_key key, const uint64_t* keys, size_t keyCount, kiln_remember_init init) {
    TRY {
        struct Value {
            void* value = nullptr;
            void (*drop)(void*) = nullptr;
            ~Value() { if (drop && value) drop(value); }
        };
        const auto make = [&] {
            auto out = std::make_shared<Value>();
            CallbackScope s;
            out->value = init.call ? init.call(init.user) : nullptr;
            out->drop = init.drop_value;
            return out;
        };
        if (!rt::Composition::Current()) {
            // kiln++ and Rust give a reference to it. Whoever has that may keep it, so this one stays for good.
            LogError(__func__, "called outside content: the value is a new one each time");
            static auto* forGood = new std::vector<std::shared_ptr<Value>>;
            static std::mutex mutex;
            auto v = make();
            std::lock_guard lock(mutex);
            forGood->push_back(v);
            return v->value;
        }
        auto& v = Current().Remember<std::shared_ptr<Value>>(make, ToKeys(keys, keyCount), ToKey(key));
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
KILN_API void kiln_with_local(kiln_key key, kiln_local* local, kiln_local_value v, kiln_fn content) {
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

KILN_API kiln_shape* kiln_shape_rectangle(void) { return TransientShape(fd::RectangleShape()); }
KILN_API kiln_shape* kiln_shape_circle(void) { return TransientShape(fd::CircleShape()); }
KILN_API kiln_shape* kiln_shape_rounded(float r) { return TransientShape(fd::RoundedCorner(ui::Dp(r))); }
KILN_API kiln_shape* kiln_shape_rounded_percent(float p) { return TransientShape(fd::RoundedCornerPercent(p)); }
KILN_API kiln_shape* kiln_shape_rounded_corners(float ts, float te, float be, float bs) {
    using fd::CornerSize;
    return TransientShape(fd::RoundedCorner(CornerSize::Of(ui::Dp(ts)), CornerSize::Of(ui::Dp(te)), CornerSize::Of(ui::Dp(be)), CornerSize::Of(ui::Dp(bs))));
}
KILN_API kiln_shape* kiln_shape_cut(float s) { return TransientShape(fd::CutCorner(ui::Dp(s))); }
KILN_API kiln_shape* kiln_shape_cut_corners(float ts, float te, float be, float bs) {
    using fd::CornerSize;
    return TransientShape(fd::CutCorner(CornerSize::Of(ui::Dp(ts)), CornerSize::Of(ui::Dp(te)), CornerSize::Of(ui::Dp(be)), CornerSize::Of(ui::Dp(bs))));
}
KILN_API kiln_shape* kiln_shape_rounded_absolute(float tl, float tr, float br, float bl) {
    using fd::CornerSize;
    return TransientShape(fd::AbsoluteRoundedCorner(CornerSize::Of(ui::Dp(tl)), CornerSize::Of(ui::Dp(tr)), CornerSize::Of(ui::Dp(br)), CornerSize::Of(ui::Dp(bl))));
}
KILN_API kiln_shape* kiln_shape_cut_absolute(float tl, float tr, float br, float bl) {
    using fd::CornerSize;
    return TransientShape(fd::AbsoluteCutCorner(CornerSize::Of(ui::Dp(tl)), CornerSize::Of(ui::Dp(tr)), CornerSize::Of(ui::Dp(br)), CornerSize::Of(ui::Dp(bl))));
}
KILN_API kiln_shape* kiln_shape_keep(const kiln_shape* s) { return Retain(const_cast<kiln_shape*>(s)); }
KILN_API void kiln_shape_free(kiln_shape* s) { Release(s); }

KILN_API void kiln_text_style_options_init_sized(kiln_text_style_options* out, size_t size) {
    kiln_text_style_options o{};
    o.font_size_sp = NAN;
    o.letter_spacing_sp = NAN;
    o.line_height_sp = NAN;
    FillOptions(out, size, o);
}
KILN_API kiln_text_style* kiln_text_style_of(const kiln_text_style_options* in) {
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
        return TransientTextStyle(o.base ? o.base->style.Merge(s) : std::move(s));
    } CATCH(nullptr)
}
KILN_API kiln_text_style* kiln_text_style_merge(const kiln_text_style* base, const kiln_text_style* other) {
    TRY {
        text::TextStyle s = base ? base->style : text::TextStyle{};
        if (other) s = s.Merge(other->style);
        return TransientTextStyle(std::move(s));
    } CATCH(nullptr)
}
KILN_API kiln_text_style* kiln_text_style_keep(const kiln_text_style* s) { return Retain(const_cast<kiln_text_style*>(s)); }
KILN_API void kiln_text_style_free(kiln_text_style* s) { Release(s); }

KILN_API kiln_anim_spec* kiln_anim_spring(float damping, float stiffness) {
    TRY {
        return TransientSpec(anim::Spring(std::isnan(damping) ? anim::spring::DampingRatioNoBouncy : damping,
                                          std::isnan(stiffness) ? anim::spring::StiffnessMedium : stiffness));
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
        return TransientSpec(anim::Tween(duration, delay, e));
    } CATCH(nullptr)
}
KILN_API kiln_anim_spec* kiln_anim_spec_keep(const kiln_anim_spec* s) { return Retain(const_cast<kiln_anim_spec*>(s)); }
KILN_API void kiln_anim_spec_free(kiln_anim_spec* s) { Release(s); }

KILN_API kiln_image_bitmap* kiln_image_bitmap_decode(const uint8_t* bytes, size_t length) {
    TRY {
        if (!bytes) return nullptr;
        return TransientBitmap(gfx::ImageBitmap::Decode({ bytes, length }));
    } CATCH(nullptr)
}
KILN_API kiln_image_bitmap* kiln_image_bitmap_from_asset(const char* path) {
    TRY {
        if (!path) return nullptr;
        const auto bytes = ReadAsset(path);
        return bytes ? TransientBitmap(gfx::ImageBitmap::Decode(*bytes)) : nullptr;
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
        return TransientBitmap(gfx::ImageBitmap::FromPixels(w, h, rgba));
    } CATCH(nullptr)
}
KILN_API int32_t kiln_image_bitmap_width(const kiln_image_bitmap* b) { return b ? b->bitmap.Width() : 0; }
KILN_API int32_t kiln_image_bitmap_height(const kiln_image_bitmap* b) { return b ? b->bitmap.Height() : 0; }
KILN_API kiln_image_bitmap* kiln_image_bitmap_keep(const kiln_image_bitmap* b) { return Retain(const_cast<kiln_image_bitmap*>(b)); }
KILN_API void kiln_image_bitmap_free(kiln_image_bitmap* b) { Release(b); }

KILN_API kiln_shape* kiln_shape_polygon(const kiln_rounded_polygon* p, int32_t startAngle) {
    TRY { return p ? TransientShape(fd::ToShape(p->polygon, startAngle)) : nullptr; } CATCH(nullptr)
}
KILN_API kiln_rounded_polygon* kiln_rounded_polygon_keep(const kiln_rounded_polygon* p) { return Retain(const_cast<kiln_rounded_polygon*>(p)); }
KILN_API void kiln_rounded_polygon_free(kiln_rounded_polygon* p) { Release(p); }

namespace {
    const fd::WindowInsets& InsetsOf(const kiln_window_insets* h) {
        static const fd::WindowInsets none;
        return h ? h->insets : none;
    }
}
KILN_API kiln_window_insets* kiln_window_insets_of(kiln_window_insets_type type) {
    TRY {
        using W = fd::WindowInsets;
        switch (type) {
        case KILN_INSETS_SYSTEM_BARS: return TransientInsets(W::SystemBars());
        case KILN_INSETS_STATUS_BARS: return TransientInsets(W::StatusBars());
        case KILN_INSETS_NAVIGATION_BARS: return TransientInsets(W::NavigationBars());
        case KILN_INSETS_CAPTION_BAR: return TransientInsets(W::CaptionBar());
        case KILN_INSETS_IME: return TransientInsets(W::Ime());
        case KILN_INSETS_DISPLAY_CUTOUT: return TransientInsets(W::DisplayCutout());
        case KILN_INSETS_SAFE_DRAWING: return TransientInsets(W::SafeDrawing());
        case KILN_INSETS_SAFE_GESTURES: return TransientInsets(W::SafeGestures());
        case KILN_INSETS_SAFE_CONTENT: return TransientInsets(W::SafeContent());
        case KILN_INSETS_SYSTEM_GESTURES: return TransientInsets(W::SystemGestures());
        case KILN_INSETS_MANDATORY_SYSTEM_GESTURES: return TransientInsets(W::MandatorySystemGestures());
        case KILN_INSETS_TAPPABLE_ELEMENT: return TransientInsets(W::TappableElement());
        case KILN_INSETS_WATERFALL: return TransientInsets(W::Waterfall());
        default: return TransientInsets(W());
        }
    } CATCH(nullptr)
}
KILN_API kiln_window_insets* kiln_window_insets_fixed(float l, float t, float r, float b) {
    TRY { return TransientInsets(fd::WindowInsets::Fixed(ui::Dp(l), ui::Dp(t), ui::Dp(r), ui::Dp(b))); } CATCH(nullptr)
}
KILN_API kiln_window_insets* kiln_window_insets_union(const kiln_window_insets* a, const kiln_window_insets* b) {
    TRY { return TransientInsets(InsetsOf(a).Union(InsetsOf(b))); } CATCH(nullptr)
}
KILN_API kiln_window_insets* kiln_window_insets_add(const kiln_window_insets* a, const kiln_window_insets* b) {
    TRY { return TransientInsets(InsetsOf(a).Add(InsetsOf(b))); } CATCH(nullptr)
}
KILN_API kiln_window_insets* kiln_window_insets_exclude(const kiln_window_insets* a, const kiln_window_insets* b) {
    TRY { return TransientInsets(InsetsOf(a).Exclude(InsetsOf(b))); } CATCH(nullptr)
}
KILN_API kiln_window_insets* kiln_window_insets_only(const kiln_window_insets* i, uint32_t sides) {
    TRY { return TransientInsets(InsetsOf(i).Only(fd::WindowInsetsSides{ std::uint8_t(sides) })); } CATCH(nullptr)
}
KILN_API kiln_window_insets* kiln_window_insets_keep(const kiln_window_insets* i) { return Retain(const_cast<kiln_window_insets*>(i)); }
KILN_API void kiln_window_insets_free(kiln_window_insets* i) { Release(i); }

KILN_API const char* kiln_files_dir(void) { TRY { return ReturnString(ui::FilesDir()); } CATCH("") }
KILN_API const char* kiln_cache_dir(void) { TRY { return ReturnString(ui::CacheDir()); } CATCH("") }
KILN_API const char* kiln_no_backup_files_dir(void) { TRY { return ReturnString(ui::NoBackupFilesDir()); } CATCH("") }
KILN_API const char* kiln_database_path(const char* name) { TRY { return ReturnString(ui::DatabasePath(name ? name : "")); } CATCH("") }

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
KILN_API const char* kiln_intent_mime_type(const kiln_intent* i) { return i ? OptStr(i->i.type) : nullptr; }
KILN_API int32_t kiln_intent_flags(const kiln_intent* i) { return i ? i->i.flags : 0; }
KILN_API const char* kiln_intent_extra_text(const kiln_intent* i, const char* name) {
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
KILN_API size_t kiln_intent_extra_texts(const kiln_intent* i, const char* name, const char** items, size_t capacity) {
    const ui::BundleValue* v = i && name ? i->i.extras.Get(name) : nullptr;
    const auto* all = v ? std::get_if<std::vector<std::string>>(v) : nullptr;
    if (const auto* uris = v ? std::get_if<ui::BundleUriList>(v) : nullptr) all = &uris->uris;
    for (size_t n = 0; all && items && n < all->size() && n < capacity; ++n) items[n] = (*all)[n].c_str();
    return all ? all->size() : 0;
}
KILN_API size_t kiln_intent_clip_uri_count(const kiln_intent* i) { return i ? i->i.clipUris.size() : 0; }
KILN_API const char* kiln_intent_clip_uri_at(const kiln_intent* i, size_t index) {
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
                case KILN_FORMAT_F64: out.emplace_back(args[i].d); break;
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
KILN_API const char* kiln_text_format(const char* pattern, const kiln_format_arg* args, size_t count, const char* language) {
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
KILN_API const char* kiln_string_array_resource_at(const char* name, size_t index) {
    TRY {
        if (!name) return nullptr;
        const auto items = ui::StringArrayResource(ui::StringArrayRes{ name });
        return index < items.size() ? ReturnString(items[index]) : nullptr;
    } CATCH(nullptr)
}
KILN_API size_t kiln_string_array_resource_count(const char* name) {
    TRY { return name ? ui::StringArrayResource(ui::StringArrayRes{ name }).size() : 0; } CATCH(0)
}
KILN_API int32_t kiln_int_array_resource_at(const char* name, size_t index) {
    TRY {
        if (!name) return 0;
        const auto items = ui::IntegerArrayResource(ui::IntArrayRes{ name });
        return index < items.size() ? items[index] : 0;
    } CATCH(0)
}
KILN_API size_t kiln_int_array_resource_count(const char* name) {
    TRY { return name ? ui::IntegerArrayResource(ui::IntArrayRes{ name }).size() : 0; } CATCH(0)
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
KILN_API bool kiln_int_resource(const char* name, int32_t* out) {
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
        return TransientVector(fd::BuildVectorResource(ui::ReadDrawableResource(ui::DrawableRes{ name }).vector, density));
    } CATCH(nullptr)
}
KILN_API kiln_image_bitmap* kiln_image_resource(const char* name) {
    TRY {
        if (!name) return nullptr;
        const ui::DrawableResource d = ui::ReadDrawableResource(ui::DrawableRes{ name });
        if (d.IsVector()) return nullptr;
        gfx::ImageBitmap b = gfx::ImageBitmap::Decode(d.bitmap);
        return b ? TransientBitmap(std::move(b)) : nullptr;
    } CATCH(nullptr)
}
KILN_API kiln_image_vector* kiln_image_vector_from_paths(float w, float h, float vw, float vh, const char* const* paths, size_t count,
                                                         bool autoMirror) {
    TRY {
        gfx::vector::ImageVector::Builder b("", ui::Dp(w), ui::Dp(h), vw, vh, ui::Color::Unspecified(), gfx::BlendMode::SrcIn, autoMirror);
        for (size_t i = 0; paths && i < count; ++i)
            if (paths[i]) b.Path(gfx::vector::ParsePathString(paths[i]), gfx::Brush::SolidColor(ui::Color::Black()));
        return TransientVector(b.Build());
    } CATCH(nullptr)
}
KILN_API kiln_image_vector* kiln_image_vector_from_svg(const char* svg, bool autoMirror) {
    TRY {
        if (!svg) return nullptr;
        return TransientVector(gfx::vector::ParseSvg(svg, autoMirror));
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
KILN_API kiln_image_vector* kiln_image_vector_keep(const kiln_image_vector* v) { return Retain(const_cast<kiln_image_vector*>(v)); }
KILN_API void kiln_image_vector_free(kiln_image_vector* v) { Release(v); }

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
KILN_API bool kiln_focus_requester_request(kiln_focus_requester* r) {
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
KILN_API void kiln_focus_clear(bool force) {
    TRY { if (auto fm = ui::CurrentFocusManager()) fm->ClearFocus(force); } CATCH_VOID
}
KILN_API kiln_modifier* kiln_mod_nested_scroll_connection(kiln_modifier* m, const kiln_nested_scroll_connection* c) {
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
    ui::DrawScope* ToDraw(kiln_draw* s) { return reinterpret_cast<ui::DrawScope*>(s); }
    const ui::DrawScope* ToDraw(const kiln_draw* s) { return reinterpret_cast<const ui::DrawScope*>(s); }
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

KILN_API kiln_path* kiln_path_new_copy(const kiln_path* p) { return p ? new kiln_path{ p->path } : nullptr; }
KILN_API void kiln_path_assign(kiln_path* p, const kiln_path* other) { if (p && other && p != other) p->path = other->path; }
KILN_API kiln_shape* kiln_shape_path(kiln_fn_shape_path build) {
    auto o = Own(build);
    if (!o) return nullptr;
    return TransientShape(std::make_shared<gfx::GenericShape>([o](gfx::Path& out, ui::Size size, ui::LayoutDirection dir) {
        CallbackScope s;
        kiln_path path{};
        o->f.call(o->f.user, &path, { size.width, size.height }, dir == ui::LayoutDirection::Rtl);
        out = std::move(path.path);
    }));
}
KILN_API kiln_path* kiln_path_new_from_svg(const char* data) {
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

KILN_API kiln_size kiln_draw_size(const kiln_draw* s) {
    if (!s) return {};
    const ui::Size z = ToDraw(s)->GetSize();
    return { z.width, z.height };
}
KILN_API float kiln_draw_density(const kiln_draw* s) { return s ? ToDraw(s)->density : 1; }
KILN_API bool kiln_draw_is_rtl(const kiln_draw* s) { return s && ToDraw(s)->Direction() == ui::LayoutDirection::Rtl; }
KILN_API void kiln_draw_rect(kiln_draw* s, kiln_color c, kiln_offset tl, kiln_size size, const kiln_draw_style* st) {
    TRY { if (s) ToDraw(s)->DrawRect(Solid(c), ToOffset(tl), ToSize(size), 1, ToStyle(st)); } CATCH_VOID
}
KILN_API void kiln_draw_round_rect(kiln_draw* s, kiln_color c, kiln_offset tl, kiln_size size, float r, const kiln_draw_style* st) {
    TRY { if (s) ToDraw(s)->DrawRoundRect(Solid(c), ToOffset(tl), ToSize(size), ui::Offset{ r, r }, 1, ToStyle(st)); } CATCH_VOID
}
KILN_API void kiln_draw_circle(kiln_draw* s, kiln_color c, kiln_offset center, float radius, const kiln_draw_style* st) {
    TRY { if (s) ToDraw(s)->DrawCircle(Solid(c), radius, ToOffset(center), 1, ToStyle(st)); } CATCH_VOID
}
KILN_API void kiln_draw_oval(kiln_draw* s, kiln_color c, kiln_offset tl, kiln_size size, const kiln_draw_style* st) {
    TRY { if (s) ToDraw(s)->DrawOval(Solid(c), ToOffset(tl), ToSize(size), 1, ToStyle(st)); } CATCH_VOID
}
KILN_API void kiln_draw_arc(kiln_draw* s, kiln_color c, float start, float sweep, bool useCenter, kiln_offset tl, kiln_size size,
                            const kiln_draw_style* st) {
    TRY { if (s) ToDraw(s)->DrawArc(Solid(c), start, sweep, useCenter, ToOffset(tl), ToSize(size), 1, ToStyle(st)); } CATCH_VOID
}
KILN_API void kiln_draw_line(kiln_draw* s, kiln_color c, kiln_offset a, kiln_offset b, float width, kiln_stroke_cap cap) {
    TRY { if (s) ToDraw(s)->DrawLine(ToColor(c), ToOffset(a), ToOffset(b), width, gfx::StrokeCap(cap)); } CATCH_VOID
}
KILN_API void kiln_draw_path(kiln_draw* s, const kiln_path* p, kiln_color c, const kiln_draw_style* st) {
    TRY { if (s && p) ToDraw(s)->DrawPath(p->path, Solid(c), 1, ToStyle(st)); } CATCH_VOID
}
KILN_API void kiln_draw_image(kiln_draw* s, const kiln_image_bitmap* image, kiln_offset tl, float alpha) {
    TRY { if (s && image) ToDraw(s)->DrawImage(image->bitmap, ToOffset(tl), alpha); } CATCH_VOID
}
KILN_API void kiln_draw_save(kiln_draw* s) { TRY { if (s) ToDraw(s)->Save(); } CATCH_VOID }
KILN_API void kiln_draw_restore(kiln_draw* s) { TRY { if (s) ToDraw(s)->Restore(); } CATCH_VOID }
KILN_API void kiln_draw_translate(kiln_draw* s, float dx, float dy) { TRY { if (s) ToDraw(s)->Translate({ dx, dy }); } CATCH_VOID }
KILN_API void kiln_draw_rotate(kiln_draw* s, float degrees, kiln_offset pivot) { TRY { if (s) ToDraw(s)->Rotate(degrees, ToOffset(pivot)); } CATCH_VOID }
KILN_API void kiln_draw_scale(kiln_draw* s, float sx, float sy, kiln_offset pivot) { TRY { if (s) ToDraw(s)->Scale(sx, sy, ToOffset(pivot)); } CATCH_VOID }
KILN_API void kiln_draw_clip_rect(kiln_draw* s, kiln_rect r, float radius) { TRY { if (s) ToDraw(s)->ClipRect(ToRect(r), radius); } CATCH_VOID }
KILN_API void kiln_draw_clip_path(kiln_draw* s, const kiln_path* p) { TRY { if (s && p) ToDraw(s)->ClipPath(p->path); } CATCH_VOID }
KILN_API void kiln_draw_multiply_alpha(kiln_draw* s, float a) { TRY { if (s) ToDraw(s)->MultiplyAlpha(a); } CATCH_VOID }
KILN_API void kiln_draw_content(kiln_draw* s) {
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

KILN_API void kiln_box_options_init_sized(kiln_box_options* out, size_t size) {
    kiln_box_options o{};
    o.content_alignment = KILN_ALIGN_TOP_START;
    FillOptions(out, size, o);
}
KILN_API void kiln_box(kiln_key key, const kiln_modifier* m, const kiln_box_options* in, kiln_fn content) {
    TRY {
        const auto o = ReadOptions(in, kiln_box_options_init);
        fd::Box(ToModifier(m), ToAlignment(o.content_alignment), o.propagate_min_constraints, Fn(content), ToKey(key));
    } CATCH_VOID
}

KILN_API void kiln_row_options_init_sized(kiln_row_options* out, size_t size) {
    kiln_row_options o{};
    o.horizontal_arrangement = { KILN_ARRANGE_START, 0, NAN, false, nullptr };
    o.vertical_alignment = KILN_ALIGN_START;
    FillOptions(out, size, o);
}
KILN_API void kiln_row(kiln_key key, const kiln_modifier* m, const kiln_row_options* in, kiln_fn content) {
    TRY {
        const auto o = ReadOptions(in, kiln_row_options_init);
        auto fn = Fn(content);
        fd::Row(ToModifier(m), ToArrangement(o.horizontal_arrangement, false), ui::AlignmentV{ o.vertical_alignment },
                fn ? fn : [] {}, ToKey(key));
    } CATCH_VOID
}

KILN_API void kiln_column_options_init_sized(kiln_column_options* out, size_t size) {
    kiln_column_options o{};
    o.vertical_arrangement = { KILN_ARRANGE_START, 0, NAN, false, nullptr };
    o.horizontal_alignment = KILN_ALIGN_START;
    FillOptions(out, size, o);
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
        return { ViewBlock(o->update), ViewBlock(o->on_reset), ViewBlock(o->on_release), !o->ignores_touches };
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
    ui::MeasureScope* ToMS(kiln_measure* s) { return reinterpret_cast<ui::MeasureScope*>(s); }
    const ui::MeasureScope* ToMS(const kiln_measure* s) { return reinterpret_cast<const ui::MeasureScope*>(s); }
    ui::Measurable* ToMeas(kiln_measurable* m) { return reinterpret_cast<ui::Measurable*>(m); }
    ui::Placeable* ToPl(kiln_placeable* p) { return reinterpret_cast<ui::Placeable*>(p); }
    const ui::Placeable* ToPl(const kiln_placeable* p) { return reinterpret_cast<const ui::Placeable*>(p); }
    ui::PlacementScope* ToPS(kiln_placement* s) { return reinterpret_cast<ui::PlacementScope*>(s); }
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
KILN_API float kiln_measure_density(const kiln_measure* s) { return s ? ToMS(s)->density : 1; }
KILN_API bool kiln_measure_is_rtl(const kiln_measure* s) { return s && ToMS(s)->Direction() == ui::LayoutDirection::Rtl; }
KILN_API kiln_measure_result* kiln_measure_layout(kiln_measure* s, int32_t w, int32_t h, kiln_fn_place place) {
    TRY {
        if (!s) return nullptr;
        auto own = Own(place);
        auto* r = NewTransient<kiln_measure_result>();
        r->r = ToMS(s)->Layout(std::max(0, w), std::max(0, h), [own](ui::PlacementScope& ps) {
            if (!own) return;
            CallbackScope cs;
            own->f.call(own->f.user, reinterpret_cast<kiln_placement*>(&ps));
        });
        return r;
    } CATCH(nullptr)
}
KILN_API bool kiln_measure_is_looking_ahead(const kiln_measure* s) { return s && ToMS(s)->IsLookingAhead(); }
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
KILN_API float kiln_measurable_layout_float(const kiln_measurable* m, const char* name, float fallback) {
    TRY { return m ? fd::LayoutNumberOf(*reinterpret_cast<const ui::Measurable*>(m), ToString(name)).value_or(fallback) : fallback; } CATCH(fallback)
}
KILN_API int32_t kiln_placeable_width(const kiln_placeable* p) { return p ? ToPl(p)->Width() : 0; }
KILN_API int32_t kiln_placeable_height(const kiln_placeable* p) { return p ? ToPl(p)->Height() : 0; }
KILN_API int32_t kiln_placeable_line(kiln_placeable* p, const kiln_alignment_line* line) {
    if (!p || !line) return INT32_MIN;
    TRY { return ToPl(p)->Get(*reinterpret_cast<const ui::AlignmentLine*>(line)); } CATCH(INT32_MIN)
}
KILN_API void kiln_place(kiln_placement* s, kiln_placeable* p, int32_t x, int32_t y) { TRY { if (s && p) ToPS(s)->Place(*ToPl(p), x, y); } CATCH_VOID }
KILN_API void kiln_place_relative(kiln_placement* s, kiln_placeable* p, int32_t x, int32_t y) {
    TRY { if (s && p) ToPS(s)->PlaceRelative(*ToPl(p), x, y); } CATCH_VOID
}
KILN_API void kiln_place_at(kiln_placement* s, kiln_placeable* p, int32_t x, int32_t y, float z) {
    TRY { if (s && p) ToPS(s)->Place(*ToPl(p), x, y, z); } CATCH_VOID
}
KILN_API void kiln_placement_scrolled(kiln_placement* s, kiln_fn place) {
    TRY { if (auto fn = Fn(place); fn && s) ToPS(s)->WithMotionFrameOfReferencePlacement(fn); } CATCH_VOID
}
KILN_API const kiln_layout_coordinates* kiln_placement_coordinates(kiln_placement* s) {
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
KILN_API float kiln_placement_ruler(kiln_placement* s, const kiln_ruler* ruler, float fallback) {
    TRY { return s && ruler ? ToPS(s)->Current(AnyRuler(ruler), fallback) : fallback; } CATCH(fallback)
}
KILN_API kiln_modifier* kiln_mod_fit_inside(kiln_modifier* m, const kiln_ruler* l, const kiln_ruler* t, const kiln_ruler* r, const kiln_ruler* b) {
    MOD(fd::FitInside(base, Rulers(l, t, r, b)))
}
KILN_API kiln_modifier* kiln_mod_fit_outside(kiln_modifier* m, const kiln_ruler* l, const kiln_ruler* t, const kiln_ruler* r, const kiln_ruler* b) {
    MOD(fd::FitOutside(base, Rulers(l, t, r, b)))
}
KILN_API void kiln_layout(kiln_key key, const kiln_modifier* m, kiln_fn_measure measure, kiln_fn content) {
    TRY {
        auto fn = Fn(content);
        auto own = Own(measure);
        auto policy = std::make_shared<ui::LambdaMeasurePolicy>([own](ui::MeasureScope& s, std::span<ui::Measurable* const> children, const ui::Constraints& c) {
            if (!own) return s.Layout(c.minWidth, c.minHeight);
            CallbackScope cs;
            auto* r = own->f.call(own->f.user, reinterpret_cast<kiln_measure*>(&s),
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
        return TakeMeasureResult(own->f.call(own->f.user, reinterpret_cast<kiln_measure*>(&s), reinterpret_cast<kiln_measurable*>(&meas),
                                             FromConstraints(c)));
    }))
}
KILN_API kiln_modifier* kiln_mod_layout_id(kiln_modifier* m, const char* id) { MOD(fd::LayoutId(base, ToString(id))) }

// --- Text and images ----------------------------------------------------------------------------

KILN_API kiln_text_layout_result* kiln_text_layout_result_keep(const kiln_text_layout_result* l) { return Retain(const_cast<kiln_text_layout_result*>(l)); }
KILN_API void kiln_text_layout_result_free(kiln_text_layout_result* l) { Release(l); }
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
KILN_API int32_t kiln_text_layout_result_line_for_y(const kiln_text_layout_result* l, float y) {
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


struct kiln_text_builder {
    text::AnnotatedStringBuilder b;
    std::vector<int> open;   // what each pop goes back to
    int bullets = 0;
    std::vector<bool> isBullet;
    void Opened(int index, bool bullet = false) { open.push_back(index); isBullet.push_back(bullet); bullets += bullet; }
};
namespace {
    text::LinkInteractionListener LinkListener(kiln_fn_text onClick, bool url) {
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
KILN_API void kiln_text_builder_push_link_url(kiln_text_builder* b, const char* url, kiln_fn_text onClick) {
    TRY { if (b) b->Opened(b->b.PushLink(text::LinkAnnotation::Url(ToString(url), {}, LinkListener(onClick, true)))); } CATCH_VOID
}
KILN_API void kiln_text_builder_push_link_clickable(kiln_text_builder* b, const char* tag, kiln_fn_text onClick) {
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
        return TransientAnnotated(b ? b->b.ToAnnotatedString() : text::AnnotatedString{});
    } CATCH(nullptr)
}
KILN_API void kiln_text_builder_free(kiln_text_builder* b) { delete b; }
KILN_API kiln_annotated_string* kiln_annotated_string_keep(const kiln_annotated_string* s) { return Retain(const_cast<kiln_annotated_string*>(s)); }
KILN_API void kiln_annotated_string_free(kiln_annotated_string* s) { Release(s); }
KILN_API kiln_annotated_string* kiln_annotated_string_change_case(const kiln_annotated_string* from, kiln_case_change change, const char* language) {
    TRY {
        if (!from) return nullptr;
        const std::string l = language && *language ? language : text::Locale::Current().ToLanguageTag();
        switch (change) {
            case KILN_CASE_UPPER: return TransientAnnotated(text::ToUpperCase(from->text, l));
            case KILN_CASE_LOWER: return TransientAnnotated(text::ToLowerCase(from->text, l));
            case KILN_CASE_CAPITALIZE: return TransientAnnotated(text::Capitalize(from->text, l));
            default: return TransientAnnotated(text::Decapitalize(from->text, l));
        }
    } CATCH(nullptr)
}
KILN_API kiln_annotated_string* kiln_annotated_string_from_html(const char* html, const kiln_text_style* linkStyle, kiln_fn_text onLink) {
    TRY {
        text::TextLinkStyles styles;
        if (linkStyle) styles.style = linkStyle->style.span;
        auto listener = LinkListener(onLink, true);
        return TransientAnnotated(text::FromHtml(ToString(html), styles, std::move(listener)));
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

KILN_API void kiln_image_options_init_sized(kiln_image_options* out, size_t size) {
    kiln_image_options o{};
    o.alignment = KILN_ALIGN_CENTER;
    o.content_scale = KILN_CONTENT_SCALE_FIT;
    o.alpha = 1;
    FillOptions(out, size, o);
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

KILN_API void kiln_async_image_options_init_sized(kiln_async_image_options* out, size_t size) {
    kiln_async_image_options o{};
    o.alignment = KILN_ALIGN_CENTER;
    o.content_scale = KILN_CONTENT_SCALE_FIT;
    o.alpha = 1;
    FillOptions(out, size, o);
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
        options.crossfadeMillis = o.crossfade_ms;
        kiln::image::ImageRequest request;
        request.data = ToString(model);
        if (o.circle_crop) request.transformations.list.push_back(std::make_shared<kiln::image::CircleCropTransformation>());
        if (o.corner_radius > 0) request.transformations.list.push_back(std::make_shared<kiln::image::RoundedCornersTransformation>(o.corner_radius));
        const auto desc = ToOptString(description);
        const ui::Modifier mod = ToModifier(m);
        InGroup(key, [&] { fd::AsyncImage(request, desc, mod, options); });
    } CATCH_VOID
}

// --- Text fields, permissions ---------------------------------------------------------------

KILN_API bool kiln_permission_is_granted(const char* permission) {
    TRY { return kiln::ui::CheckSelfPermission(ToString(permission)); } CATCH(false)
}
KILN_API kiln_text_field_state* kiln_remember_text_field_state(kiln_key key, const char* initial) {
    TRY {
        kiln_text_field_state* out = nullptr;
        const std::string init = ToString(initial);
        InGroup(key, [&] {
            auto& c = rt::Composition::Here();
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
            out = &rt::Composition::Here().Remember<kiln_scroll_state>([&] { return kiln_scroll_state{ &state, scope }; });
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
            out = &rt::Composition::Here().Remember<kiln_lazy_list_state>([&] { return kiln_lazy_list_state{ &state, scope }; });
        });
        return out;
    } CATCH(nullptr)
}
KILN_API int32_t kiln_lazy_list_state_first_visible_index(const kiln_lazy_list_state* s) { return s ? s->state->FirstVisibleItemIndex() : 0; }
KILN_API int32_t kiln_lazy_list_state_first_visible_offset(const kiln_lazy_list_state* s) {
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

namespace {
    struct ArrangeBy final : fd::ArrangementPolicy {
        std::shared_ptr<Owned<kiln_fn_arrange>> place;
        ui::Dp space;
        ui::Dp Spacing() const override { return space; }
        void Arrange(const ui::Density&, int total, std::span<const int> sizes, ui::LayoutDirection dir, std::span<int> out) const override {
            CallbackScope scope;
            place->f.call(place->f.user, total, sizes.data(), int32_t(sizes.size()), dir == ui::LayoutDirection::Rtl, out.data());
        }
        bool Equals(const fd::ArrangementPolicy& o) const override { return this == &o; }
    };
}
KILN_API kiln_arrangement kiln_arrangement_by(float spacing, kiln_fn_arrange place) {
    kiln_arrangement a{ KILN_ARRANGE_START, 0, NAN, false, nullptr };
    TRY {
        auto own = Own(place);
        if (!own) return a;
        auto policy = std::make_shared<ArrangeBy>();
        policy->place = std::move(own);
        policy->space = ui::Dp(spacing);
        auto* rule = NewTransient<kiln_arrangement_rule>();
        rule->policy = std::move(policy);
        a.rule = rule;
        return a;
    } CATCH(a)
}
KILN_API void kiln_lazy_content_type(kiln_lazy* scope, kiln_fn_item_key type) {
    TRY {
        auto own = Own(type);
        if (scope) scope->types.type = std::move(own);
    } CATCH_VOID
}
KILN_API void kiln_lazy_item(kiln_lazy* scope, const kiln_key* key, kiln_fn content) {
    TRY {
        if (!scope) return;
        auto fn = Fn(content);
        scope->scope->Item(fn ? fn : [] {}, key ? ToKey(*key) : rt::Key::Positional(), scope->types.One());
    } CATCH_VOID
}
KILN_API void kiln_lazy_items(kiln_lazy* scope, int32_t count, kiln_fn_item_key itemKey, kiln_fn_int content) {
    TRY {
        if (!scope) return;
        auto fn = Fn(content);
        kiln::Function<rt::Key(int)> keyFn;
        if (auto k = Own(itemKey)) keyFn = [k](int i) { CallbackScope s; return ToKey(k->f.call(k->f.user, i)); };
        scope->scope->Items(count, fn ? fn : [](int) {}, std::move(keyFn), scope->types.Each());
    } CATCH_VOID
}
KILN_API void kiln_lazy_sticky_header(kiln_lazy* scope, const kiln_key* key, kiln_fn_int content) {
    TRY {
        if (!scope) return;
        auto fn = Fn(content);
        scope->scope->StickyHeader(fn ? fn : [](int) {}, key ? ToKey(*key) : rt::Key::Positional(), scope->types.One());
    } CATCH_VOID
}

KILN_API void kiln_lazy_list_options_init_sized(kiln_lazy_list_options* out, size_t size) {
    kiln_lazy_list_options o{};
    o.arrangement = { KILN_ARRANGE_START, 0, NAN, false, nullptr };
    o.alignment = KILN_ALIGN_START;
    o.user_scroll_enabled = true;
    o.overscroll_enabled = true;
    FillOptions(out, size, o);
}

namespace {
    fd::OverscrollParam ToOverscroll(const kiln_overscroll_effect* effect, bool enabled) {
        if (!enabled) return std::shared_ptr<fd::OverscrollEffect>();
        return effect ? fd::OverscrollParam(effect->Shared()) : std::nullopt;
    }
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
        lo.overscrollEffect = ToOverscroll(o.overscroll, o.overscroll_enabled);
        if (o.cache_window) lo.cacheWindow = o.cache_window->Shared();
        auto own = Own(content);
        auto items = [own](fd::LazyListScope& s) {
            if (!own) return;
            kiln_lazy scope{ &s, {} };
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
            out = &rt::Composition::Here().Remember<kiln_lazy_grid_state>([&] { return kiln_lazy_grid_state{ &state, scope }; });
        });
        return out;
    } CATCH(nullptr)
}
KILN_API int32_t kiln_lazy_grid_state_first_visible_index(const kiln_lazy_grid_state* s) { return s ? s->state->FirstVisibleItemIndex() : 0; }
KILN_API int32_t kiln_lazy_grid_state_first_visible_offset(const kiln_lazy_grid_state* s) {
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
KILN_API void kiln_lazy_grid_content_type(kiln_lazy_grid* scope, kiln_fn_item_key type) {
    TRY {
        auto own = Own(type);
        if (scope) scope->types.type = std::move(own);
    } CATCH_VOID
}
KILN_API void kiln_lazy_grid_item(kiln_lazy_grid* scope, const kiln_key* key, kiln_fn_grid_span span, kiln_fn content) {
    TRY {
        if (!scope) return;
        auto fn = Fn(content);
        kiln::Function<int(const fd::GridItemSpanScope&)> one;
        if (auto sp = ToGridSpan(span)) one = [sp](const fd::GridItemSpanScope& sc) { return sp(sc, 0); };
        scope->scope->Item(fn ? fn : [] {}, key ? ToKey(*key) : rt::Key::Positional(), std::move(one), scope->types.One());
    } CATCH_VOID
}
KILN_API void kiln_lazy_grid_items(kiln_lazy_grid* scope, int32_t count, kiln_fn_item_key itemKey,
                                   kiln_fn_grid_span span, kiln_fn_int content) {
    TRY {
        if (!scope) return;
        auto fn = Fn(content);
        kiln::Function<rt::Key(int)> keyFn;
        if (auto k = Own(itemKey)) keyFn = [k](int i) { CallbackScope s; return ToKey(k->f.call(k->f.user, i)); };
        scope->scope->Items(count, fn ? fn : [](int) {}, std::move(keyFn), ToGridSpan(span), scope->types.Each());
    } CATCH_VOID
}
KILN_API void kiln_lazy_grid_sticky_header(kiln_lazy_grid* scope, const kiln_key* key, kiln_fn_int content) {
    TRY {
        if (!scope) return;
        auto fn = Fn(content);
        scope->scope->StickyHeader(fn ? fn : [](int) {}, key ? ToKey(*key) : rt::Key::Positional(), scope->types.One());
    } CATCH_VOID
}
KILN_API void kiln_lazy_grid_options_init_sized(kiln_lazy_grid_options* out, size_t size) {
    kiln_lazy_grid_options o{};
    o.main_axis_arrangement = { KILN_ARRANGE_AUTO, 0, NAN, false, nullptr };
    o.cross_axis_arrangement = { KILN_ARRANGE_START, 0, NAN, false, nullptr };
    o.user_scroll_enabled = true;
    o.overscroll_enabled = true;
    FillOptions(out, size, o);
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
        go.overscrollEffect = ToOverscroll(o.overscroll, o.overscroll_enabled);
        if (o.cache_window) go.cacheWindow = o.cache_window->Shared();
        auto own = Own(content);
        auto items = [own](fd::LazyGridScope& s) {
            if (!own) return;
            kiln_lazy_grid scope{ &s, {} };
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

KILN_API kiln_staggered_grid_state* kiln_remember_staggered_grid_state(kiln_key key, int32_t index, int32_t offset) {
    TRY {
        kiln_staggered_grid_state* out = nullptr;
        InGroup(key, [&] {
            auto& state = fd::RememberLazyStaggeredGridState(index, offset);
            auto scope = rt::RememberCoroutineScope();
            out = &rt::Composition::Here().Remember<kiln_staggered_grid_state>([&] { return kiln_staggered_grid_state{ &state, scope }; });
        });
        return out;
    } CATCH(nullptr)
}
KILN_API int32_t kiln_staggered_grid_state_first_visible_index(const kiln_staggered_grid_state* s) {
    return s ? s->state->FirstVisibleItemIndex() : 0;
}
KILN_API int32_t kiln_staggered_grid_state_first_visible_offset(const kiln_staggered_grid_state* s) {
    return s ? s->state->FirstVisibleItemScrollOffset() : 0;
}
KILN_API bool kiln_staggered_grid_state_can_scroll_forward(const kiln_staggered_grid_state* s) { return s && s->state->CanScrollForward(); }
KILN_API bool kiln_staggered_grid_state_can_scroll_backward(const kiln_staggered_grid_state* s) { return s && s->state->CanScrollBackward(); }
KILN_API kiln_scrollable_state* kiln_staggered_grid_state_scrollable(kiln_staggered_grid_state* s) {
    return s ? reinterpret_cast<kiln_scrollable_state*>(static_cast<fd::ScrollableState*>(s->state)) : nullptr;
}
KILN_API void kiln_staggered_grid_state_scroll_to_item(kiln_staggered_grid_state* s, int32_t index, int32_t offset, kiln_fn done) {
    TRY {
        auto fn = Fn(done);
        if (s) s->state->ScrollToItem(index, offset);
        if (fn) fn();
    } CATCH_VOID
}
KILN_API void kiln_staggered_grid_state_animate_scroll_to_item(kiln_staggered_grid_state* s, int32_t index, int32_t offset,
                                                                    kiln_fn done) {
    TRY {
        if (!s) { Fn(done); return; }
        fd::LazyStaggeredGridState* st = s->state;
        LaunchIn(s->scope, [st, index, offset] { return st->AnimateScrollToItem(index, offset); }, done);
    } CATCH_VOID
}
KILN_API void kiln_staggered_grid_content_type(kiln_staggered_grid* scope, kiln_fn_item_key type) {
    TRY {
        auto own = Own(type);
        if (scope) scope->types.type = std::move(own);
    } CATCH_VOID
}
KILN_API void kiln_staggered_grid_item(kiln_staggered_grid* scope, const kiln_key* key, bool fullLine, kiln_fn content) {
    TRY {
        if (!scope) return;
        auto fn = Fn(content);
        scope->scope->Item(fn ? fn : [] {}, key ? ToKey(*key) : rt::Key::Positional(), fullLine, scope->types.One());
    } CATCH_VOID
}
KILN_API void kiln_staggered_grid_items(kiln_staggered_grid* scope, int32_t count, kiln_fn_item_key itemKey,
                                        kiln_fn_item_full_line fullLine, kiln_fn_int content) {
    TRY {
        if (!scope) return;
        auto fn = Fn(content);
        kiln::Function<rt::Key(int)> keyFn;
        if (auto k = Own(itemKey)) keyFn = [k](int i) { CallbackScope s; return ToKey(k->f.call(k->f.user, i)); };
        kiln::Function<bool(int)> fullFn;
        if (auto f = Own(fullLine)) fullFn = [f](int i) { CallbackScope s; return f->f.call(f->f.user, i); };
        scope->scope->Items(count, fn ? fn : [](int) {}, std::move(keyFn), std::move(fullFn), scope->types.Each());
    } CATCH_VOID
}
KILN_API void kiln_staggered_grid_options_init_sized(kiln_staggered_grid_options* out, size_t size) {
    kiln_staggered_grid_options o{};
    o.cross_axis_arrangement = { KILN_ARRANGE_START, 0, NAN, false, nullptr };
    o.user_scroll_enabled = true;
    o.overscroll_enabled = true;
    FillOptions(out, size, o);
}
namespace {
    void LazyStaggeredGrid(bool vertical, kiln_key key, const kiln_modifier* m, kiln_grid_cells cells, kiln_staggered_grid_state* state,
                           const kiln_staggered_grid_options* in, kiln_fn_staggered_grid content) {
        const auto o = ReadOptions(in, kiln_staggered_grid_options_init);
        fd::LazyStaggeredGridOptions so;
        so.contentPadding = ToPadding(o.content_padding);
        so.mainAxisItemSpacing = ui::Dp(o.main_axis_item_spacing);
        so.crossAxisArrangement = ToArrangement(o.cross_axis_arrangement, !vertical);
        so.reverseLayout = o.reverse_layout;
        so.userScrollEnabled = o.user_scroll_enabled;
        if (o.fling_behavior) so.flingBehavior = o.fling_behavior->fling;
        so.overscrollEffect = ToOverscroll(o.overscroll, o.overscroll_enabled);
        if (o.cache_window) so.cacheWindow = o.cache_window->Shared();
        auto own = Own(content);
        auto items = [own](fd::LazyStaggeredGridScope& s) {
            if (!own) return;
            kiln_staggered_grid scope{ &s, {} };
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
KILN_API void kiln_vertical_staggered_grid(kiln_key key, const kiln_modifier* m, kiln_grid_cells columns,
                                                kiln_staggered_grid_state* state, const kiln_staggered_grid_options* o,
                                                kiln_fn_staggered_grid content) {
    TRY { LazyStaggeredGrid(true, key, m, columns, state, o, content); } CATCH_VOID
}
KILN_API void kiln_horizontal_staggered_grid(kiln_key key, const kiln_modifier* m, kiln_grid_cells rows,
                                                  kiln_staggered_grid_state* state, const kiln_staggered_grid_options* o,
                                                  kiln_fn_staggered_grid content) {
    TRY { LazyStaggeredGrid(false, key, m, rows, state, o, content); } CATCH_VOID
}

KILN_API kiln_pager_state* kiln_remember_pager_state(kiln_key key, int32_t initialPage, kiln_fn_count pageCount) {
    return kiln_remember_pager_state_at(key, initialPage, 0, pageCount);
}
KILN_API kiln_pager_state* kiln_remember_pager_state_at(kiln_key key, int32_t initialPage, float offsetFraction, kiln_fn_count pageCount) {
    TRY {
        auto own = Own(pageCount);
        kiln::Function<int()> count = [own] {
            if (!own) return 0;
            CallbackScope s;
            return int(own->f.call(own->f.user));
        };
        kiln_pager_state* out = nullptr;
        InGroup(key, [&] {
            auto& state = fd::RememberPagerState(initialPage, offsetFraction, count);
            auto scope = rt::RememberCoroutineScope();
            out = &rt::Composition::Here().Remember<kiln_pager_state>([&] { return kiln_pager_state{ &state, scope }; });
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
KILN_API void kiln_pager_options_init_sized(kiln_pager_options* out, size_t size) {
    kiln_pager_options o{};
    o.user_scroll_enabled = true;
    o.overscroll_enabled = true;
    o.snap_pages = 1;
    o.snap_threshold = 0.5f;
    FillOptions(out, size, o);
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
        po.overscrollEffect = ToOverscroll(o.overscroll, o.overscroll_enabled);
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


namespace {
    fd::MutableTransitionState<bool>* ToTransition(const kiln_transition_state* s) {
        return reinterpret_cast<fd::MutableTransitionState<bool>*>(const_cast<kiln_transition_state*>(s));
    }
}
KILN_API kiln_transition_state* kiln_remember_transition_state(kiln_key key, bool initial) {
    TRY {
        kiln_transition_state* out = nullptr;
        InGroup(key, [&] {
            auto& st = rt::Composition::Here().Remember<std::shared_ptr<fd::MutableTransitionState<bool>>>(
                [&] { return std::make_shared<fd::MutableTransitionState<bool>>(initial); });
            out = reinterpret_cast<kiln_transition_state*>(st.get());
        });
        return out;
    } CATCH(nullptr)
}
KILN_API bool kiln_transition_state_value(const kiln_transition_state* s) { return s && ToTransition(s)->CurrentState(); }
KILN_API bool kiln_transition_state_target(const kiln_transition_state* s) { return s && ToTransition(s)->TargetState(); }
KILN_API void kiln_transition_state_set_target(kiln_transition_state* s, bool target) {
    TRY { if (s) ToTransition(s)->SetTargetState(target); } CATCH_VOID
}
KILN_API bool kiln_transition_state_is_idle(const kiln_transition_state* s) { return !s || ToTransition(s)->IsIdle(); }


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

KILN_API void kiln_volition_adapter_init_sized(kiln_volition_adapter* out, size_t size) {
    kiln_volition_adapter o{};
    FillOptions(out, size, o);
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

KILN_API void kiln_volition_field_text(kiln_volition_fields* f, const char* key, const char* value) {
    PutField(f, key, value ? kiln::ui::volition::Value(std::string(value)) : kiln::ui::volition::Value(nullptr));
}
KILN_API void kiln_volition_field_f64(kiln_volition_fields* f, const char* key, double value) { PutField(f, key, value); }
KILN_API void kiln_volition_field_bool(kiln_volition_fields* f, const char* key, bool value) { PutField(f, key, value); }
KILN_API void kiln_volition_field_texts(kiln_volition_fields* f, const char* key, const char* const* values, size_t count) {
    std::vector<kiln::ui::volition::Value> list;
    for (size_t i = 0; i < count; ++i) list.push_back(std::string(values && values[i] ? values[i] : ""));
    PutField(f, key, std::move(list));
}
KILN_API void kiln_volition_line(kiln_volition_lines* l, const char* line) {
    if (l && l->lines && line) l->lines->push_back(line);
}

KILN_API void kiln_window_set_orientation(int32_t o) { TRY { kiln::ui::SetRequestedOrientation(kiln::ui::ScreenOrientation(o)); } CATCH_VOID }
// --- Tracing --------------------------------------------------------------------------------

KILN_API void kiln_trace_begin(const char* name) { if (name) kiln::trace::Begin(name); }
KILN_API void kiln_trace_end(void) { kiln::trace::End(); }
KILN_API void kiln_trace_counter(const char* name, int64_t value) { if (name) kiln::trace::Counter(name, value); }
KILN_API bool kiln_trace_is_enabled(void) { return kiln::trace::Enabled(); }
KILN_API void kiln_trace_async_begin(const char* name, int32_t cookie) { if (name) kiln::trace::AsyncBegin(name, cookie); }
KILN_API void kiln_trace_async_end(const char* name, int32_t cookie) { if (name) kiln::trace::AsyncEnd(name, cookie); }

// --- Logging --------------------------------------------------------------------------------

KILN_API void kiln_post(kiln_fn fn) {
    if (fn.call) kiln::rt::Dispatcher::Ui().PostFromAnyThread([o = Own(fn)] { o->f.call(o->f.user); });
}

namespace {
    // What waits for its work, by number; touched on the main thread alone, so that a callback which
    // holds what belongs there (a state, an Rc) never leaves it.
    std::unordered_map<std::int64_t, std::shared_ptr<Owned<kiln_fn>>>& BackgroundDone() {
        static std::unordered_map<std::int64_t, std::shared_ptr<Owned<kiln_fn>>> all;
        return all;
    }
}
KILN_API int64_t kiln_background_start(kiln_fn work, kiln_fn done) {
    static std::int64_t last = 0;
    auto run = Own(work);
    const std::int64_t id = ++last;
    BackgroundDone()[id] = Own(done);
    TRY {
        kiln::rt::TaskDispatchers::Platform().IO().Execute([run = std::move(run), id]() mutable {
            if (run) run->f.call(run->f.user);
            run.reset();
            kiln::rt::Dispatcher::Ui().PostFromAnyThread([id] {
                const auto done = BackgroundDone().extract(id);
                if (done && done.mapped()) done.mapped()->f.call(done.mapped()->f.user);
            });
        });
        return id;
    } CATCH((BackgroundDone().erase(id), 0))
}
KILN_API void kiln_background_stop(int64_t id) { const auto dropped = BackgroundDone().extract(id); }

namespace {
    std::unordered_map<std::int64_t, rt::Job>& AppTasks() {
        static std::unordered_map<std::int64_t, rt::Job> all;
        return all;
    }
}
KILN_API int64_t kiln_task_start(kiln_fn_task start) {
    static std::int64_t last = 0;
    auto step = Own(start);
    TRY {
        auto& all = AppTasks();
        std::erase_if(all, [](const auto& t) { return t.second.Done(); });
        const std::int64_t id = ++last;
        // Its first step runs once it has its number, so that it can stop itself.
        all[id] = rt::Launch(rt::Dispatcher::Main(), [](std::shared_ptr<Owned<kiln_fn_task>> step) -> rt::Task<> {
            co_await rt::Yield();
            co_await RunTask(std::move(step));
        }(std::move(step)));
        return id;
    } CATCH(0)
}
KILN_API void kiln_task_stop(int64_t id) { const auto stopped = AppTasks().extract(id); }

KILN_API void kiln_log(kiln_log_level level, const char* tag, const char* message) {
    TRY { kiln::log::Write(kiln::log::Level(level), tag ? tag : "kiln", message ? message : ""); } CATCH_VOID
}
KILN_API bool kiln_log_is_enabled(kiln_log_level level, const char* tag) {
    TRY { return kiln::log::IsLoggable(kiln::log::Level(level), tag ? tag : "kiln"); } CATCH(false)
}

KILN_API void kiln_splash_screen_keep(bool keep) { kiln::ui::KeepSplashScreenOnScreen(keep); }

// --- Sharing --------------------------------------------------------------------------------

KILN_API bool kiln_uri_open(const char* uri) { TRY { return uri && kiln::ui::OpenUri(uri); } CATCH(false) }
KILN_API void kiln_application_set_locales(const char* tags) {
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
KILN_API void kiln_application_set_night_mode(kiln_night_mode mode) {
    TRY { kiln::ui::SetDefaultNightMode(kiln::ui::NightMode(int(mode))); } CATCH_VOID
}
KILN_API kiln_night_mode kiln_application_night_mode(void) {
    TRY { return kiln_night_mode(int(kiln::ui::GetDefaultNightMode())); } CATCH(KILN_NIGHT_MODE_FOLLOW_SYSTEM)
}
KILN_API bool kiln_system_is_in_dark_theme(void) {
    TRY { return ui::IsSystemInDarkTheme(); } CATCH(false)
}
KILN_API const char* kiln_application_locales(void) {
    TRY {
        std::string joined;
        for (const auto& t : kiln::ui::GetApplicationLocales()) joined += (joined.empty() ? "" : ",") + t;
        return ReturnString(std::move(joined));
    } CATCH(nullptr)
}
KILN_API const char* kiln_file_uri(const char* path, const char* name) {
    TRY {
        if (!path) return nullptr;
        return ReturnString(kiln::ui::GetUriForFile(path, name ? name : ""));
    } CATCH(nullptr)
}
KILN_API bool kiln_permission_should_explain(const char* p) {
    TRY { return p && kiln::ui::ShouldShowRequestPermissionRationale(p); } CATCH(false)
}

// --- Vibration, alarms ----------------------------------------------------------------------

KILN_API bool kiln_vibration_start_waveform(const int64_t* t, const int32_t* a, size_t n, int32_t repeat) {
    TRY {
        if (!t || n == 0) return false;
        std::vector<std::int64_t> timings(t, t + n);
        std::vector<int> amps;
        if (a) amps.assign(a, a + n);
        return kiln::ui::Vibrate(n == 1 && !repeat ? kiln::ui::VibrationEffect::OneShot(timings[0], amps.empty() ? -1 : amps[0])
                                                   : kiln::ui::VibrationEffect::Waveform(std::move(timings), std::move(amps), repeat));
    } CATCH(false)
}
KILN_API bool kiln_vibration_start_predefined(int32_t effect) { TRY { return kiln::ui::Vibrate(kiln::ui::VibrationEffect::CreatePredefined(effect)); } CATCH(false) }
KILN_API void kiln_vibration_cancel(void) { TRY { kiln::ui::CancelVibration(); } CATCH_VOID }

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


// --- Pools ----------------------------------------------------------------------------------------

KILN_API void kiln_pool_begin(void) {
    auto& a = t_Arena;
    a.pools.push_back(a.values.size());
}
KILN_API void kiln_pool_end(void) {
    auto& a = t_Arena;
    if (a.pools.empty()) return LogError(__func__, "no pool to end");
    const auto mark = a.pools.back();
    a.Truncate(mark);
    a.pools.pop_back();
}
