// kiln++: header-only C++ over the kiln C ABI (kiln.h). Lambdas for callbacks, keys from the
// call site, RAII for refcounted handles, a chaining modifier builder. It uses only the C
// functions, so it works against a prebuilt libkiln (the AAR) as well as a source build.
// Material 3 is in kiln_m3.hpp (generated).
//
//   #include <kiln/kilnpp.hpp>
//   extern "C" void kiln_main(kiln_app* app) {
//       kpp::set_content(app, [] {
//           auto count = kpp::remember_state<int64_t>(0);
//           kpp::column().padding(16).gap(8).content([=] {
//               kpp::text("Count " + std::to_string(count.get())).font_size(24).bold();
//               kpp::text("Add").padding(12).on_click([=] { count.set(count.get() + 1); });
//           });
//       });
//   }
//
// An element is a value whose settings follow it; it shows at the end of its statement
// (kilnpp_elements.hpp).
//
// Content lambdas run again on their own when state they read changes, after the call that
// gave them has returned: capture by value (handles and states are pointers, cheap to copy).
#pragma once

#include <kiln/kiln.h>
#include <kiln/kiln_base.h>

#include <algorithm>

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <source_location>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

namespace kpp {

    // --- Callbacks: any callable as any kiln_fn* struct ---------------------------------------

    namespace detail {
        template<typename Call, typename H> struct Trampoline;
        template<typename R, typename... A, typename H>
        struct Trampoline<R (*)(void*, A...), H> {
            // A result that owns what kiln takes a pointer to (an AnimSpec, a string) stays until the next call.
            static constexpr bool Owns = [] {
                if constexpr (std::is_pointer_v<R> && std::is_invocable_v<H&, A...>) {
                    using T = std::invoke_result_t<H&, A...>;
                    return !std::is_reference_v<T> && std::is_class_v<T>;
                }
                return false;
            }();
            static R call(void* user, A... a) {
                auto& h = *static_cast<Held*>(user);
                if constexpr (Owns) {
                    h.last.emplace(h.f(a...));
                    if constexpr (requires { h.last->c_str(); }) return h.last->c_str();
                    else if constexpr (requires { static_cast<R>(*h.last); }) return static_cast<R>(*h.last);
                    else if constexpr (requires { R(&*h.last); }) return &*h.last;           // the C struct itself
                    else return *h.last ? R(&**h.last) : nullptr;                            // or nothing
                } else if constexpr (std::is_void_v<R> && !std::is_invocable_v<H&, A...>) {
                    Give(h, std::tuple<A...>(a...), std::make_index_sequence<sizeof...(A) - 1>{});
                } else {
                    return h.f(a...);
                }
            }
            // The struct kiln wants written to its last parameter, given back instead.
            template<typename Hd, typename Args, size_t... I>
            static void Give(Hd& h, const Args& a, std::index_sequence<I...>) {
                auto r = h.f(std::get<I>(a)...);
                if constexpr (requires { r.kept(); }) {
                    *std::get<sizeof...(I)>(a) = r.c();
                    h.keep = r.kept();
                } else {
                    *std::get<sizeof...(I)>(a) = r;
                }
            }
            template<bool O, typename Dummy = void> struct HeldOf { H f; std::shared_ptr<void> keep; };
            template<typename Dummy> struct HeldOf<true, Dummy> { H f; std::optional<std::invoke_result_t<H&, A...>> last; };
            using Held = HeldOf<Owns>;
        };
        inline const char* Nz(const char* s) { return s ? s : ""; }
        inline std::optional<std::string> Opt(const char* s) { return s ? std::optional<std::string>(s) : std::nullopt; }
        // What a function writes to an array of its caller's.
        template<typename C, typename T, typename F> std::vector<T> Listed(F write) {
            std::vector<C> all(write(nullptr, 0));
            all.resize(std::min(all.size(), write(all.data(), all.size())));
            return std::vector<T>(all.begin(), all.end());
        }
        template<typename O> auto Given(O o) { return o.set ? std::optional(o.value) : std::nullopt; }      // a kiln_opt_*
        inline std::optional<kiln_offset> Opt(const kiln_offset* o) { return o ? std::optional<kiln_offset>(*o) : std::nullopt; }
    }

    // fn<kiln_fn_bool>([](bool v) { ... }): kiln owns the copy and destroys it when done with it.
    template<typename CFn, typename F>
    CFn fn(F&& f) {
        using H = std::decay_t<F>;
        CFn out{};
        using T = detail::Trampoline<decltype(out.call), H>;
        out.user = new typename T::Held{ std::forward<F>(f), {} };
        out.call = &T::call;
        out.drop = [](void* u) { delete static_cast<typename T::Held*>(u); };
        return out;
    }

    // A parameter taking a callable (or nothing) for the C callback struct CFn.
    template<typename CFn>
    class Callback {
    public:
        Callback() = default;
        Callback(std::nullptr_t) {}
        Callback(CFn raw) : m_Fn(raw) {}
        template<typename F, typename = std::enable_if_t<!std::is_same_v<std::decay_t<F>, Callback> && !std::is_same_v<std::decay_t<F>, CFn>
                                                         && !std::is_same_v<std::decay_t<F>, std::nullptr_t>>>
        Callback(F&& f) : m_Fn(fn<CFn>(std::forward<F>(f))) {}
        Callback(Callback&& o) noexcept : m_Fn(o.m_Fn) { o.m_Fn = CFn{}; }
        Callback(const Callback&) = delete;
        Callback& operator=(const Callback&) = delete;
        Callback& operator=(Callback&& o) noexcept { std::swap(m_Fn, o.m_Fn); return *this; }
        explicit operator bool() const { return m_Fn.call != nullptr; }
        ~Callback() { if (m_Fn.drop) m_Fn.drop(m_Fn.user); }
        // Hands the callback to kiln (once).
        CFn release() { CFn f = m_Fn; m_Fn = CFn{}; return f; }
    private:
        CFn m_Fn{};
    };

    // A number or a bool that need not be given: 3, {} or a std::optional.
    template<typename C> class Maybe {
        using T = decltype(C::value);
    public:
        Maybe() = default;
        Maybe(T v) : m_C{ true, v } {}
        Maybe(std::nullopt_t) {}
        Maybe(const std::optional<T>& v) : m_C{ v.has_value(), v.value_or(T{}) } {}
        Maybe(const C& v) : m_C(v) {}
        operator C() const { return m_C; }
    private:
        C m_C{};
    };

    // Several strings: { "a", "b" } or a std::vector<std::string>.
    class StringList {
    public:
        StringList() = default;
        StringList(std::initializer_list<std::string_view> all) { m_Own.assign(all.begin(), all.end()); Point(); }
        StringList(std::vector<std::string> all) : m_Own(std::move(all)) { Point(); }
        StringList(StringList&& o) noexcept : m_Own(std::move(o.m_Own)), m_C(std::move(o.m_C)) {}   // the texts stay where they are
        const char* const* data() const { return m_C.data(); }
        size_t size() const { return m_C.size(); }
    private:
        void Point() { for (const auto& s : m_Own) m_C.push_back(s.c_str()); }
        std::vector<std::string> m_Own;
        std::vector<const char*> m_C;
    };

    // A string parameter: a literal or a std::string.
    class Str {
    public:
        Str(const char* s) : m_S(s) {}
        Str(const std::string& s) : m_S(s.c_str()) {}
        Str(std::nullptr_t) : m_S(nullptr) {}
        const char* c_str() const { return m_S; }
    private:
        const char* m_S;
    };

    // --- Keys -----------------------------------------------------------------------------------

    // The call site by default; an explicit identity from an int or a string.
    struct Key {
        kiln_key k;
        Key(std::source_location loc = std::source_location::current()) : k(kiln_key_at(loc.file_name(), loc.line(), loc.column())) {}
        Key(int v) : k(kiln_key_int(v)) {}
        Key(int64_t v) : k(kiln_key_int(v)) {}
        Key(const char* s) : k(kiln_key_str(s)) {}
        Key(const std::string& s) : k(kiln_key_str(s.c_str())) {}
        operator kiln_key() const { return k; }
    };

    // Calls `content` with its own identity (key(k) { }).
    template<typename F>
    void group(Key key, F&& content) { kiln_group(key, fn<kiln_fn>(std::forward<F>(content))); }

    // --- Values that are shared ---------------------------------------------------------------------

    // What C makes is lent until the callback that is running returns. This gives it back when `f` returns:
    // for a thread of your own that uses the C calls, and for long loops of them.
    template<typename F>
    decltype(auto) pool(F&& f) {
        struct Pool { Pool() { kiln_pool_begin(); } ~Pool() { kiln_pool_end(); } } own;
        return std::forward<F>(f)();
    }

    template<typename T, T* (*Keep)(const T*), void (*Free)(T*)>
    class Ref {
    public:
        Ref() = default;
        // Keeps one that C lent for the callback that is running.
        static Ref keep(const T* p) { Ref r; r.m_P = Keep(p); return r; }
        // Makes one and keeps it: nothing of it waits for the callback to return.
        template<typename F>
        static Ref made(F&& make) { return pool([&] { return keep(make()); }); }
        Ref(const Ref& o) : m_P(Keep(o.m_P)) {}
        Ref(Ref&& o) noexcept : m_P(std::exchange(o.m_P, nullptr)) {}
        Ref& operator=(Ref o) noexcept { std::swap(m_P, o.m_P); return *this; }
        ~Ref() { Free(m_P); }
        T* get() const { return m_P; }
        operator T*() const { return m_P; }
        explicit operator bool() const { return m_P != nullptr; }
    private:
        T* m_P = nullptr;
    };
    using Shape = Ref<kiln_shape, kiln_shape_keep, kiln_shape_free>;
    using TextStyleRef = Ref<kiln_text_style, kiln_text_style_keep, kiln_text_style_free>;
    using AnimSpec = Ref<kiln_anim_spec, kiln_anim_spec_keep, kiln_anim_spec_free>;
    using ImageBitmap = Ref<kiln_image_bitmap, kiln_image_bitmap_keep, kiln_image_bitmap_free>;
    using ImageVector = Ref<kiln_image_vector, kiln_image_vector_keep, kiln_image_vector_free>;
    using WindowInsets = Ref<kiln_window_insets, kiln_window_insets_keep, kiln_window_insets_free>;
    using RoundedPolygon = Ref<kiln_rounded_polygon, kiln_rounded_polygon_keep, kiln_rounded_polygon_free>;

    namespace shapes {
        inline Shape rectangle() { return Shape::made([&] { return kiln_shape_rectangle(); }); }
        inline Shape circle() { return Shape::made([&] { return kiln_shape_circle(); }); }
        inline Shape rounded(float dp) { return Shape::made([&] { return kiln_shape_rounded(dp); }); }
        inline Shape rounded_percent(float percent) { return Shape::made([&] { return kiln_shape_rounded_percent(percent); }); }
        inline Shape rounded(float topStart, float topEnd, float bottomEnd, float bottomStart) {
            return Shape::made([&] { return kiln_shape_rounded_corners(topStart, topEnd, bottomEnd, bottomStart); });
        }
        inline Shape cut(float dp) { return Shape::made([&] { return kiln_shape_cut(dp); }); }
        inline Shape cut(float topStart, float topEnd, float bottomEnd, float bottomStart) {
            return Shape::made([&] { return kiln_shape_cut_corners(topStart, topEnd, bottomEnd, bottomStart); });
        }
        // The same corners whichever way the text runs.
        inline Shape rounded_absolute(float topLeft, float topRight, float bottomRight, float bottomLeft) {
            return Shape::made([&] { return kiln_shape_rounded_absolute(topLeft, topRight, bottomRight, bottomLeft); });
        }
        inline Shape cut_absolute(float topLeft, float topRight, float bottomRight, float bottomLeft) {
            return Shape::made([&] { return kiln_shape_cut_absolute(topLeft, topRight, bottomRight, bottomLeft); });
        }
        inline Shape from_polygon(const kiln_rounded_polygon* p, int32_t startAngle = 0) { return Shape::made([&] { return kiln_shape_from_polygon(p, startAngle); }); }
    }

    inline AnimSpec spring(float dampingRatio = NAN, float stiffness = NAN) { return AnimSpec::made([&] { return kiln_anim_spring(dampingRatio, stiffness); }); }
    inline AnimSpec tween(int32_t durationMillis = 300, int32_t delayMillis = 0, kiln_easing e = KILN_EASING_FAST_OUT_SLOW_IN) {
        return AnimSpec::made([&] { return kiln_anim_tween(durationMillis, delayMillis, e); });
    }

