// Elements: what content is made of. Included by kilnpp.hpp.
//
// An element is a value whose settings follow it, and which shows where its statement ends:
//
//   kpp::column().padding(16).gap(8).content([=] {
//       kpp::text("Notes").font_size(24).bold();
//       kpp::text(count.get()).color(faint);
//   });
//
// One kept in a variable shows when the variable goes, so do not keep them. What an element
// cannot do without is given to its function, everything else is a setting. The names are the
// Rust crate's.
#ifndef KILNPP_HPP   // a part of kilnpp.hpp, which includes it
#include <kiln/kilnpp.hpp>
#else
#pragma once

#include <charconv>
#include <concepts>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace kpp {

    class Modifier;
    class TextStyle;
    namespace glass { struct Style; struct Corners; class Ink; }   // kiln_glass.hpp

    // --- Values ---------------------------------------------------------------------------------

    // A size in a text: a number is in sp, and em(0.5f) is half the text's own size.
    struct TextSize {
        TextSize(float sp) : unit{ sp, KILN_TEXT_UNIT_SP } {}
        TextSize(kiln_text_unit u) : unit(u) {}
        operator kiln_text_unit() const { return unit; }
        kiln_text_unit unit;
    };
    inline kiln_text_unit em(float times) { return { times, KILN_TEXT_UNIT_EM }; }

    // A text to show: a string, or a number as it is written ("12", "0.5").
    class Words {
    public:
        Words(const char* s) : m_S(s ? s : ""), m_None(!s) {}
        Words(std::string s) : m_S(std::move(s)) {}
        Words(std::string_view s) : m_S(s) {}
        template<typename N> requires (std::is_arithmetic_v<N> && !std::same_as<N, bool> && !std::same_as<N, char>)
        Words(N n) {
            char b[64];
            m_S.assign(b, std::to_chars(b, b + sizeof b, n).ptr);
        }
        const char* c_str() const { return m_None ? nullptr : m_S.c_str(); }
        const std::string& str() const { return m_S; }
    private:
        std::string m_S;
        bool m_None = false;
    };

    // A place along one side: Align::Start (top), Align::Center, Align::End (bottom), or from -1 to 1.
    struct Align {
        float at;
        constexpr Align(float v) : at(v) {}
        constexpr operator float() const { return at; }
        static const Align Start, Center, End;
    };
    inline constexpr Align Align::Start{ -1.f }, Align::Center{ 0.f }, Align::End{ 1.f };

    // A place in a stack: Alignment::BottomEnd, or both sides from -1 to 1.
    struct Alignment {
        float horizontal, vertical;
        bool absolute = false;      // from the left to the right, whichever way the text runs
        constexpr Alignment(float h, float v) : horizontal(h), vertical(v) {}
        constexpr Alignment(kiln_alignment a) : horizontal(a.horizontal), vertical(a.vertical), absolute(a.absolute) {}
        constexpr operator kiln_alignment() const { return { horizontal, vertical, absolute }; }
        static const Alignment TopStart, TopCenter, TopEnd, CenterStart, Center, CenterEnd, BottomStart, BottomCenter, BottomEnd;
    };
    inline constexpr Alignment Alignment::TopStart{ -1, -1 }, Alignment::TopCenter{ 0, -1 }, Alignment::TopEnd{ 1, -1 },
        Alignment::CenterStart{ -1, 0 }, Alignment::Center{ 0, 0 }, Alignment::CenterEnd{ 1, 0 },
        Alignment::BottomStart{ -1, 1 }, Alignment::BottomCenter{ 0, 1 }, Alignment::BottomEnd{ 1, 1 };

    // How the elements of a row or column share its length: Arrange::SpaceBetween, or so far apart: Arrange::gap(8).
    struct Arrange {
        kiln_arrangement c;
        constexpr Arrange(kiln_arrangement a) : c(a) {}
        constexpr Arrange(kiln_arrangement_kind kind) : c{ kind, 0, NAN, false, nullptr } {}
        constexpr operator kiln_arrangement() const { return c; }
        // `at`: where they sit in the space left over.
        static constexpr Arrange gap(float dp, float at = NAN) { return kiln_arrangement{ KILN_ARRANGE_SPACED_BY, dp, at, false, nullptr }; }
        // Your own: place(total, sizes, count, rtl, positions) writes where each child starts, px. `spacing`:
        // dp the layout keeps between children besides. Good in the content that made it.
        static Arrange by(Callback<kiln_fn_arrange> place, float spacing = 0) { return kiln_arrangement_by(spacing, place.release()); }
        // From the left to the right, whichever way the text runs.
        constexpr Arrange absolute() const { Arrange a = *this; a.c.absolute = true; return a; }
        static const Arrange Start, Center, End, SpaceBetween, SpaceAround, SpaceEvenly;
    };
    inline constexpr Arrange Arrange::Start{ KILN_ARRANGE_START }, Arrange::Center{ KILN_ARRANGE_CENTER }, Arrange::End{ KILN_ARRANGE_END },
        Arrange::SpaceBetween{ KILN_ARRANGE_SPACE_BETWEEN }, Arrange::SpaceAround{ KILN_ARRANGE_SPACE_AROUND },
        Arrange::SpaceEvenly{ KILN_ARRANGE_SPACE_EVENLY };

    // How a lazy grid's cross axis splits: so many slots, as many as fit at least so wide, or slots of exactly that size (dp).
    struct Cells {
        kiln_grid_cells c;
        constexpr Cells(kiln_grid_cells g) : c(g) {}
        constexpr operator kiln_grid_cells() const { return c; }
        static constexpr Cells fixed(int32_t count) { return kiln_grid_cells{ KILN_GRID_CELLS_FIXED, count, 0 }; }
        static constexpr Cells adaptive(float dp) { return kiln_grid_cells{ KILN_GRID_CELLS_ADAPTIVE, 1, dp }; }
        static constexpr Cells fixed_size(float dp) { return kiln_grid_cells{ KILN_GRID_CELLS_FIXED_SIZE, 1, dp }; }
    };

    // A shape setting: one of kpp::shapes, or a pointer that outlives the element.
    class ShapeArg {
    public:
        ShapeArg(Shape s) : m_Own(std::move(s)) {}
        ShapeArg(const kiln_shape* s) : m_P(s) {}
        const kiln_shape* get() const { return m_Own ? m_Own.get() : m_P; }
    private:
        Shape m_Own;
        const kiln_shape* m_P = nullptr;
    };
    // A setting that takes one of the shared values (kpp::tween(300), a picture): the value, which is
    // kept, or a pointer that outlives the element.
    template<typename R>
    class RefArg {
    public:
        RefArg(R r) : m_Own(std::move(r)) {}
        RefArg(const typename R::C* p) : m_P(p) {}
        const typename R::C* get() const { return m_Own ? m_Own.get() : m_P; }
    private:
        R m_Own;
        const typename R::C* m_P = nullptr;
    };

    namespace detail {
        // What an element's settings point to, kept until it has shown.
        class Keep {
            struct Node { std::unique_ptr<Node> next; virtual ~Node() = default; };
            template<typename T> struct Of : Node { explicit Of(T&& v) : value(std::move(v)) {} T value; };
        public:
            template<typename T> T* put(T v) {
                auto n = std::make_unique<Of<T>>(std::move(v));
                T* p = &n->value;
                n->next = std::move(m_First);
                m_First = std::move(n);
                return p;
            }
            const char* str(Words w) { return w.c_str() ? put(std::move(w))->c_str() : nullptr; }
            const kiln_shape* shape(ShapeArg s) { return put(std::move(s))->get(); }
            template<typename S> const kiln_text_style* style(S s) { return put(std::move(s))->get(); }
            template<typename R> const typename R::C* ref(RefArg<R> a) { return put(std::move(a))->get(); }
            template<typename R> const typename R::C* const* refs(std::vector<RefArg<R>> v) {
                const auto* kept = put(std::move(v));
                std::vector<const typename R::C*> p;
                for (const auto& r : *kept) p.push_back(r.get());
                return list(std::move(p));
            }
            const char* const* strs(std::vector<std::string> v) {
                const auto* kept = put(std::move(v));
                std::vector<const char*> p;
                for (const auto& s : *kept) p.push_back(s.c_str());
                return list(std::move(p));
            }
            template<typename B> auto all(std::vector<B> v) {
                const auto* kept = put(std::move(v));
                std::vector<std::remove_cvref_t<decltype(*kept->front().get())>> p;
                for (const auto& b : *kept) p.push_back(*b.get());
                return list(std::move(p));
            }
            template<typename T> const T* list(std::vector<T> v) { return put(std::move(v))->data(); }
        private:
            std::unique_ptr<Node> m_First;
        };
        // Puts a callback in place of the one there.
        template<typename C> void put(C& slot, Callback<std::type_identity_t<C>> v) {
            if (slot.drop) slot.drop(slot.user);
            slot = v.release();
        }
        template<typename O> O init(void (*f)(O*)) { O o; f(&o); return o; }

        // The callbacks in a struct's settings, by where they are in it. Each call a struct is passed to
        // owns them from then on, so each is given a hold of its own; one is the settings'.
        class Callbacks {
            struct Hold {
                Hold(Counted* c, void* u, void (*d)(void*)) : counted(c), user(u), drop(d) {}
                Hold(const Hold&) = delete;
                Hold& operator=(const Hold&) = delete;
                ~Hold() { drop(user); }
                Counted* counted;
                void* user;
                void (*drop)(void*);
            };
            struct At { ptrdiff_t where; std::shared_ptr<const Hold> own; std::vector<std::shared_ptr<const Callbacks>> parts; };
        public:
            template<typename C> C put(ptrdiff_t where, Callback<C> v) {
                Clear(where);
                Counted* counted = v.counted();
                C c = v.release();
                if (counted) m_All.push_back({ where, std::make_shared<const Hold>(counted, c.user, c.drop), {} });
                return c;
            }
            void parts(ptrdiff_t where, std::vector<std::shared_ptr<const Callbacks>> v) {
                Clear(where);
                std::erase(v, nullptr);
                if (!v.empty()) m_All.push_back({ where, nullptr, std::move(v) });
            }
            // For one more call.
            void give() const {
                for (const At& a : m_All) {
                    if (a.own) a.own->counted->holders.fetch_add(1, std::memory_order_relaxed);
                    for (const auto& p : a.parts) p->give();
                }
            }
            bool empty() const { return m_All.empty(); }
        private:
            void Clear(ptrdiff_t where) { std::erase_if(m_All, [&](const At& a) { return a.where == where; }); }
            std::vector<At> m_All;
        };
    }
    template<typename T> class Built;

    // A C struct made with chained settings (MarqueeOptions, TapGestures, ...), and what it points to.
    template<typename T, void (*Init)(T*)>
    class Builder {
    public:
        using C = T;
        Builder() : m_Keep(std::make_shared<detail::Keep>()) { Init(&m_C); }
        // The struct, for one call of C's; valid as long as this is.
        const T& c() const { m_Callbacks.give(); return m_C; }
        const std::shared_ptr<detail::Keep>& kept() const { return m_Keep; }
    protected:
        friend class Built<T>;
        detail::Keep& keep() { return *m_Keep; }
        // A callback, a struct and a list of structs of its settings.
        template<typename C> void own(C& slot, Callback<std::type_identity_t<C>> v) { slot = m_Callbacks.put(Where(&slot), std::move(v)); }
        template<typename S> void part(const S*& slot, Built<std::type_identity_t<S>> v) {
            m_Callbacks.parts(Where(&slot), { v.m_Callbacks });
            slot = m_Keep->put(std::move(v))->Raw();
        }
        template<typename S> void parts(const S*& slot, std::vector<Built<std::type_identity_t<S>>> v) {
            std::vector<std::shared_ptr<const detail::Callbacks>> held;
            std::vector<S> all;
            for (const auto& b : v) {
                held.push_back(b.m_Callbacks);
                all.push_back(*b.Raw());
            }
            m_Callbacks.parts(Where(&slot), std::move(held));
            m_Keep->put(std::move(v));
            slot = m_Keep->list(std::move(all));
        }
        T m_C;
    private:
        ptrdiff_t Where(const void* slot) const { return static_cast<const char*>(slot) - reinterpret_cast<const char*>(&m_C); }
        std::shared_ptr<detail::Keep> m_Keep;
        detail::Callbacks m_Callbacks;
    };
    // A struct setting: from a Builder, a function that returned the struct, or a pointer that
    // outlives the call. {}: the defaults.
    namespace detail { template<typename T> struct Stands {}; }
    template<typename T>
    class Built {
    public:
        Built() = default;
        Built(const T& v) : m_C(v), m_P(nullptr), m_Own(true) {}
        Built(const T* p) : m_P(p) {}
        template<typename B> requires std::same_as<typename B::C, T>
        Built(const B& b) : m_C(b.m_C), m_P(nullptr), m_Keep(b.kept()), m_Own(true) {
            if (!b.m_Callbacks.empty()) m_Callbacks = std::make_shared<const detail::Callbacks>(b.m_Callbacks);
        }
        // A colour is a fill, a number of dp a breadth.
        Built(kiln_color c) requires std::same_as<T, kiln_style_fill> : m_Own(true) { kiln_style_fill_init(&m_C); m_C.color = c; }
        Built(float dp) requires std::same_as<T, kiln_style_breadth> : m_Own(true) { kiln_style_breadth_init(&m_C); m_C.distance = dp; }
        // What a library says stands for its struct: a name for a picture, a role for a colour.
        template<typename V> requires requires(T& c, const V& v, detail::Keep& k) { detail::Stands<T>::set(c, v, k); }
        Built(const V& v) : m_Keep(std::make_shared<detail::Keep>()), m_Own(true) { detail::Stands<T>::set(m_C, v, *m_Keep); }
        // For the one call it was made for.
        const T* get() const {
            if (m_Callbacks && !m_Given) m_Callbacks->give();
            m_Given = true;
            return Raw();
        }
    private:
        template<typename S, void (*Init)(S*)> friend class Builder;
        const T* Raw() const { return m_Own ? &m_C : m_P; }
        T m_C;
        const T* m_P = nullptr;
        std::shared_ptr<detail::Keep> m_Keep;
        std::shared_ptr<const detail::Callbacks> m_Callbacks;
        mutable bool m_Given = false;
        bool m_Own = false;
    };
    template<typename T>
    class BuiltList {
    public:
        BuiltList() = default;
        BuiltList(std::initializer_list<Built<T>> v) : BuiltList(std::vector<Built<T>>(v)) {}
        BuiltList(std::vector<Built<T>> v) : m_Own(std::move(v)) { for (const auto& b : m_Own) m_C.push_back(*b.get()); }
        const T* data() const { return m_C.data(); }
        size_t size() const { return m_C.size(); }
    private:
        std::vector<Built<T>> m_Own;
        std::vector<T> m_C;
    };

    template<typename D> class Chain;
}
#include <kiln/kiln_base_settings.hpp>
namespace kpp {

