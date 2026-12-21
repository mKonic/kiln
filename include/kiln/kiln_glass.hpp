// Glass for kiln++: controls that float over the content as pieces of glass (docs/glass.md).
//
//   kpp::glass::button().tint(accent).label("Save").on_click(save);
//
// All controls show the value they are given and report what the user asks for. What is not here
// is in kpp::glass_api (kiln_glass_api.hpp), every function of kiln_glass.h.
#pragma once

#include <kiln/kiln_glass_api.hpp>

#include <optional>

namespace kpp::glass {

    // What glass looks like, in numbers (edge, bend, blur, ...: GlassLook in Glass.h). Start from
    // one and change what you like: auto look = Look::clear(); look.edge = 20;
    struct Look : kiln_glass_look {
        Look(const kiln_glass_look& l) : kiln_glass_look(l) {}
        // Clear, with a gentle edge that keeps what is behind readable.
        static Look clear(kpp::Key key = {}) { return glass_api::look_clear(key); }
        // Clear, with a rim that curls like a thick drop's: for small things without text.
        static Look drop(kpp::Key key = {}) { return glass_api::look_drop(key); }
        // Clear, softened a little so that text on it has less to compete with.
        static Look soft(kpp::Key key = {}) { return glass_api::look_soft(key); }
        // Blurred and evened out: black (dark: white) text on it is readable over anything.
        static Look frosted(bool dark, kpp::Key key = {}) { return glass_api::look_frosted(dark, key); }
    };

    // One piece's look, colour and touch response: Style{ .tint = accent, .interactive = true }.
    struct Style {
        std::optional<Look> look = {};      // the theme's, unless set
        kiln_color tint = 0;                // coloured glass, for the one action that matters most
        bool interactive = false;           // grows, follows the finger a little and lights up under it
        bool visible = true;                // a piece that turns invisible or visible fades

        // For the C functions, while this is there.
        kiln_glass_style c() const {
            kiln_glass_style s;
            kiln_glass_style_init(&s);
            s.look = look ? &*look : nullptr;
            if (tint) s.tint = tint;
            s.interactive = interactive;
            s.visible = visible;
            return s;
        }
    };

    // The corners of a piece: Corners::pill() has round ends, Corners(20) a radius in dp.
    struct Corners {
        kiln_corner_shape shape;
        Corners(float radius) : Corners(radius, radius, radius, radius) {}
        Corners(float top_start, float top_end, float bottom_end, float bottom_start) {
            kiln_corner_shape_init(&shape);
            shape.top_start = top_start, shape.top_end = top_end, shape.bottom_end = bottom_end, shape.bottom_start = bottom_start;
        }
        static Corners pill() { Corners c(0); c.shape.percent = 50; return c; }
    };

    // Black or white, whichever reads on the glass over what is behind it now.
    class Ink {
    public:
        explicit Ink(kiln_glass_ink* i) : m_I(i) {}
        // Content that asks runs again when it changes.
        kiln_color get() const { return kiln_glass_ink_get(m_I); }
        operator kiln_glass_ink*() const { return m_I; }
    private:
        kiln_glass_ink* m_I;
    };
    inline Ink remember_ink(const Style& style = {}, kpp::Key key = {}) { const auto c = style.c(); return Ink(kiln_glass_remember_ink(key, &c)); }

    // The colour to draw with inside a part: what reads on its glass.
    inline kiln_color content_color(kpp::Key key = {}) { return kiln_glass_local_content_color_current(key); }

    // What draws an icon in the colour it is given: an icon (KILN_ICON_HOME), or a function of the colour.
    class IconArg {
    public:
        IconArg() = default;
        IconArg(const char* icon) : m_F([icon](kiln_color c) { kpp::icon(icon).tint(c); }) {}
        template<typename F> requires std::invocable<F&, kiln_color>
        IconArg(F&& f) : m_F(std::forward<F>(f)) {}
        kiln_glass_fn_color c() const { return m_F ? kpp::fn<kiln_glass_fn_color>(m_F) : kiln_glass_fn_color{}; }
    private:
        std::function<void(kiln_color)> m_F;
    };
    // A tab of a tab_bar: { "Home", KILN_ICON_HOME }.
    struct Tab { std::string label; IconArg icon = {}; };

    namespace elements {

        // The glass of a control.
        template<typename D>
        class Glassy : public kpp::Element<D> {
        public:
            // All of a style's settings, in place of those so far.
            D& style(Style s) { m_Glass = std::move(s); return d(); }
            D& look(const Look& l) { m_Glass.look = l; return d(); }
            // Coloured glass, for the one action that matters most.
            D& tint(kiln_color c) { m_Glass.tint = c; return d(); }
        protected:
            using kpp::Element<D>::Element;
            Style m_Glass;
        private:
            D& d() { return static_cast<D&>(*this); }
        };