    namespace images {
        inline ImageBitmap from_asset(const char* path) { return ImageBitmap::made([&] { return kiln_image_bitmap_from_asset(path); }); }
        inline ImageBitmap decode(const uint8_t* bytes, size_t length) { return ImageBitmap::made([&] { return kiln_image_bitmap_decode(bytes, length); }); }
        inline ImageBitmap from_pixels(int32_t w, int32_t h, const uint32_t* argb) { return ImageBitmap::made([&] { return kiln_image_bitmap_from_pixels(w, h, argb); }); }
        // Pixels.
        inline kiln_int_size size(const kiln_image_bitmap* b) { return { kiln_image_bitmap_width(b), kiln_image_bitmap_height(b) }; }
        // One of the app's drawables; empty when there is no such one.
        inline ImageBitmap from_resource(const char* name) { return ImageBitmap::made([&] { return kiln_image_resource(name); }); }
        inline ImageVector vector_from_resource(const char* name) { return ImageVector::made([&] { return kiln_vector_resource(name); }); }
        // A vector icon from SVG path data (24 dp, viewport 24 by default).
        inline ImageVector vector(std::initializer_list<const char*> paths, float size = 24, float viewport = 24, bool autoMirror = false) {
            std::vector<const char*> p(paths);
            return ImageVector::made([&] { return kiln_image_vector_from_paths(size, size, viewport, viewport, p.data(), p.size(), autoMirror); });
        }
        // An SVG document; empty, with the reason logged, for what kiln cannot draw.
        inline ImageVector svg(const char* document, bool autoMirror = false) { return ImageVector::made([&] { return kiln_image_vector_from_svg(document, autoMirror); }); }
    }

    namespace insets {
        inline WindowInsets of(kiln_window_insets_type t) { return WindowInsets::made([&] { return kiln_window_insets_of(t); }); }
        inline WindowInsets fixed(float l, float t, float r, float b) { return WindowInsets::made([&] { return kiln_window_insets_fixed(l, t, r, b); }); }
        inline WindowInsets only(const kiln_window_insets* i, uint32_t sides) { return WindowInsets::made([&] { return kiln_window_insets_only(i, sides); }); }
        // The two together on each side.
        inline WindowInsets add(const kiln_window_insets* a, const kiln_window_insets* b) { return WindowInsets::made([&] { return kiln_window_insets_add(a, b); }); }
        // What is left of `a` after `b`.
        inline WindowInsets exclude(const kiln_window_insets* a, const kiln_window_insets* b) { return WindowInsets::made([&] { return kiln_window_insets_exclude(a, b); }); }
        // The larger of the two on each side.
        inline WindowInsets union_of(const kiln_window_insets* a, const kiln_window_insets* b) { return WindowInsets::made([&] { return kiln_window_insets_union(a, b); }); }
    }

    // --- State ----------------------------------------------------------------------------------

    // A value of a type of your own (it needs ==): content that reads it runs again when it changes. Numbers,
    // bool and std::string have their own below.
    template<typename T> class State {
    public:
        struct Shared {
            explicit Shared(T v) : value(std::move(v)), version(kiln_state_i64_new(0)) {}
            ~Shared() { kiln_state_i64_free(version); }
            Shared(const Shared&) = delete;
            Shared& operator=(const Shared&) = delete;
            T value;
            kiln_state_i64* version;
            int64_t changes = 0;
        };
        explicit State(Shared* s = nullptr) : m_S(s) {}
        // The reference is valid until it is set.
        const T& get() const { kiln_state_i64_get(m_S->version); return m_S->value; }   // observes
        void set(T v) const {
            if (m_S->value == v) return;
            m_S->value = std::move(v);
            kiln_state_i64_set(m_S->version, ++m_S->changes);
        }
        // Changes it in place: update([](auto& list) { list.push_back(1); }).
        template<typename F> void update(F&& change) const { change(m_S->value); kiln_state_i64_set(m_S->version, ++m_S->changes); }
        // Frees one made with state_for_app, once no content shows it and no copy of it is used again.
        void free() const { delete m_S; }
    private:
        Shared* m_S;
    };
    template<> class State<int64_t> {
    public:
        explicit State(kiln_state_i64* s = nullptr) : m_S(s) {}
        int64_t get() const { return kiln_state_i64_get(m_S); }   // observes
        void set(int64_t v) const { kiln_state_i64_set(m_S, v); }
        void free() const { kiln_state_i64_free(m_S); }   // one of state_for_app
        kiln_state_i64* handle() const { return m_S; }
    private:
        kiln_state_i64* m_S;
    };
    template<> class State<double> {
    public:
        explicit State(kiln_state_f64* s = nullptr) : m_S(s) {}
        double get() const { return kiln_state_f64_get(m_S); }
        void set(double v) const { kiln_state_f64_set(m_S, v); }
        void free() const { kiln_state_f64_free(m_S); }   // one of state_for_app
        kiln_state_f64* handle() const { return m_S; }
    private:
        kiln_state_f64* m_S;
    };
    template<> class State<bool> {
    public:
        explicit State(kiln_state_i64* s = nullptr) : m_S(s) {}
        bool get() const { return kiln_state_i64_get(m_S) != 0; }
        void set(bool v) const { kiln_state_i64_set(m_S, v ? 1 : 0); }
        void toggle() const { set(!get()); }
        void free() const { kiln_state_i64_free(m_S); }   // one of state_for_app
        kiln_state_i64* handle() const { return m_S; }
    private:
        kiln_state_i64* m_S;
    };
    template<> class State<std::string> {
    public:
        explicit State(kiln_state_str* s = nullptr) : m_S(s) {}
        std::string get() const { return kiln_state_str_get(m_S); }
        void set(const std::string& v) const { kiln_state_str_set(m_S, v.c_str()); }
        void free() const { kiln_state_str_free(m_S); }   // one of state_for_app
        kiln_state_str* handle() const { return m_S; }
    private:
        kiln_state_str* m_S;
    };

    // Any integer is kept as an int64_t, float as a double.
    template<typename T>
    using StateOf = State<std::conditional_t<std::is_same_v<T, bool>, bool, std::conditional_t<std::is_integral_v<T>, int64_t,
                                             std::conditional_t<std::is_floating_point_v<T>, double,
                                             std::conditional_t<std::is_convertible_v<T, std::string>, std::string, T>>>>>;
    // remember { mutableStateOf(initial) }: a number, bool, text, or a value of a type of your own with ==.
    template<typename T>
    StateOf<T> remember_state(const T& initial, Key key = {}) {
        if constexpr (std::is_same_v<T, bool>) return State<bool>(kiln_remember_state_i64(key, initial ? 1 : 0));
        else if constexpr (std::is_integral_v<T>) return State<int64_t>(kiln_remember_state_i64(key, int64_t(initial)));
        else if constexpr (std::is_floating_point_v<T>) return State<double>(kiln_remember_state_f64(key, double(initial)));
        else if constexpr (std::is_convertible_v<T, std::string>) return State<std::string>(kiln_remember_state_str(key, std::string(initial).c_str()));
        else {
            using Shared = typename State<T>::Shared;
            kiln_remember_init ri{};
            ri.call = [](void* u) -> void* { return new Shared(*static_cast<const T*>(u)); };
            ri.user = const_cast<T*>(&initial);
            ri.drop_value = [](void* v) { delete static_cast<Shared*>(v); };
            return State<T>(static_cast<Shared*>(kiln_remember(key, nullptr, 0, ri)));
        }
    }
    // One outside content, kept until free().
    template<typename T>
    StateOf<T> state_for_app(const T& initial) {
        if constexpr (std::is_same_v<T, bool>) return State<bool>(kiln_state_i64_new(initial ? 1 : 0));
        else if constexpr (std::is_integral_v<T>) return State<int64_t>(kiln_state_i64_new(int64_t(initial)));
        else if constexpr (std::is_floating_point_v<T>) return State<double>(kiln_state_f64_new(double(initial)));
        else if constexpr (std::is_convertible_v<T, std::string>) return State<std::string>(kiln_state_str_new(std::string(initial).c_str()));
        else return State<T>(new typename State<T>::Shared(initial));
    }
    inline State<std::string> remember_state(const char* initial, Key key = {}) { return State<std::string>(kiln_remember_state_str(key, initial)); }
    // rememberSaveable: survives the activity being recreated.
    template<typename T>
    StateOf<T> remember_saveable(const T& initial, Key key = {}) {
        if constexpr (std::is_same_v<T, bool>) return State<bool>(kiln_remember_saveable_i64(key, initial ? 1 : 0));
        else if constexpr (std::is_integral_v<T>) return State<int64_t>(kiln_remember_saveable_i64(key, int64_t(initial)));
        else if constexpr (std::is_floating_point_v<T>) return State<double>(kiln_remember_saveable_f64(key, double(initial)));
        else return State<std::string>(kiln_remember_saveable_str(key, std::string(initial).c_str()));
    }

    // remember(keys) { T(...) }: a value of any type, kept while the call stays.
    template<typename T, typename Init>
    T& remember(Init&& init, std::initializer_list<uint64_t> keys = {}, Key key = {}) {
        struct Ctx { Init* init; };
        Ctx ctx{ &init };
        kiln_remember_init ri{};
        ri.call = [](void* u) -> void* { return new T((*static_cast<Ctx*>(u)->init)()); };
        ri.user = &ctx;
        ri.drop_value = [](void* v) { delete static_cast<T*>(v); };
        return *static_cast<T*>(kiln_remember(key, keys.begin(), keys.size(), ri));
    }

    // rememberSaveable for a type of your own: save(value) gives a text, restore(text) an std::optional<T>.
    template<typename T, typename Save, typename Restore>
    State<T> remember_saveable(const T& initial, Save save, Restore restore, Key key = {}) {
        using Shared = typename State<T>::Shared;
        struct Slot { Shared* shared = nullptr; };
        auto& slot = remember<Slot>([] { return Slot{}; }, {}, key);
        const auto saved = detail::Opt(kiln_remember_saved_text(key, fn<kiln_fn_to_string>([&slot, save] { return std::string(save(slot.shared->value)); })));
        struct Made { const T* initial; const std::optional<std::string>& saved; Restore* restore; Slot* slot; } made{ &initial, saved, &restore, &slot };
        kiln_remember_init ri{};
        ri.call = [](void* u) -> void* {
            auto& m = *static_cast<Made*>(u);
            std::optional<T> back;
            if (m.saved) back = (*m.restore)(*m.saved);
            return m.slot->shared = new Shared(back ? std::move(*back) : *m.initial);
        };
        ri.user = &made;
        ri.drop_value = [](void* v) { delete static_cast<Shared*>(v); };
        return State<T>(static_cast<Shared*>(kiln_remember(key, nullptr, 0, ri)));
    }

    // derivedStateOf: a value made from states. Content that reads it runs again when the value is another,
    // not whenever they change. The first `compute` is kept until `input` changes.
    template<typename T>
    class Derived {
    public:
        struct Made { std::optional<T> value; int64_t changes = 0; kiln_derived_number* number = nullptr; };
        explicit Derived(Made* m) : m_M(m) {}
        const T& get() const { kiln_derived_number_get(m_M->number); return *m_M->value; }   // observes
    private:
        Made* m_M;
    };
    template<typename F>
    auto remember_derived(F compute, Key input = Key(0), Key key = {}) {
        using T = std::decay_t<decltype(compute())>;
        using Made = typename Derived<T>::Made;
        auto& made = *remember<std::shared_ptr<Made>>([] { return std::make_shared<Made>(); }, {}, key);
        made.number = kiln_remember_derived_number(key, input, fn<kiln_fn_to_long>([made = &made, compute]() mutable {
            T next = compute();
            if (!made->value || !(*made->value == next)) { made->value = std::move(next); ++made->changes; }
            return made->changes;
        }));
        return Derived<T>(&made);
    }

