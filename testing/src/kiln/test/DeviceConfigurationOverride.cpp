#include "kiln/test/DeviceConfigurationOverride.h"

#include "kiln/foundation/Compose.h"
#include "kiln/foundation/Subcompose.h"
#include "kiln/ui/Configuration.h"
#include "kiln/ui/Locals.h"
#include "kiln/ui/PlatformServices.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <utility>

#if defined(__ANDROID__)
#include <unicode/uloc.h>
#endif

namespace kiln::test {
    namespace {
        using Override = DeviceConfigurationOverride;
        Override ChangeConfiguration(kiln::Function<void(ui::Configuration&)> change) {
            return Override([change = std::move(change)](Override::Content content) {
                auto& c = *rt::Composition::Current();
                auto config = c.Read(ui::LocalConfiguration);
                change(config);
                c.Provide(ui::LocalConfiguration, std::move(config), std::move(content));
            });
        }
        struct TestWindowInfo final : ui::WindowInfo {
            TestWindowInfo(const ui::WindowInfo* original, ui::DpSize size, ui::Density density)
                : original(original), size(size), pixels{density.RoundToPx(size.width), density.RoundToPx(size.height)} {}
            bool IsWindowFocused() const override { return ui::IsWindowFocused(original); }
            ui::PointerKeyboardModifiers KeyboardModifiers() const override {
                return original ? original->KeyboardModifiers() : ui::WindowInfo::KeyboardModifiers();
            }
            ui::IntSize ContainerSize() const override { return pixels; }
            ui::DpSize ContainerDpSize() const override { return size; }
            const ui::WindowInfo* original;
            ui::DpSize size;
            ui::IntSize pixels;
        };
        int ScreenLayoutSize(int w, int h) {
            const int shortSide = std::min(w, h), longSide = std::max(w, h);
            if (longSide < 470) return 0x01 | 0x10; // small, not long
            const int size = longSide >= 960 && shortSide >= 720 ? 4 : longSide >= 640 && shortSide >= 480 ? 3 : 2;
            return size | (std::int64_t(longSide) * 3 / 5 >= shortSide - 1 ? 0x20 : 0x10);
        }
    }

    void SetScreenSize(ui::Configuration& c, ui::DpSize size) {
        using C = ui::Configuration;
        c.screenWidthDp = ui::RoundJava(size.width.value);
        c.screenHeightDp = ui::RoundJava(size.height.value);
        c.smallestScreenWidthDp = std::min(c.screenWidthDp, c.screenHeightDp);
        c.orientation = c.screenWidthDp > c.screenHeightDp ? C::kOrientationLandscape : C::kOrientationPortrait;
        c.screenLayout = (c.screenLayout & ~0x3f) | ScreenLayoutSize(c.screenWidthDp, c.screenHeightDp);
    }