    // --- Settings every element has -------------------------------------------------------------

    // The settings every element and Modifier shares. Their order matters: each applies inside the
    // one before it, so padding(8).background(c) leaves the padding clear and background(c).padding(8)
    // colours it.
    template<typename D>
    class Chain : public MoreSettings<D> {
        friend class MoreSettings<D>;
        using R = std::conditional_t<std::same_as<D, Modifier>, Modifier, D&>;
    public:
        // Settings kept apart, after the ones so far.
        R modifier(const Modifier& m) const;

        // Space around, dp.
        R padding(float all) const { return on(kiln_mod_padding_all(m(), all)); }
        R padding(float sides, float ends) const { return on(kiln_mod_padding_hv(m(), sides, ends)); }
        R padding(float start, float top, float end, float bottom) const { return on(kiln_mod_padding(m(), start, top, end, bottom)); }
        // The space a scaffold's content is given.
        R padding(kiln_padding p) const { return padding(p.start, p.top, p.end, p.bottom); }
        R padding_x(float sides) const { return padding(sides, 0); }
        R padding_y(float ends) const { return padding(0, ends); }
        R padding_top(float dp) const { return padding(0, dp, 0, 0); }
        R padding_bottom(float dp) const { return padding(0, 0, 0, dp); }
        R padding_start(float dp) const { return padding(dp, 0, 0, 0); }
        R padding_end(float dp) const { return padding(0, 0, dp, 0); }
        // Room for the status and navigation bars, a cutout and the keyboard.
        R safe_drawing_padding() const { return on(kiln_mod_safe_drawing_padding(m())); }
        R system_bars_padding() const { return on(kiln_mod_system_bars_padding(m())); }
        // Room for the keyboard.
        R ime_padding() const { return on(kiln_mod_ime_padding(m())); }
        R window_insets_padding(const kiln_window_insets* i) const { return on(kiln_mod_window_insets_padding(m(), i)); }
        // From a baseline to the edges, dp.
        R padding_from(const kiln_alignment_line* line, float before = KILN_DP_UNSPECIFIED, float after = KILN_DP_UNSPECIFIED) const {
            return on(kiln_mod_padding_from(m(), line, before, after));
        }