    // snapshotFlow: changed(value) runs with what read() gives, now and when a state it read makes it another,
    // without the content running again. The first of each are kept until `input` changes.
    template<typename Read, typename Changed>
    void on_change(Read read, Changed changed, Key input = Key(0), Key key = {}) {
        using T = std::decay_t<decltype(read())>;
        struct Last { std::optional<T> value; int64_t changes = 0; };
        auto last = std::make_shared<Last>();
        kiln_on_number_change(key, input, fn<kiln_fn_to_long>([last, read]() mutable {
            T next = read();
            if (!last->value || !(*last->value == next)) { last->value = std::move(next); ++last->changes; }
            return last->changes;
        }), fn<kiln_fn_long>([last, changed](int64_t) mutable { changed(*last->value); }));
    }

    // A value of your own (it needs ==) for all the content inside, such as the app's theme. Make it once:
    // inline kpp::Local<Theme> theme{ Theme{} };
    template<typename T>
    class Local {
    public:
        explicit Local(T otherwise) : m_Otherwise(std::move(otherwise)), m_L(kiln_local_new()) {}
        const T& current() const { const void* v = kiln_local_current(m_L); return v ? *static_cast<const T*>(v) : m_Otherwise; }   // observes
        template<typename F>
        void provide(T value, F&& content, Key key = {}) const {
            kiln_local_provide(key, m_L, { new T(std::move(value)),
                                           [](const void* a, const void* b) { return *static_cast<const T*>(a) == *static_cast<const T*>(b); },
                                           [](void* v) { delete static_cast<T*>(v); } }, fn<kiln_fn>(std::forward<F>(content)));
        }
    private:
        T m_Otherwise;
        kiln_local* m_L;
    };

    // --- Effects --------------------------------------------------------------------------------

    template<typename F>
    void side_effect(F&& effect, Key key = {}) { kiln_side_effect(key, fn<kiln_fn>(std::forward<F>(effect))); }

    // See kiln_back_handler.
    template<typename F>
    void back_handler(bool enabled, F&& onBack, Key key = {}) { kiln_back_handler(key, enabled, fn<kiln_fn>(std::forward<F>(onBack))); }

    // effect returns the disposer: disposable_effect({ id }, [=] { start(); return [=] { stop(); }; });
    template<typename F>
    void disposable_effect(std::initializer_list<uint64_t> keys, F&& effect, Key key = {}) {
        auto wrapped = [e = std::forward<F>(effect)]() mutable -> kiln_fn { return fn<kiln_fn>(e()); };
        kiln_disposable_effect(key, keys.begin(), keys.size(), fn<kiln_fn_effect>(std::move(wrapped)));
    }

    // A launched task's handle: ask for the next step before returning from a step.
    class Task {
    public:
        explicit Task(kiln_task* t) : m_T(t) {}
        float scroll_by(float pixels) const { return kiln_task_scroll_by(m_T, pixels); }
        void drag_by(float pixels) const { kiln_task_drag_by(m_T, pixels); }
        template<typename F> void delay(int64_t millis, F&& next) const { kiln_task_delay(m_T, millis, fn<kiln_fn_task>(Adapt(std::forward<F>(next)))); }
        template<typename F> void next_frame(F&& next) const {
            auto a = [n = std::forward<F>(next)](kiln_task* t, int64_t time) mutable { n(Task(t), time); };
            kiln_task_next_frame(m_T, fn<kiln_fn_task_frame>(std::move(a)));
        }
    private:
        template<typename F> static auto Adapt(F&& f) { return [n = std::forward<F>(f)](kiln_task* t) mutable { n(Task(t)); }; }
        kiln_task* m_T;
    };
    // LaunchedEffect(keys): start(Task) runs first; steps continue it.
    template<typename F>
    void launched_effect(std::initializer_list<uint64_t> keys, F&& start, Key key = {}) {
        auto a = [s = std::forward<F>(start)](kiln_task* t) mutable { s(Task(t)); };
        kiln_launched_effect(key, keys.begin(), keys.size(), fn<kiln_fn_task>(std::move(a)));
    }

    // A media player remembered at the call; see kiln_remember_player.
    class Player {
    public:
        explicit Player(Key key = {}) : m_P(kiln_remember_player(key)) {}
        operator kiln_player*() const { return m_P; }
        void setMediaUri(const std::string& uri) { kiln_player_set_media_uri(m_P, uri.c_str()); }
        void play() { kiln_player_play(m_P); }
        void pause() { kiln_player_pause(m_P); }
        void seekTo(int64_t ms) { kiln_player_seek_to(m_P, ms); }
        void seekToDefaultPosition() { kiln_player_seek_to_default_position(m_P); }
        void setRepeat(bool repeat) { kiln_player_set_repeat(m_P, repeat); }
        void setVolume(float volume) { kiln_player_set_volume(m_P, volume); }
        // usage / contentType: AudioAttributes.USAGE_* / CONTENT_TYPE_* (1 media, 2 music).
        void setAudioAttributes(int32_t usage, int32_t contentType, bool handleAudioFocus) {
            kiln_player_set_audio_attributes(m_P, usage, contentType, handleAudioFocus);
        }
        void setHandleAudioBecomingNoisy(bool handle) { kiln_player_set_handle_audio_becoming_noisy(m_P, handle); }
        kiln_player_state state() const {
            kiln_player_state s;
            kiln_player_get_state(m_P, &s);
            return s;
        }
        // The playlist; see kiln_player_set_media_items.
        void setMediaItems(const std::vector<kiln_media_item>& items, bool resetPosition = true) {
            kiln_player_set_media_items(m_P, items.data(), items.size(), resetPosition);
        }
        void addMediaItems(const std::vector<kiln_media_item>& items, int32_t index = -1) { kiln_player_add_media_items(m_P, index, items.data(), items.size()); }
        bool setMediaItemsWithDrmFlags(const std::vector<kiln_media_item_with_drm>& items,
                                      const std::vector<std::uint32_t>& flags, bool resetPosition = true) {
            return items.size() == flags.size() &&
                kiln_player_set_media_items_with_drm_flags(m_P, items.data(), items.size(), flags.data(), resetPosition);
        }
        bool addMediaItemsWithDrmFlags(const std::vector<kiln_media_item_with_drm>& items,
                                      const std::vector<std::uint32_t>& flags, int32_t index = -1) {
            return items.size() == flags.size() &&
                kiln_player_add_media_items_with_drm_flags(m_P, index, items.data(), items.size(), flags.data());
        }
        void setMediaItemsWithDrm(const std::vector<kiln_media_item_with_drm>& items, bool resetPosition = true) {
            kiln_player_set_media_items_with_drm(m_P, items.data(), items.size(), resetPosition);
        }
        void addMediaItemsWithDrm(const std::vector<kiln_media_item_with_drm>& items, int32_t index = -1) {
            kiln_player_add_media_items_with_drm(m_P, index, items.data(), items.size());
        }
        void moveMediaItems(int32_t from, int32_t to, int32_t newIndex) { kiln_player_move_media_items(m_P, from, to, newIndex); }
        void removeMediaItems(int32_t from, int32_t to) { kiln_player_remove_media_items(m_P, from, to); }
        void prepare() { kiln_player_prepare(m_P); }
        void stop() { kiln_player_stop(m_P); }
        void seekTo(int32_t mediaItemIndex, int64_t ms) { kiln_player_seek_to_media_item(m_P, mediaItemIndex, ms); }
        void seekToNext() { kiln_player_seek_to_next(m_P); }
        void seekToPrevious() { kiln_player_seek_to_previous(m_P); }
        void seekBack() { kiln_player_seek_back(m_P); }
        void seekForward() { kiln_player_seek_forward(m_P); }
        void setRepeatMode(kiln_repeat_mode mode) { kiln_player_set_repeat_mode(m_P, mode); }
        void setShuffleModeEnabled(bool enabled) { kiln_player_set_shuffle_mode_enabled(m_P, enabled); }
        void setPlaybackSpeed(float speed) { kiln_player_set_playback_parameters(m_P, speed, 1.0f); }
        void setPlaybackParameters(float speed, float pitch) { kiln_player_set_playback_parameters(m_P, speed, pitch); }
        // Tracks; see kiln_player_get_track.
        struct Track {
            std::string groupId, language, label, mimeType;
            int32_t type = 0, index = 0;
            bool supported = false, selected = false;
        };
        std::vector<Track> tracks() const {
            std::vector<Track> out;
            for (size_t i = 0, n = kiln_player_track_count(m_P); i < n; ++i) {
                kiln_track t;
                if (kiln_player_get_track(m_P, i, &t)) out.push_back({ t.group_id, t.language, t.label, t.mime_type, t.type, t.index, t.supported, t.selected });
            }
            return out;
        }
        void setPreferredAudioLanguages(const std::vector<const char*>& languages) {
            kiln_player_set_preferred_audio_languages(m_P, languages.data(), languages.size());
        }
        void setPreferredTextLanguages(const std::vector<const char*>& languages) {
            kiln_player_set_preferred_text_languages(m_P, languages.data(), languages.size());
        }
        void setTrackTypeDisabled(int32_t type, bool disabled) { kiln_player_set_track_type_disabled(m_P, type, disabled); }
        void selectTrack(int32_t type, const char* groupId, int32_t track) { kiln_player_select_track(m_P, type, groupId, track); }
        // Video constraints; see kiln_player_set_max_video_size.
        void setMaxVideoSize(int32_t maxWidth, int32_t maxHeight) { kiln_player_set_max_video_size(m_P, maxWidth, maxHeight); }
        void setMaxVideoSizeSd() { setMaxVideoSize(1279, 719); }
        void setMaxVideoBitrate(int32_t maxBitrate) { kiln_player_set_max_video_bitrate(m_P, maxBitrate); }
        void setViewportSize(int32_t width, int32_t height, bool orientationMayChange) { kiln_player_set_viewport_size(m_P, width, height, orientationMayChange); }
        kiln_player* get() const { return m_P; }

    private:
        kiln_player* m_P;
    };
    // Text to speech, remembered at the call; see kiln_remember_tts. f(event, utteranceId, a, b).
    class TextToSpeech {
    public:
        explicit TextToSpeech(const char* engine = nullptr, Key key = {}) : m_T(kiln_remember_tts(key, engine)) {}
        template<typename F> void setListener(F&& f) { kiln_tts_set_listener(m_T, fn<kiln_fn_tts_event>(std::forward<F>(f))); }
        bool speak(const std::string& text, bool flush = false, const char* utteranceId = nullptr) {
            return kiln_tts_speak(m_T, text.c_str(), flush, utteranceId);
        }
        int32_t status() const { return kiln_tts_status(m_T); }   // 0 binding, 1 ready, 2 no engine
        void stop() { kiln_tts_stop(m_T); }
        bool isSpeaking() const { return kiln_tts_is_speaking(m_T); }
        void setSpeechRate(float rate) { kiln_tts_set_speech_rate(m_T, rate); }
        void setPitch(float pitch) { kiln_tts_set_pitch(m_T, pitch); }
        int32_t setLanguage(const char* languageTag) { return kiln_tts_set_language(m_T, languageTag); }
        kiln_tts* get() const { return m_T; }
        operator kiln_tts*() const { return m_T; }

    private:
        kiln_tts* m_T;
    };
    // Speech to text, remembered at the call; see kiln_remember_speech_recognizer. f(event, text, value).
    class SpeechRecognizer {
    public:
        explicit SpeechRecognizer(bool onDevice = false, Key key = {}) : m_R(kiln_remember_speech_recognizer(key, onDevice)) {}
        template<typename F> void setListener(F&& f) { kiln_speech_recognizer_set_listener(m_R, fn<kiln_fn_recognition>(std::forward<F>(f))); }
        void start(const char* language = nullptr, bool partialResults = true) { kiln_speech_recognizer_start(m_R, language, partialResults); }
        void stop() { kiln_speech_recognizer_stop(m_R); }
        void cancel() { kiln_speech_recognizer_cancel(m_R); }
        static bool available(bool onDevice = false) { return kiln_speech_recognition_available(onDevice); }
        kiln_speech_recognizer* get() const { return m_R; }
        operator kiln_speech_recognizer*() const { return m_R; }