    DeviceConfigurationOverride DeviceConfigurationOverride::Then(DeviceConfigurationOverride other) const {
        return DeviceConfigurationOverride([first = *this, other = std::move(other)](Content content) {
            first.Override([other, content = std::move(content)] { other.Override(content); });
        });
    }
    DeviceConfigurationOverride DeviceConfigurationOverride::DarkMode(bool enabled) {
        return ChangeConfiguration([enabled](ui::Configuration& c) {
            using C = ui::Configuration;
            c.uiMode = (c.uiMode & ~C::kUiModeNightMask) | (enabled ? C::kUiModeNightYes : C::kUiModeNightNo);
        });
    }
    DeviceConfigurationOverride DeviceConfigurationOverride::RoundScreen(bool enabled) {
        return ChangeConfiguration([enabled](ui::Configuration& c) {
            c.screenLayout = (c.screenLayout & ~ui::Configuration::kScreenLayoutRoundMask) |
                (enabled ? ui::Configuration::kScreenLayoutRoundYes : 0x100);
        });
    }
    DeviceConfigurationOverride DeviceConfigurationOverride::FontScale(float scale) {
        if (!(scale > 0) || !std::isfinite(scale)) throw std::invalid_argument("FontScale must be positive and finite");
        return DeviceConfigurationOverride([scale](Content content) {
            auto& c = *rt::Composition::Current();
            auto density = c.Read(ui::LocalDensity);
            density.fontScale = scale;
            c.Provide(ui::LocalDensity, density, [scale, content = std::move(content)] {
                ChangeConfiguration([scale](ui::Configuration& config) { config.fontScale = scale; }).Override(content);
            });
        });
    }
    DeviceConfigurationOverride DeviceConfigurationOverride::FontWeightAdjustment(int adjustment) {
        return DeviceConfigurationOverride([adjustment](Content content) {
            auto& c = *rt::Composition::Current();
            auto density = c.Read(ui::LocalDensity);
            density.fontWeightAdjustment = adjustment;
            c.Provide(ui::LocalDensity, density, [adjustment, content = std::move(content)] {
                ChangeConfiguration([adjustment](ui::Configuration& config) { config.fontWeightAdjustment = adjustment; }).Override(content);
            });
        });
    }
    DeviceConfigurationOverride DeviceConfigurationOverride::Locales(text::LocaleList locales) {
        std::vector<std::string> tags;
        for (const auto& locale : locales) tags.push_back(locale.ToLanguageTag());
        bool rtl = false;
        if (!locales.IsEmpty()) {
#if defined(__ANDROID__)
            rtl = uloc_isRightToLeft(tags.front().c_str());
#else
            // The host does not ship ICU's likely-script data. Recognize explicit RTL
            // scripts and the usual RTL languages when no script was supplied.
            const auto& first = locales[0];
            static constexpr std::string_view scripts[]{"Adlm", "Arab", "Hebr", "Mand", "Nkoo", "Rohg", "Samr", "Syrc", "Thaa"};
            static constexpr std::string_view languages[]{"ar", "ckb", "dv", "fa", "he", "iw", "ji", "ks", "ps", "sd", "ug", "ur", "yi"};
            rtl = first.Script().empty() ? std::ranges::find(languages, first.Language()) != std::end(languages)
                                         : std::ranges::find(scripts, first.Script()) != std::end(scripts);
#endif
        }
        return DeviceConfigurationOverride([tags = std::move(tags), rtl](Content content) {
            auto override = ChangeConfiguration([tags](ui::Configuration& c) { c.locales = tags; });
            if (!tags.empty()) override = override.Then(LayoutDirection(rtl ? ui::LayoutDirection::Rtl : ui::LayoutDirection::Ltr));
            override.Override([tags, content = std::move(content)] {
                rt::Composition::Current()->Provide(ui::LocalLocaleList, std::optional{tags}, content);
            });
        });
    }
    DeviceConfigurationOverride DeviceConfigurationOverride::Keyboard(int type, bool hardHidden, bool hidden) {
        return ChangeConfiguration([=](ui::Configuration& c) {
            c.keyboard = type;
            c.hardKeyboardHidden = hardHidden ? ui::Configuration::kHardKeyboardHiddenYes : ui::Configuration::kHardKeyboardHiddenNo;
            c.keyboardHidden = hidden ? 2 : 1; // KEYBOARDHIDDEN_YES / NO
        });
    }
    DeviceConfigurationOverride DeviceConfigurationOverride::Navigation(int type, bool hidden) {
        return ChangeConfiguration([=](ui::Configuration& c) {
            c.navigation = type;
            c.navigationHidden = hidden ? 2 : 1; // NAVIGATIONHIDDEN_YES / NO
        });
    }
    DeviceConfigurationOverride DeviceConfigurationOverride::Touchscreen(bool enabled) {
        return ChangeConfiguration([=](ui::Configuration& c) {
            c.touchscreen = enabled ? ui::Configuration::kTouchscreenFinger : ui::Configuration::kTouchscreenNoTouch;
        });
    }
    DeviceConfigurationOverride DeviceConfigurationOverride::UiMode(int type) {
        return ChangeConfiguration([=](ui::Configuration& c) {
            constexpr int mask = ui::Configuration::kUiModeTypeMask;
            c.uiMode = (c.uiMode & ~mask) | (type & mask);
        });
    }
    DeviceConfigurationOverride DeviceConfigurationOverride::WindowInsets(InsetTypes types, std::vector<ui::InsetsRect> cutouts) {
        return DeviceConfigurationOverride([types, cutouts = std::move(cutouts)](Content content) {
            auto& c = *rt::Composition::Current();
            auto& holder = c.RememberNew<ui::WindowInsetsHolder>({}, {});
            holder.SetHasInsets(true);
            holder.SetCutoutRects(cutouts);
            for (std::size_t i = 0; i < types.size(); ++i) {
                const auto kind = static_cast<ui::InsetsType>(i);
                holder.Set(kind, types[i].visible ? types[i].value : ui::InsetsValue{});
                holder.SetIgnoringVisibility(kind, types[i].ignoringVisibility);
                holder.SetVisible(kind, types[i].visible);
            }
            c.Provide(ui::LocalWindowInsets, &holder, std::move(content));
        });
    }
    DeviceConfigurationOverride DeviceConfigurationOverride::LayoutDirection(ui::LayoutDirection direction) {
        return DeviceConfigurationOverride([direction](Content content) {
            rt::Composition::Current()->Provide(ui::LocalLayoutDirection, direction, [direction, content = std::move(content)] {
                ChangeConfiguration([direction](ui::Configuration& c) {
                    c.screenLayout = (c.screenLayout & ~0xc0) | (direction == ui::LayoutDirection::Rtl ? 0x80 : 0x40);
                }).Override(content);
            });
        });
    }
    DeviceConfigurationOverride DeviceConfigurationOverride::ForcedSize(ui::DpSize size) {
        if (size.Specified() && (size.width.value < 0 || size.height.value < 0 ||
                                !std::isfinite(size.width.value) || !std::isfinite(size.height.value)))
            throw std::invalid_argument("ForcedSize requires finite non-negative dimensions or DpSize::Unspecified()");
        return DeviceConfigurationOverride([size](Content content) {
            foundation::SubcomposeLayout({}, [size, content = std::move(content)](foundation::SubcomposeMeasureScope& s, const ui::Constraints& c) {
                // DensityForcedSize: reduce density only if the requested dp size does not fit,
                // then floor to whole Android dpi so pixel rounding still fits the constraints.
                ui::Density density = s;
                if (size.Specified()) {
                    auto fit = [&](ui::Dp dp, int max) { return dp.value > 0 && max != ui::Constraints::Infinity ? float(max) / dp.value : density.density; };
                    density.density = std::min({density.density, fit(size.width, c.maxWidth), fit(size.height, c.maxHeight)});
                }
                const auto dpi = std::max(1, int(std::floor(density.density * 160)));
                density.density = float(dpi) / 160;
                const auto measurables = s.Subcompose(rt::Key(0), [size, density, dpi, content] {
                    auto& compose = *rt::Composition::Current();
                    compose.Provide(ui::LocalDensity, density, [size, dpi, content] {
                        ChangeConfiguration([dpi](ui::Configuration& config) { config.densityDpi = dpi; }).Override([size, content] {
                            auto modifier = size.Specified() ? foundation::SizeMod({}, size.width, size.height) : ui::Modifier{};
                            foundation::Box(modifier, ui::Alignment::TopStart(), true, content);
                        });
                    });
                });
                if (measurables.empty()) return s.Layout(c.minWidth, c.minHeight);
                auto& p = measurables.front()->Measure(c);
                return s.Layout(p.Width(), p.Height(), [&p](ui::PlacementScope& ps) { ps.Place(p, 0, 0); });
            });
        });
    }
    DeviceConfigurationOverride DeviceConfigurationOverride::WindowSize(ui::DpSize size) {
        if (!size.Specified()) throw std::invalid_argument("WindowSize requires explicit dimensions");
        return ForcedSize(size).Then(DeviceConfigurationOverride([size](Content content) {
            auto& c = *rt::Composition::Current();
            const auto* original = c.Read(ui::LocalWindowInfo);
            const auto density = c.Read(ui::LocalDensity);
            auto& info = c.RememberNew<TestWindowInfo>(rt::Keys(original, density.density, size.width.value, size.height.value), {}, original, size, density);
            c.Provide(ui::LocalWindowInfo, static_cast<const ui::WindowInfo*>(&info), [size, content = std::move(content)] {
                ChangeConfiguration([size](ui::Configuration& c) { SetScreenSize(c, size); }).Override(content);
            });
        }));
    }
}
