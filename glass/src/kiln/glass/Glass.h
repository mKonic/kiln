#pragma once

// Glass: controls that float over content as pieces of glass. What is behind them shows through,
// blurred and evened out enough to read on, bends at their rounded edges and catches light along
// them. Pieces in one GlassGroup flow together where they come close.
//
// Meant for what sits above the content (bars, buttons, menus), not for the content itself.

#include "kiln/Internal.h"
#include "kiln/foundation/Interaction.h"
#include "kiln/foundation/Layouts.h"
#include "kiln/runtime/Composition.h"
#include "kiln/ui/Draw.h"

#include <cstdint>
#include <optional>

namespace kiln::glass {

    using foundation::CornerShape;
    using ui::Color;
    using ui::Dp;
    using ui::Modifier;

    // Layered glass, as system interfaces draw it, by the size of what it is for: a control, a menu
    // or a sheet; or the nearly clear glass over pictures. Light and dark differ.
    enum class GlassMaterial : std::uint8_t { None, Small, Medium, Large, Clear };

    // What glass looks like, all of it in numbers: start from one of these and change what you
    // like, for the whole app (LocalGlassLook, GlassTheme) or one piece (GlassStyle::Look).
    struct GlassLook {
        // Set, it decides everything here but the fringe and the solid colour.
        GlassMaterial material = GlassMaterial::None;
        // The rounded edge, which bends what is behind it.
        Dp edge{ 16 };               // how wide, up to 0.4 of the piece's shorter side
        float bend = 0.32f;          // how far, as a part of that width: past a third the image folds over at the rim
        float fringe = 0.04f;        // how far colours part there
        // What is behind.
        Dp blur{ 0 };
        float saturation = 1.1f;
        float darkest = 0;           // black behind it shows as this (0 to 1), white as `lightest`:
        float lightest = 0.86f;      // the narrower the range, the easier it is to read on
        // The light on it and the shadow under it.
        float highlight = 1;         // along the rim
        Dp highlightWidth{ 1.5f };
        float outline = 0.14f;       // a thin dark line around it
        float shadow = 0.12f;
        Dp shadowRadius{ 12 }, shadowOffset{ 3 };
        // What it turns into when it must not be seen through.
        Color solid = Color(0xFF3A3A3Cu);
        bool operator==(const GlassLook&) const = default;

        // Clear, with a gentle edge that keeps what is behind readable.
        static GlassLook Clear() { return {}; }
        // Clear, with a rim that curls like a thick drop's: for small things without text.
        static GlassLook Drop();
        // Clear, softened a little so that text on it has less to compete with.
        static GlassLook Soft();
        // Blurred and evened out: black (dark: white) text on it is readable over anything.
        static GlassLook Frosted(bool dark = false);
        static GlassLook Of(GlassMaterial material) { GlassLook l; l.material = material; return l; }
    };

    // One piece's look, colour and touch response.
    struct GlassStyle {
        std::optional<GlassLook> look;   // unset: LocalGlassLook
        Color tint = Color::Transparent();
        bool interactive = false;
        bool visible = true;

        // Glass that is not there; a piece whose style changes to or from it fades out or in.
        static GlassStyle None() { GlassStyle s; s.visible = false; return s; }
        GlassStyle Look(GlassLook l) const { GlassStyle s = *this; s.look = l; return s; }
        // Coloured glass, for the one action that matters most.
        GlassStyle Tint(Color c) const { GlassStyle s = *this; s.tint = c; return s; }
        // Grows, follows the finger a little and lights up under it.
        GlassStyle Interactive(bool on = true) const { GlassStyle s = *this; s.interactive = on; return s; }
        bool operator==(const GlassStyle&) const = default;
    };

    // The look of all glass without its own. On Atrium OS it is made of the system's materials.
#ifdef KILN_ATRIUM
    inline rt::Local<GlassLook> LocalGlassLook{ GlassLook::Of(GlassMaterial::Small) };
#else
    inline rt::Local<GlassLook> LocalGlassLook{ GlassLook{} };
#endif
    // From 0, the look as it is, through frosted at a half to 1, not see-through at all: a setting
    // for the app's users. With the system's high-contrast text on, glass is solid regardless.
    inline rt::Local<float> LocalGlassStrength{ 0.0f };
    // Whether glass is dark; unset follows the system.
    inline rt::Local<std::optional<bool>> LocalGlassDark{ std::nullopt };
    bool IsGlassDark();
    // Runs `content` with these for the glass in it.
    void GlassTheme(GlassLook look, std::optional<bool> dark, float strength, kiln::Function<void()> content);

    // The colour that reads on this glass as far as its look alone tells: black or white.
    Color GlassContentColor(const GlassStyle& style = {});

    // Black or white, whichever reads on the glass over what is behind it now; changes as that
    // does. Pass it to Glass and draw the content in its colour.
    class GlassInk {
    public:
        // Read in composition or drawing: they run again when it changes.
        Color Get() const { return m_Fixed.value_or(m_White.Get() ? Color::White() : Color::Black()); }
    private:
        friend std::shared_ptr<GlassInk> RememberGlassInk(const GlassStyle& style);
        friend std::shared_ptr<ui::GlassProbe> ProbeOf(const std::shared_ptr<GlassInk>& ink);
        struct Probe;
        std::shared_ptr<Probe> m_Probe;
        std::optional<Color> m_Fixed;   // on glass whose own colour decides
        rt::State<bool> m_White{ true };
    };
    std::shared_ptr<GlassInk> RememberGlassInk(const GlassStyle& style = {});
    KILN_INTERNAL std::shared_ptr<ui::GlassProbe> ProbeOf(const std::shared_ptr<GlassInk>& ink);

    // Glass behind the content, which stays sharp. Put it after the modifiers that size the
    // element. It sees what was drawn before it in the same window, not video or camera surfaces.
    Modifier Glass(Modifier m, GlassStyle style = {}, CornerShape shape = CornerShape::Pill());
    // The same with the presses of `source` (a clickable's) instead of the element's own touches.
    Modifier Glass(Modifier m, GlassStyle style, CornerShape shape, std::shared_ptr<foundation::MutableInteractionSource> source,
                   std::shared_ptr<GlassInk> ink = nullptr);

    // Draws the glass inside it together, before its content: pieces share one image of what is
    // behind them, which is much faster than glass on its own, and flow into one another when
    // they are closer than `spacing`. That is for pieces that move into or out of each other; leave
    // it 0 for ones that just sit side by side. Glass in a group never shows other glass of the group.
    Modifier GlassGroup(Modifier m, Dp spacing = Dp(0));

    // The optics a look draws with, for a piece `minSide` pixels across at its narrowest.
    KILN_INTERNAL ui::GlassOptics GlassOpticsFor(const GlassLook& look, bool dark, float strength, bool highContrast, float minSide, const ui::Density& density);

}