    private:
        kiln_speech_recognizer* m_R;
    };
    // A media session for a player, remembered at the call (its options are taken the first
    // time); see kiln_remember_media_session.
    class MediaSession {
    public:
        struct Options {
            Callback<kiln_fn> onSkipToPrevious, onSkipToNext;
            const char* sessionActivityUri = nullptr;
            bool notification = true;
            Callback<kiln_fn_str> onCustomCommand;                // (const char* action)
            Callback<kiln_fn_rating> onSetRating;                 // (kind, rated, liked, maxStars, value)
            Callback<kiln_fn_media_request> onMediaRequest;       // (mediaId, uri, query) -> the URI to play, or nullptr
        };
        // A CommandButton (kiln_command_button): a custom action or a player command.
        struct Button {
            int32_t icon = 0;
            std::string displayName, customAction, iconResource;
            int32_t playerCommand = 0;
            std::vector<int32_t> slots;
            bool enabled = true;
            int32_t compactViewIndex = -1;
        };
        explicit MediaSession(const Player& player) : MediaSession(player, Options{}) {}
        MediaSession(const Player& player, Options o, Key key = {}) {
            kiln_media_session_options c;
            kiln_media_session_options_init(&c);
            c.on_skip_to_previous = o.onSkipToPrevious.release();
            c.on_skip_to_next = o.onSkipToNext.release();
            c.session_activity_uri = o.sessionActivityUri;
            c.notification = o.notification;
            c.on_custom_command = o.onCustomCommand.release();
            c.on_set_rating = o.onSetRating.release();
            c.on_media_request = o.onMediaRequest.release();
            m_S = kiln_remember_media_session(key, player.get(), &c);
        }
        void setMediaButtonPreferences(const std::vector<Button>& buttons) {
            std::vector<kiln_command_button> c(buttons.size());
            for (std::size_t i = 0; i < buttons.size(); ++i) {
                const Button& b = buttons[i];
                kiln_command_button_init(&c[i]);
                c[i].icon = b.icon;
                c[i].icon_resource = b.iconResource.empty() ? nullptr : b.iconResource.c_str();
                c[i].display_name = b.displayName.c_str();
                c[i].custom_action = b.customAction.empty() ? nullptr : b.customAction.c_str();
                c[i].player_command = b.playerCommand;
                c[i].slots = b.slots.data();
                c[i].slot_count = b.slots.size();
                c[i].enabled = b.enabled;
                c[i].compact_view_index = b.compactViewIndex;
            }
            kiln_media_session_set_media_button_preferences(m_S, c.data(), c.size());
        }
        void setExtras(const std::vector<std::pair<std::string, std::string>>& extras) {
            std::vector<const char*> k, v;
            for (const auto& [a, b] : extras) {
                k.push_back(a.c_str());
                v.push_back(b.c_str());
            }
            kiln_media_session_set_extras(m_S, k.data(), v.data(), k.size());
        }
        operator kiln_media_session*() const { return m_S; }
        void setMetadata(const std::string& title, const std::string& artist = {}, const std::string& albumTitle = {},
                         const std::string& artworkUri = {}) {
            kiln_media_session_set_metadata(m_S, title.c_str(), artist.c_str(), albumTitle.c_str(), artworkUri.c_str());
        }

    private:
        kiln_media_session* m_S;
    };
    inline bool check_self_permission(const char* permission) { return kiln_check_self_permission(permission); }
    // A camera with its use cases, remembered at the call; see kiln_remember_camera.
    // The id of the first camera facing that way (0 front, 1 back, 2 external).
    inline std::optional<std::string> find_camera(int32_t facing) { return detail::Opt(kiln_find_camera(facing)); }
    // The frame rates a camera can be asked to keep to.
    inline std::vector<kiln_camera_frame_rate_range> camera_frame_rate_ranges(const char* camera_id) {
        std::vector<kiln_camera_frame_rate_range> out(kiln_camera_frame_rate_ranges(camera_id, nullptr, 0));
        out.resize(std::min(out.size(), kiln_camera_frame_rate_ranges(camera_id, out.data(), out.size())));
        return out;
    }

    // Main-thread camera topology subscription. Destruction stops future notifications.
    class CameraPresenceSubscription {
    public:
        explicit CameraPresenceSubscription(Callback<kiln_fn_camera_presence_change> listener)
            : m_Watch(kiln_camera_listen_for_presence(listener.release())) { }
        CameraPresenceSubscription(CameraPresenceSubscription&& other) noexcept : m_Watch(std::exchange(other.m_Watch, nullptr)) { }
        CameraPresenceSubscription& operator=(CameraPresenceSubscription&& other) noexcept {
            if (this != &other) {
                kiln_camera_presence_unsubscribe(m_Watch);
                m_Watch = std::exchange(other.m_Watch, nullptr);
            }
            return *this;
        }
        ~CameraPresenceSubscription() { kiln_camera_presence_unsubscribe(m_Watch); }
        explicit operator bool() const { return m_Watch != nullptr; }
    private:
        kiln_camera_presence_subscription* m_Watch;
    };

    class Camera {
    public:
        explicit Camera(const char* cameraId, bool imageCapture = true, int32_t captureMode = 1, int32_t flashMode = 2, Key key = {})
            : m_C(kiln_remember_camera(key, cameraId, imageCapture, captureMode, flashMode)) {}
        Camera(const char* cameraId, const kiln_camera_options& options, Key key = {})
            : m_C(kiln_remember_camera_with_options(key, cameraId, &options)) {}
        Camera(const char* cameraId, const kiln_camera_options& options, const kiln_camera_analysis_options& analysis, Key key = {})
            : m_C(kiln_remember_camera_with_analysis(key, cameraId, &options, &analysis)) {}
        static Camera configured(const char* id, const kiln_camera_options& options, const kiln_camera_session_features& features,
                                 const kiln_camera_analysis_options* analysis = nullptr, Key key = {}) {
            return Camera(kiln_remember_configured_camera(key, id, &options, analysis, &features));
        }
        static Camera configured(const char* id, const kiln_camera_options& options, const kiln_camera_session_features& features,
                                 const kiln_camera_session_constraints& constraints, const kiln_camera_analysis_options* analysis = nullptr,
                                 Key key = {}) {
            return Camera(kiln_remember_camera_with_constraints(key, id, &options, analysis, &features, &constraints));
        }
        static Camera configured(const char* id, const kiln_camera_options& options, const kiln_camera_session_features& features,
                                 const kiln_camera_session_constraints& constraints, const kiln_camera_resolution_options& resolutions,
                                 const kiln_camera_analysis_options* analysis = nullptr, Key key = {}) {
            return Camera(kiln_remember_camera_with_resolutions(key, id, &options, analysis, &features, &constraints, &resolutions));
        }
        static Camera configured(const char* id, const kiln_camera_options& options, const kiln_camera_view_port& viewPort,
                                 const kiln_camera_analysis_options* analysis = nullptr, const kiln_camera_session_features* features = nullptr,
                                 const kiln_camera_session_constraints* constraints = nullptr, const kiln_camera_resolution_options* resolutions = nullptr,
                                 Key key = {}) {
            return Camera(kiln_remember_camera_with_view_port(key, id, &options, analysis, features, constraints, resolutions, &viewPort));
        }
        static Camera withPostviewResolution(const char* id, const kiln_camera_options& options,
                                            const kiln_camera_resolution_selector& postview,
                                            const kiln_camera_resolution_options* resolutions = nullptr,
                                            const kiln_camera_view_port* viewPort = nullptr, Key key = {}) {
            return Camera(kiln_remember_camera_with_postview_resolution(key, id, &options, resolutions, viewPort, &postview));
        }
        static Camera videoOnly(const char* id, const kiln_camera_options& options,
                                const kiln_camera_session_constraints& constraints, Key key = {}) {
            return Camera(kiln_remember_video_camera_with_constraints(key, id, &options, &constraints));
        }
        static Camera videoOnlyWithViewPort(const char* id, const kiln_camera_options& options,
                                            const kiln_camera_session_constraints& constraints,
                                            const kiln_camera_view_port& viewPort, Key key = {}) {
            return Camera(kiln_remember_video_camera_with_view_port(key, id, &options, &constraints, &viewPort));
        }
        static void setDefaultForceRepeatingStream(bool enabled) {
            kiln_camera_set_default_force_repeating_stream(enabled);
        }
        static bool setDefaultOpenRetryCeiling(std::int64_t milliseconds) {
            return kiln_camera_set_default_open_retry_ceiling(milliseconds);
        }
        static bool supportsStabilization(const char* id, kiln_camera_stabilization_mode mode) {
            return kiln_camera_supports_stabilization(id, mode);
        }
        std::optional<kiln_camera_group_quality> selectedVideoQuality() const {
            kiln_camera_group_quality quality{};
            if (!kiln_camera_get_selected_video_quality(m_C, &quality)) return std::nullopt;
            return quality;
        }
        std::optional<std::vector<kiln_camera_group_feature>> selectedFeatures() const {
            std::size_t count = 0;
            if (!kiln_camera_get_selected_features(m_C, nullptr, 0, &count)) return std::nullopt;
            std::vector<kiln_camera_group_feature> features(count);
            if (count && !kiln_camera_get_selected_features(m_C, features.data(), count, nullptr)) return std::nullopt;
            return features;
        }
        bool observeSelectedFeatures(Callback<kiln_fn_camera_selected_features> observer) const {
            return kiln_camera_observe_selected_features(m_C, observer.release());
        }
        std::optional<kiln_camera_resolution_info> resolutionInfo(kiln_camera_resolution_output output, int displayRotation = 0) const {
            kiln_camera_resolution_info info{};
            if (!kiln_camera_get_resolution_info(m_C, output, displayRotation, &info)) return std::nullopt;
            return info;
        }
        std::optional<kiln_camera_stabilization_mode> stabilization() const {
            int32_t mode;
            if (!kiln_camera_get_stabilization(m_C, &mode)) return std::nullopt;
            return kiln_camera_stabilization_mode(mode);
        }
        bool setVideoMirrorMode(kiln_camera_mirror_mode mode) { return kiln_camera_set_video_mirror_mode(m_C, mode); }
        std::optional<kiln_camera_mirror_mode> videoMirrorMode() const {
            const auto value = kiln_camera_get_video_mirror_mode(m_C);
            return value < 0 ? std::nullopt : std::optional{kiln_camera_mirror_mode(value)};
        }
        bool setPreviewMirrorMode(kiln_camera_mirror_mode mode) { return kiln_camera_set_preview_mirror_mode(m_C, mode); }
        std::optional<kiln_camera_mirror_mode> previewMirrorMode() const {
            const auto value = kiln_camera_get_preview_mirror_mode(m_C);
            return value < 0 ? std::nullopt : std::optional{kiln_camera_mirror_mode(value)};
        }
        static bool supportsPrivateAnalysis(const char* cameraId) { return kiln_camera_supports_private_analysis(cameraId); }
        void setAnalyzer(Callback<kiln_fn_camera_analyzer> callback = {}) { kiln_camera_set_analyzer(m_C, callback.release()); }
        void setAnalyzerWithMetadata(Callback<kiln_fn_camera_analyzer_with_metadata> callback = {}) {
            kiln_camera_set_analyzer_with_metadata(m_C, callback.release());
        }
        void setAnalysisTargetRotation(int32_t degrees) { kiln_camera_set_analysis_target_rotation(m_C, degrees); }
        static bool isExtensionAvailable(const char* cameraId, int32_t mode) { return kiln_camera_is_extension_available(cameraId, mode); }
        static bool queryExtensionCapabilities(const char* cameraId, int32_t mode, Callback<kiln_fn_camera_capabilities> callback = {}) {
            return kiln_camera_query_extension_capabilities(cameraId, mode, callback.release());
        }
        static bool queryRawCapabilities(const char* cameraId, Callback<kiln_fn_camera_raw_capabilities> callback = {}) {
            return kiln_camera_query_raw_capabilities(cameraId, callback.release());
        }
        static std::optional<kiln_camera_latency_range> estimatedCaptureLatency(const char* cameraId, int32_t mode) {
            kiln_camera_latency_range result{};
            if (!kiln_camera_estimated_capture_latency_range(cameraId, mode, &result)) return std::nullopt;
            return result;
        }
        kiln_camera_extension_state extensionState() const {
            kiln_camera_extension_state result{};
            kiln_camera_get_extension_state(m_C, &result);
            return result;
        }
        bool setExtensionStrength(int32_t strength) { return kiln_camera_set_extension_strength(m_C, strength); }
        kiln_camera_capture_latency realtimeCaptureLatency() const {
            kiln_camera_capture_latency result{};
            kiln_camera_get_realtime_capture_latency(m_C, &result);
            return result;
        }
        kiln_camera_state state() const {
            kiln_camera_state s;
            kiln_camera_get_state(m_C, &s);
            return s;
        }
        void setZoomRatio(float ratio, Callback<kiln_fn_camera_done> done = {}) { kiln_camera_set_zoom_ratio(m_C, ratio, done.release()); }
        void setLinearZoom(float z, Callback<kiln_fn_camera_done> done = {}) { kiln_camera_set_linear_zoom(m_C, z, done.release()); }
        static float intrinsicZoomRatio(const char* cameraId) { return kiln_camera_get_intrinsic_zoom_ratio(cameraId); }
        float activeIntrinsicZoomRatio() const { return kiln_camera_get_active_intrinsic_zoom_ratio(m_C); }
        void enableTorch(bool on, Callback<kiln_fn_camera_done> done = {}) { kiln_camera_enable_torch(m_C, on, done.release()); }
        kiln_camera_torch_strength torchStrength() const {
            kiln_camera_torch_strength strength;
            kiln_camera_get_torch_strength(m_C, &strength);
            return strength;
        }
        void setTorchStrengthLevel(int32_t level, Callback<kiln_fn_camera_done> done = {}) {
            kiln_camera_set_torch_strength_level(m_C, level, done.release());
        }
        kiln_camera_low_light_boost lowLightBoost() const {
            kiln_camera_low_light_boost state;
            kiln_camera_get_low_light_boost(m_C, &state);
            return state;
        }
        void enableLowLightBoost(bool on, Callback<kiln_fn_camera_done> done = {}) {
            kiln_camera_enable_low_light_boost(m_C, on, done.release());
        }
        static bool supportsZeroShutterLag(const char* cameraId) { return kiln_camera_supports_zero_shutter_lag(cameraId); }
        static bool supportsNightModeIndicator(const char* cameraId) {
            return kiln_camera_supports_night_mode_indicator(cameraId);
        }
        kiln_camera_night_mode_indicator nightModeIndicator() const {
            return kiln_camera_night_mode_indicator(kiln_camera_get_night_mode_indicator(m_C));
        }
        static bool mustPlayShutterSound() { return kiln_camera_must_play_shutter_sound(); }
        void setExposureCompensationIndex(int32_t i, Callback<kiln_fn_camera_done> done = {}) {
            kiln_camera_set_exposure_compensation_index(m_C, i, done.release());
        }
        void focusAndMeter(float x, float y, Callback<kiln_fn_bool> done = {}) { kiln_camera_focus_and_meter(m_C, x, y, done.release()); }
        void cancelFocusAndMetering() { kiln_camera_cancel_focus_and_metering(m_C); }
        void setScreenFlash(Callback<kiln_fn_camera_screen_flash> light = {}) { kiln_camera_set_screen_flash(m_C, light.release()); }
        static void screenFlashReady(std::uint64_t token) { kiln_camera_screen_flash_ready(token); }
        void setFlashMode(int32_t mode) { kiln_camera_set_flash_mode(m_C, mode); }
        bool setStillCropAspectRatio(int32_t width, int32_t height, int32_t referenceRotation = 0) {
            return kiln_camera_set_still_crop_aspect_ratio(m_C, width, height, referenceRotation);
        }
        // done(error: -1 none, uri or message).
        void takePicture(const std::string& file, Callback<kiln_fn_picture> done, int32_t displayRotation = 0) {
            kiln_camera_take_picture(m_C, file.c_str(), displayRotation, done.release());
        }
        void takePictureWithEvents(const char* file, Callback<kiln_fn_camera_picture_event> listener, int32_t displayRotation = 0) {
            kiln_camera_take_picture_with_events(m_C, file, displayRotation, listener.release());
        }
        void takePictureWithDng(const char* file, const char* rawFile, Callback<kiln_fn_camera_picture_event_with_dng> listener,
                                int32_t displayRotation = 0) {
            kiln_camera_take_picture_with_dng(m_C, file, rawFile, displayRotation, listener.release());
        }
        void takePictureWithMetadata(const char* file, const char* rawFile, Callback<kiln_fn_camera_picture_event_with_metadata> listener,
                                     int32_t displayRotation = 0) {
            kiln_camera_take_picture_with_metadata(m_C, file, rawFile, displayRotation, listener.release());
        }
        void takePictureWithCrop(const char* file, const char* rawFile, Callback<kiln_fn_camera_picture_event_with_crop> listener,
                                 int32_t displayRotation = 0) {
            kiln_camera_take_picture_with_crop(m_C, file, rawFile, displayRotation, listener.release());
        }
        // Destination write callbacks, if supplied, transfer to this single call.
        void takePictureTo(kiln_camera_still_destination primary, kiln_camera_still_destination raw,
                           Callback<kiln_fn_camera_picture_event_with_crops> listener, int32_t displayRotation = 0) {
            kiln_camera_take_picture_to(m_C, primary, raw, displayRotation, listener.release());
        }
        void takePictureTo(kiln_camera_still_destination primary, kiln_camera_still_destination raw, const kiln_camera_still_metadata& metadata,
                           Callback<kiln_fn_camera_picture_event_with_crops> listener, int32_t displayRotation = 0) {
            kiln_camera_take_picture_to_with_metadata(m_C, primary, raw, displayRotation, &metadata, listener.release());
        }
        void takePictureWithCrops(const char* file, const char* rawFile, Callback<kiln_fn_camera_picture_event_with_crops> listener,
                                 int32_t displayRotation = 0) {
            kiln_camera_take_picture_with_crops(m_C, file, rawFile, displayRotation, listener.release());
        }
        // A recording, stopped when this goes; see kiln_camera_start_recording.
        class Recording {
        public:
            explicit Recording(kiln_recording* r = nullptr) : m_R(r) {}     // its own from here on
            operator kiln_recording*() const { return m_R; }
            Recording(Recording&& o) noexcept : m_R(std::exchange(o.m_R, nullptr)) {}
            Recording& operator=(Recording&& o) noexcept {
                if (this != &o) {
                    kiln_recording_free(m_R);
                    m_R = std::exchange(o.m_R, nullptr);
                }
                return *this;
            }
            ~Recording() { kiln_recording_free(m_R); }
            void pause() { kiln_recording_pause(m_R); }
            void resume() { kiln_recording_resume(m_R); }
            void mute(bool m) { kiln_recording_mute(m_R, m); }
            void stop() { kiln_recording_stop(m_R); }
            bool isPersistent() const { return kiln_recording_is_persistent(m_R); }
            bool detachSource() { return kiln_recording_detach_source(m_R); }
            bool bindSource(const Camera& camera) { return kiln_recording_bind_source(m_R, camera.m_C); }

