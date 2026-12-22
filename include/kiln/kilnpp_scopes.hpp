// kiln++: what callbacks are given (drawing, measuring, positions, text layouts, intents), text
// with styled parts, drawing frames by hand and offline licences. Included by kilnpp.hpp.
//
// The scopes are made from the C pointers a callback gets, so naming one as the parameter is enough:
// kpp::canvas([](kpp::DrawScope d) { d.draw_circle(red, 50, 50, 20); });
#pragma once

#include <kiln/kilnpp.hpp>

#include <span>

namespace kpp {

    // --- Drawing --------------------------------------------------------------------------------

    // Drawn as a line `width` px wide instead of filled.
    inline kiln_draw_style stroke(float width, kiln_stroke_cap cap = KILN_STROKE_CAP_BUTT, kiln_stroke_join join = KILN_STROKE_JOIN_MITER, float miter = 4) {
        kiln_draw_style s{};
        s.width = width, s.miter = miter, s.cap = cap, s.join = join;
        return s;
    }

    // A drawing (px, y down); only valid inside its callback.
    class DrawScope {
        using Style = std::optional<kiln_draw_style>;
        static const kiln_draw_style* p(const Style& s) { return s ? &*s : nullptr; }
    public:
        DrawScope(kiln_draw_scope* s) : m_S(s) {}
        operator kiln_draw_scope*() const { return m_S; }
        kiln_size size() const { return kiln_draw_scope_size(m_S); }
        float density() const { return kiln_draw_scope_density(m_S); }
        bool is_rtl() const { return kiln_draw_scope_is_rtl(m_S); }
        // Filled, or with a stroke(width).
        void draw_rect(kiln_color c, float x, float y, float w, float h, Style style = {}) const { kiln_draw_rect(m_S, c, { x, y }, { w, h }, p(style)); }
        void draw_round_rect(kiln_color c, float x, float y, float w, float h, float radius, Style style = {}) const {
            kiln_draw_round_rect(m_S, c, { x, y }, { w, h }, radius, p(style));
        }
        void draw_circle(kiln_color c, float x, float y, float radius, Style style = {}) const { kiln_draw_circle(m_S, c, { x, y }, radius, p(style)); }
        void draw_oval(kiln_color c, float x, float y, float w, float h, Style style = {}) const { kiln_draw_oval(m_S, c, { x, y }, { w, h }, p(style)); }
        // Degrees, clockwise from the right; use_center: a slice of a pie.
        void draw_arc(kiln_color c, float start, float sweep, bool use_center, float x, float y, float w, float h, Style style = {}) const {
            kiln_draw_arc(m_S, c, start, sweep, use_center, { x, y }, { w, h }, p(style));
        }
        void draw_line(kiln_color c, float x0, float y0, float x1, float y1, float width, kiln_stroke_cap cap = KILN_STROKE_CAP_BUTT) const {
            kiln_draw_line(m_S, c, { x0, y0 }, { x1, y1 }, width, cap);
        }
        void draw_path(const kiln_path* path, kiln_color c, Style style = {}) const { kiln_draw_path(m_S, path, c, p(style)); }
        // A picture with its top left corner there, in its own size.
        void draw_image(const kiln_image_bitmap* image, float x = 0, float y = 0, float alpha = 1) const { kiln_draw_image(m_S, image, { x, y }, alpha); }
        // In draw_with_content: what the element itself draws.
        void draw_content() const { kiln_draw_content(m_S); }
        // What follows is moved, turned, cut and faded until the matching restore.
        void save() const { kiln_draw_save(m_S); }
        void restore() const { kiln_draw_restore(m_S); }
        void translate(float dx, float dy) const { kiln_draw_translate(m_S, dx, dy); }
        // Around a point.
        void rotate(float degrees, float x, float y) const { kiln_draw_rotate(m_S, degrees, { x, y }); }
        void scale(float sx, float sy, float x, float y) const { kiln_draw_scale(m_S, sx, sy, { x, y }); }
        void clip_rect(kiln_rect r, float corner_radius = 0) const { kiln_draw_clip_rect(m_S, r, corner_radius); }
        void clip_path(const kiln_path* path) const { kiln_draw_clip_path(m_S, path); }
        void multiply_alpha(float alpha) const { kiln_draw_multiply_alpha(m_S, alpha); }
    private:
        kiln_draw_scope* m_S;
    };