        R size(float width, float height) const { return on(kiln_mod_size(m(), width, height)); }
        R size(float both) const { return size(both, both); }
        R width(float w) const { return on(kiln_mod_width(m(), w)); }
        R height(float h) const { return on(kiln_mod_height(m(), h)); }
        R min_size(float width, float height) const { return on(kiln_mod_size_in(m(), width, height, NAN, NAN)); }
        R max_size(float width, float height) const { return on(kiln_mod_size_in(m(), NAN, NAN, width, height)); }
        // All the width there is, or a part of it, 0 to 1.
        R fill_width(float part = 1) const { return on(kiln_mod_fill_max_width(m(), part)); }
        R fill_height(float part = 1) const { return on(kiln_mod_fill_max_height(m(), part)); }
        R fill(float part = 1) const { return on(kiln_mod_fill_max_size(m(), part)); }
        // Exactly this, whatever space it is given.
        R required_size(float width, float height) const { return on(kiln_mod_required_size(m(), width, height)); }
        // At least this, unless something else sets its size.
        R default_min_size(float width, float height) const { return on(kiln_mod_default_min_size(m(), width, height)); }
        // Its own size, placed so in the space it must fill.
        R wrap_content(Alignment a = Alignment::Center) const { return on(kiln_mod_wrap_content_size(m(), a)); }
        // The size of the stack it is in, without making that larger.
        R match_parent() const { return on(kiln_mod_match_parent_size(m())); }
        R aspect_ratio(float ratio) const { return on(kiln_mod_aspect_ratio(m(), ratio)); }
        // In a row or column: its share of the space the others leave.
        R weight(float w) const { return on(kiln_mod_weight(m(), w, true)); }
        // The same share at most: it may stay smaller.
        R weight_at_most(float w) const { return on(kiln_mod_weight(m(), w, false)); }
        R offset(float x, float y) const { return on(kiln_mod_offset(m(), x, y)); }
        // Its place in a stack.
        R align(Alignment a) const { return on(kiln_mod_align_in_box(m(), a)); }
        // Its place across a row or column, in place of their own.
        R align_in_row(Align a) const { return on(kiln_mod_align_in_row(m(), a)); }
        R align_in_column(Align a) const { return on(kiln_mod_align_in_column(m(), a)); }
        // Lined up on `line` with its neighbours that use it.
        R align_by(const kiln_alignment_line* line) const { return on(kiln_mod_align_by(m(), line)); }

        R background(kiln_color c, const kiln_shape* shape = nullptr) const { return on(kiln_mod_background(m(), c, shape)); }
        R border(float width, kiln_color c, const kiln_shape* shape = nullptr) const { return on(kiln_mod_border(m(), width, c, shape)); }
        // Cuts what follows, touch effects included, to a shape.
        R clip(const kiln_shape* shape) const { return on(kiln_mod_clip(m(), shape)); }
        // Cut to round corners of `radius` dp.
        R rounded(float radius) const { return clip(shapes::rounded(radius)); }
        // Cut to a circle, or to round ends when it is longer than high.
        R round() const { return clip(shapes::circle()); }
        R shadow(float elevation, const kiln_shape* shape = nullptr) const { return on(kiln_mod_shadow(m(), elevation, shape)); }
        R alpha(float a) const { return on(kiln_mod_alpha(m(), a)); }
        R rotate(float degrees) const { return on(kiln_mod_rotate(m(), degrees)); }
        R scale(float s) const { return scale(s, s); }
        R scale(float x, float y) const { return on(kiln_mod_scale(m(), x, y)); }
        R z_index(float z) const { return on(kiln_mod_z_index(m(), z)); }
        // on_draw(Draw) draws below the content.
        R draw_behind(Callback<kiln_fn_draw> on_draw) const { return on(kiln_mod_draw_behind(m(), on_draw.release())); }
        // on_draw draws the content itself with kiln_draw_content.
        R draw_with_content(Callback<kiln_fn_draw> on_draw) const { return on(kiln_mod_draw_with_content(m(), on_draw.release())); }
        // Glass drawn behind the content, after the settings that size it (kiln_glass.hpp).
        R glass(Key key = {}) const;
        R glass(const kpp::glass::Style& style, const kpp::glass::Corners& corners, Key key = {}) const;
        // The same; `ink` learns what is behind it.
        R glass(const kpp::glass::Style& style, const kpp::glass::Corners& corners, const kpp::glass::Ink& ink, Key key = {}) const;
        // Draws the glass inside it together: much faster than each on its own, and pieces closer
        // than `spacing` dp flow into one another (0: never).
        R glass_group(float spacing, Key key = {}) const;

        // Pressed, or clicked by a keyboard or a screen reader.
        R on_click(Callback<kiln_fn> f, bool enabled = true) const { return on(kiln_mod_clickable(m(), enabled, f.release())); }
        R vertical_scroll(kiln_scroll_state* s, bool enabled = true) const { return on(kiln_mod_vertical_scroll(m(), s, enabled)); }
        R horizontal_scroll(kiln_scroll_state* s, bool enabled = true) const { return on(kiln_mod_horizontal_scroll(m(), s, enabled)); }
        R nested_scroll_connection(const kiln_nested_scroll_connection* c) const { return on(kiln_mod_nested_scroll_connection(m(), c)); }
        R focus_requester(kiln_focus_requester* r) const { return on(kiln_mod_focus_requester(m(), r)); }
        R focusable(bool enabled = true) const { return on(kiln_mod_focusable(m(), enabled)); }
        // on_change(focused) for the first focus target after it.
        R on_focus_changed(Callback<kiln_fn_bool> on_change) const { return on(kiln_mod_on_focus_changed(m(), on_change.release())); }

