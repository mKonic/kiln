#pragma once

#include "kiln/ui/LayoutNode.h"

#include <atrium/surface.h>

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace kiln::atrium {
    // What is on screen, for assistive technologies and the developer bridge: an empty layer over each
    // thing with a name, which the system reads as it does any app's.
    class SemanticsLayers {
    public:
        SemanticsLayers(AtSurface* surface, std::uint32_t parent, float scale) : m_Surface(surface), m_Parent(parent), m_Scale(scale) {}
        // The layers as the semantics are now; true when something was sent (it takes a commit).
        bool Update(ui::Owner& owner);
        // An assistive technology acted on one of the layers.
        void Act(ui::Owner& owner, std::uint32_t layer, std::int32_t action);

    private:
        struct Shown {
            std::uint32_t layer = 0;
            AtRect frame{};
            AtRole role = AT_ROLE_NONE;
            std::string label, value, hint;
            std::uint32_t traits = 0;
            std::vector<std::string> actions;
            bool operator==(const Shown&) const = default;
        };
        AtSurface* m_Surface;
        std::uint32_t m_Parent;
        float m_Scale;
        std::map<int, Shown> m_Shown;   // by semantics id
    };
}