    // --- Measuring and placing (px); valid during the measure pass -------------------------------

    class Placeable {
    public:
        Placeable(kiln_placeable* p) : m_P(p) {}
        operator kiln_placeable*() const { return m_P; }
        int32_t width() const { return kiln_placeable_width(m_P); }
        int32_t height() const { return kiln_placeable_height(m_P); }
        // Where a line (first_baseline()) is in it; INT32_MIN when it has none.
        int32_t line(const kiln_alignment_line* line) const { return kiln_placeable_get(m_P, line); }
    private:
        kiln_placeable* m_P;
    };
    inline const kiln_alignment_line* first_baseline() { return kiln_first_baseline(); }
    inline const kiln_alignment_line* last_baseline() { return kiln_last_baseline(); }
    // A line of your own, the same one for the same name; a layout around several that have it takes the last, or the first.
    inline const kiln_alignment_line* horizontal_line(const char* name, bool last = false) { return kiln_alignment_line_named(name, true, last); }
    inline const kiln_alignment_line* vertical_line(const char* name, bool last = false) { return kiln_alignment_line_named(name, false, last); }

    // A line that a layout gives everything inside it, however deep (MeasureResult::ruler), read while placing.
    // The same one for the same name; vertical: a distance from the left.
    inline const kiln_ruler* vertical_ruler(const char* name) { return kiln_ruler_named(name, true); }
    inline const kiln_ruler* horizontal_ruler(const char* name) { return kiln_ruler_named(name, false); }
    // An edge of the system's insets: side KILN_SIDES_LEFT, _TOP, _RIGHT or _BOTTOM.
    inline const kiln_ruler* insets_ruler(kiln_window_insets_type type, uint32_t side) { return kiln_window_insets_ruler(type, side); }

    class Measurable {
    public:
        Measurable(kiln_measurable* m) : m_M(m) {}
        operator kiln_measurable*() const { return m_M; }
        Placeable measure(kiln_int_constraints c) const { return kiln_measurable_measure(m_M, c); }
        std::optional<std::string> layout_id() const { return detail::Opt(kiln_measurable_layout_id(m_M)); }
        // What the element says with layout_number.
        float layout_number(const char* name, float fallback = 0) const { return kiln_measurable_layout_number(m_M, name, fallback); }
        // The size it wants when the other side is so long.
        int32_t min_intrinsic_width(int32_t height) const { return kiln_measurable_min_intrinsic_width(m_M, height); }
        int32_t max_intrinsic_width(int32_t height) const { return kiln_measurable_max_intrinsic_width(m_M, height); }
        int32_t min_intrinsic_height(int32_t width) const { return kiln_measurable_min_intrinsic_height(m_M, width); }
        int32_t max_intrinsic_height(int32_t width) const { return kiln_measurable_max_intrinsic_height(m_M, width); }
    private:
        kiln_measurable* m_M;
    };