        // f(LayoutCoordinates), valid during the call: where it is, after any move in the window.
        R on_globally_positioned(Callback<kiln_fn_layout_coordinates> f) const { return on(kiln_mod_on_globally_positioned(m(), f.release())); }
        R on_placed(Callback<kiln_fn_layout_coordinates> f) const { return on(kiln_mod_on_placed(m(), f.release())); }
        // f(kiln_int_size) in px.
        R on_size_changed(Callback<kiln_fn_size> f) const { return on(kiln_mod_on_size_changed(m(), f.release())); }
        // f(Measure, Measurable, kiln_int_constraints) -> Measure::layout(..) measures and places what it wraps.
        R measured_by(Callback<kiln_fn_layout_modifier> f) const { return on(kiln_mod_layout(m(), f.release())); }
        R layout_id(Str id) const { return on(kiln_mod_layout_id(m(), id.c_str())); }
        // In the room between four rulers, and beside them.
        R fit_inside(const kiln_ruler* left, const kiln_ruler* top, const kiln_ruler* right, const kiln_ruler* bottom) const { return on(kiln_mod_fit_inside(m(), left, top, right, bottom)); }
        R fit_outside(const kiln_ruler* left, const kiln_ruler* top, const kiln_ruler* right, const kiln_ruler* bottom) const { return on(kiln_mod_fit_outside(m(), left, top, right, bottom)); }
        // In the room the system's insets leave, wherever the element is.
        R fit_inside(kiln_window_insets_type insets) const {
            return fit_inside(insets_ruler(insets, KILN_SIDES_LEFT), insets_ruler(insets, KILN_SIDES_TOP), insets_ruler(insets, KILN_SIDES_RIGHT), insets_ruler(insets, KILN_SIDES_BOTTOM));
        }
        R test_tag(Str tag) const { return on(kiln_mod_test_tag(m(), tag.c_str())); }
        // What a screen reader says for it.
        R describe(Str description) const { return on(kiln_mod_content_description(m(), description.c_str())); }
    private:
        kiln_modifier* m() const { return static_cast<const D&>(*this).m_M; }
        R on(kiln_modifier* next) const {
            if constexpr (std::same_as<D, Modifier>) {
                return R(next);
            } else {
                D& d = const_cast<D&>(static_cast<const D&>(*this));
                d.m_M = next;
                return d;
            }
        }
    };

    // Settings without an element, for a function that takes some: each setting gives a new
    // Modifier. Good for the content that built it and all content inside it, like kiln_modifier*.
    class [[nodiscard]] Modifier : public Chain<Modifier> {
    public:
        Modifier() = default;
        Modifier(kiln_modifier* m) : m_M(m) {}
        operator const kiln_modifier*() const { return m_M; }
        kiln_modifier* get() const { return m_M; }
    private:
        friend class Chain<Modifier>;
        kiln_modifier* m_M = nullptr;
    };
    template<typename D> typename Chain<D>::R Chain<D>::modifier(const Modifier& o) const { return on(kiln_mod_then(m(), o)); }

    // --- Text styles ----------------------------------------------------------------------------

    // What can be set on text, and on a TextStyle.
    // A style's settings, with the style they start from.
    struct StyleOptions : kiln_text_style_options { TextStyleRef held; };

    template<typename D>
    class Styled {
    public:
        // sp: it grows with the text size chosen in the phone's settings.
        D& font_size(float sp) { o().font_size_sp = sp; return d(); }
        // 100 (thin) to 900 (black); 400 is regular.
        D& font_weight(int32_t w) { o().font_weight = w; return d(); }
        D& bold() { return font_weight(700); }
        D& italic(bool on = true) { o().italic = { true, on }; return d(); }
        D& color(kiln_color c) { o().color = c; return d(); }
        D& letter_spacing(float sp) { o().letter_spacing_sp = sp; return d(); }
        D& line_height(float sp) { o().line_height_sp = sp; return d(); }
        D& text_align(kiln_text_align a) { o().text_align = a; return d(); }
        D& decoration(kiln_text_decoration v) { o().decoration = v; return d(); }
        // Behind the letters.
        D& text_background(kiln_color c) { o().background = c; return d(); }
        // The letters filled with a gradient, in place of a colour.
        D& text_brush(const kiln_brush* b) { return more([&](kiln_text_style_details& m) { m.brush = b; }); }
        // font_family_serif(), font_family_system("..") or font_family_of(fonts).
        D& font_family(Built<kiln_font_family> f) { return more([&](kiln_text_style_details& m) { m.font_family = f.get(); }); }
        D& text_shadow(Built<kiln_text_shadow> s) { return more([&](kiln_text_style_details& m) { m.shadow = s.get(); }); }
        // The rest of what a style can have: a TextStyleDetails. What it does not set stays as it is.
        D& details(Built<kiln_text_style_details> v) { return base(kiln_text_style_add_details(o().base, v.get())); }
        // Starts from a style of the theme's: what is set here wins.
        D& base(const kiln_text_style* s) {
            d().m_Style.held = TextStyleRef::keep(s);
            o().base = s;
            return d();
        }
    private:
        template<typename F> D& more(F&& set) {
            kiln_text_style_details m;
            kiln_text_style_details_init(&m);
            set(m);
            return base(kiln_text_style_add_details(o().base, &m));
        }
        D& d() { return static_cast<D&>(*this); }
        kiln_text_style_options& o() { return d().m_Style; }
    };

    // How text looks: TextStyle().font_size(20).bold(). What is not set comes from around it.
    class TextStyle : public Styled<TextStyle> {
    public:
        TextStyle() { kiln_text_style_options_init(&m_Style); }
        const StyleOptions& options() const { return m_Style; }
        // As C has it.
        TextStyleRef build() const { return TextStyleRef::made([&] { return kiln_text_style_of(&m_Style); }); }
    private:
        friend class Styled<TextStyle>;
        StyleOptions m_Style;
    };
    // A text style setting: a TextStyle, or one of the theme's.
    class StyleArg {
    public:
        StyleArg(const TextStyle& s) : m_Own(s.build()) {}
        StyleArg(TextStyleRef s) : m_Own(std::move(s)) {}
        StyleArg(const kiln_text_style* s) : m_P(s) {}
        const kiln_text_style* get() const { return m_Own ? m_Own.get() : m_P; }
    private:
        TextStyleRef m_Own;
        const kiln_text_style* m_P = nullptr;
    };

    // --- What an element is made of -------------------------------------------------------------

    template<typename D>
    class Element : public Chain<D> {
    public:
        Element(const Element&) = delete;
        Element& operator=(const Element&) = delete;
    protected:
        explicit Element(const Key& key) : m_Key(key.k) {}
        ~Element() = default;
        kiln_key m_Key;
        kiln_modifier* m_M = nullptr;
        detail::Keep m_Keep;
    private:
        template<typename> friend class Chain;
    };
    // One that has only the settings of its own, such as those of home screen widgets.
    template<typename D>
    class BareElement {
    public:
        BareElement(const BareElement&) = delete;
        BareElement& operator=(const BareElement&) = delete;
    protected:
        explicit BareElement(const Key& key) : m_Key(key.k) {}
        ~BareElement() = default;
        kiln_key m_Key;
        detail::Keep m_Keep;
    };

    // The items of a lazy list.
    class Lazy {
    public:
        explicit Lazy(kiln_lazy* s) : m_S(s) {}
        // type(index), a number or a string: items declared after this that say the same use each other's elements again.
        template<typename K> void content_type(K&& type) const { kiln_lazy_content_type(m_S, key_of(std::forward<K>(type))); }
        void item(Callback<kiln_fn> content) const { kiln_lazy_item(m_S, nullptr, content.release()); }
        void item(Key key, Callback<kiln_fn> content) const { kiln_lazy_item(m_S, &key.k, content.release()); }
        void items(size_t count, Callback<kiln_fn_int> content) const { kiln_lazy_items(m_S, int32_t(count), kiln_fn_item_key{}, content.release()); }
        // key(index), a number or a string, gives each item's identity.
        template<typename K> void items(size_t count, K&& key, Callback<kiln_fn_int> content) const {
            kiln_lazy_items(m_S, int32_t(count), key_of(std::forward<K>(key)), content.release());
        }
        // Stays at the edge while the items after it scroll.
        void sticky_header(Callback<kiln_fn_int> content) const { kiln_lazy_sticky_header(m_S, nullptr, content.release()); }