        private:
            friend class Camera;
            kiln_recording* m_R;
        };
        Recording startRecording(const std::string& file, bool withAudio, Callback<kiln_fn_record_event> listener, int32_t displayRotation = 0,
                                 int64_t fileSizeLimitBytes = 0, int64_t durationLimitMs = 0) {
            return Recording(kiln_camera_start_recording(m_C, file.c_str(), withAudio, fileSizeLimitBytes, durationLimitMs, displayRotation,
                                                         listener.release()));
        }
        Recording startRecording(const kiln_recording_options& options, Callback<kiln_fn_record_event> listener) {
            return Recording(kiln_camera_start_recording_with_options(m_C, &options, listener.release()));
        }
        Recording startPersistentRecording(const kiln_recording_options& options, Callback<kiln_fn_record_event> listener) {
            return Recording(kiln_camera_start_persistent_recording(m_C, &options, listener.release()));
        }
        // With video capture: Camera::video(id, ...).
        static Camera video(const char* cameraId, bool imageCapture = true, Key key = {}) {
            return Camera(kiln_remember_video_camera(key, cameraId, imageCapture, true));
        }
        kiln_camera* get() const { return m_C; }
        explicit Camera(kiln_camera* c) : m_C(c) {}
        operator kiln_camera*() const { return m_C; }

    private:
        kiln_camera* m_C;
    };

    class TextFieldState {
    public:
        explicit TextFieldState(kiln_text_field_state* s = nullptr) : m_S(s) {}
        std::string text() const { return kiln_text_field_state_text(m_S); }   // observes
        void set_text(const std::string& t) const { kiln_text_field_state_set_text(m_S, t.c_str()); }
        // edit([](kpp::TextEdit e) { ... }): several changes as one.
        void edit(Callback<kiln_fn_text_edit> f) const { kiln_text_field_state_edit(m_S, f.release()); }
        // Offsets count UTF-16 units, as Compose's do.
        kiln_text_range selection() const { return kiln_text_field_state_selection(m_S); }
        void select(kiln_text_range r) const { kiln_text_field_state_select(m_S, r); }
        std::string selected_text() const { return kiln_text_field_state_selected_text(m_S); }
        // What the keyboard is still composing.
        std::optional<kiln_text_range> composition() const {
            const kiln_text_range* r = kiln_text_field_state_composition(m_S);
            return r ? std::optional(*r) : std::nullopt;
        }
        void clear() const { kiln_text_field_state_clear(m_S); }
        bool can_undo() const { return kiln_text_field_state_can_undo(m_S); }
        bool can_redo() const { return kiln_text_field_state_can_redo(m_S); }
        void undo() const { kiln_text_field_state_undo(m_S); }
        void redo() const { kiln_text_field_state_redo(m_S); }
        void clear_undo_history() const { kiln_text_field_state_clear_undo_history(m_S); }
        operator kiln_text_field_state*() const { return m_S; }
    private:
        kiln_text_field_state* m_S;
    };
    inline TextFieldState remember_text_field_state(const char* initial = "", Key key = {}) {
        return TextFieldState(kiln_remember_text_field_state(key, initial));
    }
    // --- Scrolling, lazy lists, pagers ----------------------------------------------------------

    class ScrollState {
    public:
        explicit ScrollState(kiln_scroll_state* s = nullptr) : m_S(s) {}
        int32_t value() const { return kiln_scroll_state_value(m_S); }
        int32_t max_value() const { return kiln_scroll_state_max_value(m_S); }
        void animate_to(int32_t v, Callback<kiln_fn> done = {}) const { kiln_scroll_state_animate_to(m_S, v, done.release()); }
        void scroll_to(int32_t v) const { kiln_scroll_state_scroll_to(m_S, v, kiln_fn{}); }
        operator kiln_scroll_state*() const { return m_S; }
    private:
        kiln_scroll_state* m_S;
    };
    // rememberNestedScrollInteropConnection: kiln content inside a CoordinatorLayout (or another
    // nested-scrolling parent) scrolls the parent's app bar with it.
    inline const kiln_nested_scroll_connection* remember_nested_scroll_interop_connection(Key key = {}) {
        return kiln_remember_nested_scroll_interop_connection(key);
    }
    inline ScrollState remember_scroll_state(int32_t initial = 0, Key key = {}) { return ScrollState(kiln_remember_scroll_state(key, initial)); }

    class LazyListState {
    public:
        explicit LazyListState(kiln_lazy_list_state* s = nullptr) : m_S(s) {}
        int32_t first_visible_item_index() const { return kiln_lazy_list_state_first_visible_item_index(m_S); }
        int32_t first_visible_item_scroll_offset() const { return kiln_lazy_list_state_first_visible_item_scroll_offset(m_S); }
        bool can_scroll_forward() const { return kiln_lazy_list_state_can_scroll_forward(m_S); }
        bool can_scroll_backward() const { return kiln_lazy_list_state_can_scroll_backward(m_S); }
        void scroll_to_item(int32_t i, int32_t offset = 0) const { kiln_lazy_list_state_scroll_to_item(m_S, i, offset, kiln_fn{}); }
        void animate_scroll_to_item(int32_t i, int32_t offset = 0, Callback<kiln_fn> done = {}) const {
            kiln_lazy_list_state_animate_scroll_to_item(m_S, i, offset, done.release());
        }
        operator kiln_lazy_list_state*() const { return m_S; }
    private:
        kiln_lazy_list_state* m_S;
    };
    inline LazyListState remember_lazy_list_state(int32_t index = 0, int32_t offset = 0, Key key = {}) {
        return LazyListState(kiln_remember_lazy_list_state(key, index, offset));
    }