    class PlacementScope {
    public:
        PlacementScope(kiln_placement_scope* s) : m_S(s) {}
        operator kiln_placement_scope*() const { return m_S; }
        void place(Placeable p, int32_t x, int32_t y) const { kiln_place(m_S, p, x, y); }
        // From the right in languages written from right to left.
        void place_relative(Placeable p, int32_t x, int32_t y) const { kiln_place_relative(m_S, p, x, y); }
        // Over those with a lower z, whatever their order.
        void place_at(Placeable p, int32_t x, int32_t y, float z) const { kiln_place_at(m_S, p, x, y, z); }
        // In a layer of its own: block(GraphicsLayerParams&) turns, fades or scales it.
        template<typename B> void place_with_layer(Placeable p, int32_t x, int32_t y, B&& block, float z = 0) const {
            kiln_placement_scope_place_with_layer(m_S, p, x, y, fn<kiln_fn_graphics_layer_params>(std::forward<B>(block)), z);
        }
        // What `place` places is scrolled there: elements that animate their place do not follow it.
        template<typename P> void scrolled(P&& place) const { kiln_placement_scope_scrolled(m_S, fn<kiln_fn>(std::forward<P>(place))); }
        // The layout that is placing; NULL when it is not known yet. Reading it places again when it moves.
        const kiln_layout_coordinates* coordinates() const { return kiln_placement_scope_coordinates(m_S); }
        // Where the ruler is in this layout, px, or `fallback` when no layout around it has it.
        float ruler(const kiln_ruler* ruler, float fallback) const { return kiln_placement_scope_ruler(m_S, ruler, fallback); }
    private:
        kiln_placement_scope* m_S;
    };

    // What a measure callback returns.
    class MeasureResult {
    public:
        MeasureResult(kiln_measure_result* r) : m_R(r) {}
        operator kiln_measure_result*() const { return m_R; }
        // The layout has the line there, px.
        MeasureResult line(const kiln_alignment_line* line, int32_t position) const { return kiln_measure_result_set_line(m_R, line, position); }
        // Everything inside it finds the ruler there, px.
        MeasureResult ruler(const kiln_ruler* ruler, float position) const { return kiln_measure_result_set_ruler(m_R, ruler, position); }
    private:
        kiln_measure_result* m_R;
    };

    class MeasureScope {
    public:
        MeasureScope(kiln_measure_scope* s) : m_S(s) {}
        operator kiln_measure_scope*() const { return m_S; }
        float density() const { return kiln_measure_scope_density(m_S); }
        bool is_rtl() const { return kiln_measure_scope_is_rtl(m_S); }
        // This measure finds out where all will be; the one after it moves there (lookahead_layout).
        bool is_looking_ahead() const { return kiln_measure_scope_is_looking_ahead(m_S); }
        // The callback's result: a size, and place(PlacementScope) to put what was measured.
        template<typename P> MeasureResult layout(int32_t width, int32_t height, P&& place) const {
            return kiln_measure_scope_layout(m_S, width, height, fn<kiln_fn_place>(std::forward<P>(place)));
        }
    private:
        kiln_measure_scope* m_S;
    };

    // Where an element is, px; only valid inside the callback that gave it.
    class LayoutCoordinates {
    public:
        LayoutCoordinates(const kiln_layout_coordinates* c) : m_C(c) {}
        operator const kiln_layout_coordinates*() const { return m_C; }
        bool is_attached() const { return kiln_layout_coordinates_is_attached(m_C); }
        kiln_int_size size() const { return kiln_layout_coordinates_size(m_C); }
        kiln_offset position_in_root() const { return kiln_layout_coordinates_position_in_root(m_C); }
        kiln_rect bounds_in_root() const { return kiln_layout_coordinates_bounds_in_root(m_C); }
        kiln_offset position_in_window() const { return kiln_layout_coordinates_position_in_window(m_C); }
        kiln_rect bounds_in_window() const { return kiln_layout_coordinates_bounds_in_window(m_C); }
        kiln_offset position_in_parent() const { return kiln_layout_coordinates_position_in_parent(m_C); }
        kiln_rect bounds_in_parent() const { return kiln_layout_coordinates_bounds_in_parent(m_C); }
        // A point of `source` in this one's space.
        kiln_offset local_position_of(LayoutCoordinates source, kiln_offset in_source = {}) const {
            return kiln_layout_coordinates_local_position_of(m_C, source, in_source);
        }
        kiln_rect local_bounding_box_of(LayoutCoordinates source) const { return kiln_layout_coordinates_local_bounding_box_of(m_C, source); }
    private:
        const kiln_layout_coordinates* m_C;
    };

