#include "kiln/foundation/platform/Pictures.h"

#include "kiln/runtime/TaskDispatchers.h"

namespace kiln::foundation::platform {

    namespace {
        gfx::Palette Generate(const gfx::ImageBitmap& picture, const ImageColorsOptions& o) {
            auto b = gfx::Palette::From(picture);
            b.MaximumColorCount(o.maximumColors).ResizeBitmapArea(o.maximumArea);
            if (o.right > o.left && o.bottom > o.top) b.SetRegion(o.left, o.top, o.right, o.bottom);
            if (o.keepExtremes) b.ClearFilters();
            if (o.filter) b.AddFilter([f = o.filter](std::uint32_t argb, const std::array<float, 3>&) { return f(ui::Color(argb)); });
            for (const auto& t : o.targets) b.AddTarget(t);
            return b.Generate();
        }
        const gfx::PaletteTarget& TargetOf(ImageTone t) {
            switch (t) {
                case ImageTone::LightVibrant: return gfx::PaletteTarget::LightVibrant();
                case ImageTone::DarkVibrant: return gfx::PaletteTarget::DarkVibrant();
                case ImageTone::Muted: return gfx::PaletteTarget::Muted();
                case ImageTone::LightMuted: return gfx::PaletteTarget::LightMuted();
                case ImageTone::DarkMuted: return gfx::PaletteTarget::DarkMuted();
                default: return gfx::PaletteTarget::Vibrant();
            }
        }
    }
    int ImageColors::Find(ImageTone tone) const { return IndexOf(m_P.SwatchFor(TargetOf(tone))); }
    int ImageColors::Target(int index) const {
        constexpr std::size_t tones = 6;      // Palette::From adds these before the options' own
        const auto i = tones + std::size_t(index);
        return index >= 0 && i < m_P.Targets().size() ? IndexOf(m_P.SwatchFor(m_P.Targets()[i])) : -1;
    }
    ImageColors ColorsOf(const gfx::ImageBitmap& picture, const ImageColorsOptions& options) { return ImageColors(Generate(picture, options)); }
    void OnImageColors(const gfx::ImageBitmap& picture, const ImageColorsOptions& options, kiln::Function<void(const ImageColors&)> callback, rt::Key key) {
        using Callback = kiln::Function<void(const ImageColors&)>;
        auto& c = *rt::Composition::Current();
        auto latest = c.Remember<std::shared_ptr<Callback>>([] { return std::make_shared<Callback>(); }, {}, key);
        *latest = std::move(callback);
        c.LaunchedEffect(rt::Keys(picture.Pixels(), options.maximumColors, options.maximumArea, options.left, options.top, options.right, options.bottom, options.keepExtremes),
            [latest, picture, options] {
                return [](std::shared_ptr<Callback> latest, gfx::ImageBitmap picture, ImageColorsOptions options) -> rt::Task<> {
                    if (!picture.Pixels()) co_return;
                    const gfx::Palette p = co_await rt::WithContext(rt::TaskDispatchers::Platform().Default(), [picture, options] { return Generate(picture, options); });
                    if (*latest) (*latest)(ImageColors(p));
                }(latest, picture, options);
            }, key);
    }

    Hsl ToHsl(ui::Color color) { const auto h = gfx::color_utils::ColorToHsl(color.argb); return { h[0], h[1], h[2] }; }
    ui::Color FromHsl(const Hsl& h) { return ui::Color(gfx::color_utils::HslToColor({ h.hue, h.saturation, h.lightness })); }
    double Luminance(ui::Color color) { return gfx::color_utils::CalculateLuminance(color.argb); }
    double Contrast(ui::Color f, ui::Color b) { return gfx::color_utils::CalculateContrast(f.argb, b.argb); }
    int MinimumAlpha(ui::Color f, ui::Color b, float contrast) { return gfx::color_utils::CalculateMinimumAlpha(f.argb, b.argb, contrast); }
    ui::Color Over(ui::Color f, ui::Color b) { return ui::Color(gfx::color_utils::CompositeColors(f.argb, b.argb)); }

    std::string PathToSvg(const gfx::Path& path, bool wholeFile) { return gfx::ToSvg(path, wholeFile); }
    void AddSvgToPath(gfx::Path& path, const std::string& data) { gfx::AddSvg(path, data); }
    void ReversePath(const gfx::Path& path, gfx::Path& into) { into = gfx::Reverse(path); }
    int PathPartCount(const gfx::Path& path) { return int(gfx::Divide(path).size()); }
    bool PathPart(const gfx::Path& path, int index, gfx::Path& into) {
        auto parts = gfx::Divide(path);
        if (index < 0 || std::size_t(index) >= parts.size()) return false;
        into = std::move(parts[std::size_t(index)]);
        return true;
    }
    bool IsPathClockwise(const gfx::Path& path) { return gfx::ComputeDirection(path) == gfx::Path::Direction::Clockwise; }
    PathArea& RememberPathArea(rt::Key key) { return rt::Composition::Current()->RememberNew<PathArea>({}, key); }

    PathSteps::PathSteps(const gfx::Path& path, gfx::PathIterator::ConicEvaluation conics, float tolerance) {
        gfx::PathIterator it(path, conics, tolerance);
        while (it.HasNext()) m_All.push_back(it.Next());
    }
    ui::Offset PathSteps::Point(int index, int point) const { const auto p = At(index).points.at(std::size_t(point)); return { p.x, p.y }; }
    PathSteps StepsOf(const gfx::Path& path, bool keepConics, float tolerance) {
        using Conics = gfx::PathIterator::ConicEvaluation;
        return PathSteps(path, keepConics ? Conics::AsConic : Conics::AsQuadratics, tolerance);
    }

}