        class Theme : public kpp::Element<Theme> {
        public:
            Theme(const Look& look, const kpp::Key& key) : Element(key), m_Look(look) {}
            ~Theme() { kiln_glass_theme(m_Key, &m_Look, m_Dark, m_Strength, m_Content); }
            // Dark or light glass, whatever the system shows.
            Theme& dark(bool on = true) { m_Dark = { true, on }; return *this; }
            // From 0, the look as it is, through frosted at a half to 1, not see-through: a setting
            // for the app's users.
            Theme& strength(float s) { m_Strength = s; return *this; }
            Theme& content(kpp::Callback<kiln_fn> f) { kpp::detail::put(m_Content, std::move(f)); return *this; }
        private:
            Look m_Look;
            kiln_opt_bool m_Dark{};
            float m_Strength = 0;
            kiln_fn m_Content{};
        };

        class Accent : public kpp::Element<Accent> {
        public:
            Accent(kiln_color color, const kpp::Key& key) : Element(key), m_Color(color) {}
            ~Accent() { kiln_glass_local_accent_provide(m_Key, m_Color, m_Content); }
            Accent& content(kpp::Callback<kiln_fn> f) { kpp::detail::put(m_Content, std::move(f)); return *this; }
        private:
            kiln_color m_Color;
            kiln_fn m_Content{};
        };

        class Text : public kpp::Element<Text> {
        public:
            Text(kpp::Words text, const kpp::Key& key) : Element(key), m_Text(std::move(text)) {}
            ~Text() { kiln_glass_text(m_Key, m_Text.c_str(), m_Size, m_Bold, m_M); }
            Text& font_size(float sp) { m_Size = sp; return *this; }
            Text& bold(bool on = true) { m_Bold = on; return *this; }
        private:
            kpp::Words m_Text;
            float m_Size = 16;
            bool m_Bold = false;
        };

        class Button : public Glassy<Button> {
        public:
            explicit Button(const kpp::Key& key) : Glassy(key) { m_Glass.interactive = true; kiln_glass_button_options_init(&m_O); }
            ~Button() {
                const auto style = m_Glass.c();
                m_O.style = &style;
                m_O.shape = &m_Corners.shape;
                kiln_glass_button(m_Key, m_OnClick, m_Content, m_M, &m_O);
            }
            Button& on_click(kpp::Callback<kiln_fn> f) { kpp::detail::put(m_OnClick, std::move(f)); return *this; }
            Button& content(kpp::Callback<kiln_fn> f) { kpp::detail::put(m_Content, std::move(f)); return *this; }
            // A text as its content.
            Button& label(kpp::Words text) { return content([text = std::move(text)] { Text(text, kpp::Key{}).bold(); }); }
            // An icon as its content.
            Button& icon(const char* icon) { return content([icon] { kpp::icon(icon).tint(content_color()); }); }
            // What a screen reader says, for a button without text.
            Button& describe(kpp::Words d) { m_O.label = m_Keep.str(std::move(d)); return *this; }
            Button& enabled(bool on) { m_O.enabled = on; return *this; }
            Button& corners(const Corners& c) { m_Corners = c; return *this; }
        private:
            Corners m_Corners = Corners::pill();
            kiln_glass_button_options m_O;
            kiln_fn m_OnClick{}, m_Content{};
        };

        class ButtonGroup : public Glassy<ButtonGroup> {
        public:
            explicit ButtonGroup(const kpp::Key& key) : Glassy(key) {}
            ~ButtonGroup() { const auto style = m_Glass.c(); kiln_glass_button_group(m_Key, m_Content, m_M, &style); }
            ButtonGroup& content(kpp::Callback<kiln_fn> f) { kpp::detail::put(m_Content, std::move(f)); return *this; }
        private:
            kiln_fn m_Content{};
        };

        class Toolbar : public kpp::Element<Toolbar> {
        public:
            explicit Toolbar(const kpp::Key& key) : Element(key) {}
            ~Toolbar() { kiln_glass_toolbar(m_Key, m_Content, m_M, m_Arrange); }
            Toolbar& arrange(kpp::Arrange a) { m_Arrange = a; return *this; }
            Toolbar& content(kpp::Callback<kiln_fn> f) { kpp::detail::put(m_Content, std::move(f)); return *this; }
        private:
            kpp::Arrange m_Arrange = kpp::Arrange::SpaceBetween;
            kiln_fn m_Content{};
        };