    // --- Text -----------------------------------------------------------------------------------

    // How a text was laid out. Offsets count UTF-16 units, as Compose's do; positions are px in the
    // text's space. It can be kept.
    class TextLayout {
    public:
        TextLayout(const kiln_text_layout_result* l) : m_L(kiln_text_layout_result_keep(l)) {}
        TextLayout(const TextLayout& o) : TextLayout(o.m_L) {}
        TextLayout& operator=(TextLayout o) noexcept { std::swap(m_L, o.m_L); return *this; }
        ~TextLayout() { kiln_text_layout_result_free(m_L); }
        operator const kiln_text_layout_result*() const { return m_L; }
        kiln_int_size size() const { return kiln_text_layout_result_size(m_L); }
        float first_baseline() const { return kiln_text_layout_result_first_baseline(m_L); }
        float last_baseline() const { return kiln_text_layout_result_last_baseline(m_L); }
        bool did_overflow_width() const { return kiln_text_layout_result_did_overflow_width(m_L); }
        bool did_overflow_height() const { return kiln_text_layout_result_did_overflow_height(m_L); }
        // Some of the text is not shown.
        bool has_visual_overflow() const { return kiln_text_layout_result_has_visual_overflow(m_L); }
        int32_t line_count() const { return kiln_text_layout_result_line_count(m_L); }
        int32_t line_start(int32_t line) const { return kiln_text_layout_result_line_start(m_L, line); }
        // visible: without the spaces and the line break at its end.
        int32_t line_end(int32_t line, bool visible = false) const { return kiln_text_layout_result_line_end(m_L, line, visible); }
        bool is_line_ellipsized(int32_t line) const { return kiln_text_layout_result_is_line_ellipsized(m_L, line); }
        float line_top(int32_t line) const { return kiln_text_layout_result_line_top(m_L, line); }
        float line_bottom(int32_t line) const { return kiln_text_layout_result_line_bottom(m_L, line); }
        float line_baseline(int32_t line) const { return kiln_text_layout_result_line_baseline(m_L, line); }
        float line_left(int32_t line) const { return kiln_text_layout_result_line_left(m_L, line); }
        float line_right(int32_t line) const { return kiln_text_layout_result_line_right(m_L, line); }
        int32_t line_for_offset(int32_t offset) const { return kiln_text_layout_result_line_for_offset(m_L, offset); }
        int32_t line_for_vertical_position(float y) const { return kiln_text_layout_result_line_for_vertical_position(m_L, y); }
        // Where `offset` is along its line; primary: in the direction the paragraph is read.
        float horizontal_position(int32_t offset, bool primary = true) const { return kiln_text_layout_result_horizontal_position(m_L, offset, primary); }
        int32_t offset_for_position(float x, float y) const { return kiln_text_layout_result_offset_for_position(m_L, { x, y }); }
        kiln_rect bounding_box(int32_t offset) const { return kiln_text_layout_result_bounding_box(m_L, offset); }
        kiln_rect cursor_rect(int32_t offset) const { return kiln_text_layout_result_cursor_rect(m_L, offset); }
    private:
        kiln_text_layout_result* m_L;
    };

