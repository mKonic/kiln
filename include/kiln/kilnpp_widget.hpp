// What the widgets of kiln_widget.hpp take in place of their structs. Included by it.
#pragma once

#include <kiln/kiln_widget.h>
#include <kiln/kilnpp_elements.hpp>

#include <string>
#include <utility>

namespace kpp::detail {

    // A role of the theme, a colour, or one for the day and one for the night.
    template<> struct Stands<kiln_widget_paint> {
        static void set(kiln_widget_paint& p, kiln_widget_role role, Keep&) { kiln_widget_paint_init(&p); p.role = role; }
        static void set(kiln_widget_paint& p, kiln_color color, Keep&) { kiln_widget_paint_init(&p); p.color = color; }
        static void set(kiln_widget_paint& p, const std::pair<kiln_color, kiln_color>& c, Keep&) { kiln_widget_paint_init(&p); p.color = c.first; p.night = c.second; }
    };
    // A drawable of the app, by name.
    template<> struct Stands<kiln_widget_picture> {
        static void set(kiln_widget_picture& p, const std::string& name, Keep& k) { kiln_widget_picture_init(&p); p.drawable = k.str(name); }
    };
    // What a tap runs: an action, by name.
    template<> struct Stands<kiln_widget_tap> {
        static void set(kiln_widget_tap& t, const std::string& action, Keep& k) { kiln_widget_tap_init(&t); t.action = k.str(action); }
    };

}
