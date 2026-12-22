#pragma once

// Colours in other colour spaces, as values and callbacks, for languages without C++'s classes (the C
// API, kiln++ and Rust). C++ apps use kiln/graphics/ColorSpace.h. Kiln draws in sRGB.

#include <kiln/Function.h>

#include "kiln/Internal.h"
#include "kiln/foundation/Compose.h"
#include "kiln/graphics/ColorSpace.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>

namespace kiln::foundation {

    enum class NamedColorSpace : std::uint8_t {
        Srgb, LinearSrgb, ExtendedSrgb, LinearExtendedSrgb, Bt709, Bt2020, DciP3, DisplayP3, Ntsc1953, SmpteC, AdobeRgb, ProPhotoRgb, Aces, Acescg,
        CieXyz, CieLab, Bt2020Hlg, Bt2020Pq, Oklab
    };
    // A colour in one of them: red, green and blue, or what the space has instead.
    struct ColorParts {
        float first = 0, second = 0, third = 0, alpha = 1;
    };
    class ColorProfile {
    public:
        KILN_INTERNAL explicit ColorProfile(gfx::colorspace::ColorSpacePtr space) : m_Space(std::move(space)) {}
        std::string Name() const { return m_Space->Name(); }
        int ComponentCount() const { return m_Space->ComponentCount(); }
        bool IsWideGamut() const { return m_Space->IsWideGamut(); }
        bool IsSrgb() const { return m_Space->IsSrgb(); }
        // Of the first, second or third part (0 to 2).
        float MinValue(int component) const { return m_Space->GetMinValue(component); }
        float MaxValue(int component) const { return m_Space->GetMaxValue(component); }
        ColorParts Parts(ui::Color color) const;
        // The nearest colour that sRGB has.
        ui::Color Color(ColorParts parts) const;
        ColorParts Convert(ColorParts parts, const ColorProfile& to, gfx::colorspace::RenderIntent intent = gfx::colorspace::RenderIntent::Perceptual) const;
        KILN_INTERNAL const gfx::colorspace::ColorSpacePtr& Space() const { return m_Space; }
    private:
        gfx::colorspace::ColorSpacePtr m_Space;
    };
    std::shared_ptr<const ColorProfile> ColorProfileOf(NamedColorSpace space);

    // An RGB space of your own: where its colours are (CIE x and y; sRGB's when left alone), and how its
    // values are encoded: the ICC curve (a x + b)^gamma + e from d on, c x + f below it, or your functions.
    struct RgbProfile {
        float redX = 0.640f, redY = 0.330f, greenX = 0.300f, greenY = 0.600f, blueX = 0.150f, blueY = 0.060f;
        float whiteX = 0.31271f, whiteY = 0.32902f;
        double gamma = 1, curveA = 1, curveB = 0, curveC = 0, curveD = 0, curveE = 0, curveF = 0;
        kiln::Function<double(double)> encode, decode;      // from linear light, and to it; both or neither
        float min = 0, max = 1;
    };
    std::shared_ptr<const ColorProfile> RgbColorProfile(const std::string& name, const RgbProfile& profile);
    // An RGB space under another white (CIE x and y); others stay as they are.
    std::shared_ptr<const ColorProfile> ColorProfileUnderWhite(const ColorProfile& profile, float whiteX, float whiteY);

    // Between two colours as the eye sees it (in Oklab): how colours animate.
    ui::Color MixedColor(ui::Color start, ui::Color end, float fraction);

}