        template<typename K> static kiln_fn_item_key key_of(K&& key) {
            return fn<kiln_fn_item_key>([f = std::forward<K>(key)](int32_t i) mutable -> kiln_key { return Key(f(i)); });
        }
    private:
        kiln_lazy* m_S;
    };
    // The items of a lazy grid.
    class LazyGrid {
    public:
        explicit LazyGrid(kiln_lazy_grid* s) : m_S(s) {}
        template<typename K> void content_type(K&& type) const { kiln_lazy_grid_content_type(m_S, Lazy::key_of(std::forward<K>(type))); }
        void item(Callback<kiln_fn> content) const { kiln_lazy_grid_item(m_S, nullptr, kiln_fn_grid_span{}, content.release()); }
        void item(Key key, Callback<kiln_fn> content) const { kiln_lazy_grid_item(m_S, &key.k, kiln_fn_grid_span{}, content.release()); }
        // span(index, max_current_line_span, max_line_span) gives an item's slots.
        void item(Key key, Callback<kiln_fn_grid_span> span, Callback<kiln_fn> content) const { kiln_lazy_grid_item(m_S, &key.k, span.release(), content.release()); }
        // An item across the whole line (a header).
        void full_line_item(Callback<kiln_fn> content) const {
            kiln_lazy_grid_item(m_S, nullptr, fn<kiln_fn_grid_span>([](int32_t, int32_t, int32_t all) { return all; }), content.release());
        }
        void items(size_t count, Callback<kiln_fn_int> content) const {
            kiln_lazy_grid_items(m_S, int32_t(count), kiln_fn_item_key{}, kiln_fn_grid_span{}, content.release());
        }
        template<typename K> void items(size_t count, K&& key, Callback<kiln_fn_int> content) const {
            kiln_lazy_grid_items(m_S, int32_t(count), Lazy::key_of(std::forward<K>(key)), kiln_fn_grid_span{}, content.release());
        }
        template<typename K> void items(size_t count, K&& key, Callback<kiln_fn_grid_span> span, Callback<kiln_fn_int> content) const {
            kiln_lazy_grid_items(m_S, int32_t(count), Lazy::key_of(std::forward<K>(key)), span.release(), content.release());
        }
        void sticky_header(Callback<kiln_fn_int> content) const { kiln_lazy_grid_sticky_header(m_S, nullptr, content.release()); }
        void sticky_header(Key key, Callback<kiln_fn_int> content) const { kiln_lazy_grid_sticky_header(m_S, &key.k, content.release()); }
    private:
        kiln_lazy_grid* m_S;
    };
    // The items of a staggered grid: each goes to the shortest lane.
    class StaggeredGrid {
    public:
        explicit StaggeredGrid(kiln_staggered_grid* s) : m_S(s) {}
        template<typename K> void content_type(K&& type) const { kiln_staggered_grid_content_type(m_S, Lazy::key_of(std::forward<K>(type))); }
        void item(Callback<kiln_fn> content) const { kiln_staggered_grid_item(m_S, nullptr, false, content.release()); }
        void item(Key key, Callback<kiln_fn> content) const { kiln_staggered_grid_item(m_S, &key.k, false, content.release()); }
        // An item across every lane (a header).
        void full_line_item(Callback<kiln_fn> content) const { kiln_staggered_grid_item(m_S, nullptr, true, content.release()); }
        void items(size_t count, Callback<kiln_fn_int> content) const {
            kiln_staggered_grid_items(m_S, int32_t(count), kiln_fn_item_key{}, kiln_fn_item_full_line{}, content.release());
        }
        template<typename K> void items(size_t count, K&& key, Callback<kiln_fn_int> content) const {
            kiln_staggered_grid_items(m_S, int32_t(count), Lazy::key_of(std::forward<K>(key)), kiln_fn_item_full_line{}, content.release());
        }
        // full_line(index): the item spans every lane.
        template<typename K> void items(size_t count, K&& key, Callback<kiln_fn_item_full_line> full_line, Callback<kiln_fn_int> content) const {
            kiln_staggered_grid_items(m_S, int32_t(count), Lazy::key_of(std::forward<K>(key)), full_line.release(), content.release());
        }
    private:
        kiln_staggered_grid* m_S;
    };

    // --- The elements ---------------------------------------------------------------------------

    // Their types: write the functions below instead.
    namespace elements {

        class Row : public Element<Row> {
        public:
            explicit Row(const Key& key) : Element(key) { kiln_row_options_init(&m_O); }
            ~Row() { kiln_row(m_Key, m_M, &m_O, m_Content); }
            // Space between the elements, dp.
            Row& gap(float dp) { return arrange(Arrange::gap(dp)); }
            Row& arrange(Arrange a) { m_O.horizontal_arrangement = a; return *this; }
            // Where the elements sit across the row: the top, unless set.
            Row& align_items(Align a) { m_O.vertical_alignment = a; return *this; }
            // What it holds; runs again when a state it reads changes.
            Row& content(Callback<kiln_fn> f) { detail::put(m_Content, std::move(f)); return *this; }
        private:
            kiln_row_options m_O;
            kiln_fn m_Content{};
        };

        class Column : public Element<Column> {
        public:
            explicit Column(const Key& key) : Element(key) { kiln_column_options_init(&m_O); }
            ~Column() { kiln_column(m_Key, m_M, &m_O, m_Content); }
            Column& gap(float dp) { return arrange(Arrange::gap(dp)); }
            Column& arrange(Arrange a) { m_O.vertical_arrangement = a; return *this; }
            // Where the elements sit across the column: the start, unless set.
            Column& align_items(Align a) { m_O.horizontal_alignment = a; return *this; }
            Column& content(Callback<kiln_fn> f) { detail::put(m_Content, std::move(f)); return *this; }
        private:
            kiln_column_options m_O;
            kiln_fn m_Content{};
        };

        class Stack : public Element<Stack> {
        public:
            explicit Stack(const Key& key) : Element(key) { kiln_box_options_init(&m_O); }
            ~Stack() { kiln_box(m_Key, m_M, &m_O, m_Content); }
            // Where the elements sit: the top start, unless set.
            Stack& align_items(Alignment a) { m_O.content_alignment = a; return *this; }
            Stack& center() { return align_items(Alignment::Center); }
            // Its elements are at least as large as it must be.
            Stack& propagate_min_size() { m_O.propagate_min_constraints = true; return *this; }
            Stack& content(Callback<kiln_fn> f) { detail::put(m_Content, std::move(f)); return *this; }
        private:
            kiln_box_options m_O;
            kiln_fn m_Content{};
        };

        class StackWithConstraints : public Element<StackWithConstraints> {
        public:
            StackWithConstraints(Callback<kiln_fn_constraints> content, const Key& key) : Element(key), m_Content(content.release()) { kiln_box_options_init(&m_O); }
            ~StackWithConstraints() { kiln_box_with_constraints(m_Key, m_M, &m_O, m_Content); }
            StackWithConstraints& align_items(Alignment a) { m_O.content_alignment = a; return *this; }
            StackWithConstraints& propagate_min_size() { m_O.propagate_min_constraints = true; return *this; }
        private:
            kiln_box_options m_O;
            kiln_fn_constraints m_Content;
        };

        class Spacer : public Element<Spacer> {
        public:
            explicit Spacer(const Key& key) : Element(key) {}
            ~Spacer() { kiln_spacer(m_Key, m_M); }
        };

        class Layout : public Element<Layout> {
        public:
            Layout(Callback<kiln_fn_measure> measure, const Key& key) : Element(key), m_Measure(measure.release()) {}
            ~Layout() { kiln_layout(m_Key, m_M, m_Measure, m_Content); }
            Layout& content(Callback<kiln_fn> f) { detail::put(m_Content, std::move(f)); return *this; }
        private:
            kiln_fn_measure m_Measure;
            kiln_fn m_Content{};
        };

        class Canvas : public Element<Canvas> {
        public:
            Canvas(Callback<kiln_fn_draw> on_draw, const Key& key) : Element(key), m_Draw(on_draw.release()) {}
            ~Canvas() { kiln_canvas(m_Key, m_M, m_Draw); }
        private:
            kiln_fn_draw m_Draw;
        };