    // Text with styled parts and links, shown by text(..):
    //   kpp::TextBuilder().text("Read the ").link("https://example.com", "guide")
    //       .styled(kpp::TextStyle().bold(), [](kpp::TextBuilder& b) { b.text(" first"); }).build()
    class AnnotatedString : public Ref<kiln_annotated_string, kiln_annotated_string_keep, kiln_annotated_string_free> {
    public:
        AnnotatedString() = default;
        AnnotatedString(Ref r) : Ref(std::move(r)) {}
        // HTML as Android reads it: b, i, u, headings, lists, links ... link_style: how links look
        // (a kpp::TextStyle, or one of the theme's). on_link(address): in place of opening it.
        static AnnotatedString from_html(Str html) { return Ref::made([&] { return kiln_annotated_string_from_html(html.c_str(), nullptr, {}); }); }
        template<typename S> static AnnotatedString from_html(Str html, const S& link_style, Callback<kiln_fn_str> on_link = {}) {
            if constexpr (std::is_convertible_v<const S&, const kiln_text_style*>) {
                return Ref::made([&] { return kiln_annotated_string_from_html(html.c_str(), link_style, on_link.release()); });
            } else {
                return Ref::made([&] { return kiln_annotated_string_from_html(html.c_str(), kiln_text_style_of(&link_style.options()), on_link.release()); });
            }
        }
        std::string text() const { return kiln_annotated_string_text(*this); }
        int32_t length() const { return kiln_annotated_string_length(*this); }   // UTF-16 units
        // In other letters: KILN_CASE_UPPER ...; its styles go with them. language: the user's when empty.
        AnnotatedString change_case(kiln_case_change change, Str language = "") const { return Ref::made([&] { return kiln_annotated_string_change_case(*this, change, language.c_str()); }); }
        // Its value there; nullopt: none.
        std::optional<std::string> annotation(Str tag, int32_t offset) const {
            const char* v = kiln_annotated_string_annotation(*this, tag.c_str(), offset);
            return v ? std::optional<std::string>(v) : std::nullopt;
        }
    };
    class TextBuilder {
    public:
        TextBuilder() : m_B(kiln_text_builder_new()) {}
        ~TextBuilder() { kiln_text_builder_free(m_B); }
        TextBuilder(const TextBuilder&) = delete;
        TextBuilder& operator=(const TextBuilder&) = delete;
        TextBuilder& text(Str t) { kiln_text_builder_append(m_B, t.c_str()); return *this; }
        // What part(builder) adds has this style: a kpp::TextStyle, or one of the theme's.
        template<typename S, typename F> TextBuilder& styled(const S& style, F&& part) {
            if constexpr (std::is_convertible_v<const S&, const kiln_text_style*>) {
                kiln_text_builder_push_style(m_B, style);
            } else {
                kiln_text_builder_push_style(m_B, TextStyleRef::made([&] { return kiln_text_style_of(&style.options()); }));
            }
            return Rest(part);
        }
        // Opens `url` when pressed.
        TextBuilder& link(Str url, Str shown) {
            kiln_text_builder_push_link_url(m_B, url.c_str(), kiln_fn_str{});
            return Rest([&](TextBuilder& b) { b.text(shown); });
        }
        // The same, with on_click(url) in place of opening it.
        template<typename F> TextBuilder& link(Str url, Callback<kiln_fn_str> on_click, F&& part) {
            kiln_text_builder_push_link_url(m_B, url.c_str(), on_click.release());
            return Rest(part);
        }
        // A part that can be pressed: on_click(tag).
        template<typename F> TextBuilder& clickable(Str tag, Callback<kiln_fn_str> on_click, F&& part) {
            kiln_text_builder_push_link_clickable(m_B, tag.c_str(), on_click.release());
            return Rest(part);
        }
        // Room for the element that the text's inline_content(id, ..) shows; `instead` is what is
        // copied and read aloud.
        TextBuilder& inline_content(Str id, Str instead = nullptr) { kiln_text_builder_append_inline_content(m_B, id.c_str(), instead.c_str()); return *this; }
        // A paragraph of its own: the style's alignment, line height, indent ...
        template<typename S, typename F> TextBuilder& paragraph(const S& style, F&& part) {
            if constexpr (std::is_convertible_v<const S&, const kiln_text_style*>) {
                kiln_text_builder_push_paragraph(m_B, style);
            } else {
                kiln_text_builder_push_paragraph(m_B, TextStyleRef::made([&] { return kiln_text_style_of(&style.options()); }));
            }
            return Rest(part);
        }
        // An item of a list, behind a dot; one within another is further in.
        template<typename F> TextBuilder& bullet(F&& part) { kiln_text_builder_push_bullet(m_B); return Rest(part); }
        // A note to find again with AnnotatedString::annotation.
        template<typename F> TextBuilder& annotated(Str tag, Str value, F&& part) {
            kiln_text_builder_push_annotation(m_B, tag.c_str(), value.c_str());
            return Rest(part);
        }
        TextBuilder& append(const kiln_annotated_string* t) { kiln_text_builder_append_annotated(m_B, t); return *this; }
        AnnotatedString build() const { return AnnotatedString::made([&] { return kiln_text_builder_build(m_B); }); }
    private:
        template<typename F> TextBuilder& Rest(F&& part) { part(*this); kiln_text_builder_pop(m_B); return *this; }
        kiln_text_builder* m_B;
    };
    // `base`, with what `other` sets in place of its own.
    inline TextStyleRef merge(const kiln_text_style* base, const kiln_text_style* other) { return TextStyleRef::made([&] { return kiln_text_style_merge(base, other); }); }

