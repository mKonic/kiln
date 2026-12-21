// What makes the common Material 3 elements shorter. Included by kiln_m3.hpp.
//
//   kpp::m3::theme().content([=] {
//       kpp::m3::scaffold().content([=](kiln_padding p) {
//           kpp::column().padding(p).content([=] { kpp::m3::button().label("Add").on_click(add); });
//       }).top_bar([] { kpp::m3::top_app_bar([] { kpp::m3::text("Notes"); }); });
//   });
#pragma once

#include <kiln/kiln_m3.hpp>

namespace kpp::m3 {

    namespace elements {
        class Theme : public kpp::Element<Theme> {
        public:
            explicit Theme(const kpp::Key& key) : Element(key) {}
            ~Theme() {
                kiln_m3_color_scheme light_or_dark;
                if (!m_Scheme) {
                    kiln_m3_color_scheme_init(&light_or_dark);
                    if (m_Dark) kiln_m3_dark_color_scheme(m_Key, {}, &light_or_dark);
                    else kiln_m3_light_color_scheme(m_Key, {}, &light_or_dark);
                }
                kiln_m3_material_theme_args args;
                kiln_m3_material_theme_args_init(&args);
                args.color_scheme = m_Scheme ? m_Scheme : &light_or_dark;
                kiln_m3_material_theme(m_Key, &args, m_Content);
            }
            Theme& dark(bool on = true) { m_Dark = on; return *this; }
            Theme& colors(const kiln_m3_color_scheme& scheme) { m_Scheme = m_Keep.put(scheme); return *this; }
            Theme& content(kpp::Callback<kiln_fn> f) { kpp::detail::put(m_Content, std::move(f)); return *this; }
        private:
            bool m_Dark = false;
            const kiln_m3_color_scheme* m_Scheme = nullptr;
            kiln_fn m_Content{};
        };

        class BuiltInIcon : public kpp::Element<BuiltInIcon> {
        public:
            BuiltInIcon(const char* icon, const kpp::Key& key) : Element(key), m_Icon(icon) {}
            ~BuiltInIcon() { kiln_m3_icon(m_Key, kiln_icon_vector(m_Icon), m_Description, m_M, m_Tint); }
            BuiltInIcon& tint(kiln_color c) { m_Tint = c; return *this; }
            // What a screen reader says.
            BuiltInIcon& describe(kpp::Words d) { m_Description = m_Keep.str(std::move(d)); return *this; }
        private:
            const char* m_Icon;
            const char* m_Description = nullptr;
            kiln_color m_Tint = KILN_COLOR_UNSPECIFIED;
        };
    }

    // Material's colours, text styles and shapes for what it holds: the light colours, unless set.
    inline elements::Theme theme(kpp::Key key = {}) { return elements::Theme(key); }
    // The theme's colours here.
    inline kiln_m3_color_scheme colors(kpp::Key key = {}) { return material_theme_color_scheme(key); }
    // An icon in the colour of the text around it, 24 dp unless sized: icon(KILN_ICON_SEARCH). Keep
    // `icon` for as long as the app runs, as the built-in ones and R::icon are.
    inline elements::BuiltInIcon icon(const char* icon, kpp::Key key = {}) { return elements::BuiltInIcon(icon, key); }

    namespace elements {
        template<int N> Text<N>& Text<N>::bold() {
            kiln_font_weight w;
            kiln_font_weight_init(&w);
            w.weight = 700;
            return font_weight(w);
        }
        // A text as the content.
#define KILN_LABEL_(T) template<int N> T<N>& T<N>::label(kpp::Words text) { return content([text = std::move(text)] { m3::text(text); }); }
        KILN_LABEL_(Button) KILN_LABEL_(ElevatedButton) KILN_LABEL_(FilledTonalButton) KILN_LABEL_(OutlinedButton) KILN_LABEL_(TextButton)
        KILN_LABEL_(FloatingActionButton) KILN_LABEL_(SmallFloatingActionButton) KILN_LABEL_(LargeFloatingActionButton)
#undef KILN_LABEL_
        // An icon as the content; say what it does with .describe("Close").
#define KILN_ICONED_(T) template<int N> T<N>& T<N>::icon(const char* icon) { return content([icon] { m3::icon(icon); }); }
        KILN_ICONED_(IconButton) KILN_ICONED_(FilledIconButton) KILN_ICONED_(FilledTonalIconButton) KILN_ICONED_(OutlinedIconButton)
        KILN_ICONED_(FloatingActionButton) KILN_ICONED_(SmallFloatingActionButton) KILN_ICONED_(LargeFloatingActionButton)
#undef KILN_ICONED_
    }
}