    class LazyGridState {
    public:
        explicit LazyGridState(kiln_lazy_grid_state* s = nullptr) : m_S(s) {}
        int32_t first_visible_item_index() const { return kiln_lazy_grid_state_first_visible_item_index(m_S); }
        int32_t first_visible_item_scroll_offset() const { return kiln_lazy_grid_state_first_visible_item_scroll_offset(m_S); }
        bool can_scroll_forward() const { return kiln_lazy_grid_state_can_scroll_forward(m_S); }
        bool can_scroll_backward() const { return kiln_lazy_grid_state_can_scroll_backward(m_S); }
        void scroll_to_item(int32_t i, int32_t offset = 0) const { kiln_lazy_grid_state_scroll_to_item(m_S, i, offset, kiln_fn{}); }
        void animate_scroll_to_item(int32_t i, int32_t offset = 0, Callback<kiln_fn> done = {}) const {
            kiln_lazy_grid_state_animate_scroll_to_item(m_S, i, offset, done.release());
        }
        operator kiln_lazy_grid_state*() const { return m_S; }
    private:
        kiln_lazy_grid_state* m_S;
    };
    inline LazyGridState remember_lazy_grid_state(int32_t index = 0, int32_t offset = 0, Key key = {}) {
        return LazyGridState(kiln_remember_lazy_grid_state(key, index, offset));
    }
    class LazyStaggeredGridState {
    public:
        explicit LazyStaggeredGridState(kiln_lazy_staggered_grid_state* s = nullptr) : m_S(s) {}
        int32_t first_visible_item_index() const { return kiln_lazy_staggered_grid_state_first_visible_item_index(m_S); }
        int32_t first_visible_item_scroll_offset() const { return kiln_lazy_staggered_grid_state_first_visible_item_scroll_offset(m_S); }
        bool can_scroll_forward() const { return kiln_lazy_staggered_grid_state_can_scroll_forward(m_S); }
        bool can_scroll_backward() const { return kiln_lazy_staggered_grid_state_can_scroll_backward(m_S); }
        void scroll_to_item(int32_t i, int32_t offset = 0) const { kiln_lazy_staggered_grid_state_scroll_to_item(m_S, i, offset, kiln_fn{}); }
        void animate_scroll_to_item(int32_t i, int32_t offset = 0, Callback<kiln_fn> done = {}) const {
            kiln_lazy_staggered_grid_state_animate_scroll_to_item(m_S, i, offset, done.release());
        }
        operator kiln_lazy_staggered_grid_state*() const { return m_S; }
    private:
        kiln_lazy_staggered_grid_state* m_S;
    };
    inline LazyStaggeredGridState remember_lazy_staggered_grid_state(int32_t index = 0, int32_t offset = 0, Key key = {}) {
        return LazyStaggeredGridState(kiln_remember_lazy_staggered_grid_state(key, index, offset));
    }
    class PagerState {
    public:
        explicit PagerState(kiln_pager_state* s = nullptr) : m_S(s) {}
        int32_t current_page() const { return kiln_pager_state_current_page(m_S); }
        int32_t settled_page() const { return kiln_pager_state_settled_page(m_S); }
        float current_page_offset_fraction() const { return kiln_pager_state_current_page_offset_fraction(m_S); }
        void animate_scroll_to_page(int32_t p, Callback<kiln_fn> done = {}) const { kiln_pager_state_animate_scroll_to_page(m_S, p, done.release()); }
        void scroll_to_page(int32_t p) const { kiln_pager_state_scroll_to_page(m_S, p, kiln_fn{}); }
        operator kiln_pager_state*() const { return m_S; }
    private:
        kiln_pager_state* m_S;
    };
    template<typename F>
    PagerState remember_pager_state(int32_t initialPage, F&& pageCount, Key key = {}) {
        return PagerState(kiln_remember_pager_state(key, initialPage, fn<kiln_fn_count>(std::forward<F>(pageCount))));
    }
    // The same, starting so much of a page further: -0.5 to 0.5.
    template<typename F>
    PagerState remember_pager_state_at(int32_t initialPage, float offsetFraction, F&& pageCount, Key key = {}) {
        return PagerState(kiln_remember_pager_state_at(key, initialPage, offsetFraction, fn<kiln_fn_count>(std::forward<F>(pageCount))));
    }
    // --- Animation ------------------------------------------------------------------------------

    inline float animate_float(float target, const kiln_anim_spec* spec = nullptr, Key key = {}) { return kiln_animate_float(key, target, spec); }
    inline float animate_dp(float target, const kiln_anim_spec* spec = nullptr, Key key = {}) { return kiln_animate_dp(key, target, spec); }
    inline kiln_color animate_color(kiln_color target, const kiln_anim_spec* spec = nullptr, Key key = {}) { return kiln_animate_color(key, target, spec); }
    // MutableTransitionState<Boolean>.
    // kiln_measure_scope_layout with a callable placement.
    template<typename P> kiln_measure_result* measure_layout(kiln_measure_scope* s, int32_t w, int32_t h, P&& place) {
        return kiln_measure_scope_layout(s, w, h, fn<kiln_fn_place>(std::forward<P>(place)));
    }
    // Content from pickers and shares (see kiln_content_open_fd): the bytes, or nullopt.
    inline std::optional<std::vector<uint8_t>> read_content(const char* uri) {
        size_t n = 0;
        uint8_t* p = kiln_content_read(uri, &n);
        if (!p) return std::nullopt;
        std::vector<uint8_t> out(p, p + n);
        kiln_content_free(p);
        return out;
    }
    inline bool write_content(const char* uri, const std::vector<uint8_t>& bytes, const char* mode = "wt") {
        return kiln_content_write(uri, bytes.data(), bytes.size(), mode);
    }
    // Bytes; nothing when its owner does not say.
    inline std::optional<int64_t> content_size(const char* uri) { const int64_t n = kiln_content_size(uri); return n >= 0 ? std::optional(n) : std::nullopt; }
    // Its MIME type.
    inline std::optional<std::string> content_type(const char* uri) { return detail::Opt(kiln_content_type(uri)); }
    // A file descriptor that is yours to close; negative when it cannot be opened. mode: "r", "w", "rw".
    inline int open_content(const char* uri, const char* mode = "r") { return kiln_content_open_fd(uri, mode); }
    // Keeps the access a picker gave, through restarts.
    inline bool take_persistable_content(const char* uri, bool read = true, bool write = false) { return kiln_content_take_persistable(uri, read, write); }
    inline bool release_persistable_content(const char* uri, bool read = true, bool write = false) { return kiln_content_release_persistable(uri, read, write); }
    inline std::string content_display_name(const char* uri) { const char* s = kiln_content_display_name(uri); return s ? s : ""; }

    // The activity's launch intent (NULL off Android) and OnNewIntent; see kiln_activity_intent.
    inline const kiln_intent* activity_intent() { return kiln_activity_intent(); }
    template<typename F> void on_new_intent(F&& f, Key key = {}) { kiln_on_new_intent(key, fn<kiln_fn_intent>(std::forward<F>(f))); }

    // App resources by name (kiln_res_c.h's R_string_app_name...); see kiln_string_resource.
    namespace detail {
        inline kiln_format_arg FormatArgOf(const char* s) { return { KILN_FORMAT_STRING, s, 0, 0 }; }
        inline kiln_format_arg FormatArgOf(const std::string& s) { return { KILN_FORMAT_STRING, s.c_str(), 0, 0 }; }
        template<typename T> requires std::is_integral_v<T> kiln_format_arg FormatArgOf(T v) { return { KILN_FORMAT_INT, nullptr, int64_t(v), 0 }; }
        template<typename T> requires std::is_floating_point_v<T> kiln_format_arg FormatArgOf(T v) { return { KILN_FORMAT_DOUBLE, nullptr, 0, double(v) }; }
        inline std::string Str(const char* s) { return s ? std::string(s) : std::string(); }
    }
    template<typename... A> std::string string_resource(const char* name, const A&... args) {
        const kiln_format_arg a[] = { detail::FormatArgOf(args)..., kiln_format_arg{} };
        return detail::Str(kiln_string_resource(name, a, sizeof...(A)));
    }
    template<typename... A> std::string plural_string_resource(const char* name, int32_t quantity, const A&... args) {
        const kiln_format_arg a[] = { detail::FormatArgOf(args)..., kiln_format_arg{} };
        return detail::Str(kiln_plural_string_resource(name, quantity, a, sizeof...(A)));
    }
    // String.format, in the user's language or another: format_text("%s has %,d notes", name, count).
    template<typename... A> std::string format_text(const char* pattern, const A&... args) {
        const kiln_format_arg a[] = { detail::FormatArgOf(args)..., kiln_format_arg{} };
        return detail::Str(kiln_format_text(pattern, a, sizeof...(A), nullptr));
    }
    template<typename... A> std::string format_text_in(const char* language, const char* pattern, const A&... args) {
        const kiln_format_arg a[] = { detail::FormatArgOf(args)..., kiln_format_arg{} };
        return detail::Str(kiln_format_text(pattern, a, sizeof...(A), language));
    }
    // The app's private directories; see kiln_files_dir.
    inline std::string files_dir() { return detail::Str(kiln_files_dir()); }
    inline std::string cache_dir() { return detail::Str(kiln_cache_dir()); }
    inline std::string no_backup_files_dir() { return detail::Str(kiln_no_backup_files_dir()); }
    inline std::string database_path(const char* name) { return detail::Str(kiln_database_path(name)); }

    // Preferences (DataStore); see kiln_preferences_open. The getters are for content.
    class Preferences {
    public:
        explicit Preferences(const char* name) : m_P(kiln_preferences_open(name)) {}
        bool get(const char* name, bool fallback, Key key = {}) const { return kiln_preferences_bool(key, m_P, name, fallback); }
        int64_t get(const char* name, int64_t fallback, Key key = {}) const { return kiln_preferences_i64(key, m_P, name, fallback); }
        int64_t get(const char* name, int fallback, Key key = {}) const { return kiln_preferences_i64(key, m_P, name, fallback); }
        double get(const char* name, double fallback, Key key = {}) const { return kiln_preferences_f64(key, m_P, name, fallback); }
        std::string get(const char* name, const char* fallback, Key key = {}) const { return detail::Str(kiln_preferences_str(key, m_P, name, fallback)); }
        void set(const char* name, bool v) const { kiln_preferences_set_bool(m_P, name, v); }
        void set(const char* name, int64_t v) const { kiln_preferences_set_i64(m_P, name, v); }
        void set(const char* name, int v) const { kiln_preferences_set_i64(m_P, name, v); }
        void set(const char* name, double v) const { kiln_preferences_set_f64(m_P, name, v); }
        void set(const char* name, const char* v) const { kiln_preferences_set_str(m_P, name, v); }
        void set(const char* name, const std::string& v) const { kiln_preferences_set_str(m_P, name, v.c_str()); }
        void remove(const char* name) const { kiln_preferences_remove(m_P, name); }
        void clear() const { kiln_preferences_clear(m_P); }
    private:
        kiln_preferences* m_P;
    };

    // Secrets at rest; see kiln_secure_store_open.
    class SecureStore {
    public:
        explicit SecureStore(const char* name) : m_S(kiln_secure_store_open(name)) {}
        std::optional<std::string> get(const char* key) const {
            const char* v = kiln_secure_store_get(m_S, key);
            return v ? std::optional<std::string>(v) : std::nullopt;
        }
        void set(const char* key, const std::string& value) const { kiln_secure_store_set(m_S, key, value.c_str()); }
        void remove(const char* key) const { kiln_secure_store_remove(m_S, key); }
        void clear() const { kiln_secure_store_clear(m_S); }
    private:
        kiln_secure_store* m_S;
    };