    // --- What scrolls ---------------------------------------------------------------------------

    // What a scrollbar draws of something that scrolls: px along it, INT32_MAX while unknown.
    class ScrollIndicator {
    public:
        ScrollIndicator(const kiln_scroll_indicator_state* s) : m_S(s) {}
        operator const kiln_scroll_indicator_state*() const { return m_S; }
        int32_t scroll_offset() const { return kiln_scroll_indicator_state_scroll_offset(m_S); }
        int32_t content_size() const { return kiln_scroll_indicator_state_content_size(m_S); }
        int32_t viewport_size() const { return kiln_scroll_indicator_state_viewport_size(m_S); }
    private:
        const kiln_scroll_indicator_state* m_S;
    };
    // Any scrolling state, for what follows one, as a top bar does.
    class Scrollable {
    public:
        Scrollable(kiln_scrollable_state* s) : m_S(s) {}
        Scrollable(const ScrollState& s) : m_S(kiln_scroll_state_scrollable(s)) {}
        Scrollable(const LazyListState& s) : m_S(kiln_lazy_list_state_scrollable(s)) {}
        Scrollable(const LazyGridState& s) : m_S(kiln_lazy_grid_state_scrollable(s)) {}
        Scrollable(const LazyStaggeredGridState& s) : m_S(kiln_lazy_staggered_grid_state_scrollable(s)) {}
        operator kiln_scrollable_state*() const { return m_S; }
        // Nothing when it has none.
        std::optional<ScrollIndicator> indicator() const {
            const auto* i = kiln_scrollable_state_scroll_indicator(m_S);
            return i ? std::optional<ScrollIndicator>(i) : std::nullopt;
        }
    private:
        kiln_scrollable_state* m_S;
    };

    // --- Intents --------------------------------------------------------------------------------

    // A deep link or a share: only valid inside the callback that gave it.
    class Intent {
    public:
        Intent(const kiln_intent* i) : m_I(i) {}
        operator const kiln_intent*() const { return m_I; }
        explicit operator bool() const { return m_I != nullptr; }
        std::optional<std::string> action() const { return detail::Opt(kiln_intent_action(m_I)); }
        std::optional<std::string> data() const { return detail::Opt(kiln_intent_data(m_I)); }
        std::optional<std::string> mime_type() const { return detail::Opt(kiln_intent_type(m_I)); }
        int32_t flags() const { return kiln_intent_flags(m_I); }
        std::optional<std::string> extra_string(Str name) const { return detail::Opt(kiln_intent_extra_string(m_I, name.c_str())); }
        bool has_extra(Str name) const { return kiln_intent_has_extra(m_I, name.c_str()); }
        // A number, or a flag as 0 or 1.
        int64_t extra_number(Str name, int64_t fallback = 0) const { return kiln_intent_extra_i64(m_I, name.c_str(), fallback); }
        std::vector<std::string> extra_strings(Str name) const {
            std::vector<const char*> all(kiln_intent_extra_strings(m_I, name.c_str(), nullptr, 0));
            kiln_intent_extra_strings(m_I, name.c_str(), all.data(), all.size());
            return { all.begin(), all.end() };
        }
        std::vector<std::string> clip_uris() const {
            std::vector<std::string> out;
            for (size_t i = 0, n = kiln_intent_clip_uri_count(m_I); i < n; ++i) out.emplace_back(detail::Nz(kiln_intent_clip_uri(m_I, i)));
            return out;
        }
    private:
        const kiln_intent* m_I;
    };

