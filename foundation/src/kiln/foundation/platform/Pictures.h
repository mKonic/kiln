#pragma once

// The colours of a picture, and paths looked into, for languages other than C++ (kiln_platform.h,
// kpp::platform, kiln::platform). C++ apps use graphics/Palette.h, graphics/PathGeometry.h and
// graphics/PathIterator.h.

#include <kiln/Function.h>

#include "kiln/Internal.h"
#include "kiln/LongLived.h"
#include "kiln/graphics/Image.h"
#include "kiln/graphics/Palette.h"
#include "kiln/graphics/Path.h"
#include "kiln/graphics/PathGeometry.h"
#include "kiln/graphics/PathIterator.h"
#include "kiln/runtime/Composition.h"
#include "kiln/ui/Geometry.h"

#include <cstdint>
#include <string>
#include <vector>

namespace kiln::foundation::platform {

    // --- The colours of a picture ---------------------------------------------------------------------

    enum class Tone { Vibrant, LightVibrant, DarkVibrant, Muted, LightMuted, DarkMuted };
    struct PictureColorsOptions {
        int maximumColors = 16;                // more are nearer to the picture, and take longer
        int maximumArea = 112 * 112;           // px the picture is made smaller to; 0 keeps its size
        // Only this part of the picture (px); all of it when it is empty.
        int left = 0, top = 0, right = 0, bottom = 0;
        bool keepExtremes = false;             // also nearly black, nearly white, and skin
        kiln::Function<bool(ui::Color color)> filter;      // whether a colour may be in it
        std::vector<gfx::PaletteTarget> targets;           // to look for besides the tones: see target
    };
    // Colours found in a picture, and texts that can be read on them.
    class PictureColors {
    public:
        explicit PictureColors(gfx::Palette p) : m_P(std::move(p)) {}
        int Count() const { return int(m_P.Swatches().size()); }
        ui::Color Color(int index) const { return ui::Color(At(index).Rgb()); }
        // How many px have it, in the smaller picture.
        int Population(int index) const { return At(index).Population(); }
        ui::Color TitleColor(int index) const { return ui::Color(At(index).TitleTextColor()); }
        ui::Color BodyColor(int index) const { return ui::Color(At(index).BodyTextColor()); }
        // The place of the one that is nearest to it; -1 when the picture has none.
        int Find(Tone tone) const;
        // The place of the one with the most px; -1 without any.
        int Dominant() const { return IndexOf(m_P.DominantSwatch()); }
        // For the options' own target of that place.
        int Target(int index) const;
    private:
        const gfx::Palette::Swatch& At(int index) const { return m_P.Swatches().at(std::size_t(index)); }
        int IndexOf(const gfx::Palette::Swatch* s) const { return s ? int(s - m_P.Swatches().data()) : -1; }
        gfx::Palette m_P;
    };
    // At once, which may take longer than a frame.
    PictureColors ColorsOf(const gfx::ImageBitmap& picture, const PictureColorsOptions& options = {});
    // Aside, while the content shows; again when the picture is another. Without a filter: that runs aside too.
    void OnPictureColors(const gfx::ImageBitmap& picture, const PictureColorsOptions& options, kiln::Function<void(const PictureColors& colors)> callback, rt::Key key = {});

    struct Hsl {
        float hue = 0, saturation = 0, lightness = 0;      // 0 to 360, and 0 to 1
    };
    Hsl ToHsl(ui::Color color);
    ui::Color FromHsl(const Hsl& hsl);
    // 0 for black to 1 for white.
    double Luminance(ui::Color color);
    // 1 for the same colour to 21; texts need 4.5, large ones 3.
    double Contrast(ui::Color foreground, ui::Color background);
    // The least alpha (0 to 255) that has so much contrast; -1 when none has.
    int MinimumAlpha(ui::Color foreground, ui::Color background, float contrast);
    // What is seen of one over the other.
    ui::Color Over(ui::Color foreground, ui::Color background);

    // --- Paths ------------------------------------------------------------------------------------------

    // As in the d of an SVG path, or a whole SVG file.
    std::string PathToSvg(const gfx::Path& path, bool wholeFile = false);
    void AddSvgToPath(gfx::Path& path, const std::string& data);
    // Puts it, drawn the other way round, in `into`.
    void ReversePath(const gfx::Path& path, gfx::Path& into);
    // The lines that are drawn without lifting the pen: how many, and one of them put in `into`.
    int PathPartCount(const gfx::Path& path);
    bool PathPart(const gfx::Path& path, int index, gfx::Path& into);
    bool IsPathClockwise(const gfx::Path& path);

    // Whether places are inside a path, for touches on a shape.
    class PathArea : public LongLived {
    public:
        bool Contains(ui::Offset place) const { return m_Tester.Contains({ place.x, place.y }); }
        void Set(const gfx::Path& path, float tolerance = 0.5f) { m_Tester.UpdatePath(path, tolerance); }
    private:
        gfx::PathHitTester m_Tester;
    };
    PathArea& RememberPathArea(rt::Key key = {});

    // What a path is made of, step by step.
    class PathSteps {
    public:
        explicit PathSteps(const gfx::Path& path, gfx::PathIterator::ConicEvaluation conics, float tolerance);
        int Count() const { return int(m_All.size()); }
        gfx::PathSegment::Type Kind(int index) const { return At(index).type; }
        // Its first is where the step before it ended.
        int PointCount(int index) const { return int(At(index).points.size()); }
        ui::Offset Point(int index, int point) const;
        float Weight(int index) const { return At(index).weight; }      // of a conic
    private:
        const gfx::PathSegment& At(int index) const { return m_All.at(std::size_t(index)); }
        std::vector<gfx::PathSegment> m_All;
    };
    PathSteps StepsOf(const gfx::Path& path, bool keepConics = false, float tolerance = 0.25f);

}