    // HTTP; see kiln_http_fetch. `done` runs on the main thread with the response (status 0 and
    // an error when there was none).
    struct HttpRequest {
        std::string url;
        std::string method = "GET";
        std::vector<std::pair<std::string, std::string>> headers;
        std::string body;
        std::string body_file, response_file;
        int connect_timeout_ms = 0, read_timeout_ms = 0;   // 0: 10 s; negative: no limit
        bool follow_redirects = true;
    };
    struct HttpResponse {
        int status = 0;
        std::string status_text, url, body, error;
        const kiln_http_response* raw = nullptr;   // during the callback
        bool ok() const { return status >= 200 && status < 300; }
        std::string header(const char* name) const { return raw ? detail::Str(kiln_http_response_header(raw, name)) : std::string(); }
    };
    template<typename F>
    uint64_t http_fetch(const HttpRequest& request, F&& done) {
        std::vector<const char*> headers;
        for (const auto& [name, value] : request.headers) { headers.push_back(name.c_str()); headers.push_back(value.c_str()); }
        kiln_http_request r{};
        r.size = sizeof r;
        r.url = request.url.c_str();
        r.method = request.method.c_str();
        r.headers = headers.data();
        r.header_count = request.headers.size();
        r.body = request.body.data();
        r.body_size = request.body.size();
        r.body_file = request.body_file.empty() ? nullptr : request.body_file.c_str();
        r.response_file = request.response_file.empty() ? nullptr : request.response_file.c_str();
        r.connect_timeout_ms = request.connect_timeout_ms;
        r.read_timeout_ms = request.read_timeout_ms;
        r.no_redirects = !request.follow_redirects;
        return kiln_http_fetch(&r, fn<kiln_fn_http>([done = std::forward<F>(done)](const kiln_http_response* c) mutable {
            HttpResponse out;
            out.status = c->status;
            out.status_text = detail::Nz(c->status_text);
            out.url = detail::Nz(c->url);
            out.body.assign(c->body ? c->body : "", c->body_size);
            out.error = detail::Nz(c->error);
            out.raw = c;
            done(out);
        }));
    }
    inline void http_cancel(uint64_t request) { kiln_http_cancel(request); }
    // See kiln_share.
    inline bool share(const std::string& text, const std::string& subject = {}, const std::vector<std::string>& streams = {},
                      const std::string& mimeType = {}, const char* chooserTitle = nullptr) {
        std::vector<const char*> s;
        for (const auto& u : streams) s.push_back(u.c_str());
        return kiln_share(text.c_str(), subject.c_str(), s.data(), s.size(), mimeType.c_str(), chooserTitle);
    }
    inline bool open_uri(const std::string& uri) { return kiln_open_uri(uri.c_str()); }
    // See kiln_set_application_locales: "de-DE", "fr-CA,fr", or "" for the system's.
    inline void set_application_locales(const std::string& tags) { kiln_set_application_locales(tags.c_str()); }
    inline std::string get_application_locales() {
        const char* t = kiln_get_application_locales();
        return t ? t : "";
    }
    // See kiln_set_default_night_mode.
    inline void set_default_night_mode(kiln_night_mode mode) { kiln_set_default_night_mode(mode); }
    inline kiln_night_mode get_default_night_mode() { return kiln_get_default_night_mode(); }
    // Whether the app shows in dark colours now; observes.
    inline bool is_system_in_dark_theme() { return kiln_is_system_in_dark_theme(); }
    // See kiln_get_uri_for_file; empty for a file outside the app's folders.
    inline std::string get_uri_for_file(const std::string& path, const std::string& displayName = {}) {
        const char* u = kiln_get_uri_for_file(path.c_str(), displayName.c_str());
        return u ? u : "";
    }
    inline bool should_show_permission_rationale(const char* permission) { return kiln_should_show_permission_rationale(permission); }

    // See kiln_launch_custom_tab and kiln_set_dynamic_shortcuts.
    inline bool launch_custom_tab(const std::string& url, kiln_color toolbarColor = KILN_COLOR_UNSPECIFIED, bool showTitle = false) {
        return kiln_launch_custom_tab(url.c_str(), toolbarColor, showTitle);
    }
    inline bool set_dynamic_shortcuts(const std::vector<kiln_shortcut>& shortcuts) { return kiln_set_dynamic_shortcuts(shortcuts.data(), shortcuts.size()); }
    inline void remove_all_dynamic_shortcuts() { kiln_remove_all_dynamic_shortcuts(); }
    inline void report_shortcut_used(const char* id) { kiln_report_shortcut_used(id); }

    // Notifications; see kiln_notify.
    inline bool create_notification_channel(const char* id, const char* name, int32_t importance = 3) { return kiln_create_notification_channel(id, name, importance); }
    inline bool notify(int32_t id, const char* channel, const std::string& title, const std::string& text, const std::string& data = {}) {
        return kiln_notify(id, channel, title.c_str(), text.c_str(), data.c_str());
    }
    // Whether the user lets the app show notifications.
    inline bool notifications_enabled() { return kiln_notifications_enabled(); }
    inline void cancel_notification(int32_t id) { kiln_cancel_notification(id); }

    // Device; see kiln_vibrate_waveform and the calls after it.
    inline bool vibrate(const std::vector<int64_t>& timingsMs, const std::vector<int32_t>& amplitudes = {}, int32_t repeat = -1) {
        return kiln_vibrate_waveform(timingsMs.data(), amplitudes.empty() ? nullptr : amplitudes.data(), timingsMs.size(), repeat);
    }
    template<typename F> uint64_t sensor_listen(int32_t type, int32_t periodUs, F&& f) { return kiln_sensor_listen(type, periodUs, fn<kiln_fn_sensor>(std::forward<F>(f))); }
    inline bool has_sensor(int32_t type) { return kiln_has_sensor(type); }
    // One of VibrationEffect's: 0 click, 1 double click, 2 tick, 5 heavy click.
    inline bool vibrate_predefined(int32_t effect) { return kiln_vibrate_predefined(effect); }
    inline void cancel_vibration() { kiln_cancel_vibration(); }
    // Latitude and longitude, when one is known.
    inline std::optional<std::pair<double, double>> last_known_location() {
        std::pair<double, double> at;
        return kiln_last_known_location(&at.first, &at.second) ? std::optional(at) : std::nullopt;
    }
    // BiometricManager.canAuthenticate: 0 when it can. authenticators: 15 strong, 255 strong or weak.
    inline int32_t can_authenticate(int32_t authenticators = 255) { return kiln_can_authenticate(authenticators); }
    inline void sensor_stop(uint64_t id) { kiln_sensor_stop(id); }
    template<typename F> void current_location(F&& f) { kiln_current_location(fn<kiln_fn_location>(std::forward<F>(f))); }
    template<typename F> void authenticate(const char* title, F&& f, int32_t authenticators = 0) {
        kiln_authenticate(title, nullptr, nullptr, authenticators, fn<kiln_fn_biometric>(std::forward<F>(f)));
    }

    // A worker's answer: complete() it once, from any thread.
    class WorkDone {
    public:
        WorkDone(kiln_work_done* d) : m_D(d) {}
        operator kiln_work_done*() const { return m_D; }
        void complete(kiln_work_result result = KILN_WORK_SUCCESS) const { kiln_work_complete(m_D, result); }
    private:
        kiln_work_done* m_D;
    };
    // Background work; see kiln_work_enqueue. f(name, input, attempt, WorkDone).
    template<typename F> void register_worker(const char* name, F&& f) {
        kiln_work_register_worker(name, fn<kiln_fn_worker>(std::forward<F>(f)));
    }
    inline void enqueue_work(const char* name, const kiln_work_request& request, bool keepExisting = false) {
        kiln_work_enqueue(name, &request, keepExisting);
    }
    inline void cancel_all_work() { kiln_work_cancel_all(); }
    inline bool work_is_scheduled(const char* name) { return kiln_work_is_scheduled(name); }
    inline void cancel_work(const char* name) { kiln_work_cancel(name); }

    // Alarms at a time; see kiln_alarm_schedule. f(name, payload, triggerAtMs) runs when it goes off.
    template<typename F> void register_alarm_handler(const char* name, F&& f) {
        kiln_alarm_register_handler(name, fn<kiln_fn_alarm>(std::forward<F>(f)));
    }
    inline bool schedule_alarm(const char* name, int64_t triggerAtMs, const char* payload = nullptr,
                               kiln_alarm_kind kind = KILN_ALARM_EXACT_WHILE_IDLE) {
        kiln_alarm a{};
        a.name = name;
        a.trigger_at_ms = triggerAtMs;
        a.kind = kind;
        a.payload = payload;
        return kiln_alarm_schedule(&a);
    }
    inline bool can_schedule_exact_alarms() { return kiln_alarm_can_schedule_exact(); }
    inline void open_exact_alarm_settings() { kiln_alarm_open_exact_settings(); }
    inline void cancel_alarm(const char* name) { kiln_alarm_cancel(name); }
    inline bool alarm_pending(const char* name) { return kiln_alarm_is_pending(name); }

    // See kiln_keep_splash_screen.
    inline void keep_splash_screen(bool keep) { kiln_keep_splash_screen(keep); }

    // Runs f once on the main thread, from any thread; see kiln_post.
    template<typename F> void post(F&& f) { kiln_post(fn<kiln_fn>(std::forward<F>(f))); }

    // Logging; see kiln_log. Messages below info are kept only for enabled tags.
    inline void log(kiln_log_level level, const char* tag, const std::string& message) {
        if (kiln_log_is_loggable(level, tag)) kiln_log(level, tag, message.c_str());
    }
    inline void log_info(const char* tag, const std::string& message) { log(KILN_LOG_INFO, tag, message); }
    inline void log_warn(const char* tag, const std::string& message) { log(KILN_LOG_WARN, tag, message); }
    inline void log_error(const char* tag, const std::string& message) { log(KILN_LOG_ERROR, tag, message); }
    inline void log_debug(const char* tag, const std::string& message) { log(KILN_LOG_DEBUG, tag, message); }

    // A number over time in a system trace.
    inline void trace_counter(const char* name, int64_t value) { kiln_trace_counter(name, value); }
    inline bool trace_enabled() { return kiln_trace_enabled(); }
    // A section that may end on another thread; the cookie tells those of one name apart.
    inline void trace_async_begin(const char* name, int32_t cookie) { kiln_trace_async_begin(name, cookie); }
    inline void trace_async_end(const char* name, int32_t cookie) { kiln_trace_async_end(name, cookie); }
    // A trace section for the scope (kiln_trace_begin / kiln_trace_end).
    class TraceSection {
    public:
        explicit TraceSection(const char* name) { kiln_trace_begin(name); }
        ~TraceSection() { kiln_trace_end(); }
        TraceSection(const TraceSection&) = delete;
        TraceSection& operator=(const TraceSection&) = delete;
    };

    // See kiln_enter_picture_in_picture.
    inline bool enter_picture_in_picture(int32_t aspectWidth = 0, int32_t aspectHeight = 0) { return kiln_enter_picture_in_picture(aspectWidth, aspectHeight); }
    inline bool set_picture_in_picture_params(int32_t aspectWidth, int32_t aspectHeight, bool autoEnter) {
        return kiln_set_picture_in_picture_params(aspectWidth, aspectHeight, autoEnter);
    }
    inline bool is_in_picture_in_picture() { return kiln_is_in_picture_in_picture(); }
    inline void set_requested_orientation(int32_t orientation) { kiln_set_requested_orientation(orientation); }
    inline bool network_connected(Key key = {}) { return kiln_network_connected(key); }

    inline std::vector<std::string> string_array_resource(const char* name) {
        std::vector<std::string> out;
        for (size_t i = 0, n = kiln_string_array_resource_size(name); i < n; ++i) out.push_back(detail::Str(kiln_string_array_resource(name, i)));
        return out;
    }
    inline std::vector<int32_t> integer_array_resource(const char* name) {
        std::vector<int32_t> out(kiln_integer_array_resource_size(name));
        for (size_t i = 0; i < out.size(); ++i) out[i] = kiln_integer_array_resource(name, i);
        return out;
    }
    inline kiln_color color_resource(const char* name) { kiln_color c = KILN_COLOR_UNSPECIFIED; kiln_color_resource(name, &c); return c; }
    inline float dimension_resource(const char* name) { float d = 0; kiln_dimension_resource(name, &d); return d; }
    inline int32_t integer_resource(const char* name) { int32_t v = 0; kiln_integer_resource(name, &v); return v; }
    inline bool bool_resource(const char* name) { bool v = false; kiln_bool_resource(name, &v); return v; }