    // --- Whole frames, without elements ---------------------------------------------------------

    // The version of the C interface the library has; KILN_ABI_VERSION is the one built against.
    inline int abi_version() { return kiln_abi_version(); }

    // A text ready to draw on a Frame.
    class Paragraph {
    public:
        explicit Paragraph(kiln_paragraph* p) : m_P(p) {}
        Paragraph(Paragraph&& o) noexcept : m_P(std::exchange(o.m_P, nullptr)) {}
        Paragraph& operator=(Paragraph&& o) noexcept { std::swap(m_P, o.m_P); return *this; }
        ~Paragraph() { if (m_P) kiln_paragraph_free(m_P); }
        operator const kiln_paragraph*() const { return m_P; }
        float width() const { return kiln_paragraph_width(m_P); }
        float height() const { return kiln_paragraph_height(m_P); }
        int line_count() const { return kiln_paragraph_line_count(m_P); }
    private:
        kiln_paragraph* m_P;
    };
    // A frame being drawn: px, y down, colours 0xAARRGGBB.
    class Frame {
    public:
        Frame(kiln_frame* f) : m_F(f) {}
        operator kiln_frame*() const { return m_F; }
        kiln_size size() const { kiln_size s{}; kiln_frame_size(m_F, &s.width, &s.height); return s; }
        void clear(uint32_t argb) const { kiln_frame_clear(m_F, argb); }
        void fill_rect(float x, float y, float w, float h, uint32_t argb, float corner_radius = 0) const { kiln_frame_fill_rect(m_F, x, y, w, h, argb, corner_radius); }
        void draw_paragraph(const Paragraph& p, float x, float y, uint32_t argb) const { kiln_frame_draw_paragraph(m_F, p, x, y, argb); }
    private:
        kiln_frame* m_F;
    };
    // The app kiln_main is given.
    class App {
    public:
        App(kiln_app* a) : m_A(a) {}
        operator kiln_app*() const { return m_A; }
        // px in a dp.
        float density() const { return kiln_app_density(m_A); }
        // The text size chosen in the phone's settings; 1 is regular.
        float font_scale() const { return kiln_app_font_scale(m_A); }
        void request_frame() const { kiln_app_request_frame(m_A); }
        // In place of content: f(Frame, seconds) draws each frame that was requested.
        template<typename F> void on_frame(F&& f) const {
            using H = std::decay_t<F>;
            // The app lasts as long as the process, and so does this.
            const kiln_app_callbacks c{ sizeof(kiln_app_callbacks), new H(std::forward<F>(f)),
                                        [](void* u, kiln_frame* frame, double seconds) { (*static_cast<H*>(u))(Frame(frame), seconds); } };
            kiln_app_set_callbacks(m_A, &c);
        }
        // A text ready to draw, no wider than `width` px.
        Paragraph paragraph(Str text, float size_sp, float width) const { return Paragraph(kiln_text_layout(m_A, text.c_str(), size_sp, width)); }
    private:
        kiln_app* m_A;
    };

    // --- Offline licences -----------------------------------------------------------------------

