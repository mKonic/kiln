#include "kiln/foundation/CallbackColor.h"

#include "kiln/ui/ColorSpace.h"

namespace kiln::foundation {

    namespace cs = gfx::colorspace;

    ColorParts ColorProfile::Parts(ui::Color color) const {
        const auto v = cs::ConvertColor(color, m_Space);
        return { v[0], v[1], v[2], v[3] };
    }
    ui::Color ColorProfile::Color(ColorParts p) const { return cs::ColorFromSpace(p.first, p.second, p.third, p.alpha, m_Space); }
    ColorParts ColorProfile::Convert(ColorParts p, const ColorProfile& to, cs::RenderIntent intent) const {
        const auto v = cs::Connect(m_Space, to.m_Space, intent).Transform(p.first, p.second, p.third);
        return { v[0], v[1], v[2], p.alpha };
    }

    std::shared_ptr<const ColorProfile> ColorProfileOf(NamedColorSpace space) {
        using S = cs::ColorSpaces;
        const cs::ColorSpacePtr& s = [&]() -> const cs::ColorSpacePtr& {
            switch (space) {
                case NamedColorSpace::Srgb: break;
                case NamedColorSpace::LinearSrgb: return S::LinearSrgb();
                case NamedColorSpace::ExtendedSrgb: return S::ExtendedSrgb();
                case NamedColorSpace::LinearExtendedSrgb: return S::LinearExtendedSrgb();
                case NamedColorSpace::Bt709: return S::Bt709();
                case NamedColorSpace::Bt2020: return S::Bt2020();
                case NamedColorSpace::DciP3: return S::DciP3();
                case NamedColorSpace::DisplayP3: return S::DisplayP3();
                case NamedColorSpace::Ntsc1953: return S::Ntsc1953();
                case NamedColorSpace::SmpteC: return S::SmpteC();
                case NamedColorSpace::AdobeRgb: return S::AdobeRgb();
                case NamedColorSpace::ProPhotoRgb: return S::ProPhotoRgb();
                case NamedColorSpace::Aces: return S::Aces();
                case NamedColorSpace::Acescg: return S::Acescg();
                case NamedColorSpace::CieXyz: return S::CieXyz();
                case NamedColorSpace::CieLab: return S::CieLab();
                case NamedColorSpace::Bt2020Hlg: return S::Bt2020Hlg();
                case NamedColorSpace::Bt2020Pq: return S::Bt2020Pq();
                case NamedColorSpace::Oklab: return S::Oklab();
            }
            return S::Srgb();
        }();
        return std::make_shared<ColorProfile>(s);
    }
    std::shared_ptr<const ColorProfile> RgbColorProfile(const std::string& name, const RgbProfile& p) {
        std::vector<float> primaries{ p.redX, p.redY, p.greenX, p.greenY, p.blueX, p.blueY };
        const cs::WhitePoint white{ p.whiteX, p.whiteY };
        if (p.encode && p.decode)
            return std::make_shared<ColorProfile>(std::make_shared<cs::Rgb>(name, std::move(primaries), white, p.encode, p.decode, p.min, p.max));
        cs::TransferParameters curve;
        curve.gamma = p.gamma; curve.a = p.curveA; curve.b = p.curveB; curve.c = p.curveC; curve.d = p.curveD; curve.e = p.curveE; curve.f = p.curveF;
        return std::make_shared<ColorProfile>(std::make_shared<cs::Rgb>(name, std::move(primaries), white, curve));
    }
    std::shared_ptr<const ColorProfile> ColorProfileUnderWhite(const ColorProfile& profile, float x, float y) {
        return std::make_shared<ColorProfile>(cs::Adapt(profile.Space(), { x, y }));
    }
    ui::Color MixedColor(ui::Color start, ui::Color end, float fraction) { return ui::Lerp(start, end, fraction); }

}