        class Text : public Element<Text>, public Styled<Text> {
        public:
            Text(Words text, const Key& key) : Text(key) { m_Text = std::move(text); }
            Text(AnnotatedString text, const Key& key) : Text(key) { m_Annotated = std::move(text); }
            ~Text() {
                const TextStyleRef own = m_Ready ? TextStyleRef() : TextStyleRef::made([&] { return kiln_text_style_of(&m_Style); });
                const kiln_text_style* style = m_Ready ? m_Ready : own.get();
                m_O.inline_content = m_Inline.data();
                m_O.inline_content_count = m_Inline.size();
                if (m_Annotated) kiln_basic_annotated_text(m_Key, m_Annotated, m_M, style, &m_O);
                else kiln_basic_text(m_Key, m_Text.c_str(), m_M, style, &m_O);
            }
            // All of a style's settings, in place of those so far: before font_size() and the like.
            Text& style(const TextStyle& s) { m_Style = s.options(); m_Ready = nullptr; return *this; }
            // One of the theme's, as it is.
            Text& style(const kiln_text_style* s) { m_Ready = s; return *this; }
            // One of your own: merge(a, b), TextStyle().build().
            Text& style(TextStyleRef s) { m_Ready = m_Keep.put(std::move(s))->get(); return *this; }
            // At most `n` lines, the last ending in … when there is more.
            Text& max_lines(int32_t n) { m_O.max_lines = n; m_O.overflow = KILN_TEXT_OVERFLOW_ELLIPSIS; return *this; }
            Text& single_line() { return max_lines(1); }
            Text& min_lines(int32_t n) { m_O.min_lines = n; return *this; }
            Text& no_wrap() { m_O.soft_wrap = false; return *this; }
            Text& overflow(kiln_text_overflow o) { m_O.overflow = o; return *this; }
            // f(TextLayout), after each layout.
            Text& on_text_layout(Callback<kiln_fn_text_layout> f) { detail::put(m_O.on_text_layout, std::move(f)); return *this; }
            // As large as fits, one of text_auto_size_step_based(..)'s sizes.
            Text& auto_size(kiln_text_auto_size* sizes) { m_O.auto_size = sizes; return *this; }
            // Asked for the colour at each drawing: a colour that moves does not run the content again.
            Text& color_by(Callback<kiln_fn_to_color> f) { detail::put(m_O.color_by, std::move(f)); return *this; }
            // The element at the place TextBuilder::inline_content(id) made, width x height sp.
            // content(text) is given the text that stands for it.
            Text& inline_content(Words id, float width, float height, Callback<kiln_fn_text> content,
                                 kiln_placeholder_vertical_align align = KILN_PLACEHOLDER_TEXT_CENTER) {
                m_Inline.push_back({ m_Keep.str(std::move(id)), { width, KILN_TEXT_UNIT_SP }, { height, KILN_TEXT_UNIT_SP }, align, content.release() });
                return *this;
            }
        private:
            template<typename> friend class kpp::Styled;
            explicit Text(const Key& key) : Element(key), m_Text("") {
                kiln_text_style_options_init(&m_Style);
                kiln_basic_text_options_init(&m_O);
            }
            Words m_Text;
            AnnotatedString m_Annotated;
            StyleOptions m_Style;
            const kiln_text_style* m_Ready = nullptr;
            kiln_basic_text_options m_O;
            std::vector<kiln_inline_content> m_Inline;
        };

        class TextField : public Element<TextField>, public Styled<TextField> {
        public:
            TextField(kiln_text_field_state* state, const Key& key) : Element(key), m_State(state) {
                kiln_text_style_options_init(&m_Style);
                kiln_basic_text_field_options_init(&m_O);
            }
            ~TextField() {
                const TextStyleRef own = TextStyleRef::made([&] { return kiln_text_style_of(&m_Style); });
                m_O.text_style = own.get();
                kiln_basic_text_field(m_Key, m_State, m_M, &m_O);
            }
            TextField& style(const TextStyle& s) { m_Style = s.options(); return *this; }
            TextField& enabled(bool on) { m_O.enabled = on; return *this; }
            TextField& read_only(bool on = true) { m_O.read_only = on; return *this; }
            TextField& single_line(bool on = true) {
                kiln_text_field_line_limits l;
                kiln_text_field_line_limits_init(&l);
                if (on) kiln_text_field_line_limits_single_line(&l);
                return line_limits(l);
            }
            // text_field_line_limits_multi_line(min, max): as tall as its text, within these.
            TextField& line_limits(Built<kiln_text_field_line_limits> v) { m_O.line_limits = m_Keep.put(std::move(v))->get(); return *this; }
            TextField& cursor_color(kiln_color c) { return cursor_brush(kiln_brush_solid_color(c)); }
            TextField& cursor_brush(const kiln_brush* b) { m_O.cursor_brush = b; return *this; }
            // What changes or refuses the user's edits: input_by, input_max_length ...
            TextField& input_transformation(kiln_input_transformation* t) { m_O.input_transformation = t; return *this; }
            // What is shown in place of the text: output_by.
            TextField& output_transformation(kiln_output_transformation* t) { m_O.output_transformation = t; return *this; }
            TextField& keyboard_options(Built<kiln_keyboard_options> v) { m_O.keyboard_options = m_Keep.put(std::move(v))->get(); return *this; }
            // The keyboard's action key, or Enter in a single line; given the default action to call.
            TextField& on_keyboard_action(Callback<kiln_fn_fn> f) { detail::put(m_O.on_keyboard_action, std::move(f)); return *this; }
            // f(TextLayout), after each layout.
            TextField& on_text_layout(Callback<kiln_fn_text_layout> f) { detail::put(m_O.on_text_layout, std::move(f)); return *this; }
            // Draws around the text: given the field's inner part, which it shows once by calling it.
            TextField& decorator(Callback<kiln_fn_fn> f) { detail::put(m_O.decorator, std::move(f)); return *this; }
            TextField& interaction_source(kiln_interaction_source* s) { m_O.interaction_source = s; return *this; }
            TextField& scroll_state(kiln_scroll_state* s) { m_O.scroll_state = s; return *this; }
            // Misspelled words get a red line; a tap on one offers others.
            TextField& spell_check(bool on = true) { m_O.spell_check = on; return *this; }
        private:
            template<typename> friend class kpp::Styled;
            kiln_text_field_state* m_State;
            StyleOptions m_Style;
            kiln_basic_text_field_options m_O;
        };

        class Icon : public Element<Icon> {
        public:
            Icon(const char* icon, const Key& key) : Element(key), m_Icon(icon) {}
            ~Icon() { kiln_icon(m_Key, m_Icon, m_Description, m_M, m_Tint); }
            Icon& tint(kiln_color c) { m_Tint = c; return *this; }
            // What a screen reader says; without it, it is decoration.
            Icon& describe(Words d) { m_Description = m_Keep.str(std::move(d)); return *this; }
        private:
            const char* m_Icon;
            const char* m_Description = nullptr;
            kiln_color m_Tint = KILN_COLOR_UNSPECIFIED;
        };

        class Image : public Element<Image> {
        public:
            Image(const kiln_image_bitmap* bitmap, const Key& key) : Element(key), m_Bitmap(bitmap) { kiln_image_options_init(&m_O); }
            ~Image() { kiln_image(m_Key, m_Bitmap, m_Description, m_M, &m_O); }
            Image& describe(Words d) { m_Description = m_Keep.str(std::move(d)); return *this; }
            Image& scale_to(kiln_content_scale s) { m_O.content_scale = s; return *this; }
            Image& align_image(Alignment a) { m_O.alignment = a; return *this; }
            Image& image_alpha(float a) { m_O.alpha = a; return *this; }
        private:
            const kiln_image_bitmap* m_Bitmap;
            const char* m_Description = nullptr;
            kiln_image_options m_O;
        };