    // Cancels one operation from another thread. Used once.
    class OfflineDrmCall {
    public:
        OfflineDrmCall() : m_C(kiln_offline_drm_call_new()) {}
        ~OfflineDrmCall() { kiln_offline_drm_call_free(m_C); }
        OfflineDrmCall(const OfflineDrmCall&) = delete;
        OfflineDrmCall& operator=(const OfflineDrmCall&) = delete;
        void cancel() const { kiln_offline_drm_call_cancel(m_C); }
        operator kiln_offline_drm_call*() const { return m_C; }
    private:
        kiln_offline_drm_call* m_C;
    };
    // error 0: it worked. key_set: from acquire and renew, to save. The rest: from query.
    struct OfflineDrmResult {
        int32_t error = 0;
        std::string message;
        std::vector<uint8_t> key_set;
        bool expired = false;
        std::optional<int64_t> license_seconds, playback_seconds;
        explicit operator bool() const { return error == 0; }
    };
    // Android's own licence store for playing without a network. Its operations block: call them on
    // a thread of your own. Some phones only keep a licence while this object is there.
    class OfflineDrmLicenses {
    public:
        // `error`, when given, is set to why it could not be made.
        explicit OfflineDrmLicenses(const kiln_media_drm_configuration& config, int32_t* error = nullptr) {
            int32_t code = 0;
            m_D = kiln_offline_drm_create(&config, &code);
            if (error) *error = code;
        }
        ~OfflineDrmLicenses() { if (m_D) kiln_offline_drm_free(m_D); }
        OfflineDrmLicenses(const OfflineDrmLicenses&) = delete;
        OfflineDrmLicenses& operator=(const OfflineDrmLicenses&) = delete;
        explicit operator bool() const { return m_D != nullptr; }
        // manifest_license_uri: used when the phone's plugin has no address of its own.
        OfflineDrmResult acquire(std::span<const uint8_t> init_data, Str mime_type, Str manifest_license_uri = nullptr, const OfflineDrmCall* call = nullptr) {
            return Run(KILN_OFFLINE_DRM_ACQUIRE, init_data, mime_type.c_str(), manifest_license_uri.c_str(), call);
        }
        OfflineDrmResult renew(std::span<const uint8_t> key_set, const OfflineDrmCall* call = nullptr) { return Run(KILN_OFFLINE_DRM_RENEW, key_set, nullptr, nullptr, call); }
        OfflineDrmResult release(std::span<const uint8_t> key_set, const OfflineDrmCall* call = nullptr) { return Run(KILN_OFFLINE_DRM_RELEASE, key_set, nullptr, nullptr, call); }
        OfflineDrmResult query(std::span<const uint8_t> key_set, const OfflineDrmCall* call = nullptr) { return Run(KILN_OFFLINE_DRM_QUERY, key_set, nullptr, nullptr, call); }
    private:
        OfflineDrmResult Run(int32_t operation, std::span<const uint8_t> bytes, const char* mime, const char* uri, const OfflineDrmCall* call) {
            OfflineDrmResult out{ .error = 6006, .message = "Offline DRM did not return a result", .key_set = {}, .license_seconds = {}, .playback_seconds = {} };
            if (!m_D) return out;
            kiln_offline_drm_request r;
            kiln_offline_drm_request_init(&r);
            r.operation = operation, r.data = bytes.data(), r.data_size = bytes.size(), r.mime_type = mime, r.manifest_license_uri = uri;
            // The callback runs on this thread, before execute returns.
            kiln_offline_drm_execute(m_D, &r, call ? static_cast<kiln_offline_drm_call*>(*call) : nullptr,
                                     fn<kiln_fn_offline_drm_result>([&out](const kiln_offline_drm_result* got) {
                out.error = got->error;
                out.message = detail::Nz(got->error_message);
                if (got->key_set_id) out.key_set.assign(got->key_set_id, got->key_set_id + got->key_set_id_size);
                out.expired = got->expired;
                if (got->license_seconds >= 0) out.license_seconds = got->license_seconds;
                if (got->playback_seconds >= 0) out.playback_seconds = got->playback_seconds;
            }));
            return out;
        }
        kiln_offline_drm* m_D = nullptr;
    };

}