        class TabBar : public Glassy<TabBar> {
        public:
            TabBar(int32_t selected, std::vector<Tab> tabs, const kpp::Key& key) : Glassy(key), m_Selected(selected), m_Tabs(std::move(tabs)) {}
            ~TabBar() {
                std::vector<kiln_glass_tab> tabs(m_Tabs.size());
                for (size_t i = 0; i < tabs.size(); i++) {
                    kiln_glass_tab_init(&tabs[i]);
                    tabs[i].label = m_Tabs[i].label.c_str();
                    tabs[i].icon = m_Tabs[i].icon.c();
                }
                const auto style = m_Glass.c();
                kiln_glass_tab_bar(m_Key, m_Selected, m_OnSelect, tabs.data(), tabs.size(), m_M, &style);
            }
            TabBar& on_select(kpp::Callback<kiln_fn_int> f) { kpp::detail::put(m_OnSelect, std::move(f)); return *this; }
        private:
            int32_t m_Selected;
            std::vector<Tab> m_Tabs;
            kiln_fn_int m_OnSelect{};
        };

        class Switch : public kpp::Element<Switch> {
        public:
            Switch(bool checked, const kpp::Key& key) : Element(key), m_Checked(checked) {}
            ~Switch() { kiln_glass_switch(m_Key, m_Checked, m_OnChange, m_M, m_Enabled); }
            Switch& on_change(kpp::Callback<kiln_fn_bool> f) { kpp::detail::put(m_OnChange, std::move(f)); return *this; }
            Switch& enabled(bool on) { m_Enabled = on; return *this; }
        private:
            bool m_Checked, m_Enabled = true;
            kiln_fn_bool m_OnChange{};
        };

        class Slider : public kpp::Element<Slider> {
        public:
            Slider(float value, const kpp::Key& key) : Element(key), m_Value(value) { kiln_glass_slider_options_init(&m_O); }
            ~Slider() { kiln_glass_slider(m_Key, m_Value, m_OnChange, m_M, &m_O); }
            Slider& on_change(kpp::Callback<kiln_fn_float> f) { kpp::detail::put(m_OnChange, std::move(f)); return *this; }
            // The finger left it.
            Slider& on_change_finished(kpp::Callback<kiln_fn> f) { kpp::detail::put(m_O.on_value_change_finished, std::move(f)); return *this; }
            Slider& range(float start, float end) { m_O.start = start, m_O.end = end; return *this; }
            Slider& enabled(bool on) { m_O.enabled = on; return *this; }
        private:
            float m_Value;
            kiln_glass_slider_options m_O;
            kiln_fn_float m_OnChange{};
        };

        class Menu : public Glassy<Menu> {
        public:
            Menu(bool expanded, kpp::Callback<kiln_fn> anchor, const kpp::Key& key) : Glassy(key), m_Expanded(expanded), m_Anchor(anchor.release()) { kiln_glass_menu_options_init(&m_O); }
            ~Menu() {
                const auto style = m_Glass.c();
                m_O.style = &style;
                kiln_glass_menu(m_Key, m_Expanded, m_OnDismiss, m_Anchor, m_Content, m_M, &m_O);
            }
            // A press outside it, back, or a chosen item.
            Menu& on_dismiss(kpp::Callback<kiln_fn> f) { kpp::detail::put(m_OnDismiss, std::move(f)); return *this; }
            Menu& content(kpp::Callback<kiln_fn> f) { kpp::detail::put(m_Content, std::move(f)); return *this; }
            Menu& menu_width(float dp) { m_O.width = dp; return *this; }
            Menu& corner(float dp) { m_O.corner = dp; return *this; }
        private:
            bool m_Expanded;
            kiln_fn m_Anchor, m_OnDismiss{}, m_Content{};
            kiln_glass_menu_options m_O;
        };

        class MenuItem : public kpp::Element<MenuItem> {
        public:
            MenuItem(kpp::Words text, const kpp::Key& key) : Element(key), m_Text(std::move(text)) {}
            ~MenuItem() { kiln_glass_menu_item(m_Key, m_Text.c_str(), m_OnClick, m_Icon.c(), m_Destructive, m_Enabled); }
            MenuItem& on_click(kpp::Callback<kiln_fn> f) { kpp::detail::put(m_OnClick, std::move(f)); return *this; }
            // An icon, or what draws one in the colour given.
            MenuItem& icon(IconArg i) { m_Icon = std::move(i); return *this; }
            // Red: it takes something away.
            MenuItem& destructive(bool on = true) { m_Destructive = on; return *this; }
            MenuItem& enabled(bool on) { m_Enabled = on; return *this; }
        private:
            kpp::Words m_Text;
            IconArg m_Icon;
            bool m_Destructive = false, m_Enabled = true;
            kiln_fn m_OnClick{};
        };