        class AsyncImage : public Element<AsyncImage> {
        public:
            AsyncImage(Words address, const Key& key) : Element(key), m_Address(std::move(address)) { kiln_async_image_options_init(&m_O); }
            ~AsyncImage() { kiln_async_image(m_Key, m_Address.c_str(), m_Description, m_M, &m_O); }
            AsyncImage& describe(Words d) { m_Description = m_Keep.str(std::move(d)); return *this; }
            AsyncImage& scale_to(kiln_content_scale s) { m_O.content_scale = s; return *this; }
            AsyncImage& align_image(Alignment a) { m_O.alignment = a; return *this; }
            AsyncImage& image_alpha(float a) { m_O.alpha = a; return *this; }
            // Drawn while it loads.
            AsyncImage& placeholder(kiln_color c) { m_O.placeholder_color = c; return *this; }
            AsyncImage& placeholder(RefArg<ImageBitmap> b) { m_O.placeholder = m_Keep.ref(std::move(b)); return *this; }
            // Drawn when it cannot be loaded.
            AsyncImage& error(kiln_color c) { m_O.error_color = c; return *this; }
            AsyncImage& error(RefArg<ImageBitmap> b) { m_O.error = m_Keep.ref(std::move(b)); return *this; }
            // Fades in over `ms` when it was not in memory.
            AsyncImage& crossfade(int32_t ms) { m_O.crossfade_ms = ms; return *this; }
            // Round corners in the picture itself, px of it.
            AsyncImage& corner_radius(float px) { m_O.corner_radius = px; return *this; }
            // The largest circle in its middle.
            AsyncImage& circle_crop() { m_O.circle_crop = true; return *this; }
            // 0: loading, 1: loaded, 2: failed.
            AsyncImage& on_state(Callback<kiln_fn_int> f) { detail::put(m_O.on_state, std::move(f)); return *this; }
        private:
            Words m_Address;
            const char* m_Description = nullptr;
            kiln_async_image_options m_O;
        };

        class AndroidView : public Element<AndroidView> {
        public:
            AndroidView(Callback<kiln_fn_view_factory> factory, const Key& key) : Element(key), m_Factory(factory.release()) {}
            AndroidView(Words class_name, const Key& key) : Element(key), m_Class(std::move(class_name)) {}
            ~AndroidView() {
                if (m_Class.c_str()) kiln_android_view_class(m_Key, m_M, m_Class.c_str(), &m_O);
                else kiln_android_view(m_Key, m_M, m_Factory, &m_O);
            }
            // f(env, view) after the View is made and after each time the content runs again.
            AndroidView& update(Callback<kiln_fn_view> f) { detail::put(m_O.update, std::move(f)); return *this; }
            // The View is kept with a reused lazy item and reset here.
            AndroidView& on_reset(Callback<kiln_fn_view> f) { detail::put(m_O.on_reset, std::move(f)); return *this; }
            // The View leaves for good.
            AndroidView& on_release(Callback<kiln_fn_view> f) { detail::put(m_O.on_release, std::move(f)); return *this; }
            // It is only looked at: touches go to what is behind it.
            AndroidView& ignores_touches(bool on = true) { m_O.ignores_touches = on; return *this; }
        private:
            kiln_fn_view_factory m_Factory{};
            Words m_Class = nullptr;
            kiln_android_view_options m_O{};
        };

        // What the lazy lists and grids share: D is the element, O its options.
        template<typename D, typename O>
        class Lazy : public Element<D> {
        public:
            // Space around the items, which scrolls with them.
            D& content_padding(float all) { return content_padding(kiln_padding{ all, all, all, all }); }
            D& content_padding(kiln_padding p) { m_O.content_padding = p; return d(); }
            // From the end, as a chat is.
            D& reversed(bool on = true) { m_O.reverse_layout = on; return d(); }
            D& scrollable(bool by_touch) { m_O.user_scroll_enabled = by_touch; return d(); }
            D& fling_behavior(const kiln_fling_behavior* f) { m_O.fling_behavior = f; return d(); }
            // What happens at the ends, instead of the platform's stretch; nullptr: nothing.
            D& overscroll(kiln_overscroll_effect* effect) { m_O.overscroll = effect; m_O.overscroll_enabled = effect != nullptr; return d(); }
            // How far beyond the ends items are kept ready (lazy_cache_window).
            D& cache_window(kiln_lazy_layout_cache_window* window) { m_O.cache_window = window; return d(); }
        protected:
            Lazy(const Key& key, void (*init)(O*)) : Element<D>(key) { init(&m_O); }
            O m_O;
        private:
            D& d() { return static_cast<D&>(*this); }
        };

        template<bool Vertical>
        class LazyList : public Lazy<LazyList<Vertical>, kiln_lazy_list_options> {
        public:
            LazyList(Callback<kiln_fn_lazy> content, const Key& key) : LazyList::Lazy(key, kiln_lazy_list_options_init), m_Content(content.release()) {}
            ~LazyList() { (Vertical ? kiln_lazy_column : kiln_lazy_row)(this->m_Key, this->m_M, m_State, &this->m_O, m_Content); }
            LazyList& state(kiln_lazy_list_state* s) { m_State = s; return *this; }
            // Space between the items, dp.
            LazyList& gap(float dp) { return arrange(Arrange::gap(dp)); }
            LazyList& arrange(Arrange a) { this->m_O.has_arrangement = true; this->m_O.arrangement = a; return *this; }
            LazyList& align_items(Align a) { this->m_O.alignment = a; return *this; }
        private:
            kiln_lazy_list_state* m_State = nullptr;
            kiln_fn_lazy m_Content;
        };

        template<bool Vertical>
        class LazyGrid : public Lazy<LazyGrid<Vertical>, kiln_lazy_grid_options> {
        public:
            LazyGrid(Cells cells, Callback<kiln_fn_lazy_grid> content, const Key& key)
                : LazyGrid::Lazy(key, kiln_lazy_grid_options_init), m_Cells(cells), m_Content(content.release()) {}
            ~LazyGrid() { (Vertical ? kiln_lazy_vertical_grid : kiln_lazy_horizontal_grid)(this->m_Key, this->m_M, m_Cells, m_State, &this->m_O, m_Content); }
            LazyGrid& state(kiln_lazy_grid_state* s) { m_State = s; return *this; }
            // Space between the items, dp: both ways, or along and across.
            LazyGrid& gap(float dp) { return gap(dp, dp); }
            LazyGrid& gap(float along, float across) { return arrange(Arrange::gap(along), Arrange::gap(across)); }
            LazyGrid& arrange(Arrange along, Arrange across) { this->m_O.main_axis_arrangement = along; this->m_O.cross_axis_arrangement = across; return *this; }
        private:
            Cells m_Cells;
            kiln_lazy_grid_state* m_State = nullptr;
            kiln_fn_lazy_grid m_Content;
        };

        template<bool Vertical>
        class StaggeredGrid : public Lazy<StaggeredGrid<Vertical>, kiln_staggered_grid_options> {
        public:
            StaggeredGrid(Cells cells, Callback<kiln_fn_staggered_grid> content, const Key& key)
                : StaggeredGrid::Lazy(key, kiln_staggered_grid_options_init), m_Cells(cells), m_Content(content.release()) {}
            ~StaggeredGrid() {
                (Vertical ? kiln_vertical_staggered_grid : kiln_horizontal_staggered_grid)(this->m_Key, this->m_M, m_Cells, m_State, &this->m_O, m_Content);
            }
            StaggeredGrid& state(kiln_staggered_grid_state* s) { m_State = s; return *this; }
            StaggeredGrid& gap(float dp) { return gap(dp, dp); }
            // How the lanes share the space across.
            StaggeredGrid& arrange(Arrange across) { this->m_O.cross_axis_arrangement = across; return *this; }
            StaggeredGrid& gap(float along, float across) {
                this->m_O.main_axis_item_spacing = along;
                this->m_O.cross_axis_arrangement = Arrange::gap(across);
                return *this;
            }
        private:
            Cells m_Cells;
            kiln_staggered_grid_state* m_State = nullptr;
            kiln_fn_staggered_grid m_Content;
        };

