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
#define KILNPP_HPP

#include <kiln/kiln.h>
#include <kiln/kiln_base.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdlib>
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
        // How many hold a callable: the calls it was given to, and the settings it is in.
        struct Counted { std::atomic<int> holders{ 1 }; };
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
            // A text that is not there is null in C: a callable that takes a std::string or a string_view gets "".
            struct Pointer { operator const char*() const; };
            template<size_t I, size_t... J>
            static constexpr bool TakesPointer(std::index_sequence<J...>) {
                return std::is_invocable_v<H&, std::conditional_t<J == I, Pointer, std::tuple_element_t<J, std::tuple<A...>>>...>;
            }
            // Takes them all, or all but the last, which is where kiln wants the answer.
            static constexpr bool Takes = std::is_invocable_v<H&, A...>;
            template<size_t... I> static constexpr bool TakesFirst(std::index_sequence<I...>) {
                using All = std::tuple<A...>;
                if constexpr (!std::is_pointer_v<std::tuple_element_t<sizeof...(I), All>> || !std::is_invocable_v<H&, std::tuple_element_t<I, All>...>) return false;
                else return !std::is_void_v<std::invoke_result_t<H&, std::tuple_element_t<I, All>...>>;
            }
            static constexpr bool Answers = [] {
                if constexpr (std::is_void_v<R> && !Takes && sizeof...(A) > 0) return TakesFirst(std::make_index_sequence<sizeof...(A) - 1>{});
                return false;
            }();
            static constexpr size_t Given = sizeof...(A) - (sizeof...(A) && !std::is_invocable_v<H&, A...>);
            template<size_t I, typename T> static void Text(T& a) {
                // Not asked of a generic lambda, whose body would have to compile for it.
                if constexpr (std::is_same_v<T, const char*> && I < Given && (!std::is_class_v<H> || requires { &H::operator(); }))
                    if constexpr (!TakesPointer<I>(std::make_index_sequence<Given>{}))
                        if (!a) a = "";
            }
            static R call(void* user, A... a) {
                static_assert(Takes || Answers, "this function takes other parameters than the callback it is given for");
                [&]<size_t... I>(std::index_sequence<I...>) { (Text<I>(a), ...); }(std::index_sequence_for<A...>{});
                auto& h = *static_cast<Held*>(user);
                if constexpr (Owns) {
                    h.last.emplace(h.f(a...));
                    if constexpr (requires { h.last->c_str(); }) return h.last->c_str();
                    else if constexpr (requires { static_cast<R>(*h.last); }) return static_cast<R>(*h.last);
                    else if constexpr (requires { R(&*h.last); }) return &*h.last;           // the C struct itself
                    else return *h.last ? R(&**h.last) : nullptr;                            // or nothing
                } else if constexpr (!Takes && !Answers) {
                    std::abort();   // said above: without the errors that follow from it
                } else if constexpr (Answers) {
                    Give(h, std::tuple<A...>(a...), std::make_index_sequence<sizeof...(A) - 1>{});
                } else if constexpr (std::is_void_v<R> && requires { h.f(a...).kept(); *std::get<sizeof...(A) - 1>(std::tuple<A...>(a...)) = h.f(a...).c(); }) {
                    auto r = h.f(a...);          // the struct it was given, with its settings
                    *std::get<sizeof...(A) - 1>(std::tuple<A...>(a...)) = r.c();
                    h.keep = r.kept();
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
            template<bool O, typename Dummy = void> struct HeldOf : Counted { H f; std::shared_ptr<void> keep; };
            template<typename Dummy> struct HeldOf<true, Dummy> : Counted { H f; std::optional<std::invoke_result_t<H&, A...>> last; };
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
    CFn fn(F&& f, detail::Counted** counted = nullptr) {
        using H = std::decay_t<F>;
        CFn out{};
        using T = detail::Trampoline<decltype(out.call), H>;
        auto* held = new typename T::Held{ {}, std::forward<F>(f), {} };
        if (counted) *counted = held;
        out.user = held;
        out.call = &T::call;
        out.drop = [](void* u) {
            auto* h = static_cast<typename T::Held*>(u);
            if (h->holders.fetch_sub(1, std::memory_order_acq_rel) == 1) delete h;
        };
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
        Callback(F&& f) : m_Fn(fn<CFn>(std::forward<F>(f), &m_Counted)) {}
        Callback(Callback&& o) noexcept : m_Counted(o.m_Counted), m_Fn(o.m_Fn) { o.m_Fn = CFn{}; o.m_Counted = nullptr; }
        Callback(const Callback&) = delete;
        Callback& operator=(const Callback&) = delete;
        Callback& operator=(Callback&& o) noexcept { std::swap(m_Fn, o.m_Fn); std::swap(m_Counted, o.m_Counted); return *this; }
        explicit operator bool() const { return m_Fn.call != nullptr; }
        ~Callback() { if (m_Fn.drop) m_Fn.drop(m_Fn.user); }
        // Hands the callback to kiln (once).
        CFn release() { CFn f = m_Fn; m_Fn = CFn{}; m_Counted = nullptr; return f; }
        // Its count, for settings that hand it over more than once; null when nothing is to be dropped.
        detail::Counted* counted() {
            if (!m_Counted && m_Fn.drop) *this = Callback(Raw{ std::shared_ptr<void>(m_Fn.user, m_Fn.drop), std::exchange(m_Fn, CFn{}) });
            return m_Counted;
        }
    private:
        // One made for C, which has no count.
        struct Raw {
            std::shared_ptr<void> user;
            CFn fn;
            template<typename... A> auto operator()(A... a) { return fn.call(fn.user, a...); }
        };
        detail::Counted* m_Counted = nullptr;   // before m_Fn, whose making sets it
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
        Key(int v) : k(kiln_key_i64(v)) {}
        Key(int64_t v) : k(kiln_key_i64(v)) {}
        Key(const char* s) : k(kiln_key_text(s)) {}
        Key(const std::string& s) : k(kiln_key_text(s.c_str())) {}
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
        using C = T;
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
        inline Shape polygon(const kiln_rounded_polygon* p, int32_t startAngle = 0) { return Shape::made([&] { return kiln_shape_polygon(p, startAngle); }); }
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
        const T& get() const { kiln_state_i64_value(m_S->version); return m_S->value; }   // observes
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
        int64_t get() const { return kiln_state_i64_value(m_S); }   // observes
        void set(int64_t v) const { kiln_state_i64_set(m_S, v); }
        void free() const { kiln_state_i64_free(m_S); }   // one of state_for_app
        kiln_state_i64* handle() const { return m_S; }
    private:
        kiln_state_i64* m_S;
    };
    template<> class State<double> {
    public:
        explicit State(kiln_state_f64* s = nullptr) : m_S(s) {}
        double get() const { return kiln_state_f64_value(m_S); }
        void set(double v) const { kiln_state_f64_set(m_S, v); }
        void free() const { kiln_state_f64_free(m_S); }   // one of state_for_app
        kiln_state_f64* handle() const { return m_S; }
    private:
        kiln_state_f64* m_S;
    };
    template<> class State<bool> {
    public:
        explicit State(kiln_state_i64* s = nullptr) : m_S(s) {}
        bool get() const { return kiln_state_i64_value(m_S) != 0; }
        void set(bool v) const { kiln_state_i64_set(m_S, v ? 1 : 0); }
        void toggle() const { set(!get()); }
        void free() const { kiln_state_i64_free(m_S); }   // one of state_for_app
        kiln_state_i64* handle() const { return m_S; }
    private:
        kiln_state_i64* m_S;
    };
    template<> class State<std::string> {
    public:
        explicit State(kiln_state_text* s = nullptr) : m_S(s) {}
        std::string get() const { return kiln_state_text_value(m_S); }
        void set(const std::string& v) const { kiln_state_text_set(m_S, v.c_str()); }
        void free() const { kiln_state_text_free(m_S); }   // one of state_for_app
        kiln_state_text* handle() const { return m_S; }
    private:
        kiln_state_text* m_S;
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
        else if constexpr (std::is_convertible_v<T, std::string>) return State<std::string>(kiln_remember_state_text(key, std::string(initial).c_str()));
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
        else if constexpr (std::is_convertible_v<T, std::string>) return State<std::string>(kiln_state_text_new(std::string(initial).c_str()));
        else return State<T>(new typename State<T>::Shared(initial));
    }
    inline State<std::string> remember_state(const char* initial, Key key = {}) { return State<std::string>(kiln_remember_state_text(key, initial)); }
    // rememberSaveable: survives the activity being recreated.
    template<typename T>
    StateOf<T> remember_saveable(const T& initial, Key key = {}) {
        if constexpr (std::is_same_v<T, bool>) return State<bool>(kiln_remember_saveable_i64(key, initial ? 1 : 0));
        else if constexpr (std::is_integral_v<T>) return State<int64_t>(kiln_remember_saveable_i64(key, int64_t(initial)));
        else if constexpr (std::is_floating_point_v<T>) return State<double>(kiln_remember_saveable_f64(key, double(initial)));
        else return State<std::string>(kiln_remember_saveable_text(key, std::string(initial).c_str()));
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
        const auto saved = detail::Opt(kiln_remember_saved_text(key, fn<kiln_fn_to_text>([&slot, save] { return std::string(save(slot.shared->value)); })));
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
        struct Made { std::optional<T> value; int64_t changes = 0; kiln_derived_i64* number = nullptr; };
        explicit Derived(Made* m) : m_M(m) {}
        const T& get() const { kiln_derived_i64_value(m_M->number); return *m_M->value; }   // observes
    private:
        Made* m_M;
    };
    template<typename F>
    auto remember_derived(F compute, Key input = Key(0), Key key = {}) {
        using T = std::decay_t<decltype(compute())>;
        using Made = typename Derived<T>::Made;
        auto& made = *remember<std::shared_ptr<Made>>([] { return std::make_shared<Made>(); }, {}, key);
        made.number = kiln_remember_derived_i64(key, input, fn<kiln_fn_to_i64>([made = &made, compute]() mutable {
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
        kiln_on_i64_change(key, input, fn<kiln_fn_to_i64>([last, read]() mutable {
            T next = read();
            if (!last->value || !(*last->value == next)) { last->value = std::move(next); ++last->changes; }
            return last->changes;
        }), fn<kiln_fn_i64>([last, changed](int64_t) mutable { changed(*last->value); }));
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
            kiln_with_local(key, m_L, { new T(std::move(value)),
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
        template<typename F> void delay(int64_t ms, F&& next) const { kiln_task_delay(m_T, ms, fn<kiln_fn_task>(Adapt(std::forward<F>(next)))); }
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
    // A task of the app's own, from outside content or to outlive it; see kiln_task_start.
    template<typename F>
    std::int64_t task_start(F&& start) { return kiln_task_start(fn<kiln_fn_task>([s = std::forward<F>(start)](kiln_task* t) mutable { s(Task(t)); })); }
    inline void task_stop(std::int64_t id) { kiln_task_stop(id); }

    inline bool permission_is_granted(const char* permission) { return kiln_permission_is_granted(permission); }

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
        int32_t first_visible_index() const { return kiln_lazy_list_state_first_visible_index(m_S); }
        int32_t first_visible_offset() const { return kiln_lazy_list_state_first_visible_offset(m_S); }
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
        int32_t first_visible_index() const { return kiln_lazy_grid_state_first_visible_index(m_S); }
        int32_t first_visible_offset() const { return kiln_lazy_grid_state_first_visible_offset(m_S); }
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
    class StaggeredGridState {
    public:
        explicit StaggeredGridState(kiln_staggered_grid_state* s = nullptr) : m_S(s) {}
        int32_t first_visible_index() const { return kiln_staggered_grid_state_first_visible_index(m_S); }
        int32_t first_visible_offset() const { return kiln_staggered_grid_state_first_visible_offset(m_S); }
        bool can_scroll_forward() const { return kiln_staggered_grid_state_can_scroll_forward(m_S); }
        bool can_scroll_backward() const { return kiln_staggered_grid_state_can_scroll_backward(m_S); }
        void scroll_to_item(int32_t i, int32_t offset = 0) const { kiln_staggered_grid_state_scroll_to_item(m_S, i, offset, kiln_fn{}); }
        void animate_scroll_to_item(int32_t i, int32_t offset = 0, Callback<kiln_fn> done = {}) const {
            kiln_staggered_grid_state_animate_scroll_to_item(m_S, i, offset, done.release());
        }
        operator kiln_staggered_grid_state*() const { return m_S; }
    private:
        kiln_staggered_grid_state* m_S;
    };
    inline StaggeredGridState remember_staggered_grid_state(int32_t index = 0, int32_t offset = 0, Key key = {}) {
        return StaggeredGridState(kiln_remember_staggered_grid_state(key, index, offset));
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
    // kiln_measure_layout with a callable placement.
    template<typename P> kiln_measure_result* measure_layout(kiln_measure* s, int32_t w, int32_t h, P&& place) {
        return kiln_measure_layout(s, w, h, fn<kiln_fn_place>(std::forward<P>(place)));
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
    inline int content_open_fd(const char* uri, const char* mode = "r") { return kiln_content_open_fd(uri, mode); }
    // Keeps the access a picker gave, through restarts.
    inline bool content_take_persistable(const char* uri, bool read = true, bool write = false) { return kiln_content_take_persistable(uri, read, write); }
    inline bool content_release_persistable(const char* uri, bool read = true, bool write = false) { return kiln_content_release_persistable(uri, read, write); }
    inline std::string content_display_name(const char* uri) { const char* s = kiln_content_display_name(uri); return s ? s : ""; }

    // The activity's launch intent (NULL off Android) and OnNewIntent; see kiln_activity_intent.
    inline const kiln_intent* activity_intent() { return kiln_activity_intent(); }
    template<typename F> void on_new_intent(F&& f, Key key = {}) { kiln_on_new_intent(key, fn<kiln_fn_intent>(std::forward<F>(f))); }

    // App resources by name (kiln_res_c.h's R_string_app_name...); see kiln_string_resource.
    namespace detail {
        inline kiln_format_arg FormatArgOf(const char* s) { return { KILN_FORMAT_TEXT, s, 0, 0 }; }
        inline kiln_format_arg FormatArgOf(const std::string& s) { return { KILN_FORMAT_TEXT, s.c_str(), 0, 0 }; }
        template<typename T> requires std::is_integral_v<T> kiln_format_arg FormatArgOf(T v) { return { KILN_FORMAT_INT, nullptr, int64_t(v), 0 }; }
        template<typename T> requires std::is_floating_point_v<T> kiln_format_arg FormatArgOf(T v) { return { KILN_FORMAT_F64, nullptr, 0, double(v) }; }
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
    // String.format, in the user's language or another: text_format("%s has %,d notes", name, count).
    template<typename... A> std::string text_format(const char* pattern, const A&... args) {
        const kiln_format_arg a[] = { detail::FormatArgOf(args)..., kiln_format_arg{} };
        return detail::Str(kiln_text_format(pattern, a, sizeof...(A), nullptr));
    }
    template<typename... A> std::string format_text_in(const char* language, const char* pattern, const A&... args) {
        const kiln_format_arg a[] = { detail::FormatArgOf(args)..., kiln_format_arg{} };
        return detail::Str(kiln_text_format(pattern, a, sizeof...(A), language));
    }
    // The app's private directories; see kiln_files_dir.
    inline std::string files_dir() { return detail::Str(kiln_files_dir()); }
    inline std::string cache_dir() { return detail::Str(kiln_cache_dir()); }
    inline std::string no_backup_files_dir() { return detail::Str(kiln_no_backup_files_dir()); }
    inline std::string database_path(const char* name) { return detail::Str(kiln_database_path(name)); }

    inline bool uri_open(const std::string& uri) { return kiln_uri_open(uri.c_str()); }
    // See kiln_application_set_locales: "de-DE", "fr-CA,fr", or "" for the system's.
    inline void application_set_locales(const std::string& tags) { kiln_application_set_locales(tags.c_str()); }
    inline std::string application_locales() {
        const char* t = kiln_application_locales();
        return t ? t : "";
    }
    // See kiln_application_set_night_mode.
    inline void application_set_night_mode(kiln_night_mode mode) { kiln_application_set_night_mode(mode); }
    inline kiln_night_mode application_night_mode() { return kiln_application_night_mode(); }
    // Whether the app shows in dark colours now; observes.
    inline bool system_is_in_dark_theme() { return kiln_system_is_in_dark_theme(); }
    // See kiln_file_uri; empty for a file outside the app's folders.
    inline std::string file_uri(const std::string& path, const std::string& displayName = {}) {
        const char* u = kiln_file_uri(path.c_str(), displayName.c_str());
        return u ? u : "";
    }
    inline bool permission_should_explain(const char* permission) { return kiln_permission_should_explain(permission); }

    // Device; see kiln_vibration_start_waveform and the calls after it.
    inline bool vibration_start_waveform(const std::vector<int64_t>& timingsMs, const std::vector<int32_t>& amplitudes = {}, int32_t repeat = -1) {
        return kiln_vibration_start_waveform(timingsMs.data(), amplitudes.empty() ? nullptr : amplitudes.data(), timingsMs.size(), repeat);
    }
    // One of VibrationEffect's: 0 click, 1 double click, 2 tick, 5 heavy click.
    inline bool vibration_start_predefined(int32_t effect) { return kiln_vibration_start_predefined(effect); }
    inline void vibration_cancel() { kiln_vibration_cancel(); }

    // Alarms at a time; see kiln_alarm_schedule. f(name, payload, triggerAtMs) runs when it goes off.
    template<typename F> void alarm_register_handler(const char* name, F&& f) {
        kiln_alarm_register_handler(name, fn<kiln_fn_alarm>(std::forward<F>(f)));
    }
    inline bool alarm_schedule(const char* name, int64_t triggerAtMs, const char* payload = nullptr,
                               kiln_alarm_kind kind = KILN_ALARM_EXACT_WHILE_IDLE) {
        kiln_alarm a{};
        a.name = name;
        a.trigger_at_ms = triggerAtMs;
        a.kind = kind;
        a.payload = payload;
        return kiln_alarm_schedule(&a);
    }
    inline bool alarm_can_schedule_exact() { return kiln_alarm_can_schedule_exact(); }
    inline void alarm_open_exact_settings() { kiln_alarm_open_exact_settings(); }
    inline void alarm_cancel(const char* name) { kiln_alarm_cancel(name); }
    inline bool alarm_is_pending(const char* name) { return kiln_alarm_is_pending(name); }

    // See kiln_splash_screen_keep.
    inline void splash_screen_keep(bool keep) { kiln_splash_screen_keep(keep); }

    // What read() gives, without the content running again when the states it reads change.
    template<typename F> auto untracked(F read) {
        using T = std::invoke_result_t<F&>;
        if constexpr (std::is_void_v<T>) kiln_untracked(fn<kiln_fn>(std::move(read)));
        else {
            auto given = std::make_shared<std::optional<T>>();
            kiln_untracked(fn<kiln_fn>([given, read = std::move(read)]() mutable { given->emplace(read()); }));
            return std::move(**given);
        }
    }

    // Runs f once on the main thread, from any thread; see kiln_post.
    template<typename F> void post(F&& f) { kiln_post(fn<kiln_fn>(std::forward<F>(f))); }
    // Runs work() on a background thread, then done(what it gave) on the main thread; see
    // kiln_background_start.
    template<typename Work, typename Done> int64_t background_start(Work work, Done done) {
        using T = std::invoke_result_t<Work&>;
        if constexpr (std::is_void_v<T>) return kiln_background_start(fn<kiln_fn>(std::move(work)), fn<kiln_fn>(std::move(done)));
        else {
            auto made = std::make_shared<std::optional<T>>();
            return kiln_background_start(fn<kiln_fn>([made, work = std::move(work)]() mutable { made->emplace(work()); }),
                                         fn<kiln_fn>([made, done = std::move(done)]() mutable { done(std::move(**made)); }));
        }
    }
    inline void background_stop(int64_t id) { kiln_background_stop(id); }

    // Logging; see kiln_log. Messages below info are kept only for enabled tags.
    inline void log(kiln_log_level level, const char* tag, const std::string& message) {
        if (kiln_log_is_enabled(level, tag)) kiln_log(level, tag, message.c_str());
    }
    inline void log_info(const char* tag, const std::string& message) { log(KILN_LOG_INFO, tag, message); }
    inline void log_warn(const char* tag, const std::string& message) { log(KILN_LOG_WARN, tag, message); }
    inline void log_error(const char* tag, const std::string& message) { log(KILN_LOG_ERROR, tag, message); }
    inline void log_debug(const char* tag, const std::string& message) { log(KILN_LOG_DEBUG, tag, message); }

    // A number over time in a system trace.
    inline void trace_counter(const char* name, int64_t value) { kiln_trace_counter(name, value); }
    inline bool trace_is_enabled() { return kiln_trace_is_enabled(); }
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

    inline void window_set_orientation(int32_t orientation) { kiln_window_set_orientation(orientation); }

    inline std::vector<std::string> string_array_resource(const char* name) {
        std::vector<std::string> out;
        for (size_t i = 0, n = kiln_string_array_resource_count(name); i < n; ++i) out.push_back(detail::Str(kiln_string_array_resource_at(name, i)));
        return out;
    }
    inline std::vector<int32_t> int_array_resource(const char* name) {
        std::vector<int32_t> out(kiln_int_array_resource_count(name));
        for (size_t i = 0; i < out.size(); ++i) out[i] = kiln_int_array_resource_at(name, i);
        return out;
    }
    inline kiln_color color_resource(const char* name) { kiln_color c = KILN_COLOR_UNSPECIFIED; kiln_color_resource(name, &c); return c; }
    inline float dimension_resource(const char* name) { float d = 0; kiln_dimension_resource(name, &d); return d; }
    inline int32_t int_resource(const char* name) { int32_t v = 0; kiln_int_resource(name, &v); return v; }
    inline bool bool_resource(const char* name) { bool v = false; kiln_bool_resource(name, &v); return v; }

    // A path owned by this object.
    class Path {
    public:
        Path() : m_P(kiln_path_new()) {}
        ~Path() { kiln_path_free(m_P); }
        Path(const Path& o) : m_P(kiln_path_new_copy(o.m_P)) {}
        Path(Path&& o) noexcept : m_P(std::exchange(o.m_P, nullptr)) {}
        Path& operator=(Path o) noexcept { std::swap(m_P, o.m_P); return *this; }
        // The `d` of an SVG path: "M10 10h80v80z".
        static Path from_svg(const char* data) { Path p(nullptr); p.m_P = kiln_path_new_from_svg(data); return p; }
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

    // FocusRequester: request moves focus to the focusable after .focus_requester(r).
    class FocusRequester {
    public:
        explicit FocusRequester(kiln_focus_requester* r = nullptr) : m_R(r) {}
        bool request() const { return kiln_focus_requester_request(m_R); }
        operator kiln_focus_requester*() const { return m_R; }
    private:
        kiln_focus_requester* m_R;
    };
    inline FocusRequester remember_focus_requester(Key key = {}) { return FocusRequester(kiln_remember_focus_requester(key)); }
    inline void focus_clear(bool force = false) { kiln_focus_clear(force); }

    class TransitionState {
    public:
        explicit TransitionState(kiln_transition_state* s = nullptr) : m_S(s) {}
        bool value() const { return kiln_transition_state_value(m_S); }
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
        void text(const std::string& key, const std::string& value) { kiln_volition_field_text(m_F, key.c_str(), value.c_str()); }
        void f64(const std::string& key, double value) { kiln_volition_field_f64(m_F, key.c_str(), value); }
        void bool_(const std::string& key, bool value) { kiln_volition_field_bool(m_F, key.c_str(), value); }
        void texts(const std::string& key, const std::vector<std::string>& values) {
            std::vector<const char*> p;
            for (const auto& v : values) p.push_back(v.c_str());
            kiln_volition_field_texts(m_F, key.c_str(), p.data(), p.size());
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