    // A path owned by this object.
    class Path {
    public:
        Path() : m_P(kiln_path_new()) {}
        ~Path() { kiln_path_free(m_P); }
        Path(const Path& o) : m_P(kiln_path_copy(o.m_P)) {}
        Path(Path&& o) noexcept : m_P(std::exchange(o.m_P, nullptr)) {}
        Path& operator=(Path o) noexcept { std::swap(m_P, o.m_P); return *this; }
        // The `d` of an SVG path: "M10 10h80v80z".
        static Path from_svg(const char* data) { Path p(nullptr); p.m_P = kiln_path_from_svg(data); return p; }
        Path& move_to(float x, float y) { kiln_path_move_to(m_P, x, y); return *this; }
        Path& line_to(float x, float y) { kiln_path_line_to(m_P, x, y); return *this; }
        Path& quadratic_to(float x1, float y1, float x2, float y2) { kiln_path_quadratic_to(m_P, x1, y1, x2, y2); return *this; }
        Path& cubic_to(float x1, float y1, float x2, float y2, float x3, float y3) { kiln_path_cubic_to(m_P, x1, y1, x2, y2, x3, y3); return *this; }
        Path& add_rect(kiln_rect r) { kiln_path_add_rect(m_P, r); return *this; }
        Path& add_oval(kiln_rect r) { kiln_path_add_oval(m_P, r); return *this; }
        Path& add_round_rect(kiln_rect r, float radius) { kiln_path_add_round_rect(m_P, r, radius); return *this; }
        // Part of an oval: degrees, clockwise from the right. move_there starts a new part of the
        // path; without it a line leads there.
        Path& arc_to(kiln_rect oval, float start, float sweep, bool move_there = false) { kiln_path_arc_to(m_P, oval, start, sweep, move_there); return *this; }
        // Empty again.
        Path& reset() { kiln_path_reset(m_P); return *this; }
        Path& close() { kiln_path_close(m_P); return *this; }
        // A radius across and one down for each corner.
        Path& add_round_rect_corners(kiln_rect r, kiln_offset top_left, kiln_offset top_right, kiln_offset bottom_right, kiln_offset bottom_left) {
            kiln_path_add_round_rect_corners(m_P, r, top_left, top_right, bottom_right, bottom_left); return *this;
        }
        // A part of its own, joined to nothing.
        Path& add_arc(kiln_rect oval, float start, float sweep) { kiln_path_add_arc(m_P, oval, start, sweep); return *this; }
        Path& add_path(const Path& other, float dx = 0, float dy = 0) { kiln_path_add_path(m_P, other.m_P, { dx, dy }); return *this; }
        // weight 1: a parabola, less: an ellipse, more: a hyperbola.
        Path& conic_to(float x1, float y1, float x2, float y2, float weight) { kiln_path_conic_to(m_P, x1, y1, x2, y2, weight); return *this; }
        // From where the path is now.
        Path& relative_move_to(float dx, float dy) { kiln_path_relative_move_to(m_P, dx, dy); return *this; }
        Path& relative_line_to(float dx, float dy) { kiln_path_relative_line_to(m_P, dx, dy); return *this; }
        Path& relative_quadratic_to(float dx1, float dy1, float dx2, float dy2) { kiln_path_relative_quadratic_to(m_P, dx1, dy1, dx2, dy2); return *this; }
        Path& relative_cubic_to(float dx1, float dy1, float dx2, float dy2, float dx3, float dy3) {
            kiln_path_relative_cubic_to(m_P, dx1, dy1, dx2, dy2, dx3, dy3); return *this;
        }
        // What counts as inside where the path crosses itself: every other part instead of all.
        Path& even_odd(bool on = true) { kiln_path_set_fill(m_P, on ? KILN_PATH_FILL_EVEN_ODD : KILN_PATH_FILL_NON_ZERO); return *this; }
        Path& translate(float dx, float dy) { kiln_path_translate(m_P, dx, dy); return *this; }
        // x' = a x + c y + e, y' = b x + d y + f.
        Path& transform(float a, float b, float c, float d, float e, float f) { kiln_path_transform(m_P, a, b, c, d, e, f); return *this; }
        // The path becomes what the two make together; false: it could not be done, and nothing changed.
        bool combine(const Path& other, kiln_path_operation op) { return kiln_path_combine(m_P, other.m_P, op); }
        bool is_empty() const { return kiln_path_is_empty(m_P); }
        bool is_convex() const { return kiln_path_is_convex(m_P); }
        // Around all its points, those that only bend it included.
        kiln_rect bounds() const { return kiln_path_bounds(m_P); }
        operator const kiln_path*() const { return m_P; }
        operator kiln_path*() { return m_P; }
    private:
        explicit Path(std::nullptr_t) : m_P(nullptr) {}
        kiln_path* m_P;
    };
    namespace shapes {
        // A shape of your own: build(path, size, rtl) adds its outline, for an element of this size (px).
        template<typename F> Shape path(F build) {
            return Shape::made([&] { return kiln_shape_path(fn<kiln_fn_shape_path>([build = std::move(build)](kiln_path* out, kiln_size size, bool rtl) mutable {
                Path p;
                build(p, size, rtl);
                kiln_path_assign(out, p);
            })); });
        }
    }

    // Places along a path, by how far along (px). It measures one part (contour) of the path at a
    // time, the first one at first. Of the path as it was.
    class PathMeasure {
    public:
        explicit PathMeasure(const Path& path, bool force_closed = false) : m_M(kiln_path_measure_new(path, force_closed)) {}
        ~PathMeasure() { kiln_path_measure_free(m_M); }
        PathMeasure(const PathMeasure&) = delete;
        PathMeasure& operator=(const PathMeasure&) = delete;
        bool next_contour() { return kiln_path_measure_next_contour(m_M); }   // false: that was the last
        float length() const { return kiln_path_measure_length(m_M); }
        bool is_closed() const { return kiln_path_measure_is_closed(m_M); }
        kiln_offset position(float distance) const { return kiln_path_measure_position(m_M, distance); }
        kiln_offset tangent(float distance) const { return kiln_path_measure_tangent(m_M, distance); }   // the way it goes there, 1 long
        // Adds the part between two distances to another path; false: there is none.
        bool segment(float start, float stop, Path& into, bool start_with_move_to = true) const {
            return kiln_path_measure_segment(m_M, start, stop, into, start_with_move_to);
        }
    private:
        kiln_path_measure* m_M;
    };

    // One of kiln's objects (a brush, a path effect, a curve) kept for longer than the callback that
    // made it: what a drawing prepares once, or an app has for good.
    template<typename T> struct KeptBy;
    template<typename T>
    class Kept {
    public:
        Kept() = default;
        explicit Kept(const T* p) : m_P(KeptBy<T>::keep(p)) {}
        Kept(const Kept& o) : Kept(static_cast<const T*>(o.m_P)) {}
        Kept(Kept&& o) noexcept : m_P(std::exchange(o.m_P, nullptr)) {}
        Kept& operator=(Kept o) noexcept { std::swap(m_P, o.m_P); return *this; }
        ~Kept() { KeptBy<T>::free(m_P); }
        operator T*() const { return m_P; }
    private:
        T* m_P = nullptr;
    };

    // FocusRequester: request_focus moves focus to the focusable after .focus_requester(r).
    class FocusRequester {
    public:
        explicit FocusRequester(kiln_focus_requester* r = nullptr) : m_R(r) {}
        bool request_focus() const { return kiln_focus_requester_request_focus(m_R); }
        operator kiln_focus_requester*() const { return m_R; }
    private:
        kiln_focus_requester* m_R;
    };
    inline FocusRequester remember_focus_requester(Key key = {}) { return FocusRequester(kiln_remember_focus_requester(key)); }
    inline void clear_focus(bool force = false) { kiln_clear_focus(force); }

    class TransitionState {
    public:
        explicit TransitionState(kiln_transition_state* s = nullptr) : m_S(s) {}
        bool current() const { return kiln_transition_state_current(m_S); }
        bool target() const { return kiln_transition_state_target(m_S); }
        void set_target(bool t) const { kiln_transition_state_set_target(m_S, t); }
        bool is_idle() const { return kiln_transition_state_is_idle(m_S); }
        operator kiln_transition_state*() const { return m_S; }
    private:
        kiln_transition_state* m_S;
    };
    inline TransitionState remember_transition_state(bool initial, Key key = {}) { return TransitionState(kiln_remember_transition_state(key, initial)); }
    // --- Interaction sources --------------------------------------------------------------------

    class InteractionSource {
    public:
        explicit InteractionSource(kiln_interaction_source* s = nullptr) : m_S(s) {}
        bool is_pressed() const { return kiln_interaction_source_is_pressed(m_S); }
        bool is_hovered() const { return kiln_interaction_source_is_hovered(m_S); }
        bool is_focused() const { return kiln_interaction_source_is_focused(m_S); }
        bool is_dragged() const { return kiln_interaction_source_is_dragged(m_S); }
        operator kiln_interaction_source*() const { return m_S; }
    private:
        kiln_interaction_source* m_S;
    };
    inline InteractionSource remember_interaction_source(Key key = {}) { return InteractionSource(kiln_remember_interaction_source(key)); }

    // --- App ------------------------------------------------------------------------------------

    inline void set_content(kiln_app* app, Callback<kiln_fn> content) { kiln_app_set_content(app, content.release()); }

    // --- Volition (debug builds answer it; see kiln.h) -----------------------------------------

    class VolitionFields {
    public:
        explicit VolitionFields(kiln_volition_fields* f) : m_F(f) {}
        void string(const std::string& key, const std::string& value) { kiln_volition_field_string(m_F, key.c_str(), value.c_str()); }
        void number(const std::string& key, double value) { kiln_volition_field_number(m_F, key.c_str(), value); }
        void boolean(const std::string& key, bool value) { kiln_volition_field_bool(m_F, key.c_str(), value); }
        void strings(const std::string& key, const std::vector<std::string>& values) {
            std::vector<const char*> p;
            for (const auto& v : values) p.push_back(v.c_str());
            kiln_volition_field_strings(m_F, key.c_str(), p.data(), p.size());
        }
    private:
        kiln_volition_fields* m_F;
    };

    struct VolitionAdapter {
        std::function<void(VolitionFields&)> state;                 // `where` fields
        std::function<std::vector<std::string>()> destinations;     // "name:<argument>  what it does"
        // `go name[:argument]`: the answer, or nothing when `name` is not a destination here.
        std::function<std::optional<std::string>(const std::string& name, const std::optional<std::string>& argument)> go;
    };

    // Registered while it lives (move-only).
    class VolitionRegistration {
    public:
        VolitionRegistration() = default;
        explicit VolitionRegistration(kiln_volition_registration* r) : m_R(r) {}
        VolitionRegistration(VolitionRegistration&& o) noexcept : m_R(o.m_R) { o.m_R = nullptr; }
        VolitionRegistration& operator=(VolitionRegistration&& o) noexcept { std::swap(m_R, o.m_R); return *this; }
        ~VolitionRegistration() { if (m_R) kiln_volition_unregister(m_R); }
    private:
        kiln_volition_registration* m_R = nullptr;
    };

    inline VolitionRegistration volition_register(VolitionAdapter adapter) {
        kiln_volition_adapter a;
        kiln_volition_adapter_init(&a);
        if (adapter.state)
            a.state = fn<kiln_fn_volition_state>([f = std::move(adapter.state)](kiln_volition_fields* fields) { VolitionFields v(fields); f(v); });
        if (adapter.destinations)
            a.destinations = fn<kiln_fn_volition_lines>([f = std::move(adapter.destinations)](kiln_volition_lines* lines) {
                for (const auto& line : f()) kiln_volition_line(lines, line.c_str());
            });
        if (adapter.go)
            a.go = fn<kiln_fn_volition_go>([f = std::move(adapter.go), answer = std::string()](const char* name, const char* argument) mutable -> const char* {
                auto r = f(name, argument ? std::optional<std::string>(argument) : std::nullopt);
                if (!r) return nullptr;
                answer = std::move(*r);   // kiln copies it before the next call
                return answer.c_str();
            });
        return VolitionRegistration(kiln_volition_register(&a));
    }

}

#include <kiln/kilnpp_scopes.hpp>
#include <kiln/kilnpp_elements.hpp>
#include <kiln/kiln_base.hpp>

namespace kpp {

    // What `make(SavedTexts)` gave the first time, kept while the screen is there: through a change of
    // configuration, and when its content leaves and comes back. `name` is its own within the screen.
    // The SavedTexts also come back when the system ended the app in the background.
    template<typename T, typename F>
    std::shared_ptr<T> view_model(const std::string& name, F make, Key key = {}) {
        // Two screens may use one name for different types: the type is part of it.
        const int64_t p = remember_view_model(name + ":" + __PRETTY_FUNCTION__, [make = std::move(make)](SavedTexts saved) mutable -> int64_t {
            return int64_t(reinterpret_cast<intptr_t>(new std::shared_ptr<T>(std::make_shared<T>(make(saved)))));
        }, [](int64_t held) { delete reinterpret_cast<std::shared_ptr<T>*>(intptr_t(held)); }, key);
        return *reinterpret_cast<std::shared_ptr<T>*>(intptr_t(p));
    }

}