        class Sheet : public Glassy<Sheet> {
        public:
            Sheet(bool visible, const kpp::Key& key) : Glassy(key), m_Visible(visible) { kiln_glass_sheet_options_init(&m_O); }
            ~Sheet() {
                const auto style = m_Glass.c();
                m_O.style = &style;
                kiln_glass_sheet(m_Key, m_Visible, m_OnDismiss, m_Content, &m_O);
            }
            Sheet& on_dismiss(kpp::Callback<kiln_fn> f) { kpp::detail::put(m_OnDismiss, std::move(f)); return *this; }
            Sheet& content(kpp::Callback<kiln_fn> f) { kpp::detail::put(m_Content, std::move(f)); return *this; }
            Sheet& corner(float dp) { m_O.corner = dp; return *this; }
        private:
            bool m_Visible;
            kiln_glass_sheet_options m_O;
            kiln_fn m_OnDismiss{}, m_Content{};
        };
    }

    // The look of all glass in its content.
    inline elements::Theme theme(const Look& look, kpp::Key key = {}) { return elements::Theme(look, key); }
    // The colour of what is chosen or on, in its content.
    inline elements::Accent accent(kiln_color color, kpp::Key key = {}) { return elements::Accent(color, key); }
    // Text in content_color().
    inline elements::Text text(kpp::Words text, kpp::Key key = {}) { return elements::Text(std::move(text), key); }
    // At least 48 dp each way. Inside a button_group it has no glass of its own.
    inline elements::Button button(kpp::Key key = {}) { return elements::Button(key); }
    // Buttons side by side on one piece of glass.
    inline elements::ButtonGroup button_group(kpp::Key key = {}) { return elements::ButtonGroup(key); }
    // A row of buttons and groups over the top or bottom of a screen, apart unless set.
    inline elements::Toolbar toolbar(kpp::Key key = {}) { return elements::Toolbar(key); }
    // The chosen tab's mark lifts into a drop of glass while it moves and can be dragged along:
    // tab_bar(selected, { { "Home", KILN_ICON_HOME }, { "Search", KILN_ICON_SEARCH } }).
    inline elements::TabBar tab_bar(int32_t selected, std::vector<Tab> tabs, kpp::Key key = {}) { return elements::TabBar(selected, std::move(tabs), key); }
    inline elements::Switch switch_(bool checked, kpp::Key key = {}) { return elements::Switch(checked, key); }
    // From 0 to 1, unless set.
    inline elements::Slider slider(float value, kpp::Key key = {}) { return elements::Slider(value, key); }
    // `anchor` (a button) turns into the menu while `expanded`, and back.
    inline elements::Menu menu(bool expanded, kpp::Callback<kiln_fn> anchor, kpp::Key key = {}) { return elements::Menu(expanded, std::move(anchor), key); }
    // Closes the menu once clicked.
    inline elements::MenuItem menu_item(kpp::Words text, kpp::Key key = {}) { return elements::MenuItem(std::move(text), key); }
    // A panel from the bottom, over a dimmed app. Dragging it down, a press outside it and back
    // ask to dismiss it.
    inline elements::Sheet sheet(bool visible, kpp::Key key = {}) { return elements::Sheet(visible, key); }
}

namespace kpp {
    template<typename D> typename Chain<D>::R Chain<D>::glass(Key key) const { return glass(kpp::glass::Style{}, kpp::glass::Corners::pill(), key); }
    template<typename D> typename Chain<D>::R Chain<D>::glass(const kpp::glass::Style& style, const kpp::glass::Corners& corners, Key key) const {
        const auto c = style.c();
        return on(const_cast<kiln_modifier*>(kiln_glass_glass(key, m(), &c, &corners.shape)));
    }
    template<typename D> typename Chain<D>::R Chain<D>::glass(const kpp::glass::Style& style, const kpp::glass::Corners& corners, const kpp::glass::Ink& ink, Key key) const {
        const auto c = style.c();
        return on(const_cast<kiln_modifier*>(kiln_glass_glass_source(key, m(), &c, &corners.shape, nullptr, ink)));
    }
    template<typename D> typename Chain<D>::R Chain<D>::glass_group(float spacing, Key key) const {
        return on(const_cast<kiln_modifier*>(kiln_glass_group(key, m(), spacing)));
    }
}