        template<bool Vertical>
        class Pager : public Element<Pager<Vertical>> {
        public:
            Pager(kiln_pager_state* state, Callback<kiln_fn_int> page, const Key& key) : Pager::Element(key), m_State(state), m_Page(page.release()) { kiln_pager_options_init(&m_O); }
            ~Pager() { (Vertical ? kiln_vertical_pager : kiln_horizontal_pager)(this->m_Key, this->m_M, m_State, &m_O, m_Page); }
            Pager& content_padding(float all) { return content_padding(kiln_padding{ all, all, all, all }); }
            Pager& content_padding(kiln_padding p) { m_O.content_padding = p; return *this; }
            // Space between the pages, dp.
            Pager& gap(float dp) { m_O.page_spacing = dp; return *this; }
            // Pages made ahead, on each side of the ones in view.
            Pager& keep_ready(int32_t pages) { m_O.beyond_viewport_page_count = pages; return *this; }
            Pager& scrollable(bool by_touch) { m_O.user_scroll_enabled = by_touch; return *this; }
            Pager& reversed(bool on = true) { m_O.reverse_layout = on; return *this; }
            // Pages so long, dp, instead of as long as the pager; or as size(available, spacing) says, px.
            Pager& page_size(float dp) { m_O.page_size = dp; return *this; }
            template<typename F> requires std::is_invocable_r_v<int32_t, F, int32_t, int32_t> Pager& page_size(F&& size) {
                detail::put(m_O.page_size_by, Callback<kiln_fn_page_size>(std::forward<F>(size)));
                return *this;
            }
            // Where the current page rests: 0 the start, 1 the centre, 2 the end.
            Pager& snap_position(int32_t position) { m_O.snap_position = position; return *this; }
            // How many pages one fling may go (0: any number), and the part of a page a slow drag must pass to go on.
            Pager& snap(int32_t pages, float threshold = 0.5f) { m_O.snap_pages = pages; m_O.snap_threshold = threshold; return *this; }
            // Pages smaller than the pager across: -1 at the top or start, 0 in the middle, 1.
            Pager& align_pages(float bias) { m_O.cross_alignment = bias; return *this; }
            // key(page): what keeps a page's state when it moves.
            template<typename K> Pager& page_key(K&& key) {
                detail::put(m_O.page_key, Callback<kiln_fn_item_key>([f = std::forward<K>(key)](int32_t i) mutable -> kiln_key { return Key(f(i)); }));
                return *this;
            }
            // How a fling goes on, instead of onto a page.
            Pager& fling(const kiln_fling_behavior* fling) { m_O.fling = fling; return *this; }
            // What happens at the ends, instead of the platform's stretch; nullptr: nothing.
            Pager& overscroll(kiln_overscroll_effect* effect) { m_O.overscroll = effect; m_O.overscroll_enabled = effect != nullptr; return *this; }
            // What scrolls inside a page tells this, instead of what settles the pager first.
            Pager& page_nested_scroll(const kiln_nested_scroll_connection* connection) { m_O.nested_scroll = connection; return *this; }
        private:
            kiln_pager_state* m_State;
            kiln_fn_int m_Page;
            kiln_pager_options m_O;
        };
    }

    // Elements side by side.
    inline elements::Row row(Key key = {}) { return elements::Row(key); }
    // Elements one below another.
    inline elements::Column column(Key key = {}) { return elements::Column(key); }
    // Elements on top of each other, the last in front (Compose's Box).
    inline elements::Stack stack(Key key = {}) { return elements::Stack(key); }
    // Content that is told the space it has, a kiln_constraints in dp (a maximum may be infinite).
    inline elements::StackWithConstraints stack_with_constraints(Callback<kiln_fn_constraints> content, Key key = {}) { return elements::StackWithConstraints(std::move(content), key); }
    // Empty space.
    inline elements::Spacer spacer(Key key = {}) { return elements::Spacer(key); }
    // A layout of your own: measure(Measure, kiln_measurable* const*, size_t, kiln_int_constraints)
    // -> Measure::layout(..) measures and places the content's elements (each a Measurable).
    inline elements::Layout layout(Callback<kiln_fn_measure> measure, Key key = {}) { return elements::Layout(std::move(measure), key); }
    // A drawing: on_draw(Draw).
    inline elements::Canvas canvas(Callback<kiln_fn_draw> on_draw, Key key = {}) { return elements::Canvas(std::move(on_draw), key); }

    // Text with a style of its own; m3::text takes the theme's.
    inline elements::Text text(Words text, Key key = {}) { return elements::Text(std::move(text), key); }
    // The same with styled parts and links (TextBuilder).
    inline elements::Text text(AnnotatedString text, Key key = {}) { return elements::Text(std::move(text), key); }
    // A place to write, with nothing drawn around it.
    inline elements::TextField text_field(kiln_text_field_state* state, Key key = {}) { return elements::TextField(state, key); }

    // An icon of kiln_icons.h (KILN_ICON_SEARCH), of the app's icons/ folder (R::icon::logo) or any
    // SVG document, in its own colours unless tinted, 24 dp unless sized. m3::icon takes the theme's colour.
    inline elements::Icon icon(const char* icon, Key key = {}) { return elements::Icon(icon, key); }
    inline elements::Image image(const kiln_image_bitmap* bitmap, Key key = {}) { return elements::Image(bitmap, key); }
    // An image loaded in the background: an https, content or file address, a path, or asset:///path.
    inline elements::AsyncImage async_image(Words address, Key key = {}) { return elements::AsyncImage(std::move(address), key); }
    // An Android View: factory(env, context) returns a local reference to a new one.
    inline elements::AndroidView android_view(Callback<kiln_fn_view_factory> factory, Key key = {}) { return elements::AndroidView(std::move(factory), key); }
    // An Android View of a class with a (Context) constructor, such as "android.webkit.WebView".
    inline elements::AndroidView android_view_class(Words class_name, Key key = {}) { return elements::AndroidView(std::move(class_name), key); }

    // Lazy lists: only the elements in view exist. content(Lazy) gives the items:
    // lazy_column([=](kpp::Lazy s) { s.items(100, [](int32_t i) { kpp::text(i); }); });
    namespace detail {
        template<typename CFn, typename Scope, typename F> Callback<CFn> LazyContent(F&& f) {
            return fn<CFn>([c = std::forward<F>(f)](auto* s) mutable { c(Scope(s)); });
        }
    }
    // A scrolling column of any number of items.
    template<typename F> elements::LazyList<true> lazy_column(F&& content, Key key = {}) {
        return elements::LazyList<true>(detail::LazyContent<kiln_fn_lazy, Lazy>(std::forward<F>(content)), key);
    }
    template<typename F> elements::LazyList<false> lazy_row(F&& content, Key key = {}) {
        return elements::LazyList<false>(detail::LazyContent<kiln_fn_lazy, Lazy>(std::forward<F>(content)), key);
    }
    // A grid that scrolls down: lazy_grid(kpp::Cells::adaptive(120), [=](kpp::LazyGrid s) { ... });
    template<typename F> elements::LazyGrid<true> lazy_grid(Cells columns, F&& content, Key key = {}) {
        return elements::LazyGrid<true>(columns, detail::LazyContent<kiln_fn_lazy_grid, LazyGrid>(std::forward<F>(content)), key);
    }
    // A grid that scrolls sideways.
    template<typename F> elements::LazyGrid<false> lazy_grid_row(Cells rows, F&& content, Key key = {}) {
        return elements::LazyGrid<false>(rows, detail::LazyContent<kiln_fn_lazy_grid, LazyGrid>(std::forward<F>(content)), key);
    }
    // A grid that scrolls down, whose items have heights of their own.
    template<typename F> elements::StaggeredGrid<true> staggered_grid(Cells columns, F&& content, Key key = {}) {
        return elements::StaggeredGrid<true>(columns, detail::LazyContent<kiln_fn_staggered_grid, StaggeredGrid>(std::forward<F>(content)), key);
    }
    template<typename F> elements::StaggeredGrid<false> staggered_grid_row(Cells rows, F&& content, Key key = {}) {
        return elements::StaggeredGrid<false>(rows, detail::LazyContent<kiln_fn_staggered_grid, StaggeredGrid>(std::forward<F>(content)), key);
    }
    // Pages to swipe through; page(index) shows one.
    inline elements::Pager<false> horizontal_pager(PagerState state, Callback<kiln_fn_int> page, Key key = {}) { return elements::Pager<false>(state, std::move(page), key); }
    inline elements::Pager<true> vertical_pager(PagerState state, Callback<kiln_fn_int> page, Key key = {}) { return elements::Pager<true>(state, std::move(page), key); }
}
#endif
